package de.vw.mib.modmenu;

import de.vw.mib.asl.framework.api.dsiproxy.DSIProxyFactory;
import de.vw.mib.asl.framework.internal.framework.ServiceManager;
import de.vw.mib.genericevents.EventDispatcherHSM;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.genericevents.ThreadSwitchingTarget;
import org.dsi.ifc.powermanagement.DSIPowerManagement;

/** Ordinary system reboot from an explicitly applied, already durable menu request. */
final class MenuReboot {
    static final int NOT_SENT = 0;
    static final int SENT = 1;
    static final int UNKNOWN = 2;
    private static final long FRESH_MS = 15000;
    private static volatile MenuBootReboot lifecycle;

    private MenuReboot() {}

    static MenuSettings.ApplyRequest applyRequest() {
        final MenuBootReboot current = lifecycle;
        return new MenuSettings.ApplyRequest() {
            public String execute(MenuSettings.ApplyPlan plan, MenuSettings.Progress progress, long requestedAt) {
                if (current != null) return current.apply(plan, progress, requestedAt);
                MenuDiagnostics.log("MENU_APPLY_STOPPED", "lifecycle");
                return MenuSettings.ERROR;
            }
        };
    }

    static synchronized void attach(MenuBootReboot next) {
        if (!next.isClosed()) lifecycle = next;
    }

    static synchronized void detach(MenuBootReboot previous) {
        if (lifecycle == previous) lifecycle = null;
    }

    static boolean fresh(long requestedAt, long now) {
        long age = now - requestedAt;
        return age >= 0 && age < FRESH_MS;
    }

    static MenuBootReboot.Prepared prepare(long wait) throws InterruptedException {
        final ThreadSwitchingTarget target = ServiceManager.aslThreadSwitch;
        Request probe = new Request(target, System.currentTimeMillis(), wait, false, null);
        if (!probe.enqueue() || probe.await() != SENT) return null;
        return new MenuBootReboot.Prepared() {
            private boolean used;

            private synchronized boolean take() {
                if (used) return false;
                used = true;
                return true;
            }

            public int request(long requestedAt, long wait, MenuBootReboot lifecycle) {
                if (lifecycle.isClosed() || !take()) return NOT_SENT;
                Request request = new Request(target, requestedAt, Math.min(FRESH_MS, wait), true, lifecycle);
                if (!request.enqueue()) return request.cancelIfQueued();
                try {
                    return request.await();
                } catch (InterruptedException interrupted) {
                    Thread.currentThread().interrupt();
                    return request.cancelIfQueued();
                }
            }
        };
    }

    private static boolean current(ThreadSwitchingTarget target) {
        if (target == null || ServiceManager.aslThreadSwitch != target) return false;
        GenericEvents events = target.getMainObject();
        EventDispatcherHSM dispatcher = events == null ? null : events.getEventDispatcher();
        return dispatcher != null && !dispatcher.isQueueOverloaded()
                && dispatcher.getTarget(target.getTargetId()) == target;
    }

    private static final class Request implements Runnable {
        private final ThreadSwitchingTarget target;
        private final long requestedAt;
        private final long maxAge;
        private final boolean restart;
        private final MenuBootReboot lifecycle;
        private boolean cancelled;
        private boolean started;
        private boolean entered;
        private boolean done;
        private int result;

        Request(ThreadSwitchingTarget target, long requestedAt, long maxAge,
                boolean restart, MenuBootReboot lifecycle) {
            this.target = target;
            this.requestedAt = requestedAt;
            this.maxAge = maxAge;
            this.restart = restart;
            this.lifecycle = lifecycle;
        }

        private boolean freshTime() {
            long elapsed = System.currentTimeMillis() - requestedAt;
            return (lifecycle == null || !lifecycle.isClosed())
                    && elapsed >= 0 && elapsed < maxAge;
        }

        private boolean fresh() {
            return freshTime() && current(target);
        }

        boolean enqueue() {
            try {
                if (!fresh()) return false;
                target.enqueue(this);
                return true;
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("REBOOT_REQUEST_UNAVAILABLE", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("REBOOT_REQUEST_UNAVAILABLE", error);
            }
            return false;
        }

        synchronized int await() throws InterruptedException {
            try {
                while (!done) {
                    long remaining = requestedAt + maxAge - System.currentTimeMillis();
                    if (remaining <= 0 || remaining > maxAge ||
                            (lifecycle != null && lifecycle.isClosed())) return cancelIfQueued();
                    wait(lifecycle == null ? remaining : Math.min(remaining, 100));
                }
                return result;
            } catch (InterruptedException interrupted) {
                cancelIfQueued();
                throw interrupted;
            }
        }

        synchronized int cancelIfQueued() {
            if (done) return result;
            if (entered && restart) return UNKNOWN;
            cancelled = true;
            return NOT_SENT;
        }

        /** The waiter may cancel a queued request. After entry, delivery is uncertain
         * until the DSI call returns, even if the caller times out or is interrupted. */
        private synchronized boolean enter() {
            if (cancelled || entered || done || !freshTime()) return false;
            entered = true;
            return true;
        }

        private synchronized boolean start() {
            if (cancelled || started || done) return false;
            started = true;
            return true;
        }

        public void run() {
            if (!start()) return;
            int outcome = NOT_SENT;
            try {
                if (fresh()) {
                    DSIPowerManagement power = (DSIPowerManagement) DSIProxyFactory.getDSIProxyAPI()
                            .getDSIProxy().getService(target, DSIPowerManagement.class);
                    if (power != null && fresh() && enter()) {
                        if (restart) {
                            outcome = UNKNOWN;
                            power.rebootSystem();
                        }
                        outcome = SENT;
                    }
                }
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("REBOOT_REQUEST_UNAVAILABLE", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("REBOOT_REQUEST_UNAVAILABLE", error);
            } finally {
                synchronized (this) {
                    if (!done) {
                        result = outcome;
                        done = true;
                        notifyAll();
                    }
                }
            }
        }
    }
}
