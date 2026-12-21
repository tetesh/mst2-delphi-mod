package aidnav;

import de.vw.mib.asl.api.bap.dispatcher.BAPDispatcher;
import de.vw.mib.asl.api.bap.lcu.BAPLogicalControlUnit;
import de.vw.mib.asl.framework.api.framework.ASLFrameworkAPI;
import de.vw.mib.asl.framework.api.framework.ASLFrameworkFactory;
import de.vw.mib.asl.framework.api.framework.Services;
import de.vw.mib.asl.framework.internal.framework.ServiceManager;
import de.vw.mib.bap.mqbab2.common.api.APIFactory;
import de.vw.mib.bap.mqbab2.common.api.APIFactoryInterface;
import de.vw.mib.bap.mqbab2.common.api.configuration.ConfigurationService;
import de.vw.mib.configuration.ConfigurationManagerDiag;
import de.vw.mib.genericevents.EventDispatcherHSM;
import de.vw.mib.genericevents.EventFactory;
import de.vw.mib.genericevents.EventGeneric;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.genericevents.Target;
import de.vw.mib.timer.TimerManager;
import java.lang.reflect.Field;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.ArrayList;

public final class NavStartupRetryTest {
    private static void require(boolean passed, String condition) {
        if (!passed) throw new IllegalStateException(condition);
    }

    private static Object proxy(InvocationHandler handler, Class type) {
        return Proxy.newProxyInstance(NavStartupRetryTest.class.getClassLoader(), new Class[] {type}, handler);
    }

    private static void set(Class owner, String name, Object value) throws Exception {
        Field field = owner.getDeclaredField(name);
        field.setAccessible(true);
        field.set(null, value);
    }

    private static boolean tick() throws Exception {
        Method retry = NavStartupHook.class.getDeclaredMethod("retryOnce", new Class[0]);
        retry.setAccessible(true);
        return ((Boolean)retry.invoke(null, new Object[0])).booleanValue();
    }

    private static final class Fixture implements InvocationHandler {
        final ASLFrameworkAPI framework = (ASLFrameworkAPI)proxy(this, ASLFrameworkAPI.class);
        final Services services = (Services)proxy(this, Services.class);
        final GenericEvents events = (GenericEvents)proxy(this, GenericEvents.class);
        final EventDispatcherHSM router = (EventDispatcherHSM)proxy(this, EventDispatcherHSM.class);
        final EventFactory factory = (EventFactory)proxy(this, EventFactory.class);
        final APIFactoryInterface api = (APIFactoryInterface)proxy(this, APIFactoryInterface.class);
        final ConfigurationManagerDiag manager = (ConfigurationManagerDiag)proxy(this, ConfigurationManagerDiag.class);
        final ConfigurationService configuration = (ConfigurationService)proxy(this, ConfigurationService.class);
        final TimerManager timer = (TimerManager)proxy(this, TimerManager.class);
        final Target bap = (Target)Proxy.newProxyInstance(
                NavStartupRetryTest.class.getClassLoader(), new Class[] {Target.class, BAPDispatcher.class}, this);
        boolean managerReady = true;
        boolean dispatcherRouted = true;
        boolean partialFactory;
        boolean failConfig;
        boolean policyRefused;
        boolean failSend;
        boolean failAttach;
        int registrations;
        int attachCalls;
        int configReads;
        int lazyCalls;
        int sends;
        Target target;
        Object lcu;
        volatile EventGeneric pending;

        void install(boolean virtualScheduler) throws Exception {
            set(ASLFrameworkFactory.class, "frameworkApiInstance", framework);
            set(APIFactory.class, "INSTANCE", api);
            ServiceManager.timerManager = timer;
            System.setProperty("aidnav.bootstrap", "stand");
            set(NavStartupHook.class, "attempted", Boolean.FALSE);
            // The OLD red control fails on WAIT_LOCAL before it needs these fields.
            try {
                set(NavStartupHook.class, "closed", Boolean.FALSE);
                set(NavStartupHook.class, "retryThread", virtualScheduler ? Thread.currentThread() : null);
                set(NavStartupHook.class, "startingTimer", null);
                set(NavStartupHook.class, "startingEvents", null);
                set(NavStartupHook.class, "startingRouter", null);
                set(NavStartupHook.class, "startingApi", null);
            } catch (NoSuchFieldException oldJar) {
                if (!virtualScheduler) throw oldJar;
            }
            set(NavStartupHook.class, "target", null);
            set(NavStartupHook.class, "transport", null);
        }

