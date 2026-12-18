package aidnav.guidance;

import aidnav.guidance.AaPayload.Malformed;
import aidnav.guidance.AaPayload.Reader;

/** Bounded AA NavigationNotification and NavigationCurrentPosition wire decoders. */
final class AaNavigation17 {
    static final int DISTANCE_UNCHANGED = Integer.MIN_VALUE;
    private static final int[] EVENT = {
        0, 1, 2, 9, 9, 3, 3, 4, 4, 5, 5, 6, 6, 3, 3, 4, 4,
        5, 5, 6, 6, 3, 3, 4, 4, 9, 9, 10, 10, 10, 0, 0, 13, 13, 13, 13,
        14, 16, 17, 19, 19, 19, 19, 11, 12, 11, 12, 16, 16, 17, 17
    };
    private static final int[] SIDE = {
        0, 0, 0, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2,
        1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 0, 0, 0, 1, 1, 2, 2,
        0, 0, 0, 0, 0, 1, 2, 1, 1, 2, 2, 1, 2, 1, 2
    };

    static final class State {
        final AaPayload.Turn turn;
        final boolean singleDestination;
        final String address;

        State(AaPayload.Turn turn, int destinations, String address) {
            this.turn = turn;
            singleDestination = destinations == 1;
            this.address = singleDestination ? address : null;
        }
    }

    static final class Position {
        final int nextMeters;
        final Destination destination;

        Position(int nextMeters, Destination destination) {
            this.nextMeters = nextMeters;
            this.destination = destination;
        }
    }

    static State state(byte[] body) throws Malformed {
        Reader reader = new Reader(body);
        AaPayload.Turn turn = null;
        String address = null;
        int steps = 0, destinations = 0;
        while (reader.next()) {
            switch (reader.field) {
                case 1:
                    AaPayload.Turn step = step(reader.sub(true));
                    if (steps++ == 0) turn = step;
                    break;
                case 2:
                    String candidate = address(reader.sub(true));
                    if (destinations++ == 0) address = candidate;
                    break;
                default: reader.skip();
            }
        }
        // 8007 has a singular next-step distance. The first ordered 8006 element describes it.
        return new State(turn, destinations, address);
    }

    private static AaPayload.Turn step(Reader reader) throws Malformed {
        int[] maneuver = {-1, -1, -1};
        String roadIdentity = "", road = "", instruction = "";
        while (reader.next()) {
            switch (reader.field) {
                case 1:
                    Reader turn = reader.sub(false);
                    while (turn.next()) {
                        if (turn.field <= 3) maneuver[turn.field - 1] = turn.number();
                        else turn.skip();
                    }
                    break;
                case 2: instruction = stepInstruction(reader.sub(false)); break;
                case 3: lane(reader.sub(true)); break;
                case 4:
                    Reader names = reader.sub(false);
                    while (names.next()) {
                        if (names.field != 1) { names.skip(); continue; }
                        String name = names.road(true);
                        if (road.length() == 0) {
                            road = AaPayload.roadPrefix(name);
                            // Preserve the first displayable name. If none are visible,
                            // keep the first nonempty input name for identity.
                            if (road.length() != 0 || roadIdentity.length() == 0) roadIdentity = name;
                        }
                    }
                    break;
                default: reader.skip();
            }
        }
        int type = maneuver[0];
        int index = type > 0 && type < EVENT.length ? type : 0;
        // Distinct clock directions are explicit in modern enums. No angle without an angle-bearing type.
        int angle = type == 33 || type == 35 ? maneuver[2] : -1;
        return new AaPayload.Turn(roadIdentity, road, instruction, type, SIDE[index], EVENT[index], maneuver[1], angle);
    }

    private static void lane(Reader reader) throws Malformed {
        while (reader.next()) {
            if (reader.field != 1) { reader.skip(); continue; }
            Reader directions = reader.sub(true);
            while (directions.next()) {
                if (directions.field == 1 || directions.field == 2) directions.number();
                else directions.skip();
            }
        }
    }

    private static String stepInstruction(Reader reader) throws Malformed {
        String instruction = "";
        while (reader.next()) {
            if (reader.field == 1) instruction = reader.instruction();
            else reader.skip();
        }
        return instruction;
    }

    private static void readText(Reader reader) throws Malformed {
        while (reader.next()) {
            if (reader.field == 1) reader.text(false, 0, false);
            else reader.skip();
        }
    }

    private static String address(Reader reader) throws Malformed {
        String value = null;
        while (reader.next()) {
            switch (reader.field) {
                case 1:
                    String text = reader.text(false, AaGuidance.MAX_BODY_BYTES, false);
                    if (text.length() != 0) value = text;
                    break;
                case 2:
                    Reader charging = reader.sub(false);
                    while (charging.next()) {
                        if (charging.field <= 3) charging.number();
                        else charging.skip();
                    }
                    break;
                default: reader.skip();
            }
        }
        return value;
    }

    static Position position(byte[] body) throws Malformed {
        Reader reader = new Reader(body);
        int nextMeters = DISTANCE_UNCHANGED, destinations = 0;
        Destination destination = Destination.UNKNOWN;
        while (reader.next()) {
            switch (reader.field) {
                case 1: nextMeters = next(reader.sub(false)); break;
                case 2:
                    Destination candidate = destination(reader.sub(true));
                    if (destinations++ == 0) destination = candidate;
                    break;
                case 3: readText(reader.sub(false)); break;
                default: reader.skip();
            }
        }
        return new Position(nextMeters, destinations == 1 ? destination : Destination.UNKNOWN);
    }

    private static int next(Reader reader) throws Malformed {
        // A position without a distance field carries no new estimate.
        int meters = DISTANCE_UNCHANGED;
        while (reader.next()) {
            switch (reader.field) {
                case 1: meters = meters(reader.sub(false)); break;
                case 2: reader.longNumber(); break; // Next-step seconds never supply destination time.
                default: reader.skip();
            }
        }
        return meters;
    }

    private static Destination destination(Reader reader) throws Malformed {
        int meters = -1;
        long seconds = -1;
        while (reader.next()) {
            switch (reader.field) {
                case 1: meters = meters(reader.sub(false)); break;
                case 2: reader.text(false, 0, false); break; // Display ETA has no verified clock semantics.
                case 3: seconds = reader.longNumber(); break;
                default: reader.skip();
            }
        }
        return Destination.encode(meters, seconds);
    }

    private static int meters(Reader reader) throws Malformed {
        long meters = -1;
        while (reader.next()) {
            switch (reader.field) {
                case 1: meters = reader.longNumber(); break;
                case 2: reader.text(false, 0, false); break;
                case 3: reader.number(); break;
                default: reader.skip();
            }
        }
        return meters >= 0 && meters <= Integer.MAX_VALUE ? (int) meters : -1;
    }
}
