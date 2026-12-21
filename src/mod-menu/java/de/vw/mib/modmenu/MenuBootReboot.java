package de.vw.mib.modmenu;

import java.io.IOException;
import java.security.SecureRandom;

/** Runs one staged toolbox change while the native media owner is quiesced. */
final class MenuBootReboot {
    private static final String STAGE = "1";
    private static final int NONE = 0;
    private static final int PENDING = 11;
    private static final int READY = 12;
    private static final int CLAIMED = 13;
    private static final long WAIT_MS = 120000;
    private static final long ABORT_WAIT_MS = 15000;
    private final MenuSettings.Runner engine;
    private final Clock clock;
    private final RebootAction reboot;
    private boolean dispatching;
    private volatile boolean closed;

    interface Clock {
        long now();
        void sleep(long duration) throws InterruptedException;
    }

    interface RebootAction {
        Prepared prepare(long wait) throws InterruptedException;
    }

    interface Prepared {
        int request(long requestedAt, long wait, MenuBootReboot lifecycle) throws InterruptedException;
    }

    static MenuBootReboot create() {
        return new MenuBootReboot(MenuSettings.engineRunner(), new Clock() {
            public long now() { return System.currentTimeMillis(); }
            public void sleep(long duration) throws InterruptedException { Thread.sleep(duration); }
        }, new RebootAction() {
            public Prepared prepare(long wait) throws InterruptedException {
                return MenuReboot.prepare(wait);
            }
        });
    }

    MenuBootReboot(MenuSettings.Runner engine, Clock clock, RebootAction reboot) {
        this.engine = engine;
        this.clock = clock;
        this.reboot = reboot;
    }

    void close() {
        // A helper may be committing a hold or reservation. Let its exit
        // resolve ownership before the worker decides whether it can abort.
        closed = true;
    }

    boolean isClosed() { return closed; }
    String apply(MenuSettings.ApplyPlan plan, MenuSettings.Progress progress, long requestedAt) {
        if (!MenuReboot.fresh(requestedAt, clock.now())) return result(MenuSettings.ERROR, "expired-save");
        synchronized (this) {
            if (closed || dispatching) return result(MenuSettings.ERROR, "lifecycle");
            dispatching = true;
        }
        try {
            boolean acknowledged = stage(plan);
            String state = stagedStatus(plan, acknowledged);
            // A successful stage can be a no-op. Only a verified pending
            // transaction from an acknowledged stage can enter the handoff.
            if (acknowledged && MenuSettings.STAGED.equals(state)) {
                return complete(plan, progress, requestedAt + WAIT_MS);
            }
            return state;
        } finally {
            synchronized (this) { dispatching = false; }
        }
    }

    private boolean stage(MenuSettings.ApplyPlan plan) {
        try {
            return plan.stage() == NONE;
        } catch (IOException error) {
            MenuDiagnostics.failure("MENU_STAGE_FAILED", error);
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
        } catch (RuntimeException error) {
            MenuDiagnostics.failure("MENU_STAGE_FAILED", error);
        } catch (LinkageError error) {
            MenuDiagnostics.failure("MENU_STAGE_FAILED", error);
        }
        return false;
    }

    private String stagedStatus(MenuSettings.ApplyPlan plan, boolean acknowledged) {
        // A stage failure can still have persisted a transaction. Report only
        // the durable result, without attributing another save to this draft.
        try {
            if (!Thread.currentThread().isInterrupted()) {
                String state = MenuSettings.verifiedState(plan.status());
                return !acknowledged && MenuSettings.IDLE.equals(state) ? MenuSettings.ERROR : state;
            }
        } catch (IOException error) {
            MenuDiagnostics.failure("MENU_STATUS_FAILED", error);
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
        } catch (RuntimeException error) {
            MenuDiagnostics.failure("MENU_STATUS_FAILED", error);
        } catch (LinkageError error) {
            MenuDiagnostics.failure("MENU_STATUS_FAILED", error);
        }
        return result(MenuSettings.RECOVERY, "stage-unknown");
    }

    private String complete(MenuSettings.ApplyPlan plan, MenuSettings.Progress progress, long deadline) {
        long delay = 250;
        Hold hold = new Hold();
        String reason = "timeout";
        try {
            progress.phase(MenuSettings.STOPPING);
            while (!closed && remaining(deadline, clock.now()) > 0) {
                String terminal = advance(plan, progress, hold, deadline);
                if (terminal != null) return terminal;
                long wait = remaining(deadline, clock.now());
                if (wait == 0) break;
                clock.sleep(Math.min(delay, wait));
                delay = Math.min(delay * 2, 2000);
            }
            if (closed) reason = "lifecycle";
        } catch (IOException error) {
            MenuDiagnostics.failure("MENU_APPLY_FAILED", error);
            reason = "helper";
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
            reason = "interrupted";
        } catch (RuntimeException error) {
            MenuDiagnostics.failure("MENU_APPLY_FAILED", error);
            reason = "runtime";
        } catch (LinkageError error) {
            MenuDiagnostics.failure("MENU_APPLY_FAILED", error);
            reason = "linkage";
        } finally {
            if (!hold.release()) MenuDiagnostics.log("MENU_REBOOT_ABORT_UNCONFIRMED");
        }
        return result(hold.failureState(), reason);
    }

