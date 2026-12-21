package de.vw.mib.modmenu;

import de.vw.mib.asl.framework.api.dsiproxy.DSIProxy;
import de.vw.mib.asl.framework.api.dsiproxy.DSIProxyAPI;
import de.vw.mib.asl.framework.api.dsiproxy.DSIProxyFactory;
import de.vw.mib.asl.framework.internal.framework.ServiceManager;
import de.vw.mib.genericevents.EventDispatcherHSM;
import de.vw.mib.genericevents.EventGeneric;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.genericevents.ThreadSwitchingTarget;
import java.io.File;
import java.io.IOException;
import java.lang.reflect.Field;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import org.dsi.ifc.powermanagement.DSIPowerManagement;

public final class MenuBootRebootTest {
    private static final String AID = "settings.active_video_profile";
    private static final String DPI = "settings.android-auto.aid-12.dpi";

    private static final class Boot implements MenuSettings.Runner, MenuBootReboot.Clock,
            MenuBootReboot.RebootAction, MenuBootReboot.Prepared, MenuSettings.ApplyPlan, MenuSettings.Progress {
        final MenuBootReboot coordinator = new MenuBootReboot(this, this, this);
        int stages, applies, prepares, reservations, requests, holds, abortChecks, aborts;
        int pendingHolds, pendingApplies, pendingReservations, busyAborts;
        int readyAt = 1, reserveStatus = 12, applyStatus = 12, stageStatus, observedStatus = 10;
        boolean verified, closeInHold, closeInApply, closeInReserve, loseApplyReply, loseStageReply, foreignHold;
        int requestOutcome = MenuReboot.SENT;
        long time = 100000, stageDuration, applyDuration, reserveDuration = 200, lastPrepareTime;
        String ownerToken;
        String phase = MenuSettings.SAVING;

        public int stage() throws IOException {
            check(++stages == 1, "one durable staging call");
            time += stageDuration;
            if (loseStageReply) throw new IOException("lost stage reply");
            return stageStatus;
        }

        public int status() { return observedStatus; }

        public int apply(String token) throws IOException {
            check(token.equals(ownerToken) && holds > pendingHolds && stages == 1,
                    "apply waits for a staged draft and the same CLEAN hold");
            check(MenuSettings.APPLYING.equals(phase), "apply shows verification progress");
            if (++applies <= pendingApplies) return 11;
            time += applyDuration;
            if (closeInApply) coordinator.close();
            if (loseApplyReply) throw new IOException("lost apply reply after possible writes");
            verified = applyStatus == 12;
            return applyStatus;
        }

        public void phase(String state) { phase = state; }

        public int run(String[] args) {
            check(args.length == 3 && "1".equals(args[1]) && args[2].length() == 32,
                    "native commands use one menu hold stage");
            if ("--menu-reboot-hold".equals(args[0])) {
                check(stages == 1 && MenuSettings.STOPPING.equals(phase), "hold follows acknowledged stage");
                ++holds;
                if (foreignHold) return 13;
                if (ownerToken == null) ownerToken = args[2];
                check(ownerToken.equals(args[2]), "all hold polls use the same token");
                if (closeInHold) coordinator.close();
                return holds <= pendingHolds ? 11 : 12;
            }
            check(args[2].equals(ownerToken), "command uses the owned token");
            if ("--menu-reboot-abort".equals(args[0])) {
                check(applies == 0, "abort cannot follow a possibly mutating apply");
                if (++abortChecks <= busyAborts) return 11;
                ++aborts;
                ownerToken = null;
                return 0;
            }
            check("--menu-reboot-reserve".equals(args[0]) && verified,
                    "only verified apply authorizes reserve");
            check(MenuSettings.RESTARTING.equals(phase) && lastPrepareTime == time,
                    "reserve follows a fresh DSI availability probe after apply");
            ++reservations;
            if (closeInReserve) coordinator.close();
            time += reserveDuration;
            return reservations <= pendingReservations ? 11 : reserveStatus;
        }

        public long now() { return time; }

        public void sleep(long duration) { time += duration; }

        public MenuBootReboot.Prepared prepare(long wait) {
            check(wait > 0 && wait <= 2000, "DSI probe time is bounded");
            lastPrepareTime = time;
            return ++prepares < readyAt ? null : this;
        }

        public int request(long requestedAt, long wait, MenuBootReboot lifecycle) {
            check(verified && reservations > 0 && reserveStatus == 12 && ++requests == 1,
                    "one DSI request after durable apply and reserve");
            check(requestedAt == time && !lifecycle.isClosed(), "DSI uses fresh time and lifecycle");
            check(wait == 220000 - time && wait > 0, "DSI stays within the workflow deadline");
            return requestOutcome;
        }

        void execute(String expected, int expectedReserves, int expectedRequests, int expectedAborts) {
            String result = coordinator.apply(this, this, now());
            check(expected.equals(result), "expected " + expected + ", got " + result);
            check(reservations == expectedReserves && requests == expectedRequests, "reserve and DSI counts");
            check(aborts == expectedAborts, "pre-apply abort count");
            coordinator.close();
        }
    }

