package aidnav.guidance;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.util.Arrays;

/** Read authenticated phone metadata independently of the MOST video view. */
public final class CarPlayGuidanceInput implements Runnable {
    public static final int NONE = PhoneSelection.NONE, AA = PhoneSelection.AA,
            CARPLAY = PhoneSelection.CARPLAY;
    private static final long POLL_MS = 100;
    private static final GuidanceSnapshot CLEAR = GuidanceSnapshot.cleared(0);
    private final File bootPath, selectionPath, routePath;
    private final Thread thread;
    private volatile boolean stopped;
    private volatile Wire wire;
    private PhoneSelection selection;
    private CarPlayRoute route;
    private Choice lastChoice;
    private long observedBoot;

    public static CarPlayGuidanceInput configured() {
        try {
            String location = System.getProperty("aidnav.companionGuidanceDir");
            if (location != null && location.length() == 0) return null;
            CarPlayGuidanceInput reader = new CarPlayGuidanceInput(
                    new File(location == null ? "/dev/shmem" : location));
            reader.thread.start();
            return reader;
        } catch (RuntimeException unavailable) {
            return null;
        }
    }

    CarPlayGuidanceInput(File directory) {
        bootPath = new File(directory, "aa-permanent-boot.identity");
        selectionPath = new File(directory, "cp-route.session");
        routePath = new File(directory, "cp-route.snapshot");
        thread = new Thread(this, "CarPlay guidance input");
        thread.setDaemon(true);
    }

    public void close() {
        stopped = true;
        try { thread.interrupt(); } catch (SecurityException ignored) {}
    }

    public void run() {
        while (!stopped) {
            pollOnce();
            try { Thread.sleep(POLL_MS); }
            catch (InterruptedException stopped) { return; }
        }
    }

    void pollOnce() {
        long boot = readBoot();
        if (boot == 0) {
            wire = null;
            return;
        }
        Wire prior = wire;
        byte[] s = read(selectionPath, PhoneSelection.SIZE);
        byte[] r = read(routePath, CarPlayRoute.SIZE);
        boolean sameBoot = prior != null && prior.boot == boot;
        PhoneSelection input = sameBoot && Arrays.equals(prior.selectionBytes, s) ? prior.selection :
                s == null ? null : PhoneSelection.decode(s, boot);
        CarPlayRoute route = null;
        if (sameBoot && Arrays.equals(prior.routeBytes, r)) route = prior.route;
        else if (r != null) {
            try { route = CarPlayRoute.decode(r, boot); }
            catch (IOException unavailable) { /* Optional route input. */ }
        }
        wire = new Wire(boot, s, r, input, route);
    }

    /** A closed/expired newer phone retains its ordering boundary. Do not
     * disclose a route from an older phone when the current phone goes away. */
    public Choice choose(long now, long aaOpened, boolean aaLive) {
        Wire observed = wire;
        if (!stopped && observed != null && (observedBoot == 0 || observedBoot == observed.boot)) {
            observedBoot = observed.boot;
            PhoneSelection s = observed.selection;
            if (s != null && s.publishedAt <= now && s.supersedes(selection)) selection = s;
        }

        long cpOpened = selection == null ? 0 : selection.openedAt;
        PhoneSelection current = !stopped && observed != null && observedBoot == observed.boot &&
                selection != null && selection.live && selection.fresh(now) ? selection : null;
        int source = NONE;
        if (cpOpened > aaOpened && current != null) source = CARPLAY;
        else if (aaOpened > cpOpened && aaLive || aaOpened == 0 && cpOpened == 0) source = AA;

        GuidanceSnapshot cp = null;
        if (source == CARPLAY) {
            CarPlayRoute r = observed.route;
            if (current.matches(r, now) && r.fresh(now) && supersedes(r, route)) route = r;
            if (current.matches(route, now)) cp = route.snapshot(now);
        }
        if (cp == null) cp = CLEAR;
        PhoneSelection context = source == CARPLAY ? current : null;
        String reason = source == AA ? (aaOpened == 0 ? "initial" : "aa-live") :
                source == CARPLAY ? (cp == CLEAR ? "carplay-route-unavailable" : "carplay-bound") :
                cpOpened > aaOpened ? "carplay-session-unavailable" :
                aaOpened > cpOpened ? "aa-session-unavailable" : "ambiguous-session";
        if (lastChoice == null || lastChoice.source != source || lastChoice.snapshot != cp ||
                !sameContext(lastChoice.selection, context) || lastChoice.reason != reason)
            lastChoice = new Choice(source, context, cp, reason);
        return lastChoice;
    }

    private static boolean sameContext(PhoneSelection a, PhoneSelection b) {
        return a == b || a != null && a.sameContext(b);
    }

    private static boolean supersedes(CarPlayRoute next, CarPlayRoute last) {
        // The current controller has already matched the process identity and authenticated link.
        if (last == null || next.processStart != last.processStart || next.pid != last.pid) return true;
        if (next.publishedAt < last.publishedAt || next.serial <= last.serial || next.epoch < last.epoch)
            return false;
        if (next.generation != last.generation)
            return next.generation > last.generation && next.openedAt >= last.openedAt;
        if (next.openedAt != last.openedAt) return next.openedAt > last.openedAt;
        if (next.live && !last.live) return false;
        return next.epoch != last.epoch || next.statusAt == 0 || next.statusAt >= last.statusAt;
    }

    private long readBoot() {
        byte[] token = read(bootPath, 17);
        if (token == null || token[16] != '\n') return 0;
        long boot = 0;
        for (int i = 0; i < 16; ++i) {
            int c = token[i];
            int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digit < 0) return 0;
            boot = (boot << 4) | digit;
        }
        return boot;
    }

    private static byte[] read(File path, int size) {
        try {
            DataInputStream input = new DataInputStream(new FileInputStream(path));
            try {
                byte[] bytes = new byte[size];
                input.readFully(bytes);
                return input.read() == -1 ? bytes : null;
            } finally { input.close(); }
        } catch (IOException unavailable) {
            return null;
        } catch (SecurityException unavailable) {
            return null;
        }
    }

    private static final class Wire {
        final long boot;
        final byte[] selectionBytes, routeBytes;
        final PhoneSelection selection;
        final CarPlayRoute route;
        Wire(long boot, byte[] selectionBytes, byte[] routeBytes, PhoneSelection selection, CarPlayRoute route) {
            this.boot = boot;
            this.selectionBytes = selectionBytes;
            this.routeBytes = routeBytes;
            this.selection = selection;
            this.route = route;
        }
    }

    public static final class Choice {
        public final int source;
        public final GuidanceSnapshot snapshot;
        public final String reason;
        private final PhoneSelection selection;
        Choice(int source, PhoneSelection selection, GuidanceSnapshot snapshot, String reason) {
            this.source = source;
            this.selection = selection;
            this.snapshot = snapshot;
            this.reason = reason;
        }

        public boolean sameContext(Choice other) {
            return other != null && source == other.source &&
                    CarPlayGuidanceInput.sameContext(selection, other.selection);
        }
    }
}
