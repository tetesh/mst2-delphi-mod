package aidnav.guidance;

import de.vw.mib.bap.datatypes.BAPEntity;
import de.vw.mib.bap.mqbab2.generated.navsd.NavSDMarshaller;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.DistanceToNextManeuver_Status;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.DistanceToDestination_Status;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.TimeToDestination_Status;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.FunctionList_Status;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.ManeuverDescriptor_Status;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.RG_Status_Status;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.TurnToInfo_Status;

/** Add the phone guidance properties to the one existing NavSD owner and its marshaller. */
public final class GuidanceOutput {
    private static final int RG_STATUS = 17;
    private static final int DISTANCE = 18;
    private static final int ROAD = 20;
    private static final int DESTINATION_DISTANCE = 21;
    private static final int DESTINATION_TIME = 22;
    private static final int MANEUVER = 23;
    private static final int[] ACTIVE_ORDER = { DISTANCE, ROAD, MANEUVER, DESTINATION_DISTANCE, DESTINATION_TIME, RG_STATUS };
    private static final int[] INACTIVE_ORDER = { RG_STATUS, DISTANCE, ROAD, MANEUVER, DESTINATION_DISTANCE, DESTINATION_TIME };

    public static final class Profile {
        public static final Profile BASELINE = new Profile();
        public static final Profile NATIVE_GUIDANCE = new Profile();

        private Profile() { }

        /** Apply to the existing owner-generated list before its statusEntity(3, list). */
        public void extend(FunctionList_Status list) {
            if (this == NATIVE_GUIDANCE) {
                list.fctRg_StatusAvailable = true;
                list.fctDistanceToNextManeuverAvailable = true;
                list.fctTurnToInfoAvailable = true;
                list.fctManeuverDescriptorAvailable = true;
                list.fctDistanceToDestinationAvailable = true;
                list.fctTimeToDestinationAvailable = true;
            }
        }
    }

    public interface Authority {
        /** Positive stable owner epoch only while the owner is RUNNING and owns this snapshot. */
        long runningEpoch(long generation);
    }

    private final Thread owner = Thread.currentThread();
    private final Profile profile;
    private final NavSDMarshaller marshaller;
    private final Authority authority;
    private final GuidanceTrace trace;
    private GuidanceSnapshot delivered;
    private long deliveredEpoch;
    private long latestRevision;
    private boolean uncertain;
    private boolean publishing;

    public GuidanceOutput(Profile profile, NavSDMarshaller marshaller, Authority authority) {
        this(profile, marshaller, authority, null);
    }

    public GuidanceOutput(Profile profile, NavSDMarshaller marshaller, Authority authority, GuidanceTrace trace) {
        if (profile == null || marshaller == null || authority == null)
            throw new IllegalArgumentException("profile, marshaller and authority are required");
        this.profile = profile;
        this.marshaller = marshaller;
        this.authority = authority;
        this.trace = trace;
    }

    /** Publish changed properties. Replay the full profile after an uncertain batch or a new owner epoch. */
    public boolean flush(AaGuidance.Snapshot snapshot) { return flush((GuidanceSnapshot)snapshot); }

    public boolean flush(GuidanceSnapshot snapshot) {
        long epoch = admit(snapshot);
        if (epoch <= 0) {
            if (trace != null) trace.decision(false, "not-admitted", snapshot, 0);
            return false;
        }
        boolean all = uncertain || delivered == null || deliveredEpoch != epoch ||
                delivered.generation != snapshot.generation || delivered.routeEpoch != snapshot.routeEpoch;
        int[] order = snapshot.active ? ACTIVE_ORDER : INACTIVE_ORDER;
        publishing = true;
        boolean complete = true;
        boolean roadVisited = false;
        try {
            for (int index = 0; index < order.length; index++) {
                int fid = order[index];
                if (!all && !changed(fid, delivered, snapshot)) {
                    if (fid == ROAD && trace != null) {
                        trace.decision(false, "unchanged", snapshot, epoch);
                        roadVisited = true;
                    }
                    continue;
                }
                if (authority.runningEpoch(snapshot.generation) != epoch) {
                    if (trace != null && !roadVisited)
                        trace.decision(false, "admission-changed", snapshot, epoch);
                    uncertain = true;
                    return false;
                }
                if (fid == ROAD) roadVisited = true;
                try {
                    statusEntity(fid, snapshot, epoch, false);
                } catch (RuntimeException failure) {
                    // An optional field may fail independently of route status and the video owner.
                    complete = false;
                }
            }
            if (!complete) {
                uncertain = true;
                return false;
            }
            delivered = snapshot;
            deliveredEpoch = epoch;
            uncertain = false;
            return true;
        } catch (RuntimeException failure) {
            uncertain = true;
            return false;
        } finally {
            publishing = false;
        }
    }

    /** Same payload for solicited Get. False leaves error handling to the existing owner. */
    public boolean get(int fid, AaGuidance.Snapshot snapshot) { return get(fid, (GuidanceSnapshot)snapshot); }

