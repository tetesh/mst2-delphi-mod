package aidnav;

import aidnav.guidance.AaGuidance;
import aidnav.guidance.CarPlayGuidanceInput;
import aidnav.guidance.GuidanceIngress;
import aidnav.guidance.GuidanceFileInput;
import aidnav.guidance.GuidanceOutput;
import aidnav.guidance.GuidanceSnapshot;
import aidnav.guidance.GuidanceTrace;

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
    private final NavGuidanceSettings.Monitor settingsMonitor;
    private NavGuidanceSettings renderedSettings;
    private final GuidanceTrace trace;
    private long generation, epoch, eventTime;
    private long revision, publicationTime, aaOpened;
    private int channel;
    private boolean ownsGuidance, phaseRunning, running, cycling, clearedInitialRoad, fullProfileSeen;
    private boolean aaOpen;
    private long aaLease, lastAaLease;
    private CarPlayGuidanceInput.Choice selected;
    private GuidanceSnapshot inputSnapshot, presentation;
    private GuidanceSnapshot aaCleared = GuidanceSnapshot.cleared(0);
    private volatile String authorityDiagnostic = "initial";
    private volatile String textDiagnostic =
            "turnToInfo[phone=none source=empty active=false reason=initial roadChars=0 instructionChars=0 effectiveChars=0]";

    NavGuidance(NavHmiUnit owner, NavSource source, NavWire wire) {
        this.owner = owner;
        this.source = source;
        api = new AaGuidance(this, STALE_MS, ROUTE_IDLE_MS);
        trace = GuidanceTrace.configured();
        output = new GuidanceOutput(GuidanceOutput.Profile.NATIVE_GUIDANCE,
                                    wire.guidanceMarshaller(), this, trace);
        input = GuidanceFileInput.configured();
        carPlay = CarPlayGuidanceInput.configured();
        settingsMonitor = NavGuidanceSettings.configured();
    }

    void closeInput() {
        if (input != null) input.close();
        if (carPlay != null) carPlay.close();
        settingsMonitor.close();
        if (trace != null) trace.close();
    }

    long selectionReceived(long now, int datatype, int value, long token) {
        if (trace == null) return 0;
        try {
            return trace.selectionReceived(now, datatype, value, token);
        } catch (RuntimeException unavailable) {
            return 0;
        }
    }

    void selectionResult(long now, int datatype, int value, long token, long call, String result) {
        if (call == 0) return;
        try {
            trace.selectionResult(now, datatype, value, token, call, result);
        } catch (RuntimeException unavailable) {
            // A missing event cannot change the SetGet outcome.
        }
    }

    String diagnostic() {
        StringBuffer value = new StringBuffer(api.diagnostic()).append(' ').append(settingsMonitor.current().diagnostic)
                .append(' ').append(textDiagnostic).append(" routeAuthority=").append(authorityDiagnostic);
        if (trace != null) value.append(" fid20Trace[").append(trace.diagnostic()).append(']');
        return value.toString();
    }

    public boolean start(long openedGeneration, int service, int openedChannel) {
        // Here StartTransport acknowledges the prior native queue witness only.
        return openedGeneration == generation && service == 16 && openedChannel == channel;
    }

    void observeOwner() {
        ownsGuidance = owner.ownsGuidance();
        phaseRunning = "RUNNING".equals(source.phase());
        boolean ready = ownsGuidance && phaseRunning;
        if (ready && !running) {
            ++epoch;
            clearedInitialRoad = false;
        }
        running = ready;
    }

    public long runningEpoch(long inputGeneration) {
        if (presentation == null || inputGeneration != presentation.generation ||
                !owner.ownsGuidance() || !"RUNNING".equals(source.phase())) return 0;
        long lease = aaAuthority(publicationTime);
        boolean aaLive = lease != 0;
        if (carPlay != null) {
            CarPlayGuidanceInput.Choice latest = carPlay.choose(publicationTime, aaBoundary(publicationTime), aaLive);
            if (!latest.sameContext(selected) || selected.source == CarPlayGuidanceInput.CARPLAY &&
                    latest.snapshot != selected.snapshot) return 0;
        }
        if (isAa(selected) && presentation.active && (!aaLive || lease != aaLease)) return 0;
        return isAa(selected) && !GuidanceIngress.current(inputGeneration, presentation.active) ? 0 : epoch;
    }

    private static boolean isAa(CarPlayGuidanceInput.Choice choice) {
        return choice == null || choice.source == CarPlayGuidanceInput.AA;
    }

    private long aaAuthority(long now) {
        if (!aaOpen || !GuidanceIngress.current(generation, true)) return 0;
        return input == null ? -1 : input.continuitySince(generation, aaOpened, now);
    }

    private long aaBoundary(long now) {
        return input == null ? aaOpened : Math.max(aaOpened, input.observedOpen(now));
    }

    void tick(long now) {
        if (cycling) return;
        cycling = true;
        try {
            observeOwner();
            GuidanceIngress.Batch batch = GuidanceIngress.drainAt(now);
            updateChannel(batch, now);
            long lease = aaAuthority(now);
            if (aaOpen && (aaLease > 0 && lease == 0 ||
                    lease > 0 && lastAaLease > 0 && lease != lastAaLease)) {
                api.gap();
                // Ignore packets recorded before a broken lease was restored.
                eventTime = Math.max(eventTime, lease == 0 ? now : lease);
            }
            aaLease = lease;
            if (lease > 0) lastAaLease = lease;
            boolean aaLive = lease != 0;
            long continuousGeneration = lease > 0 ? generation : 0;
            consume(batch, now, continuousGeneration);
            api.expire(now, continuousGeneration);
            publicationTime = now;
            CarPlayGuidanceInput.Choice next = carPlay == null ? null : carPlay.choose(now, aaBoundary(now), aaLive);
            GuidanceSnapshot snapshot = isAa(next) ? api.snapshot() : next.snapshot;
            if (isAa(next) && generation != 0 && !aaLive) snapshot = aaCleared;
            boolean newContext = next != null && !next.sameContext(selected);
            if (newContext) ++epoch;
            selected = next;
            authorityDiagnostic = next != null ? next.reason : aaLive ? "aa-direct" : "aa-unavailable";
            int phone = next == null ? CarPlayGuidanceInput.AA : next.source;
            NavGuidanceSettings settings = settingsMonitor.current();
            if (newContext || inputSnapshot != snapshot || settings != renderedSettings) {
                inputSnapshot = snapshot;
                renderedSettings = settings;
                GuidanceSnapshot rendered = snapshot.presented(++revision, settings.showStreetName(phone));
                if (newContext || !rendered.sameTextDiagnostic(presentation)) {
                    String phoneName = phone == CarPlayGuidanceInput.AA ? "aa" :
                            phone == CarPlayGuidanceInput.CARPLAY ? "carplay" : "none";
                    textDiagnostic = rendered.textDiagnostic(phoneName);
                }
                presentation = rendered;
            }
            if (trace != null) trace.prepared(now, phone, epoch, ownsGuidance, phaseRunning, presentation,
                    isAa(next) ? api.diagnostic() : null);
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

    private void updateChannel(GuidanceIngress.Batch batch, long now) {
        if (batch == null || batch.generation == 0) return;
        if (batch.generation != generation) {
            generation = batch.generation;
            aaLease = lastAaLease = 0;
            aaCleared = GuidanceSnapshot.cleared(generation);
            channel = batch.channel;
            aaOpened = batch.openedAt < 0 ? now : batch.openedAt;
            if (aaOpened <= now && aaOpened > eventTime) eventTime = aaOpened;
            api.begin(generation, channel, batch.modern, eventTime);
            if (batch.open) api.opened(generation, 16, channel, eventTime);
        }
        aaOpen = batch.open;
        if (!batch.open) api.end(generation, eventTime);
    }

    private void consume(GuidanceIngress.Batch batch, long now, long continuousGeneration) {
        if (batch == null || !batch.open || batch.generation != generation) return;
        if (batch.gap) api.gap();
        // Keep initial events while OPEN and the first heartbeat are being
        // read. After authority has expired, wait for a current lease.
        if (aaLease == 0 && lastAaLease > 0) return;
        for (int i = 0; i < batch.packets.length; ++i) {
            GuidanceIngress.Packet packet = batch.packets[i];
            long at = packet.at < 0 ? now : packet.at;
            if (at < eventTime || at > now || now - at >= STALE_MS) {
                api.gap();
                continue;
            }
            if (at > eventTime) eventTime = at;
            if (api.message(generation, channel, packet.kind, packet.body, eventTime, continuousGeneration) ==
                    AaGuidance.Result.BAD_CLOCK) api.gap();
        }
    }
}
