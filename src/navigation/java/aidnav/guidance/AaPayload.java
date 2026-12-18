package aidnav.guidance;

/** The bounded protobuf subset used by AA NavigationStatus/NextTurn/NextTurnDistance. */
final class AaPayload {
    private static final int MAX_ROAD_INPUT_BYTES = 4096;

    static int status(byte[] bytes) throws Malformed {
        Reader in = new Reader(bytes);
        int status = -1;
        while (in.next()) {
            if (in.field == 1) status = in.number();
            else in.skip();
        }
        if (!in.has(1)) throw new Malformed();
        return status;
    }

    static Turn turn(byte[] bytes) throws Malformed {
        Reader in = new Reader(bytes);
        String road = "";
        int side = -1, event = -1, number = -1, angle = -1;
        while (in.next()) {
            switch (in.field) {
                case 1: road = in.road(false); break;
                case 2: side = in.number(); break;
                case 3: event = in.number(); break;
                case 4: in.blob(); break; // Optional icon. Keep only native descriptor data.
                case 5: number = in.number(); break;
                case 6: angle = in.number(); break;
                default: in.skip();
            }
        }
        if (!in.has(3)) throw new Malformed();
        return new Turn(road, roadPrefix(road), "", event, side, event, number, angle);
    }

    static int distance(byte[] bytes) throws Malformed {
        Reader in = new Reader(bytes);
        int meters = -1;
        while (in.next()) {
            switch (in.field) {
                case 1: meters = in.number(); break;
                case 2:
                case 3:
                case 4: in.number(); break; // Seconds and display values do not define meters.
                default: in.skip();
            }
        }
        return meters >= 0 ? meters : -1;
    }

    static String roadPrefix(String text) {
        String prefix = GuidanceSnapshot.displayPrefix(text);
        return prefix.trim().length() == 0 ? "" : prefix;
    }

    static final class Turn {
        final String roadIdentity, road, instruction;
        final int wireType;
        final int side;
        final int event;
        final int number;
        final int angle;

        Turn(String roadIdentity, String road, String instruction, int wireType, int side, int event, int number,
             int angle) {
            this.roadIdentity = roadIdentity;
            this.road = road;
            this.instruction = instruction;
            this.wireType = wireType;
            this.side = side;
            this.event = event;
            this.number = number;
            this.angle = angle;
        }

        boolean sameStep(Turn other, String lastInstruction) {
            // Different wire types may share the same displayed descriptor.
            if (other == null || wireType != other.wireType || side != other.side || event != other.event ||
                    number != other.number || angle != other.angle || !roadIdentity.equals(other.roadIdentity))
                return false;
            // A named step may omit instruction text. Compare against the last
            // supplied instruction when two named steps have different wording.
            return instruction.equals(lastInstruction) || road.length() != 0 &&
                    (instruction.length() == 0 || lastInstruction.length() == 0);
        }
    }

    static class Malformed extends Exception {
        private static final long serialVersionUID = 1L;
    }

    static final class Truncated extends Malformed {
        private static final long serialVersionUID = 1L;
    }

    static final class Reader {
        final byte[] bytes;
        final int end;
        int offset;
        int field;
        int wire;
        int seen;

        Reader(byte[] bytes) { this(bytes, 0, bytes.length); }

        private Reader(byte[] bytes, int offset, int end) {
            this.bytes = bytes;
            this.offset = offset;
            this.end = end;
        }

        boolean next() throws Malformed {
            if (offset == end) return false;
            long tag = varint();
            if (tag < 8 || tag > 0xffffffffL) throw new Malformed();
            field = (int) (tag >>> 3);
            wire = (int) tag & 7;
            return true;
        }

        boolean has(int index) { return (seen & (1 << index)) != 0; }

        void require(int expectedWire) throws Malformed {
            if (wire != expectedWire || has(field)) throw new Malformed();
            seen |= 1 << field;
        }

        int number() throws Malformed {
            long number = longNumber();
            if (number != (int) number) throw new Malformed();
            return (int) number;
        }

        long longNumber() throws Malformed {
            require(0);
            return varint();
        }

        Reader sub(boolean repeated) throws Malformed {
            requireLengthDelimited(repeated);
            int count = length();
            Reader child = new Reader(bytes, offset, offset + count);
            advance(count);
            return child;
        }

