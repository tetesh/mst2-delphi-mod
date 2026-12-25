package de.vw.mib.modmenu;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.Hashtable;

/** Observe the stock MOST executable from a background menu thread. */
final class MenuProcessProbe {
    private static final String ENGINE = "/extbin/apps/mst2-menu-bank/installer-engine";
    private static final String ZERO_START = "0000000000000000";
    static final String CLOCK_MS = "_clock_ms";
    private static final String STATE = "service.projection.process";
    private static final String PID = "service.projection.process_pid";
    private static final String MATCH = "service.projection.process_match";
    private static final int TIMEOUT_MS = 1000;
    private static final int POLL_MS = 20;
    private static final int MAX_REPLY = 112;

    private MenuProcessProbe() {}

    static Hashtable observe(String pid, String start) {
        if (!decimalPid(pid) || "0".equals(pid) || !hexStart(start) || ZERO_START.equals(start)) {
            pid = "0";
            start = ZERO_START;
        }
        try {
            if (!new File(ENGINE).isFile()) return result("helper_missing", null, "unknown");
            String[] command = {ENGINE, "--menu-service-probe2", pid, start};
            return collect(Runtime.getRuntime().exec(command), pid, start);
        } catch (IOException error) {
            return result("helper_failed", null, "unknown");
        } catch (SecurityException error) {
            return result("helper_failed", null, "unknown");
        }
    }

    static Hashtable collect(Process process, String expectedPid, String expectedStart) {
        InputStream stdout = process.getInputStream();
        InputStream stderr = process.getErrorStream();
        boolean exited = false;
        try {
            process.getOutputStream().close();
            long began = System.currentTimeMillis();
            byte[] output = new byte[MAX_REPLY];
            int used = 0;
            for (int polls = 0; ; ) {
                long elapsed = System.currentTimeMillis() - began;
                if (elapsed < 0 || elapsed > TIMEOUT_MS) break;
                int exit = -1;
                try {
                    exit = process.exitValue();
                    exited = true;
                } catch (IllegalThreadStateException running) {
                    // Report completion only after a successful exit.
                }
                if (stderr.available() > 0 || (exited && exit != 0))
                    return result("helper_failed", null, "unknown");
                int ready = stdout.available();
                if (ready > output.length - used) return result("invalid_reply", null, "unknown");
                if (ready > 0) {
                    // Foundation's process stream exposes the number of immediately readable bytes.
                    int count = stdout.read(output, used, ready);
                    if (count <= 0) return result("invalid_reply", null, "unknown");
                    used += count;
                    if (exited) continue;
                }
                if (exited) return parse(output, used, expectedPid, expectedStart);
                // Count sleeps separately from reads. Foundation can report one ready byte at a time.
                if (polls == TIMEOUT_MS / POLL_MS) break;
                Thread.sleep(POLL_MS);
                ++polls;
            }
            return result("timeout", null, "unknown");
        } catch (IOException error) {
            return result("helper_failed", null, "unknown");
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
            return result("helper_failed", null, "unknown");
        } finally {
            try {
                if (!exited) process.destroy();
            } finally {
                close(stdout);
                close(stderr);
            }
        }
    }

    private static Hashtable parse(byte[] bytes, int length, String expectedPid, String expectedStart) {
        StringBuffer ascii = new StringBuffer(length);
        for (int i = 0; i < length; ++i) {
            int c = bytes[i];
            if ((c < 32 || c > 126) && c != '\n') return result("invalid_reply", null, "unknown");
            ascii.append((char)c);
        }
        String reply = ascii.toString();
        boolean version2 = reply.startsWith("MST2_SERVICE_V2 process=");
        String prefix = version2 ? "MST2_SERVICE_V2 process=" : "MST2_SERVICE_V1 process=";
        int pidField = reply.indexOf(" pid=", prefix.length());
        int startField = reply.indexOf(" start=", pidField + 5);
        int ownerField = reply.indexOf(" owner=", startField + 7);
        String suffix = " end=1\n";
        int end = reply.length() - suffix.length();
        if (!reply.startsWith(prefix) || !reply.endsWith(suffix) ||
                pidField < prefix.length() || startField < pidField + 5 ||
                ownerField < startField + 7 || end < ownerField + 7)
            return result("invalid_reply", null, "unknown");
        String state = reply.substring(prefix.length(), pidField);
        String pid = reply.substring(pidField + 5, startField);
        String start = reply.substring(startField + 7, ownerField);
        int ownerEnd = end;
        String clock = null;
        if (version2) {
            ownerEnd = reply.indexOf(" mono=", ownerField + 7);
            if (ownerEnd < 0 || ownerEnd + 6 >= end) return result("invalid_reply", null, "unknown");
            String field = reply.substring(ownerEnd + 6, end);
            if (decimalUint32(field)) clock = field;
            else if (!"unknown".equals(field)) return result("invalid_reply", null, "unknown");
        }
        String owner = reply.substring(ownerField + 7, ownerEnd);
        Hashtable values;
        if ("running".equals(state)) {
            String match = "0".equals(expectedPid) ? "unknown" :
                    (pid.equals(expectedPid) && start.equals(expectedStart) ? "same" : "different");
            if (!decimalPid(pid) || "0".equals(pid) || !hexStart(start) ||
                    ZERO_START.equals(start) || !match.equals(owner))
                return result("invalid_reply", null, "unknown");
            values = result(state, pid, owner);
        } else if (("absent".equals(state) || "unknown".equals(state) || "multiple".equals(state)) &&
                "0".equals(pid) && ZERO_START.equals(start) && "unknown".equals(owner)) {
            values = result(state, null, owner);
        } else {
            return result("invalid_reply", null, "unknown");
        }
        if (clock != null) values.put(CLOCK_MS, clock);
        return values;
    }

    private static boolean decimalPid(String value) {
        return decimalUint32(value) && Long.parseLong(value) <= 2147483647L;
    }

    static boolean decimalUint32(String value) {
        if (value == null || value.length() == 0 || value.length() > 10 ||
                (value.charAt(0) == '0' && value.length() != 1)) return false;
        for (int i = 0; i < value.length(); ++i) {
            char c = value.charAt(i);
            if (c < '0' || c > '9') return false;
        }
        return Long.parseLong(value) <= 4294967295L;
    }

    private static boolean hexStart(String value) {
        if (value == null || value.length() != 16) return false;
        for (int i = 0; i < 16; ++i) {
            char c = value.charAt(i);
            if (!(c >= '0' && c <= '9' || c >= 'a' && c <= 'f')) return false;
        }
        return true;
    }

    private static Hashtable result(String state, String pid, String match) {
        Hashtable values = new Hashtable();
        values.put(STATE, state);
        values.put(MATCH, match);
        if (pid != null) values.put(PID, pid);
        return values;
    }

    private static void close(InputStream stream) {
        try {
            stream.close();
        } catch (IOException ignored) {
            // The result already accounts for the command and its reply.
        }
    }
}
