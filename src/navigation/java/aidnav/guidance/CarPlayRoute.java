package aidnav.guidance;

import java.io.UnsupportedEncodingException;
import java.util.zip.CRC32;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.ManeuverDescriptor_Status.Maneuver_1;

/** CPQ1 wire snapshot from the authenticated iAP2 route producer. */
final class CarPlayRoute {
    static final int SIZE = 636;
    private static final int GUIDING = 1, ARRIVED = 2, OBSERVED_STATE_6 = 6;
    private static final long LEASE_MS = 3000, ACTIVE_MS = 120000, ARRIVAL_MS = 5000;
    private static final int UNKNOWN_ANGLE = 1000, MAX_ROAD_BYTES = 76;
    private static final int ROUNDABOUT_JUNCTION = 4, INSTRUCTION_FALLBACK = 8;
    private static final int AHEAD = 0, LEFT = 64, RIGHT = 192, BACK = 128;
    private static final int SLIGHT_LEFT = 32, SLIGHT_RIGHT = 224;
    private static final int SHARP_LEFT = 96, SHARP_RIGHT = 160;

    final long boot, processStart, generation, epoch, serial, publishedAt, statusAt, openedAt, pid;
    final boolean live;
    private final int state;
    private final GuidanceSnapshot guidance;

    private CarPlayRoute(byte[] bytes, int flags, int state, String turnText) {
        boot = u64(bytes, 8);
        processStart = u64(bytes, 16);
        generation = u64(bytes, 24);
        epoch = u64(bytes, 32);
        serial = u64(bytes, 40);
        publishedAt = u64(bytes, 48);
        statusAt = u64(bytes, 56);
        pid = u32(bytes, 64);
        openedAt = u64(bytes, 624);
        live = (flags & 1) != 0;
        this.state = state;
        boolean active = (flags & 2) != 0;
        int index = (int)u32(bytes, 76);
        int arrow = state == ARRIVED ? descriptor(Maneuver_1.MAIN_ELEMENT_ARRIVED, AHEAD) :
                index < 0 ? 0 : maneuver((int)u32(bytes, 92), (int)u32(bytes, 96),
                                         (int)u32(bytes, 100), (int)u32(bytes, 104),
                                         (flags & ROUNDABOUT_JUNCTION) != 0);
        long distance = u32(bytes, 80);
        boolean guiding = active && (state == GUIDING || state == OBSERVED_STATE_6);
        boolean step = guiding && index >= 0;
        boolean instruction = (flags & INSTRUCTION_FALLBACK) != 0;
        int meters = step && distance <= Integer.MAX_VALUE ?
                (int)distance : -1;
        // CPQ1 stores signed 32-bit metres and seconds, with -1 for an unknown field.
        Destination destination = guiding ?
                Destination.encode((int)u32(bytes, 84), (int)u32(bytes, 88)) : Destination.UNKNOWN;
        guidance = new GuidanceSnapshot(generation, serial, epoch, active, meters,
                step && !instruction ? turnText : "", step && instruction ? turnText : "",
                active ? arrow >>> 8 : 0, active ? arrow & 255 : 0, destination);
    }