    private static final class Save implements MenuSettings.Runner, MenuSettings.ApplyRequest {
        int probes, stages, applies, restarts;
        private final String expectedProfile;
        private final int status;
        String terminal = MenuSettings.RESTART_REQUESTED;

        Save(String expectedProfile, int status) {
            this.expectedProfile = expectedProfile;
            this.status = status;
        }

        public int run(String[] args) {
            if ("--menu-status".equals(args[0])) {
                ++probes;
                return status;
            }
            if ("--menu-reboot-apply".equals(args[0])) {
                check(stages == 1 && "1".equals(args[1]) && "fixture".equals(args[2]),
                        "typed apply follows the durable stage with its hold token");
                ++applies;
                return MenuSettings.RECOVERY.equals(terminal) ? 14 : 12;
            }
            check("--menu-configure".equals(args[0]) && args.length == 3, "one settings transaction");
            String old = "active_video_profile=aid-12\n"
                    + "active_video_profile_source=coding\nactive_video_profile_coding=resolution_1\n\n";
            check(args[1].startsWith(old), "original receipt preserves the old bytes for the helper");
            check(args[2].startsWith("active_video_profile=" + expectedProfile + "\n\n")
                    && args[2].indexOf("active_video_profile_coding") < 0,
                    "draft sends the chosen AID without coding metadata");
            ++stages;
            return 0;
        }

        public String execute(MenuSettings.ApplyPlan plan, MenuSettings.Progress progress, long requestedAt) {
            try {
                check(requestedAt > 0 && plan.stage() == 0, "stage starts after Save");
                progress.phase(MenuSettings.STOPPING);
                if (MenuSettings.STAGED.equals(terminal)) return terminal;
                progress.phase(MenuSettings.APPLYING);
                if (plan.apply("fixture") == 12) {
                    progress.phase(MenuSettings.RESTARTING);
                    if (MenuSettings.RESTART_REQUESTED.equals(terminal)) ++restarts;
                }
                return terminal;
            } catch (Exception failure) {
                throw new AssertionError(failure);
            }
        }
    }

    /** Local substitutes for the OEM service and queue. No reboot leaves this fixture. */
    private static final class Dispatch implements InvocationHandler {
        // Foundation's proxy emitter duplicates the inherited invoke method here.
        final ThreadSwitchingTarget target = new ThreadSwitchingTarget() {
            public GenericEvents getMainObject() { return events; }
            public int getTargetId() { return 10; }
            public void setTargetId(int id) { throw new AssertionError("target identity changed"); }
            public void gotEvent(EventGeneric event) { throw new AssertionError("unhandled ASL event"); }
            public boolean isThreadChangeNecessary() { return true; }
            public void invoke(Runnable request) { enqueue(request); }
            public void enqueue(Runnable request) {
                if (reject) throw new IllegalStateException("injected queue failure");
                if (hold) pending = request;
                else request.run();
            }
        };
        final GenericEvents events = (GenericEvents) stub(GenericEvents.class);
        final EventDispatcherHSM dispatcher = (EventDispatcherHSM) stub(EventDispatcherHSM.class);
        final DSIProxyAPI api = (DSIProxyAPI) stub(DSIProxyAPI.class);
        final DSIProxy proxy = (DSIProxy) stub(DSIProxy.class);
        final DSIPowerManagement power = (DSIPowerManagement) stub(DSIPowerManagement.class);
        boolean registered = true;
        boolean available = true;
        boolean hold;
        boolean reject;
        volatile Runnable pending;
        volatile int dispatched;
        volatile boolean blockCall;
        boolean throwAfterEntry;

