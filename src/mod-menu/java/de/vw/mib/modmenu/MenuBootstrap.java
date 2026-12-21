package de.vw.mib.modmenu;

import de.vw.mib.asl.api.system.ASLSystemAPI;
import de.vw.mib.asl.api.system.ASLSystemFactory;
import de.vw.mib.asl.api.system.KeyListener;
import de.vw.mib.asl.framework.internal.framework.ServiceManager;
import de.vw.mib.event.dispatcher.FrameworkEventDispatcher;
import de.vw.mib.genericevents.EventDispatcherHSM;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.genericevents.ThreadSwitchingTarget;
import de.vw.mib.timer.Timer;
import de.vw.mib.timer.TimerManager;
import org.osgi.framework.BundleContext;
import org.osgi.framework.ServiceReference;

/** Starts the optional menu without making the ASL startup wait for the desktop. */
public final class MenuBootstrap {
    private static volatile Session session;

    private MenuBootstrap() {}

    public static synchronized void start() {
        if (session != null) {
            return;
        }
        try {
            TimerManager timers = ServiceManager.timerManager;
            if (timers == null) {
                MenuDiagnostics.log("TIMER_UNAVAILABLE");
                return;
            }
            Session candidate = new Session(timers);
            candidate.timer.start();
            session = candidate;
        } catch (RuntimeException error) {
            MenuDiagnostics.failure("START_FAILED", error);
        } catch (LinkageError error) {
            MenuDiagnostics.failure("START_FAILED", error);
        }
    }

    public static synchronized void shutdown() {
        Session previous = session;
        session = null;
        if (previous != null) {
            previous.stop();
        }
    }

    static final class Session implements Runnable, KeyListener {
        private final Timer timer;
        private final MenuBootReboot bootReboot = MenuBootReboot.create();
        private volatile boolean running = true;
        private volatile FrameworkEventDispatcher main;
        private volatile ThreadSwitchingTarget asl;
        private volatile NativeModMenu.Desktop menu;
        private boolean gateChecked;
        private boolean mainQueued;
        private boolean aslQueued;
        private BundleContext context;
        private ServiceReference mainReference;
        private volatile ASLSystemAPI keyApi;

        Session(TimerManager timers) {
            // The original timer thread checks local eligibility and discovers services.
            timer = timers.createTimer("mst2-delphi-mod-menu", 250, true, this,
                    Timer.TIMER_THREAD_INVOKER);
        }

