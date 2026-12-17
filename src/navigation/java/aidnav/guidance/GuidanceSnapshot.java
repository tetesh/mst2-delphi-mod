package aidnav.guidance;

/** Immutable presentation for the existing NavSD owner. */
public class GuidanceSnapshot {
    public final long generation, revision, routeEpoch;
    public final boolean active;
    public final int distanceMeters;
    final String turnToRoad;
    final int mainElement, direction;
    final Destination destination;

    GuidanceSnapshot(long generation, long revision, long routeEpoch, boolean active,
                     int meters, String turnToRoad, int mainElement, int direction,
                     Destination destination) {
        this.generation = generation;
        this.revision = revision;
        this.routeEpoch = routeEpoch;
        this.active = active;
        distanceMeters = meters;
        this.turnToRoad = turnToRoad;
        this.mainElement = mainElement;
        this.direction = direction;
        this.destination = destination;
    }

    public static GuidanceSnapshot cleared(long generation) {
        return new GuidanceSnapshot(generation, 0, 0, false, -1, "",
                Maneuver.EMPTY.mainElement, Maneuver.EMPTY.direction, Destination.UNKNOWN);
    }

    /** Put independent input revisions into the owner thread's publication order. */
    public GuidanceSnapshot revised(long ownerRevision) {
        return new GuidanceSnapshot(generation, ownerRevision, routeEpoch, active, distanceMeters,
                turnToRoad, mainElement, direction, destination);
    }
}
