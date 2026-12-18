package aidnav.guidance;

/** Ordered AA channel events, consumed by one owner thread with a monotonic receive clock. */
public final class AaGuidance {
    public static final int NAVIGATION_CHANNEL = 16;
    public static final int MAX_BODY_BYTES = GuidanceIngress.MAX_BODY;
    public static final int MAX_ROAD_BYTES = 76;

    private static final int NAVIGATION_STATUS = 0x8003;
    private static final int NEXT_TURN = 0x8004;
    private static final int NEXT_DISTANCE = 0x8005;

    public interface StartTransport {
        /** True when the post-open Start attempt is accepted locally. */
        boolean start(long generation, int service, int channel);
    }

    public static final class Result {
        public static final Result ACCEPTED = new Result("ACCEPTED");
        public static final Result IGNORED = new Result("IGNORED");
        public static final Result UNSUPPORTED = new Result("UNSUPPORTED");
        public static final Result MALFORMED = new Result("MALFORMED");
        public static final Result START_FAILED = new Result("START_FAILED");
        public static final Result BAD_CLOCK = new Result("BAD_CLOCK");

        private final String name;

        private Result(String name) { this.name = name; }

        public String toString() { return name; }
    }

    public static final class Snapshot extends GuidanceSnapshot {
        public final int turnEvent;
        public final int turnSide;
        public final int turnNumber;
        public final int turnAngle;
        public final Maneuver maneuver;
        private final AaPayload.Turn turn;

        private Snapshot(long generation, long revision, long routeEpoch, boolean active, AaPayload.Turn turn,
                         Maneuver maneuver, int meters, Destination destination) {
            super(generation, revision, routeEpoch, active, meters,
                    turn == null ? "" : turn.road, turn == null ? "" : turn.instruction,
                    maneuver.mainElement, maneuver.direction, destination);
            this.turn = turn;
            turnEvent = turn == null ? -1 : turn.event;
            turnSide = turn == null ? -1 : turn.side;
            turnNumber = turn == null ? -1 : turn.number;
            turnAngle = turn == null ? -1 : turn.angle;
            this.maneuver = maneuver;
        }
    }

    private static final long PENDING_MS = 2000;

    private static final int ENDED = 0;
    private static final int EXPECTING_OPEN = 1;
    private static final int STARTING = 2;
    private static final int START_FAILED = 3;
    private static final int OPEN = 4;

    private final Thread owner = Thread.currentThread();
    private final StartTransport transport;
    private final long staleMs;
    private final long routeIdleMs;
    private long generation;
    private long revision;
    private long nowMs;
    private long routeEpoch;
    private long routeAt = -1, turnAt = -1, distanceAt = -1, pendingTurnAt = -1;
    private boolean authorized, pendingAllowed, visible, modern;
    private boolean singleDestination;
    private String address;
    private long destinationAt = -1, pendingStateAt = -1;
    private Destination destination = Destination.UNKNOWN;
    private long idleExpirations, lastClearAt = -1;
    private String lastClearReason = "initial";
    private volatile String diagnostic = "aaGuide[reason=initial]";
    private int channel = ENDED;
    private int wireChannel;
    private AaPayload.Turn turn;
    private String stepInstruction = "";
    private Maneuver maneuver = Maneuver.EMPTY;
    private int distance = -1;
    private Snapshot snapshot = new Snapshot(0, 0, 0, false, null, Maneuver.EMPTY, -1, Destination.UNKNOWN);

    public AaGuidance(StartTransport transport, long staleMs) {
        this(transport, staleMs, staleMs);
    }

    /** Stale estimates and idle routes remain bounded in the absence of channel continuity proof. */
    public AaGuidance(StartTransport transport, long staleMs, long routeIdleMs) {
        if (transport == null || staleMs <= 0 || routeIdleMs <= 0)
            throw new IllegalArgumentException("transport or guidance lifetime");
        this.transport = transport;
        this.staleMs = staleMs;
        this.routeIdleMs = routeIdleMs;
    }

