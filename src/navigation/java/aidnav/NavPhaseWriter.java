package aidnav;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;

/** A single best-effort diagnostic mailbox. This lane cannot stop navigation. */
final class NavPhaseWriter implements Runnable {
    private static final long RETRY_MS = 1000;
    private final NavRamTransport transport;
    private final NavSession.Clock clock;
    private final File file;
    private boolean requested, closing;
    private volatile int failures;
    private long failedAt = -1;
    private String previous;

    NavPhaseWriter(NavRamTransport transport, NavSession.Clock clock, File file) {
        this.transport = transport;
        this.clock = clock;
        this.file = file;
    }

    int failures() { return failures; }

    synchronized void start() {
        try {
            Thread worker = new Thread(this, "aidnav-phase");
            worker.setDaemon(true);
            worker.start();
        } catch (RuntimeException unavailable) {
            unavailable();
        } catch (OutOfMemoryError unavailable) {
            unavailable();
        }
    }

    private void unavailable() {
        // No synchronous fallback for the live control lane.
        closing = true;
        if (failures < 9999) ++failures;
    }

    synchronized void request() {
        if (!closing) {
            requested = true;
            notifyAll();
        }
    }

    synchronized void finish() {
        if (!closing) {
            closing = true;
            requested = true;
            notifyAll();
        }
    }

    /** Used by deterministic polling, which never starts a worker. */
    void poll() {
        if (retryDelay() == 0) write();
    }

    private long retryDelay() {
        long now = clock.now();
        if (failedAt < 0 || now < failedAt || now - failedAt >= RETRY_MS) return 0;
        return RETRY_MS - (now - failedAt);
    }

    private boolean write() {
        try {
            String text = transport.phaseSnapshot();
            if (text != null && !text.equals(previous)) {
                FileOutputStream out = new FileOutputStream(file);
                try {
                    out.write(text.getBytes("US-ASCII"));
                } finally {
                    out.close();
                }
                previous = text;
            }
            failedAt = -1;
            return true;
        } catch (IOException unavailable) {
            recordFailure();
        } catch (RuntimeException unavailable) {
            recordFailure();
        }
        return false;
    }

    private void recordFailure() {
        previous = null;
        if (failures < 9999) ++failures;
        failedAt = clock.now();
    }

    public void run() {
        try {
            for (;;) {
                synchronized (this) {
                    while (!requested && !closing) wait();
                    if (!requested) return;
                    requested = false;
                }
                boolean written = write();
                synchronized (this) {
                    if (closing && (!written || !requested)) return;
                    if (!written) requested = true;
                }
                if (!written) Thread.sleep(RETRY_MS);
            }
        } catch (InterruptedException stopped) {
            // The diagnostic worker has no control authority to revoke.
        }
    }
}