        public void run() {
            if (!running) {
                return;
            }
            try {
                if (!gateChecked) {
                    if (!MenuInformation.enabled()) {
                        return;
                    }
                    gateChecked = true;
                    MenuReboot.attach(bootReboot);
                }
                requestKeyListener();
                if (keyApi != null) {
                    requestMainRefresh();
                }
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("DISCOVERY_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("DISCOVERY_FAILED", error);
            }
        }

        private synchronized void requestKeyListener() {
            if (!running || keyApi != null || aslQueued) {
                return;
            }
            ThreadSwitchingTarget target = ServiceManager.aslThreadSwitch;
            if (target == null) {
                return;
            }
            GenericEvents events = target.getMainObject();
            EventDispatcherHSM dispatcher = events == null ? null : events.getEventDispatcher();
            if (dispatcher == null || dispatcher.isQueueOverloaded()
                    || dispatcher.getTarget(target.getTargetId()) != target) {
                return;
            }
            asl = target;
            aslQueued = true;
            try {
                asl.enqueue(new Runnable() {
                    public void run() {
                        registerKeyListener();
                    }
                });
            } catch (RuntimeException error) {
                aslQueued = false;
                throw error;
            } catch (LinkageError error) {
                aslQueued = false;
                throw error;
            }
        }

        private void registerKeyListener() {
            try {
                if (running) {
                    ASLSystemAPI api = ASLSystemFactory.getSystemApi();
                    if (api != null) {
                        api.addKeyListener(KEY_MENU, this);
                        keyApi = api;
                        MenuDiagnostics.log("KEY_LISTENER_REGISTERED");
                    }
                }
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("KEY_LISTENER_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("KEY_LISTENER_FAILED", error);
            } finally {
                synchronized (this) {
                    aslQueued = false;
                }
            }
        }

        private synchronized void requestMainRefresh() {
            if (!running || mainQueued) {
                return;
            }
            if (main == null) {
                context = de.vw.mib.widgets.internal.ServiceManager.bundleContext;
                if (context == null) {
                    return;
                }
                ServiceReference reference = context.getServiceReference(
                        "de.vw.mib.event.dispatcher.FrameworkEventDispatcher");
                if (reference == null) {
                    return;
                }
                Object service = context.getService(reference);
                if (!(service instanceof FrameworkEventDispatcher)) {
                    if (service != null) {
                        context.ungetService(reference);
                    }
                    return;
                }
                mainReference = reference;
                main = (FrameworkEventDispatcher) service;
            }
            mainQueued = true;
            try {
                main.invoke(new Runnable() {
                    public void run() {
                        refreshDesktop();
                    }
                });
            } catch (RuntimeException error) {
                mainQueued = false;
                throw error;
            } catch (LinkageError error) {
                mainQueued = false;
                throw error;
            }
        }

        private void refreshDesktop() {
            try {
                if (running) {
                    if (menu == null) {
                        menu = new NativeModMenu.Desktop(context, main);
                    }
                    menu.refresh();
                }
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("REFRESH_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("REFRESH_FAILED", error);
            } finally {
                synchronized (this) {
                    mainQueued = false;
                }
            }
        }

        public void onPressed(int key) {
            NativeModMenu.Desktop current = menu;
            if (key == KEY_MENU && running && current != null) {
                current.menuKeyPressed();
            }
        }

        public void onReleased(int key) {}
        public void onLongPressed(int key) {}
        public void onLongReleased(int key) {}
        public void onUltraLongPressed(int key) {}
        public void onMultiPressed(int key) {}
        public void onRotationLeft(int key) {}
        public void onRotationRight(int key) {}

        void stop() {
            synchronized (this) {
                running = false;
            }
            bootReboot.close();
            MenuReboot.detach(bootReboot);
            try {
                timer.stop();
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("TIMER_STOP_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("TIMER_STOP_FAILED", error);
            }
            if (asl != null) {
                try {
                    asl.enqueue(new Runnable() {
                        public void run() {
                            if (keyApi != null) {
                                try {
                                    keyApi.removeKeyListener(KEY_MENU, Session.this);
                                } catch (RuntimeException error) {
                                    MenuDiagnostics.failure("KEY_LISTENER_REMOVE_FAILED", error);
                                } catch (LinkageError error) {
                                    MenuDiagnostics.failure("KEY_LISTENER_REMOVE_FAILED", error);
                                } finally {
                                    keyApi = null;
                                }
                            }
                        }
                    });
                } catch (RuntimeException error) {
                    MenuDiagnostics.failure("KEY_LISTENER_REMOVE_FAILED", error);
                } catch (LinkageError error) {
                    MenuDiagnostics.failure("KEY_LISTENER_REMOVE_FAILED", error);
                }
            }
            if (main != null) {
                try {
                    main.invoke(new Runnable() {
                        public void run() {
                            try {
                                if (menu != null) {
                                    menu.shutdown();
                                }
                            } catch (RuntimeException error) {
                                MenuDiagnostics.failure("DESKTOP_SHUTDOWN_FAILED", error);
                            } catch (LinkageError error) {
                                MenuDiagnostics.failure("DESKTOP_SHUTDOWN_FAILED", error);
                            } finally {
                                menu = null;
                                NativeModMenu.release(context, mainReference);
                            }
                        }
                    });
                } catch (RuntimeException error) {
                    MenuDiagnostics.failure("DESKTOP_SHUTDOWN_FAILED", error);
                } catch (LinkageError error) {
                    MenuDiagnostics.failure("DESKTOP_SHUTDOWN_FAILED", error);
                }
            }
        }
    }
}