    /** Null means an explicit busy or unavailable result allows a bounded retry. */
    private String advance(MenuSettings.ApplyPlan plan, MenuSettings.Progress progress, Hold hold, long deadline)
            throws IOException, InterruptedException {
        if (!hold.clean) {
            long wait = remaining(deadline, clock.now());
            if (wait == 0 || reboot.prepare(Math.min(wait, 2000)) == null || closed
                    || remaining(deadline, clock.now()) == 0) return null;
            int held = hold.acquire();
            if (held == PENDING) return null;
            if (held == CLAIMED) {
                hold.token = null;
                return result(MenuSettings.STAGED, "foreign-hold");
            }
            if (held != READY) return result(MenuSettings.STAGED, "hold");
            hold.clean = true;
        }
        if (closed || remaining(deadline, clock.now()) == 0) return null;

        if (!hold.applied) {
            progress.phase(MenuSettings.APPLYING);
            // Once launched, a failed wait cannot tell whether the helper wrote.
            // Only the helper can authorize recovery after durable apply intent.
            if (closed) return null;
            hold.applyInvoked = true;
            int applied = plan.apply(hold.token);
            if (applied == PENDING) return null;
            if (applied != READY) return result(MenuSettings.RECOVERY, "apply-unconfirmed");
            hold.applied = true;
            progress.phase(MenuSettings.RESTARTING);
        }

        long wait = remaining(deadline, clock.now());
        if (closed || wait == 0) return null;
        Prepared prepared = reboot.prepare(Math.min(wait, 2000));
        if (prepared == null || closed || remaining(deadline, clock.now()) == 0) return null;

        int reserved = hold.command("--menu-reboot-reserve");
        if (reserved == PENDING) return null;
        if (reserved != READY) return result(MenuSettings.MANUAL, "reserve");
        long requestedAt = clock.now();
        wait = remaining(deadline, requestedAt);
        if (closed || wait == 0) return result(MenuSettings.MANUAL, "reserve-expired");

        // Never repeat DSI after reservation. Even a known no-call retains
        // the applied transaction and its hold until the next real boot.
        int outcome = prepared.request(requestedAt, wait, this);
        if (outcome == MenuReboot.SENT) return result(MenuSettings.RESTART_REQUESTED, "dsi");
        return result(MenuSettings.MANUAL, outcome == MenuReboot.NOT_SENT ? "not-sent" : "dispatch-unknown");
    }

    private static long remaining(long deadline, long now) {
        long left = deadline - now;
        return left > 0 && left <= WAIT_MS ? left : 0;
    }

    private static String newToken() {
        byte[] bytes = new byte[16];
        new SecureRandom().nextBytes(bytes);
        String digits = "0123456789abcdef";
        StringBuffer token = new StringBuffer(32);
        for (int i = 0; i < bytes.length; ++i) {
            token.append(digits.charAt((bytes[i] & 255) >>> 4));
            token.append(digits.charAt(bytes[i] & 15));
        }
        return token.toString();
    }

    private final class Hold {
        private String token;
        boolean clean;
        boolean applyInvoked;
        boolean applied;

        String failureState() {
            return applied ? MenuSettings.MANUAL : applyInvoked ? MenuSettings.RECOVERY : MenuSettings.STAGED;
        }

        int acquire() throws IOException, InterruptedException {
            if (token == null) token = newToken();
            return command("--menu-reboot-hold");
        }

        int command(String action) throws IOException, InterruptedException {
            return engine.run(new String[] {action, STAGE, token});
        }

        boolean release() {
            if (token == null || applyInvoked) return true;
            boolean released = abort(this);
            token = null;
            return released;
        }
    }

    private boolean abort(Hold hold) {
        // Recover from normal lock contention. Even if the UI worker is
        // interrupted, release only the hold identified by this token.
        boolean interrupted = Thread.interrupted();
        long deadline = clock.now() + ABORT_WAIT_MS;
        try {
            for (;;) {
                int status = hold.command("--menu-reboot-abort");
                if (status == NONE || status == CLAIMED) return true;
                if (status != PENDING) break;
                long wait = deadline - clock.now();
                if (wait <= 0 || wait > ABORT_WAIT_MS) break;
                clock.sleep(Math.min(wait, 100));
            }
        } catch (IOException error) {
            MenuDiagnostics.failure("MENU_REBOOT_ABORT_FAILED", error);
        } catch (InterruptedException error) {
            interrupted = true;
        } catch (RuntimeException error) {
            MenuDiagnostics.failure("MENU_REBOOT_ABORT_FAILED", error);
        } catch (LinkageError error) {
            MenuDiagnostics.failure("MENU_REBOOT_ABORT_FAILED", error);
        } finally {
            if (interrupted) Thread.currentThread().interrupt();
        }
        return false;
    }

    private static String result(String state, String reason) {
        String event = MenuSettings.RESTART_REQUESTED.equals(state) ? "MENU_REBOOT_REQUESTED" : "MENU_APPLY_STOPPED";
        MenuDiagnostics.log(event, new StringBuffer(state).append(' ').append(reason).toString());
        return state;
    }
}