    /** Immutable owner-thread publication; contains no road names or other phone text. */
    public String diagnostic() { return diagnostic; }

    public Snapshot snapshot() {
        checkOwner();
        return snapshot;
    }

    /** The generation identifies one channel opening and never recurs for this bridge. */
    public Result begin(long nextGeneration, long now) {
        return begin(nextGeneration, NAVIGATION_CHANNEL, now);
    }

    public Result begin(long nextGeneration, int assignedChannel, long now) {
        return begin(nextGeneration, assignedChannel, false, now);
    }

    public Result begin(long nextGeneration, int assignedChannel, boolean modernMode, long now) {
        checkOwner();
        if (nextGeneration <= generation || assignedChannel < 1 || assignedChannel > 255)
            return Result.IGNORED;
        if (!advance(now)) return Result.BAD_CLOCK;
        generation = nextGeneration;
        wireChannel = assignedChannel;
        modern = modernMode;
        channel = EXPECTING_OPEN;
        cleared("channel-open", now);
        resetRoute(true);
        publish();
        return Result.ACCEPTED;
    }

    /** Call only after the original callback has successfully opened service 16 on its assigned wire channel. */
    public Result opened(long observedGeneration, int service, int id, long now) {
        checkOwner();
        if (!matches(observedGeneration, service, id) || channel != EXPECTING_OPEN)
            return Result.IGNORED;
        if (!advance(now)) return Result.BAD_CLOCK;
        // Reserve before calling the transport so duplicate/reentrant callbacks cannot start again.
        channel = STARTING;
        boolean accepted;
        try {
            accepted = transport.start(generation, service, id);
        } catch (RuntimeException failure) {
            accepted = false;
        }
        if (generation != observedGeneration || channel != STARTING) return Result.IGNORED;
        channel = accepted ? OPEN : START_FAILED;
        return accepted ? Result.ACCEPTED : Result.START_FAILED;
    }

    public Result closed(long observedGeneration, int service, int id, long now) {
        checkOwner();
        if (!matches(observedGeneration, service, id)) return Result.IGNORED;
        return end(observedGeneration, now);
    }

    /** End on channel close or receiver shutdown. Late callbacks cannot reopen this generation. */
    public Result end(long observedGeneration, long now) {
        checkOwner();
        if (observedGeneration != generation || channel == ENDED) return Result.IGNORED;
        if (!advance(now)) return Result.BAD_CLOCK;
        channel = ENDED;
        cleared("channel-close", now);
        resetRoute(false);
        publish();
        return Result.ACCEPTED;
    }

    public Result tick(long now) {
        checkOwner();
        return advance(now) ? Result.ACCEPTED : Result.BAD_CLOCK;
    }

    /** Expire against the owner clock while preserving recorded receive order. */
    public void expire(long now) {
        expire(now, 0);
    }

    /** The caller supplies the generation only while its validated navigation lease is current. */
    public void expire(long now, long continuousGeneration) {
        checkOwner();
        if (now >= nowMs) {
            expireFields(now, continuousGeneration);
            publish();
        }
    }

    /** The body starts immediately after the 16-bit AA message type. */
    public Result message(long observedGeneration, int id, int type, byte[] protobuf, long now) {
        return message(observedGeneration, id, type, protobuf, now, 0);
    }

