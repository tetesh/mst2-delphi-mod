package aidnav;

import aidnav.guidance.AaGuidance;
import aidnav.guidance.CarPlayGuidanceInput;
import aidnav.guidance.GuidanceIngress;
import aidnav.guidance.GuidanceFileInput;
import aidnav.guidance.GuidanceOutput;
import aidnav.guidance.GuidanceSnapshot;

/** Owner-thread glue for the pre-existing NavSD dispatcher and its one marshaller. */
final class NavGuidance implements GuidanceOutput.Authority, AaGuidance.StartTransport {
    private static final long STALE_MS = 12000;
    // AA reports changed instructions, not a required twelve-second heartbeat.
    // CLOSE/GAP/INACTIVE still revoke immediately; this is only the silent-route
    // safety net used when no explicit lifecycle event arrives.
    private static final long ROUTE_IDLE_MS = 15L * 60L * 1000L;
    private final NavHmiUnit owner;
    private final NavSource source;
    private final AaGuidance api;
    private final GuidanceOutput output;
    private final GuidanceFileInput input;
    private final CarPlayGuidanceInput carPlay;
    private long generation, epoch, eventTime;
    private long revision, publicationTime;
    private int channel;
    private boolean running, cycling, clearedInitialRoad, fullProfileSeen;
    private CarPlayGuidanceInput.Choice selected;
    private GuidanceSnapshot inputSnapshot, presentation;

    NavGuidance(NavHmiUnit owner, NavSource source, NavWire wire) {
        this.owner = owner;
        this.source = source;
        api = new AaGuidance(this, STALE_MS, ROUTE_IDLE_MS);
        output = new GuidanceOutput(GuidanceOutput.Profile.NATIVE_GUIDANCE,
                                    wire.guidanceMarshaller(), this);
        input = GuidanceFileInput.configured();
        carPlay = CarPlayGuidanceInput.configured();
    }

    void closeInput() {
        if (input != null) input.close();
        if (carPlay != null) carPlay.close();
    }

    String diagnostic() { return api.diagnostic(); }

    public boolean start(long openedGeneration, int service, int openedChannel) {
        // Here StartTransport acknowledges the prior native queue witness only.
        return openedGeneration == generation && service == 16 && openedChannel == channel;
    }

    void observeOwner() {
        boolean ready = owner.ownsGuidance() && "RUNNING".equals(source.phase());
        if (ready && !running) {
            ++epoch;
            clearedInitialRoad = false;
        }
        running = ready;
    }

    public long runningEpoch(long inputGeneration) {
        if (presentation == null || inputGeneration != presentation.generation ||
                !owner.ownsGuidance() || !"RUNNING".equals(source.phase())) return 0;
        if (carPlay != null) {
            CarPlayGuidanceInput.Choice latest = carPlay.choose(publicationTime);
            if (!latest.sameContext(selected) || selected.source == CarPlayGuidanceInput.CARPLAY &&
                    latest.snapshot != selected.snapshot) return 0;
        }
        return isAa(selected) && !GuidanceIngress.current(inputGeneration, presentation.active) ? 0 : epoch;
    }

    private static boolean isAa(CarPlayGuidanceInput.Choice choice) {
        return choice == null || choice.source == CarPlayGuidanceInput.AA;
    }

    void tick(long now) {
        if (cycling) return;
        cycling = true;
        try {
            observeOwner();
            consume(GuidanceIngress.drainAt(now), now);
            api.expire(now);
            publicationTime = now;
            CarPlayGuidanceInput.Choice next = carPlay == null ? null : carPlay.choose(now);
            GuidanceSnapshot snapshot = isAa(next) ? api.snapshot() : next.snapshot;
            boolean newContext = next != null && !next.sameContext(selected);
            if (newContext) ++epoch;
            selected = next;
            if (newContext || inputSnapshot != snapshot) {
                inputSnapshot = snapshot;
                presentation = snapshot.revised(++revision);
            }
            if (running) {
                if (isAa(next) && generation == 0 && !fullProfileSeen) {
                    if (!clearedInitialRoad) clearedInitialRoad = output.get(20, presentation);
                } else {
                    fullProfileSeen = true;
                    output.flush(presentation);
                }
            }
        } finally {
            cycling = false;
        }
    }

    static boolean ownsFunction(int fid) {
        return fid == 17 || fid == 18 || fid == 20 || fid == 21 || fid == 22 || fid == 23;
    }

    void get(int fid, long now) {
        if (cycling) return;
        tick(now);
        output.get(fid, presentation);
    }

    private void consume(GuidanceIngress.Batch batch, long now) {
        if (batch == null || batch.generation == 0) return;
        if (batch.generation != generation) {
            generation = batch.generation;
            channel = batch.channel;
            long openedAt = batch.openedAt < 0 ? now : batch.openedAt;
            if (openedAt <= now && openedAt > eventTime) eventTime = openedAt;
            api.begin(generation, channel, batch.modern, eventTime);
            if (batch.open) api.opened(generation, 16, channel, eventTime);
        }
        if (!batch.open) {
            api.end(generation, eventTime);
            return;
        }
        if (batch.gap) api.gap();
        for (int i = 0; i < batch.packets.length; ++i) {
            GuidanceIngress.Packet packet = batch.packets[i];
            long at = packet.at < 0 ? now : packet.at;
            if (at < eventTime || at > now || now - at >= STALE_MS) {
                api.gap();
                continue;
            }
            if (at > eventTime) eventTime = at;
            if (api.message(generation, channel, packet.kind, packet.body, eventTime) ==
                    AaGuidance.Result.BAD_CLOCK) api.gap();
        }
    }
}
