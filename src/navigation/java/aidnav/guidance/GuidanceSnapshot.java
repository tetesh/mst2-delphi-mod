package aidnav.guidance;

import de.vw.mib.bap.mqbab2.generated.navsd.serializer.ManeuverDescriptor_Status.Maneuver_1;

/** Immutable presentation for the existing NavSD owner. */
public class GuidanceSnapshot {
    public final long generation, revision, routeEpoch;
    public final boolean active;
    public final int distanceMeters;
    public final String road, instruction;
    final String turnToText;
    final String textSource, textReason;
    final int mainElement, direction;
    final Destination destination;

    GuidanceSnapshot(long generation, long revision, long routeEpoch, boolean active,
                     int meters, String road, String instruction, int mainElement, int direction,
                     Destination destination) {
        this(generation, revision, routeEpoch, active, meters, road, instruction,
                mainElement, direction, destination, true);
    }

    private GuidanceSnapshot(long generation, long revision, long routeEpoch, boolean active,
                             int meters, String road, String instruction, int mainElement, int direction,
                             Destination destination, boolean showStreetName) {
        this.generation = generation;
        this.revision = revision;
        this.routeEpoch = routeEpoch;
        this.active = active;
        distanceMeters = meters;
        this.road = road;
        this.instruction = instruction;
        if (!active || mainElement == Maneuver_1.MAIN_ELEMENT_ARRIVED) {
            turnToText = "";
            textSource = "empty";
            textReason = active ? "arrived" : "inactive";
        } else if (!showStreetName) {
            turnToText = "";
            textSource = "hidden";
            textReason = "disabled-by-setting";
        } else {
            boolean namedRoad = road.length() != 0;
            turnToText = namedRoad ? road : displayPrefix(instruction);
            textSource = namedRoad ? "road" : instruction.length() != 0 ? "instruction" : "empty";
            textReason = turnToText.length() != 0 ? "available" : "no-step-text";
        }
        this.mainElement = mainElement;
        this.direction = direction;
        this.destination = destination;
    }

    static String displayPrefix(String text) {
        // Input decoders validate UTF-8. Keep the whole-character prefix that
        // fits the serializer's 76-byte field.
        int bytes = 0;
        for (int i = 0; i < text.length();) {
            char first = text.charAt(i);
            boolean pair = first >= 0xd800 && first <= 0xdbff;
            bytes += first < 0x80 ? 1 : first < 0x800 ? 2 : pair ? 4 : 3;
            if (bytes > AaGuidance.MAX_ROAD_BYTES) return text.substring(0, i);
            i += pair ? 2 : 1;
        }
        return text;
    }

    public static GuidanceSnapshot cleared(long generation) {
        return new GuidanceSnapshot(generation, 0, 0, false, -1, "", "",
                Maneuver.EMPTY.mainElement, Maneuver.EMPTY.direction, Destination.UNKNOWN);
    }

    /** Compare only the values exposed in diagnostics, independent of phone text and distance. */
    public boolean sameTextDiagnostic(GuidanceSnapshot previous) {
        return previous != null && active == previous.active &&
                textSource.equals(previous.textSource) && textReason.equals(previous.textReason) &&
                road.length() == previous.road.length() && instruction.length() == previous.instruction.length() &&
                turnToText.length() == previous.turnToText.length();
    }

    /** Format status without including text. Lengths count Java UTF-16 code units. */
    public String textDiagnostic(String phone) {
        return new StringBuffer("turnToInfo[phone=").append(phone)
                .append(" source=").append(textSource).append(" active=").append(active)
                .append(" reason=").append(textReason).append(" roadChars=").append(road.length())
                .append(" instructionChars=").append(instruction.length())
                .append(" effectiveChars=").append(turnToText.length()).append(']').toString();
    }

    /** Apply native FID 20 visibility after selecting the current phone source. */
    public GuidanceSnapshot presented(long ownerRevision, boolean showStreetName) {
        return new GuidanceSnapshot(generation, ownerRevision, routeEpoch, active, distanceMeters,
                road, instruction, mainElement, direction, destination, showStreetName);
    }
}