    public Result message(long observedGeneration, int id, int type, byte[] protobuf, long now,
                          long continuousGeneration) {
        checkOwner();
        if (!matches(observedGeneration, NAVIGATION_CHANNEL, id) || channel != OPEN)
            return Result.IGNORED;
        if (!advance(now, continuousGeneration)) return Result.BAD_CLOCK;
        if (type != NAVIGATION_STATUS && (modern ?
                type != GuidanceIngress.STATE && type != GuidanceIngress.POSITION :
                type != NEXT_TURN && type != NEXT_DISTANCE)) return Result.UNSUPPORTED;
        try {
            if (protobuf == null) throw new AaPayload.Malformed();
            if (protobuf.length > MAX_BODY_BYTES) {
                GuidanceIngress.reportOversized();
                throw new AaPayload.Malformed();
            }
            if (type == NAVIGATION_STATUS) return receiveStatus(AaPayload.status(protobuf), now);
            if (!authorized && !pendingAllowed) return Result.IGNORED;
            if (type == GuidanceIngress.STATE) return receiveModernState(AaNavigation17.state(protobuf), now);
            if (type == GuidanceIngress.POSITION)
                return receiveModernPosition(AaNavigation17.position(protobuf), now);
            if (type == NEXT_TURN) return receiveTurn(AaPayload.turn(protobuf), now);
            int meters = AaPayload.distance(protobuf);
            if (turn == null) return Result.IGNORED;
            receiveDistance(meters, now);
            return Result.ACCEPTED;
        } catch (AaPayload.Malformed failure) {
            if (failure instanceof AaPayload.Truncated) GuidanceIngress.reportTruncated();
            if (type == NAVIGATION_STATUS) resetRoute(false);
            else if (type == GuidanceIngress.STATE) {
                clearTurn();
                clearTarget();
            } else if (type == NEXT_TURN) clearTurn();
            else {
                clearDistance();
                if (type == GuidanceIngress.POSITION) clearDestination();
            }
            return Result.MALFORMED;
        } finally {
            publish();
        }
    }

    private Result receiveStatus(int status, long now) {
        // Pinned Delphi NavigationStatusEnum_IsValid rejects 3. Modern status also defines rerouting.
        if (status < 0 || status > (modern ? 3 : 2)) return Result.UNSUPPORTED;
        if (status != 1) {
            cleared(status == 0 ? "unavailable" : status == 2 ? "inactive" : "rerouting", now);
            resetRoute(true);
            return Result.ACCEPTED;
        }
        authorized = true;
        pendingAllowed = false;
        markVisible(now);
        pendingTurnAt = pendingStateAt = -1;
        return Result.ACCEPTED;
    }

    private Result receiveModernState(AaNavigation17.State state, long now) {
        boolean sameTarget = state.singleDestination && singleDestination &&
                state.address != null && state.address.equals(address);
        if (!sameTarget) {
            boolean changedIdentity = singleDestination != state.singleDestination ||
                    address != null || state.address != null;
            if (changedIdentity) {
                if (visible) ++routeEpoch;
                clearDistance();
            }
            clearDestination();
        }
        address = state.address;
        singleDestination = state.singleDestination;
        if (!authorized) pendingStateAt = now;
        if (state.turn == null) {
            clearTurn();
            return Result.ACCEPTED;
        }
        return receiveTurn(state.turn, now);
    }

    private Result receiveModernPosition(AaNavigation17.Position position, long now) {
        if (turn != null && position.nextMeters != AaNavigation17.DISTANCE_UNCHANGED)
            receiveDistance(position.nextMeters, now);
        if (!singleDestination || position.destination == Destination.UNKNOWN) {
            clearDestination();
            return Result.ACCEPTED;
        }
        destination = position.destination;
        destinationAt = now;
        if (authorized) markVisible(now);
        return Result.ACCEPTED;
    }

    private Result receiveTurn(AaPayload.Turn next, long now) {
        Maneuver nextManeuver = Maneuver.forTurn(next);
        boolean usable = nextManeuver != Maneuver.UNSUPPORTED;
        if (!authorized && !usable) {
            clearTurn();
            return Result.UNSUPPORTED;
        }
        if (!next.sameStep(turn, stepInstruction)) {
            clearDistance();
            stepInstruction = next.instruction;
            turn = next;
            maneuver = nextManeuver;
        } else if (!next.instruction.equals(turn.instruction)) {
            if (next.instruction.length() != 0) stepInstruction = next.instruction;
            turn = next;
        }
        turnAt = now;
        if (!authorized) pendingTurnAt = now;
        else if (usable) markVisible(now);
        return usable ? Result.ACCEPTED : Result.UNSUPPORTED;
    }