        private Object stub(Class type) {
            return Proxy.newProxyInstance(type.getClassLoader(), new Class[] {type}, this);
        }

        public Object invoke(Object ignored, Method method, Object[] args) {
            String name = method.getName();
            if ("getEventDispatcher".equals(name)) return dispatcher;
            if ("getTarget".equals(name)) return registered ? target : null;
            if ("isQueueOverloaded".equals(name)) return Boolean.FALSE;
            if ("getDSIProxy".equals(name)) return proxy;
            if ("getService".equals(name)) return available ? power : null;
            if ("rebootSystem".equals(name)) {
                ++dispatched;
                while (blockCall) {
                    try {
                        Thread.sleep(5);
                    } catch (InterruptedException error) {
                        Thread.currentThread().interrupt();
                        throw new IllegalStateException("interrupted test DSI");
                    }
                }
                if (throwAfterEntry) throw new IllegalStateException("failed after DSI entry");
            }
            return null;
        }
    }

    private static void testDispatch() throws Exception {
        Dispatch fake = new Dispatch();
        ThreadSwitchingTarget previous = ServiceManager.aslThreadSwitch;
        Field api = DSIProxyFactory.class.getDeclaredField("proxyApiInstance");
        api.setAccessible(true);
        Object previousApi = api.get(null);
        ServiceManager.aslThreadSwitch = fake.target;
        api.set(null, fake.api);
        try {
            fake.hold = true;
            check(MenuReboot.prepare(10) == null, "unacknowledged ASL probe times out");
            fake.pending.run();
            check(fake.dispatched == 0, "late probe cannot dispatch");
            fake.hold = false;
            fake.reject = true;
            check(MenuReboot.prepare(1000) == null, "failed queue cannot prepare");
            fake.reject = false;
            fake.available = false;
            check(MenuReboot.prepare(1000) == null, "missing DSI service cannot prepare");
            fake.available = true;
            MenuBootReboot.Prepared prepared = MenuReboot.prepare(1000);
            check(prepared != null && fake.dispatched == 0, "ready DSI preflight does not restart");
            Boot lifecycle = new Boot();
            fake.hold = true;
            check(prepared.request(System.currentTimeMillis(), 20, lifecycle.coordinator) == MenuReboot.NOT_SENT,
                    "queue timeout before DSI is known no call");
            fake.pending.run();
            check(fake.dispatched == 0, "late queued runnable stays cancelled");
            fake.hold = false;
            prepared = MenuReboot.prepare(1000);
            fake.registered = false;
            check(prepared.request(System.currentTimeMillis(), 1000, lifecycle.coordinator) == MenuReboot.NOT_SENT,
                    "retired ASL target is known no call");
            fake.registered = true;
            prepared = MenuReboot.prepare(1000);
            check(prepared.request(System.currentTimeMillis(), 15000, lifecycle.coordinator) == MenuReboot.SENT,
                    "DSI dispatch acknowledged");
            check(prepared.request(System.currentTimeMillis(), 15000, lifecycle.coordinator) == MenuReboot.NOT_SENT
                    && fake.dispatched == 1,
                    "one prepared reservation can dispatch only once");
            prepared = MenuReboot.prepare(1000);
            fake.throwAfterEntry = true;
            check(prepared.request(System.currentTimeMillis(), 1000, lifecycle.coordinator) == MenuReboot.UNKNOWN
                    && fake.dispatched == 2, "exception after DSI entry has unknown delivery");
            fake.throwAfterEntry = false;
            testQueuedShutdown(fake);
            testInFlightShutdown(fake);
        } finally {
            ServiceManager.aslThreadSwitch = previous;
            api.set(null, previousApi);
        }
    }

