package aidnav.guidance;

import de.vw.mib.bap.mqbab2.generated.navsd.serializer.ManeuverDescriptor_Status.Maneuver_1;

/** Explicit AA to NavSD descriptor subset. Raw roundabout number and angle remain in Snapshot. */
public final class Maneuver {
    private static final int LEFT = 1;
    private static final int RIGHT = 2;
    private static final int AHEAD = 0;
    private static final int SLIGHT_LEFT = 32;
    private static final int TURN_LEFT = 64;
    private static final int SHARP_LEFT = 96;
    private static final int SHARP_RIGHT = 160;
    private static final int TURN_RIGHT = 192;
    private static final int SLIGHT_RIGHT = 224;

    static final Maneuver EMPTY = new Maneuver(Maneuver_1.MAIN_ELEMENT_NO_SYMBOL, AHEAD);
    private static final Maneuver NEUTRAL_RING =
            new Maneuver(Maneuver_1.MAIN_ELEMENT_PREPARE_ROUNDABOUT, AHEAD);
    static final Maneuver UNSUPPORTED = new Maneuver(Maneuver_1.MAIN_ELEMENT_NO_INFO, AHEAD);

    public final int mainElement;
    public final int direction;

    private Maneuver(int mainElement, int direction) {
        this.mainElement = mainElement;
        this.direction = direction;
    }

    static Maneuver forTurn(AaPayload.Turn turn) {
        switch (turn.event) {
            case 2:  // NAME_CHANGE
                return new Maneuver(Maneuver_1.MAIN_ELEMENT_FOLLOW_STREET, AHEAD);
            case 10: // MERGE
                return sided(turn, Maneuver_1.MAIN_ELEMENT_TURN_ON_MAINROAD, SLIGHT_LEFT, SLIGHT_RIGHT);
            case 3:  // SLIGHT_TURN
            case 7:  // ON_RAMP
            case 8:  // OFF_RAMP
            case 9:  // FORK
                return sided(turn, Maneuver_1.MAIN_ELEMENT_TURN, SLIGHT_LEFT, SLIGHT_RIGHT);
            case 4:  // TURN
                return sided(turn, Maneuver_1.MAIN_ELEMENT_TURN, TURN_LEFT, TURN_RIGHT);
            case 5:  // SHARP_TURN
                return sided(turn, Maneuver_1.MAIN_ELEMENT_TURN, SHARP_LEFT, SHARP_RIGHT);
            case 6:  // U_TURN
                return sided(turn, Maneuver_1.MAIN_ELEMENT_UTURN, TURN_LEFT, TURN_RIGHT);
            case 11: // ROUNDABOUT_ENTER
            case 13: // ROUNDABOUT_ENTER_AND_EXIT
                return roundabout(turn);
            case 12: // ROUNDABOUT_EXIT
                if (turn.side == LEFT)
                    return new Maneuver(Maneuver_1.MAIN_ELEMENT_EXIT_ROUNDABOUT_TRS_LEFT, TURN_LEFT);
                if (turn.side == RIGHT)
                    return new Maneuver(Maneuver_1.MAIN_ELEMENT_EXIT_ROUNDABOUT_TRS_RIGHT, TURN_RIGHT);
                return UNSUPPORTED;
            case 1:  // DEPART
            case 14: // STRAIGHT
                return new Maneuver(Maneuver_1.MAIN_ELEMENT_TURN, AHEAD);
            case 16: // FERRY_BOAT
            case 17: // FERRY_TRAIN
                return new Maneuver(Maneuver_1.MAIN_ELEMENT_FOLLOW_STREET, AHEAD);
            case 19: // DESTINATION
                return new Maneuver(Maneuver_1.MAIN_ELEMENT_ARRIVED,
                        turn.side == LEFT ? TURN_LEFT : turn.side == RIGHT ? TURN_RIGHT : AHEAD);
            default:
                return UNSUPPORTED;
        }
    }

    private static Maneuver sided(AaPayload.Turn turn, int main, int left, int right) {
        if (turn.side == LEFT) return new Maneuver(main, left);
        if (turn.side == RIGHT) return new Maneuver(main, right);
        return UNSUPPORTED;
    }

    private static Maneuver roundabout(AaPayload.Turn turn) {
        int travelAngle = turn.angle;
        if ((travelAngle == -1 || travelAngle == 0) && turn.number >= 1 && turn.number <= 19) {
            // Some AA apps supply only the exit ordinal. Approximate the exit direction
            // for the cluster's directional symbol without replacing a supplied angle.
            travelAngle = Math.min(turn.number * 90, 315);
        }
        if (travelAngle < 1 || travelAngle > 360) return NEUTRAL_RING;
        int around = travelAngle - 180;
        if (turn.side == LEFT)
            return new Maneuver(Maneuver_1.MAIN_ELEMENT_ROUNDABOUT_TRS_LEFT, direction(-around));
        if (turn.side == RIGHT)
            return new Maneuver(Maneuver_1.MAIN_ELEMENT_ROUNDABOUT_TRS_RIGHT, direction(around));
        return NEUTRAL_RING;
    }

    private static int direction(int angle) {
        return ((int) Math.round(angle / 22.5) * 16) & 255;
    }

    boolean sameAs(Maneuver other) {
        return mainElement == other.mainElement && direction == other.direction;
    }
}