    static CarPlayRoute decode(byte[] bytes, long expectedBoot) throws UnsupportedEncodingException {
        if (bytes.length != SIZE || u32(bytes, 0) != 0x43505131L ||
                u16(bytes, 6) != SIZE ||
                expectedBoot == 0 || u64(bytes, 8) != expectedBoot || !crcValid(bytes)) return null;

        long start = u64(bytes, 16), generation = u64(bytes, 24), epoch = u64(bytes, 32);
        long pub = u64(bytes, 48), status = u64(bytes, 56), opened = u64(bytes, 624);
        int flags = (int)u32(bytes, 68), state = (int)u32(bytes, 72);
        int index = (int)u32(bytes, 76), type = (int)u32(bytes, 92), angle = (int)u32(bytes, 96);
        int side = (int)u32(bytes, 100), exit = (int)u32(bytes, 104);
        boolean live = (flags & 1) != 0, active = (flags & 2) != 0;
        int version = u16(bytes, 4);
        boolean selectedStep = active && index >= 0 && state != ARRIVED;
        if (!(version == 1 && flags >= 0 && flags <= 3 ||
                version == 2 && flags == (3 | ROUNDABOUT_JUNCTION) && selectedStep ||
                version == 3 && flags >= 0 && flags <= 15 &&
                        ((flags & (ROUNDABOUT_JUNCTION | INSTRUCTION_FALLBACK)) == 0 || selectedStep)) ||
                u32(bytes, 64) == 0 || start <= 0 || u64(bytes, 40) <= 0 || pub <= 0 ||
                generation < 0 || epoch < 0 || status < 0 || status > pub ||
                opened < 0 || opened > pub || (generation == 0) != (opened == 0) ||
                status > 0 && (opened == 0 || status < opened) ||
                live && generation == 0 ||
                active && (!live || status == 0 || epoch == 0 ||
                        state != GUIDING && state != ARRIVED && state != OBSERVED_STATE_6) ||
                state == OBSERVED_STATE_6 && (index < 0 || type < 0 || u32(bytes, 80) > Integer.MAX_VALUE) ||
                !active && state != 0 ||
                index < -1 || index > 65534 || type < -1 || type > 53 ||
                (angle < -360 || angle > 360) && angle != UNKNOWN_ANGLE ||
                side < -1 || side > 1 || exit != (type >= 28 && type <= 46 ? type - 27 : -1)) return null;

        int currentLength = u16(bytes, 108), nextLength = u16(bytes, 110);
        if (!padded(bytes, 112, currentLength) || !padded(bytes, 368, nextLength)) return null;
        String turnText = road(bytes, 368, nextLength);
        if (version == 3 && (nextLength != 0 && (!selectedStep || turnText.length() == 0) ||
                (flags & INSTRUCTION_FALLBACK) != 0 && nextLength == 0)) return null;
        return new CarPlayRoute(bytes, flags, state, turnText);
    }

    boolean fresh(long now) {
        return now >= publishedAt && now - publishedAt < LEASE_MS;
    }

    GuidanceSnapshot snapshot(long now) {
        if (!fresh(now) || !live ||
                guidance.active && now - statusAt >= (state == ARRIVED ? ARRIVAL_MS : ACTIVE_MS)) return null;
        return guidance;
    }

    private static boolean padded(byte[] bytes, int offset, int length) {
        if (length > 255) return false;
        for (int i = length; i < 256; ++i) {
            if (bytes[offset + i] != 0) return false;
        }
        return true;
    }

    private static String road(byte[] bytes, int offset, int length) throws UnsupportedEncodingException {
        // Validate the entire UTF-8 field before choosing a whole-character FID 20 prefix.
        String decoded = new String(bytes, offset, length, "UTF-8");
        byte[] canonical = decoded.getBytes("UTF-8");
        if (canonical.length != length) return "";
        for (int i = 0; i < length; ++i) {
            if (canonical[i] != bytes[offset + i] || canonical[i] == 0) return "";
        }
        int cutoff = Math.min(length, MAX_ROAD_BYTES);
        while (cutoff < length && (bytes[offset + cutoff] & 0xc0) == 0x80) --cutoff;
        return new String(bytes, offset, cutoff, "UTF-8");
    }

    private static int descriptor(int main, int direction) { return main << 8 | direction; }