    private static void testQueuedShutdown(Dispatch fake) throws Exception {
        final MenuBootReboot.Prepared prepared = MenuReboot.prepare(1000);
        final Boot lifecycle = new Boot();
        final int[] outcome = {-1};
        fake.hold = true;
        fake.pending = null;
        Thread waiter = dispatch(prepared, lifecycle, outcome);
        waitForQueued(fake);
        lifecycle.coordinator.close();
        waiter.join(2000);
        check(!waiter.isAlive() && outcome[0] == MenuReboot.NOT_SENT, "HMI shutdown cancels queued DSI");
        fake.pending.run();
        check(fake.dispatched == 2, "queued work cannot outlive HMI shutdown");
        fake.hold = false;
    }

    private static void testInFlightShutdown(final Dispatch fake) throws Exception {
        final MenuBootReboot.Prepared prepared = MenuReboot.prepare(1000);
        final Boot lifecycle = new Boot();
        final int[] outcome = {-1};
        fake.hold = true;
        fake.pending = null;
        fake.blockCall = true;
        Thread waiter = dispatch(prepared, lifecycle, outcome);
        final Runnable request = waitForQueued(fake);
        Thread asl = new Thread(request);
        asl.start();
        try {
            long deadline = System.currentTimeMillis() + 2000;
            while (fake.dispatched < 3 && System.currentTimeMillis() < deadline) Thread.sleep(5);
            check(fake.dispatched == 3, "mock DSI has entered before HMI shutdown");
            lifecycle.coordinator.close();
            waiter.join(2000);
            check(!waiter.isAlive() && outcome[0] == MenuReboot.UNKNOWN, "active DSI cannot be cancelled");
        } finally {
            fake.blockCall = false;
            asl.join(2000);
        }
        request.run();
        check(fake.dispatched == 3, "completed reservation cannot dispatch again");
    }

    private static Thread dispatch(final MenuBootReboot.Prepared prepared, final Boot lifecycle,
                                   final int[] outcome) {
        Thread waiter = new Thread(new Runnable() {
            public void run() {
                try {
                    outcome[0] = prepared.request(System.currentTimeMillis(), 3000, lifecycle.coordinator);
                } catch (InterruptedException unexpected) {
                    throw new AssertionError(unexpected);
                }
            }
        });
        waiter.start();
        return waiter;
    }

    private static Runnable waitForQueued(Dispatch fake) throws Exception {
        long deadline = System.currentTimeMillis() + 2000;
        while (fake.pending == null && System.currentTimeMillis() < deadline) Thread.sleep(5);
        check(fake.pending != null, "DSI runnable queued");
        return fake.pending;
    }

    private static void testLateSaveAfterHmiRestart() {
        Boot original = new Boot();
        Boot replacement = new Boot();
        MenuReboot.attach(original.coordinator);
        MenuSettings.ApplyRequest stale = MenuReboot.applyRequest();
        original.coordinator.close();
        MenuReboot.detach(original.coordinator);
        MenuReboot.attach(replacement.coordinator);
        try {
            stale.execute(original, original, original.now());
            check(original.stages == 0 && replacement.stages == 0,
                    "an obsolete HMI cannot stage a transaction");
            MenuReboot.applyRequest().execute(replacement, replacement, replacement.now());
            check(replacement.applies == 1 && replacement.requests == 1,
                    "a new save belongs to the new HMI lifecycle");
        } finally {
            replacement.coordinator.close();
            MenuReboot.detach(replacement.coordinator);
        }
    }