    public boolean get(int fid, GuidanceSnapshot snapshot) {
        if (fid != RG_STATUS && fid != DISTANCE && fid != ROAD && fid != MANEUVER &&
                fid != DESTINATION_DISTANCE && fid != DESTINATION_TIME) return false;
        long epoch = admit(snapshot);
        if (epoch <= 0) {
            if (fid == ROAD && trace != null) trace.decision(true, "not-admitted", snapshot, 0);
            return false;
        }
        publishing = true;
        try {
            statusEntity(fid, snapshot, epoch, true);
            // A solicited value may now be visible ahead of the last complete batch.
            if (delivered == null || deliveredEpoch != epoch || changed(fid, delivered, snapshot))
                uncertain = true;
            return true;
        } catch (RuntimeException failure) {
            uncertain = true;
            return false;
        } finally {
            publishing = false;
        }
    }

    private void statusEntity(int fid, GuidanceSnapshot snapshot, long epoch, boolean get) {
        if (fid != ROAD || trace == null) {
            marshaller.statusEntity(fid, entity(fid, snapshot));
            return;
        }
        long callId = 0;
        String text = null;
        Throwable failure = null;
        try {
            TurnToInfo_Status road = (TurnToInfo_Status)entity(fid, snapshot);
            // The OEM BAPString can trim and shorten the containing text during setContent.
            text = road.turnToInfo.toString();
            callId = trace.attempt(get, snapshot, epoch, text);
            marshaller.statusEntity(fid, road);
        } catch (RuntimeException error) {
            failure = error;
            throw error;
        } catch (Error error) {
            failure = error;
            throw error;
        } finally {
            trace.outcome(get, snapshot, epoch, callId, text, failure);
        }
    }

    private long admit(GuidanceSnapshot snapshot) {
        if (Thread.currentThread() != owner) throw new IllegalStateException("wrong NavSD owner");
        if (profile != Profile.NATIVE_GUIDANCE || publishing ||
                snapshot == null || snapshot.revision < latestRevision)
            return 0;
        long epoch = authority.runningEpoch(snapshot.generation);
        if (epoch > 0) latestRevision = snapshot.revision;
        return epoch;
    }

    private static boolean changed(int fid, GuidanceSnapshot old, GuidanceSnapshot snapshot) {
        switch (fid) {
            case RG_STATUS: return old.active != snapshot.active;
            case DISTANCE: return !nextDistance(old).sameAs(nextDistance(snapshot));
            case ROAD: return !old.turnToText.equals(snapshot.turnToText);
            case DESTINATION_DISTANCE: return old.destination.distance != snapshot.destination.distance;
            case DESTINATION_TIME: return old.destination.wholeMinutes != snapshot.destination.wholeMinutes;
            case MANEUVER: return old.mainElement != snapshot.mainElement || old.direction != snapshot.direction;
            default: throw new AssertionError(fid);
        }
    }

    private static NextDistance nextDistance(GuidanceSnapshot snapshot) {
        // No read-only unit source has been verified in the attached owner. Use the OEM default.
        return NextDistance.encode(snapshot.distanceMeters, NextDistance.METRIC);
    }

    private static BAPEntity entity(int fid, GuidanceSnapshot snapshot) {
        switch (fid) {
            case RG_STATUS:
                RG_Status_Status route = new RG_Status_Status();
                route.rg_Status = snapshot.active ? RG_Status_Status.RG_STATUS_RG_ACTIVE :
                        RG_Status_Status.RG_STATUS_RG_NOT_ACTIVE;
                return route;
            case DISTANCE:
                DistanceToNextManeuver_Status distance = new DistanceToNextManeuver_Status();
                NextDistance encoded = nextDistance(snapshot);
                distance.distanceToNextManeuver.distance = encoded.value;
                distance.distanceToNextManeuver.unit = encoded.unit;
                distance.validityInformation.distanceToNextManeuverValid = encoded.valid;
                return distance;
            case DESTINATION_DISTANCE:
                DistanceToDestination_Status remainingDistance = new DistanceToDestination_Status();
                remainingDistance.distanceToDestination.distance = snapshot.destination.distance;
                remainingDistance.distanceToDestination.unit = snapshot.destination.distance >= 0 ? 1 : 255;
                remainingDistance.validityInformation.distanceToDestinationValid =
                        snapshot.destination.distance >= 0;
                return remainingDistance;
            case DESTINATION_TIME:
                TimeToDestination_Status time = new TimeToDestination_Status();
                if (snapshot.destination.wholeMinutes >= 0) {
                    time.timeInfo.timeInfoType = TimeToDestination_Status.TimeInfo.TIME_INFO_TYPE_TIME_TO_DESTINATION;
                    time.timeInfo.hour = snapshot.destination.wholeMinutes / 60;
                    time.timeInfo.minute = snapshot.destination.wholeMinutes % 60;
                    time.validityInformation.timeInfo_HourIsValid = true;
                    time.validityInformation.timeInfo_MinuteIsValid = true;
                }
                return time;
            case ROAD:
                TurnToInfo_Status road = new TurnToInfo_Status();
                road.turnToInfo.setContent(snapshot.turnToText);
                road.signPost.setContent("");
                return road;
            case MANEUVER:
                ManeuverDescriptor_Status maneuver = new ManeuverDescriptor_Status();
                maneuver.maneuver_1.mainElement = snapshot.mainElement;
                maneuver.maneuver_1.direction = snapshot.direction;
                return maneuver;
            default:
                throw new AssertionError(fid);
        }
    }
}
