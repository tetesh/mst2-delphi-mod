package aidnav;

import aidnav.guidance.AaGuidance;
import aidnav.guidance.GuidanceIngress;
import aidnav.guidance.GuidanceFileInput;
import aidnav.guidance.GuidanceOutput;

/** Owner-thread glue for the pre-existing NavSD dispatcher and its one marshaller. */
final class NavGuidance implements GuidanceOutput.Authority, AaGuidance.StartTransport {
    private static final long STALE_MS = 12000;
    private final NavHmiUnit owner;
    private final NavSource source;
    private final AaGuidance api;
    private final GuidanceOutput output;
    private final GuidanceFileInput input;
    private long generation, epoch, eventTime;
    private int channel;
    private boolean running, cycling, clearedInitialRoad;

    NavGuidance(NavHmiUnit owner, NavSource source, NavWire wire) {
        this.owner = owner;
        this.source = source;
        api = new AaGuidance(this, STALE_MS);
        output = new GuidanceOutput(GuidanceOutput.Profile.NATIVE_GUIDANCE,
                                    wire.guidanceMarshaller(), this);
        input = GuidanceFileInput.configured();
    }

    void closeInput() {
        if (input != null) input.close();
    }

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
        if (running && generation == 0 && !clearedInitialRoad)
            clearedInitialRoad = output.get(20, api.snapshot());
    }

    public long runningEpoch(long aaGeneration) {
        return aaGeneration == generation && owner.ownsGuidance() &&
               "RUNNING".equals(source.phase()) &&
               GuidanceIngress.current(aaGeneration, api.snapshot().active) ? epoch : 0;
    }

    void tick(long now) {
        if (cycling) return;
        cycling = true;
        try {
            observeOwner();
            consume(GuidanceIngress.drainAt(now), now);
            api.expire(now);
            if (running && generation != 0) output.flush(api.snapshot());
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
        output.get(fid, api.snapshot());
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