    public static void main(String[] args) throws Exception {
        Boot switched = new Boot();
        switched.readyAt = 2;
        switched.pendingHolds = 2;
        switched.pendingApplies = 1;
        switched.pendingReservations = 1;
        switched.stageDuration = 16000;
        switched.applyDuration = 20000;
        switched.execute(MenuSettings.RESTART_REQUESTED, 2, 1, 0);
        check(switched.holds == 3 && switched.applies == 2,
                "same-token retries progress once to verified apply and restart despite slow stage/apply");

        Boot incomplete = new Boot();
        incomplete.applyStatus = 14;
        incomplete.execute(MenuSettings.RECOVERY, 0, 0, 0);
        Boot unknownApply = new Boot();
        unknownApply.loseApplyReply = true;
        unknownApply.closeInApply = true;
        unknownApply.execute(MenuSettings.RECOVERY, 0, 0, 0);
        Boot closeAfterApply = new Boot();
        closeAfterApply.closeInApply = true;
        closeAfterApply.execute(MenuSettings.MANUAL, 0, 0, 0);
        Boot closeAfterReserve = new Boot();
        closeAfterReserve.closeInReserve = true;
        closeAfterReserve.execute(MenuSettings.MANUAL, 1, 0, 0);
        Boot slowApply = new Boot();
        slowApply.applyDuration = 120001;
        slowApply.execute(MenuSettings.MANUAL, 0, 0, 0);
        Boot slowReserve = new Boot();
        slowReserve.reserveDuration = 120001;
        slowReserve.execute(MenuSettings.MANUAL, 1, 0, 0);
        for (int outcome = MenuReboot.NOT_SENT; outcome <= MenuReboot.UNKNOWN; outcome += 2) {
            Boot noRestart = new Boot();
            noRestart.requestOutcome = outcome;
            noRestart.execute(MenuSettings.MANUAL, 1, 1, 0);
        }
        Boot collision = new Boot();
        collision.reserveStatus = 13;
        collision.execute(MenuSettings.MANUAL, 1, 0, 0);
        Boot foreign = new Boot();
        foreign.foreignHold = true;
        foreign.execute(MenuSettings.STAGED, 0, 0, 0);
        Boot closeBeforeApply = new Boot();
        closeBeforeApply.closeInHold = true;
        closeBeforeApply.busyAborts = 100;
        closeBeforeApply.execute(MenuSettings.STAGED, 0, 0, 1);
        check(closeBeforeApply.abortChecks == 101, "pre-apply abort survives transient lock contention");
        Boot noClean = new Boot();
        noClean.pendingHolds = Integer.MAX_VALUE;
        noClean.execute(MenuSettings.STAGED, 0, 0, 1);
        check(noClean.time == 220000, "pending CLEAN respects the workflow deadline");
        Boot noPreflight = new Boot();
        noPreflight.readyAt = Integer.MAX_VALUE;
        noPreflight.execute(MenuSettings.STAGED, 0, 0, 0);
        check(noPreflight.holds == 0, "missing DSI leaves the staged draft without a hold");
        Boot expired = new Boot();
        check(MenuSettings.ERROR.equals(expired.coordinator.apply(expired, expired, expired.now() - 15000))
                && expired.stages == 0, "expired queued consent never stages");
        Boot uncertainStage = new Boot();
        uncertainStage.loseStageReply = true;
        uncertainStage.observedStatus = 10;
        uncertainStage.execute(MenuSettings.STAGED, 0, 0, 0);
        Boot refusedStage = new Boot();
        refusedStage.stageStatus = 1;
        refusedStage.observedStatus = 0;
        refusedStage.execute(MenuSettings.ERROR, 0, 0, 0);
        Boot noChange = new Boot();
        noChange.observedStatus = 0;
        noChange.execute(MenuSettings.IDLE, 0, 0, 0);
        check(noChange.holds == 0 && noChange.applies == 0, "a verified no-op leaves projection running");
        Boot appliedElsewhere = new Boot();
        appliedElsewhere.observedStatus = 12;
        appliedElsewhere.execute(MenuSettings.APPLIED_PENDING, 0, 0, 0);
        Boot recoveredElsewhere = new Boot();
        recoveredElsewhere.observedStatus = 14;
        recoveredElsewhere.execute(MenuSettings.RECOVERY, 0, 0, 0);
        testLateSaveAfterHmiRestart();
        testDispatch();
        if (args.length != 0) testSettings(new File(args[0]).getCanonicalFile());
        System.out.println("PASS one save-time reboot");
    }