        private void requireLengthDelimited(boolean repeated) throws Malformed {
            if (!repeated) require(2);
            else if (wire != 2) throw new Malformed();
        }

        void blob() throws Malformed {
            require(2);
            advance(length());
        }

        String road(boolean repeated) throws Malformed {
            // The visible prefix is selected separately from the step identity.
            return turnText(repeated, MAX_ROAD_INPUT_BYTES);
        }

        String instruction() throws Malformed {
            // Keep the entire bounded instruction for maneuver identity.
            return turnText(false, AaGuidance.MAX_BODY_BYTES);
        }

        private String turnText(boolean repeated, int maximumInputBytes) throws Malformed {
            requireLengthDelimited(repeated);
            int count = length();
            if (count > maximumInputBytes) throw new Malformed();
            int textEnd = offset + count;
            try {
                String text = decodeText(textEnd, maximumInputBytes, true);
                return text.trim().length() == 0 ? "" : text;
            } catch (Malformed badUtf8) {
                // The envelope and field occurrence are already valid. Discard only this string.
                offset = textEnd;
                return "";
            }
        }

        String text(boolean repeated, int maximumBytes, boolean normalize) throws Malformed {
            requireLengthDelimited(repeated);
            int count = length();
            if (count > AaGuidance.MAX_BODY_BYTES) throw new Malformed();
            return decodeText(offset + count, maximumBytes, normalize);
        }

        private String decodeText(int textEnd, int maximumBytes, boolean normalize) throws Malformed {
            StringBuffer result = new StringBuffer();
            int used = 0;
            boolean atLimit = false;
            while (offset < textEnd) {
                int start = offset;
                int unicode = utf8Scalar(textEnd);
                if (normalize && (unicode < 32 || (unicode >= 127 && unicode <= 159))) unicode = ' ';
                int cost = unicode < 0x80 ? 1 : offset - start;
                if (used + cost > maximumBytes) atLimit = true;
                if (!atLimit) {
                    if (unicode <= 0xffff) {
                        result.append((char) unicode);
                    } else {
                        int pair = unicode - 0x10000;
                        result.append((char) (0xd800 + (pair >> 10)));
                        result.append((char) (0xdc00 + (pair & 0x3ff)));
                    }
                    used += cost;
                }
            }
            return result.toString();
        }

        private int utf8Scalar(int end) throws Malformed {
            int first = bytes[offset++] & 255;
            if (first < 0x80) return first;
            if (first < 0xc2 || first > 0xf4) throw new Malformed();
            int tails = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
            int scalar = first & (0x7f >> (tails + 1));
            if (end - offset < tails) throw new Truncated();
            for (int i = 0; i < tails; i++) {
                int tail = bytes[offset++] & 255;
                if ((tail & 0xc0) != 0x80) throw new Malformed();
                scalar = (scalar << 6) | (tail & 0x3f);
            }
            if ((tails == 2 && scalar < 0x800) || (tails == 3 && scalar < 0x10000) ||
                    (scalar >= 0xd800 && scalar <= 0xdfff) || scalar > 0x10ffff)
                throw new Malformed();
            return scalar;
        }

        void skip() throws Malformed {
            switch (wire) {
                case 0: varint(); return;
                case 1: advance(8); return;
                case 2: advance(length()); return;
                case 5: advance(4); return;
                default: throw new Malformed(); // Deprecated groups are outside this schema.
            }
        }

        int length() throws Malformed {
            long size = varint();
            if (size < 0 || size > Integer.MAX_VALUE) throw new Malformed();
            if (size > end - offset) throw new Truncated();
            return (int) size;
        }

        void advance(int count) throws Malformed {
            if (count > end - offset) throw new Truncated();
            offset += count;
        }

        long varint() throws Malformed {
            long value = 0;
            for (int shift = 0; shift < 64; shift += 7) {
                if (offset == end) throw new Truncated();
                int next = bytes[offset++] & 255;
                if (shift == 63 && next > 1) throw new Malformed();
                value |= (long) (next & 127) << shift;
                if (next < 128) return value;
            }
            throw new Malformed();
        }
    }
}