        public Object invoke(Object owner, Method method, Object[] args) {
            String name = method.getName();
            if (name.equals("getServices")) return services;
            if (name.equals("getGenericEvents")) return events;
            if (name.equals("getConfigurationManagerDiag")) return managerReady ? manager : null;
            if (name.equals("getEventDispatcher")) return router;
            if (name.equals("getEventFactory")) return factory;
            if (name.equals("getSystemTimeMillis")) return new Long(0);
            if (name.equals("registerTarget")) {
                registrations++;
                target = (Target)args[0];
                target.setTargetId(111);
                return new Integer(111);
            }
            if (name.equals("getTarget")) {
                return ((Integer)args[0]).intValue() == 111 ? target : dispatcherRouted ? bap : null;
            }
            if (name.equals("getTaskId")) return "hsmtask";
            if (name.equals("newEvent")) {
                EventGeneric event = new EventGeneric();
                event.setSenderTargetId(((Integer)args[0]).intValue());
                event.setReceiverTargetId(((Integer)args[1]).intValue());
                event.setReceiverEventId(((Integer)args[2]).intValue());
                return event;
            }
            if (name.equals("send")) {
                require(pending == null, "overlapping BOOT");
                pending = (EventGeneric)args[0];
                sends++;
                if (failSend) throw new IllegalStateException("unknown send outcome");
                return null;
            }
            if (name.equals("getBapDispatcher")) {
                lazyCalls++;
                if (partialFactory) dispatcherRouted = true;
                return null;
            }
            if (name.equals("getConfigurationService")) {
                configReads++;
                if (failConfig) throw new IllegalStateException("constructor may have side effects");
                return configuration;
            }
            if (name.equals("isNavigationFeatureSelected")) return Boolean.valueOf(policyRefused);
            if (name.equals("isNARVariantSelected") || name.equals("isExboxFeatureSelected")) return Boolean.FALSE;
            if (name.equals("getLogicalControlUnit")) return lcu;
            if (name.equals("registerLogicalControlUnits")) {
                attachCalls++;
                lcu = ((ArrayList)args[0]).get(0);
                if (failAttach) throw new IllegalStateException("partial attach");
                return null;
            }
            throw new IllegalStateException(name);
        }

        EventGeneric dispatch() throws Exception {
            EventGeneric event = pending;
            require(event != null, "BOOT missing");
            pending = null;
            target.gotEvent(event);
            return event;
        }

        String phase() { return ((NavBootstrapTarget)target).phase(); }
    }

    private static void lateTimer() throws Exception {
        Fixture f = new Fixture();
        f.install(true);
        ServiceManager.timerManager = null;
        NavStartupHook.afterStartup();
        require("WAIT_LOCAL/timer".equals(NavStartupHook.phase()), "late TimerManager " + NavStartupHook.phase());
        for (int ms = 5000; ms <= 900000; ms += 5000) {
            require(tick() && f.registrations == 0 && f.sends == 0, "prequeue at " + ms);
        }
        ServiceManager.timerManager = f.timer;
        require(tick() && f.registrations == 1 && f.sends == 1, "late timer BOOT");
        f.dispatch();
        require(!tick() && f.attachCalls == 1 && "WAIT_SERVICE".equals(f.phase()), "late timer attach");
        System.out.println("PASS LATE_TIMER virtual_ms=900000 targets=1 attaches=1");
    }

    private static void lateConfiguration() throws Exception {
        Fixture f = new Fixture();
        f.managerReady = false;
        f.install(true);
        NavStartupHook.afterStartup();
        EventGeneric retired = f.dispatch();
        require("REFUSED_CONFIG_SERVICE".equals(f.phase()), f.phase());
        for (int ms = 5000; ms <= 900000; ms += 5000) {
            require(tick(), "waiting config at " + ms);
            f.target.gotEvent(retired);
            int sends = f.sends;
            require(tick() && f.sends == sends && f.configReads == 0, "duplicate BOOT");
            require(f.attachCalls == 0 && f.lazyCalls == 0, "side effects before config");
            retired = f.dispatch();
        }
        f.managerReady = true;
        require(tick(), "configuration BOOT");
        EventGeneric done = f.dispatch();
        f.target.gotEvent(done);
        require(!tick() && f.registrations == 1 && f.attachCalls == 1 && f.configReads == 1
                && "WAIT_SERVICE".equals(f.phase()), "late config attach: " + f.phase());
        System.out.println("PASS LATE_CONFIGURATION virtual_ms=900000 targets=1 attaches=1");
    }