    private static void testSettings(final File fixture) throws Exception {
        MenuInformation.Snapshot snapshot = MenuInformation.read(new File(fixture, "settings-with-coding"),
                new File(fixture, "marker"), new File(fixture, "apps"), new String[6]);
        for (int i = 0; i < 2; ++i) {
            boolean aidChange = i != 0;
            Save save = new Save(aidChange ? "aid-10" : "aid-12", 0);
            MenuSettings settings = new MenuSettings(snapshot, true, save, save);
            waitForSettings(settings);
            check(settings.set(DPI, "150") && settings.isDirty() && !settings.aidChanged(), "DPI is settings-only");
            check(settings.set(AID, "aid-10") && settings.aidChanged(), "AID change edits the draft");
            if (!aidChange) {
                check(settings.set(AID, "aid-12") && !settings.aidChanged() && settings.isDirty(),
                        "switching back removes AID guidance while keeping the DPI edit");
            }
            check(settings.requestApply(), "stage the draft");
            waitForSettings(settings);
            check(settings.locked() && !settings.requestApply(), "applied draft prevents a repeat");
            check(settings.savedAidChange() == aidChange, "only the AID save retains vehicle guidance");
            check(save.probes == 1 && save.stages == 1 && save.applies == 1 && save.restarts == 1,
                    "one restart per verified apply");
        }
        String[] drafts = {MenuSettings.STAGED, MenuSettings.RECOVERY};
        for (int i = 0; i < drafts.length; ++i) {
            Save failed = new Save("aid-10", 0);
            failed.terminal = drafts[i];
            MenuSettings settings = new MenuSettings(snapshot, true, failed, failed);
            waitForSettings(settings);
            check(settings.set(AID, "aid-10") && settings.requestApply(), "apply model staged draft");
            waitForSettings(settings);
            settings.discard();
            check(drafts[i].equals(settings.applyState()) && settings.locked() && settings.isDirty()
                    && "aid-12".equals(settings.installedProfile()) && "aid-10".equals(settings.get(AID))
                    && !settings.savedAidChange() && failed.restarts == 0,
                    "pending or unconfirmed apply retains the draft without success or DSI");
        }
        int[] durableCodes = {10, 12, 14};
        String[] durableStates = {MenuSettings.STAGED, MenuSettings.APPLIED_PENDING, MenuSettings.RECOVERY};
        for (int i = 0; i < durableCodes.length; ++i) {
            Save pending = new Save("aid-12", durableCodes[i]);
            MenuSettings reopened = new MenuSettings(snapshot, true, pending, pending);
            waitForSettings(reopened);
            check(durableStates[i].equals(reopened.applyState()) && reopened.locked() && !reopened.requestApply(),
                    "durable status opens as distinct read-only state");
            check(pending.probes == 1 && pending.stages == 0 && pending.applies == 0 && pending.restarts == 0,
                    "reopening does not stage, apply or restart");
        }

        Save idle = new Save("aid-10", 0);
        MenuSettings committedDuringProbe = new MenuSettings(snapshot, true, idle, idle,
                new MenuSettings.ProjectionReader() {
                    public MenuInformation.Snapshot read() {
                        return MenuInformation.read(new File(fixture, "next"), new File(fixture, "marker"),
                                new File(fixture, "apps"), new String[6]);
                    }
                });
        waitForSettings(committedDuringProbe);
        check("aid-10".equals(committedDuringProbe.installedProfile())
                        && "aid-10".equals(committedDuringProbe.get(AID)) && !committedDuringProbe.isDirty(),
                "idle status refreshes both the draft and boot profile after the native commit");
        check(idle.probes == 1 && idle.stages == 0 && idle.restarts == 0,
                "refreshing the draft performs neither a save nor a restart");
    }

    private static void waitForSettings(MenuSettings settings) throws Exception {
        long deadline = System.currentTimeMillis() + 3000;
        while (settings.busy() && System.currentTimeMillis() < deadline) Thread.sleep(5);
        check(!settings.busy(), "settings worker completed");
    }

    private static void check(boolean condition, String reason) {
        if (!condition) throw new AssertionError(reason);
    }
}