    private void receiveDistance(int meters, long now) {
        if (meters <= 0 || maneuver == Maneuver.UNSUPPORTED) {
            clearDistance();
            return;
        }
        distance = meters;
        distanceAt = now;
        if (authorized) {
            turnAt = now;
            markVisible(now);
        }
    }

    private boolean matches(long observedGeneration, int service, int id) {
        return observedGeneration > 0 && observedGeneration == generation &&
                service == NAVIGATION_CHANNEL && id == wireChannel;
    }

    private boolean advance(long now) {
        return advance(now, 0);
    }

    private boolean advance(long now, long continuousGeneration) {
        if (now < nowMs) return false;
        nowMs = now;
        expireFields(now, continuousGeneration);
        publish();
        return true;
    }

    private void expireFields(long now, long continuousGeneration) {
        // A stationary phone may send no new estimate. The current channel can
        // sustain an explicit ACTIVE, but only route events can establish one.
        boolean sustained = authorized && visible && channel == OPEN &&
                continuousGeneration > 0 && continuousGeneration == generation;
        if (expired(now, pendingTurnAt, PENDING_MS))
            clearTurn();
        if (!sustained && expired(now, distanceAt, staleMs)) clearDistance();
        if (expired(now, pendingStateAt, PENDING_MS)) clearTarget();
        if (expired(now, destinationAt, staleMs)) clearDestination();
        if (!sustained && expired(now, routeAt, routeIdleMs)) {
            ++idleExpirations;
            cleared("route-idle", now);
            resetRoute(false);
        }
    }

    private static boolean expired(long now, long evidence, long limit) {
        return evidence >= 0 && now - evidence >= limit;
    }

    /** Missing input requires a fresh ACTIVE. Pre-approval instructions are discarded after a gap. */
    public void gap() {
        checkOwner();
        cleared("input-gap", nowMs);
        resetRoute(false);
        publish();
    }

    private void resetRoute(boolean allowPending) {
        authorized = false;
        pendingAllowed = allowPending;
        visible = false;
        routeAt = -1;
        clearTurn();
        clearTarget();
    }

    private void markVisible(long now) {
        if (!visible) ++routeEpoch;
        visible = true;
        routeAt = now;
    }

    private void clearTurn() {
        turn = null;
        stepInstruction = "";
        maneuver = Maneuver.EMPTY;
        pendingTurnAt = turnAt = -1;
        clearDistance();
    }

    private void clearDistance() {
        distance = -1;
        distanceAt = -1;
    }

    private void clearTarget() {
        address = null;
        singleDestination = false;
        pendingStateAt = -1;
        clearDestination();
    }

    private void clearDestination() {
        destination = Destination.UNKNOWN;
        destinationAt = -1;
    }

    private void publish() {
        int meters = visible ? distance : -1;
        AaPayload.Turn shown = visible ? turn : null;
        Destination target = visible ? destination : Destination.UNKNOWN;
        if (snapshot.generation == generation && snapshot.routeEpoch == routeEpoch &&
                snapshot.active == visible && snapshot.turn == shown &&
                snapshot.distanceMeters == meters && snapshot.destination == target)
            return;
        snapshot = new Snapshot(generation, ++revision, routeEpoch, visible, shown,
                visible ? maneuver : Maneuver.EMPTY, meters, target);
    }

    private void cleared(String reason, long now) {
        lastClearReason = reason;
        lastClearAt = now;
        diagnostic = new StringBuffer("aaGuide[reason=").append(lastClearReason)
                .append(" at=").append(lastClearAt).append(" generation=").append(generation)
                .append(" routeIdleMs=").append(routeIdleMs)
                .append(" fieldStaleMs=").append(staleMs)
                .append(" idleExpirations=").append(idleExpirations).append("]").toString();
    }

    private void checkOwner() {
        if (Thread.currentThread() != owner) throw new IllegalStateException("wrong guidance owner");
    }
}