    private static void terminalCases() throws Exception {
        for (int branch = 0; branch < 7; branch++) {
            Fixture f = new Fixture();
            f.failConfig = branch == 0;
            f.failAttach = branch == 1;
            f.dispatcherRouted = branch != 2;
            f.partialFactory = branch == 2;
            f.failSend = branch == 3;
            f.policyRefused = branch == 4;
            if (branch == 5) f.lcu = proxy(f, BAPLogicalControlUnit.class);
            f.install(true);
            if (branch == 6) System.setProperty("aidnav.transport", "unsupported");
            NavStartupHook.afterStartup();
            if (branch == 6) {
                System.getProperties().remove("aidnav.transport");
                require(f.target == null && !tick() && NavStartupHook.phase().startsWith("BLOCKED"),
                        "transport failure repeated");
            } else {
                EventGeneric boot = f.dispatch();
                f.target.gotEvent(boot);
                require(!tick() && f.sends == 1 && f.registrations == 1, "terminal replay " + branch);
                require(f.attachCalls == (branch == 1 ? 1 : 0), "terminal attach " + branch);
                require(f.lazyCalls == (branch == 2 ? 1 : 0), "lazy factory replay " + branch);
                require(f.phase().equals(new String[] {"BLOCKED", "BLOCKED", "REFUSED_DISPATCHER_NULL",
                        "BLOCKED", "REFUSED_CONFIG", "REFUSED_OWNER"}[branch]), branch + ": " + f.phase());
            }
        }
        System.out.println("PASS TERMINAL config_throw partial_attach partial_lazy unknown_send policy owner transport");
    }

    private static void retiredTarget() throws Exception {
        for (int branch = 0; branch < 2; branch++) {
            Fixture f = new Fixture();
            f.install(true);
            NavStartupHook.afterStartup();
            if (branch == 0) NavStartupHook.closeTransport();
            else ServiceManager.timerManager = (TimerManager)proxy(f, TimerManager.class);
            f.dispatch();
            require("STARTUP_RETIRED".equals(f.phase()) && f.attachCalls == 0 && f.configReads == 0
                    && !tick(), "retired target");
        }
        System.out.println("PASS RETIRED queued_shutdown replaced_timer");
    }

    private static void healthy() throws Exception {
        Fixture f = new Fixture();
        f.install(false);
        NavStartupHook.afterStartup();
        f.dispatch();
        Field thread = NavStartupHook.class.getDeclaredField("retryThread");
        thread.setAccessible(true);
        require(thread.get(null) == null && f.registrations == 1 && f.sends == 1 && f.attachCalls == 1,
                "healthy retry or duplicate attach");
        System.out.println("PASS HEALTHY pending_workers=0 attaches=1");
    }

    private static void scheduledRetry() throws Exception {
        Fixture f = new Fixture();
        f.install(false);
        ServiceManager.timerManager = null;
        NavStartupHook.afterStartup();
        Field field = NavStartupHook.class.getDeclaredField("retryThread");
        field.setAccessible(true);
        Thread worker = (Thread)field.get(null);
        require(worker != null && worker.isAlive(), "worker absent");
        Thread.sleep(350);
        require(f.pending == null, "premature BOOT");
        ServiceManager.timerManager = f.timer;
        for (int i = 0; i < 100 && f.pending == null; i++) Thread.sleep(25);
        require(f.pending != null && worker == field.get(null), "worker never forwarded BOOT");
        f.dispatch();
        worker.join(3000);
        require(!worker.isAlive() && f.registrations == 1 && f.attachCalls == 1, "worker did not retire");
        System.out.println("PASS REAL_WORKER started=1 retired=1 attaches=1");
    }

    public static void main(String[] args) throws Exception {
        lateTimer();
        lateConfiguration();
        terminalCases();
        retiredTarget();
        healthy();
        scheduledRetry();
    }
}