    /** Model the arrow, including a roundabout exit direction. BAP has no exit-ordinal field. */
    private static int maneuver(int type, int angle, int side, int exit, boolean junctionRoundabout) {
        boolean leftTraffic = side == 1;
        boolean knownAngle = angle >= -180 && angle <= 180;
        boolean angled = knownAngle && angle != 0;
        int turn = Maneuver_1.MAIN_ELEMENT_TURN;
        int roundabout = leftTraffic ? Maneuver_1.MAIN_ELEMENT_ROUNDABOUT_TRS_LEFT :
                Maneuver_1.MAIN_ELEMENT_ROUNDABOUT_TRS_RIGHT;
        if (exit > 0) {
            // The ordinal supplies an approximate direction when the phone omits geometry.
            // Some apps use zero as a placeholder even for a numbered exit.
            int direction = angled ? roundaboutDirection(angle) :
                    exit == 1 ? (leftTraffic ? LEFT : RIGHT) : exit == 2 ? AHEAD :
                    exit == 3 ? (leftTraffic ? RIGHT : LEFT) : BACK;
            return descriptor(roundabout, direction);
        }
        if (type == 6 || junctionRoundabout && genericJunctionType(type)) {
            return knownAngle ? descriptor(roundabout, roundaboutDirection(angle)) :
                    descriptor(Maneuver_1.MAIN_ELEMENT_PREPARE_ROUNDABOUT, AHEAD);
        }
        switch (type) {
            case -1: return 0;
            case 0: case 5: case 15: case 17:
                return descriptor(Maneuver_1.MAIN_ELEMENT_FOLLOW_STREET, AHEAD);
            case 1: return descriptor(turn, LEFT);
            case 2: return descriptor(turn, RIGHT);
            case 3: return descriptor(turn, AHEAD);
            case 4: case 18: case 26:
                return descriptor(Maneuver_1.MAIN_ELEMENT_UTURN,
                        (angled ? angle < 0 : !leftTraffic) ? LEFT : RIGHT);
            case 7: return descriptor(leftTraffic ? Maneuver_1.MAIN_ELEMENT_EXIT_ROUNDABOUT_TRS_LEFT :
                    Maneuver_1.MAIN_ELEMENT_EXIT_ROUNDABOUT_TRS_RIGHT, leftTraffic ? LEFT : RIGHT);
            case 8: case 9:
                return descriptor(turn, (angled ? angle < 0 : leftTraffic) ? SLIGHT_LEFT : SLIGHT_RIGHT);
            case 10: case 12: case 27: return descriptor(Maneuver_1.MAIN_ELEMENT_ARRIVED, AHEAD);
            case 11: case 16: case 51:
                return knownAngle ? descriptor(turn, turnDirection(angle)) :
                        descriptor(Maneuver_1.MAIN_ELEMENT_NO_INFO, AHEAD);
            case 13: case 22: case 49: return descriptor(turn, SLIGHT_LEFT);
            case 14: case 23: case 50: return descriptor(turn, SLIGHT_RIGHT);
            case 19: return descriptor(roundabout, BACK);
            case 20: return descriptor(turn, knownAngle && angle < -22 ? turnDirection(angle) : LEFT);
            case 21: return descriptor(turn, knownAngle && angle > 22 ? turnDirection(angle) : RIGHT);
            case 24: return descriptor(Maneuver_1.MAIN_ELEMENT_ARRIVED, LEFT);
            case 25: return descriptor(Maneuver_1.MAIN_ELEMENT_ARRIVED, RIGHT);
            case 47: return descriptor(turn, SHARP_LEFT);
            case 48: return descriptor(turn, SHARP_RIGHT);
            case 52: return descriptor(Maneuver_1.MAIN_ELEMENT_CHANGE_LANE, LEFT);
            case 53: return descriptor(Maneuver_1.MAIN_ELEMENT_CHANGE_LANE, RIGHT);
            default: return descriptor(Maneuver_1.MAIN_ELEMENT_NO_INFO, AHEAD);
        }
    }

    private static boolean genericJunctionType(int type) {
        // Keep explicit exit, arrival and directional commands authoritative.
        return type == -1 || type == 0 || type == 3 || type == 5 ||
                type == 11 || type == 16 || type == 51;
    }

    private static int roundaboutDirection(int angle) {
        return ((int)Math.round(-angle / 22.5) * 16) & 255;
    }

    private static int turnDirection(int angle) {
        int magnitude = Math.abs(angle);
        if (magnitude <= 22) return AHEAD;
        if (magnitude <= 67) return angle < 0 ? SLIGHT_LEFT : SLIGHT_RIGHT;
        if (magnitude <= 112) return angle < 0 ? LEFT : RIGHT;
        return angle < 0 ? SHARP_LEFT : SHARP_RIGHT;
    }

    static int u16(byte[] bytes, int offset) {
        return (bytes[offset] & 255) << 8 | bytes[offset + 1] & 255;
    }

    static long u32(byte[] bytes, int offset) {
        return (long)u16(bytes, offset) << 16 | u16(bytes, offset + 2);
    }

    static long u64(byte[] bytes, int offset) {
        return u32(bytes, offset) << 32 | u32(bytes, offset + 4);
    }

    static boolean crcValid(byte[] bytes) {
        int offset = bytes.length - 4;
        CRC32 crc = new CRC32();
        crc.update(bytes, 0, offset);
        return crc.getValue() == u32(bytes, offset);
    }
}
