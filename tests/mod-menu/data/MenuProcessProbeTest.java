package de.vw.mib.modmenu;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Hashtable;

public final class MenuProcessProbeTest {
    private static final String PREFIX = "MST2_SERVICE_V1 process=";
    private static final String START = "000000000000abcd";
    private static final String ZERO = "0000000000000000";
    private static final String SAME = PREFIX + "running pid=55 start=" + START + " owner=same end=1\n";

    private static final String V2 = "MST2_SERVICE_V2" +
            SAME.substring("MST2_SERVICE_V1".length(), SAME.indexOf(" end="));

    public static void main(String[] args) throws Exception {
        if (args.length > 0) {
            serve(args[0]);
            return;
        }
        expect(run("same"), "running", "55", "same");
        expect(run("failed"), "helper_failed", null, "unknown");
        expect(run("flood"), "invalid_reply", null, "unknown");
        expect(run("hang"), "timeout", null, "unknown");
        expect(reply(SAME, "55", START), "running", "55", "same");
        expect(reply(SAME, "55", START, true), "running", "55", "same");
        expect(reply(PREFIX + "running pid=21 start=" + START + " owner=different end=1\n", "55", START),
                "running", "21", "different");
        expect(reply(PREFIX + "running pid=21 start=" + START + " owner=unknown end=1\n", "0", ZERO),
                "running", "21", "unknown");
        expectClock(reply(SAME, "55", START), null);
        expectClock(reply(V2 + " mono=0 end=1\n", "55", START), "0");
        Hashtable wrapped = reply(V2 + " mono=4294967295 end=1\n", "55", START, true);
        expect(wrapped, "running", "55", "same");
        expectClock(wrapped, "4294967295");
        Hashtable noClock = reply(V2 + " mono=unknown end=1\n", "55", START);
        expect(noClock, "running", "55", "same");
        expectClock(noClock, null);
        String[] badClocks = {"", "00", "-1", "+1", "4294967296", "0 mono=42", "unknown ", "NaN"};
        for (int i = 0; i < badClocks.length; ++i) {
            Hashtable invalid = reply(V2 + " mono=" + badClocks[i] + " end=1\n", "55", START);
            expect(invalid, "invalid_reply", null, "unknown");
            expectClock(invalid, null);
        }
        expect(reply(V2 + " end=1\n", "55", START), "invalid_reply", null, "unknown");
        String[] nonLive = {"absent", "multiple", "unknown"};
        for (int i = 0; i < nonLive.length; ++i) {
            String state = nonLive[i];
            expect(reply(PREFIX + state + " pid=0 start=" + ZERO + " owner=unknown end=1\n", "55", START),
                    state, null, "unknown");
        }
        String[] malformed = {
            SAME + "x", SAME + SAME, SAME.substring(0, SAME.length() - 1),
            PREFIX + "running pid=055 start=" + START + " owner=same end=1\n",
            PREFIX + "running pid=2147483648 start=" + START + " owner=different end=1\n",
            PREFIX + "running pid=55 start=" + START.toUpperCase() + " owner=different end=1\n",
            PREFIX + "running pid=55 start=" + START + " owner=different end=1\n",
            PREFIX + "running pid=55 start=" + START + " owner=same owner=same end=1\n",
            PREFIX + "running pid=55 start=" + ZERO + " owner=different end=1\n",
            PREFIX + "absent pid=55 start=" + START + " owner=same end=1\n",
            PREFIX + "multiple pid=0 start=" + ZERO + " owner=same end=1\n",
            PREFIX + "unexpected pid=0 start=" + ZERO + " owner=unknown end=1\n",
            SAME + '\u0000'
        };
        for (int i = 0; i < malformed.length; ++i)
            expect(reply(malformed[i], "55", START), "invalid_reply", null, "unknown");
        System.out.println("MenuProcessProbeTest passed");
    }

    private static Hashtable run(String scenario) throws Exception {
        String java = new File(System.getProperty("java.home"), "bin/java").getPath();
        String[] command = {java, "-classpath", System.getProperty("java.class.path"),
                            MenuProcessProbeTest.class.getName(), scenario};
        long start = System.currentTimeMillis();
        Process child = Runtime.getRuntime().exec(command);
        Hashtable result = MenuProcessProbe.collect(child, "55", START);
        if (System.currentTimeMillis() - start > 2400) throw new AssertionError("slow " + scenario);
        // Call exitValue rather than waiting indefinitely when testing cleanup.
        for (int i = 0; i < 50; ++i) {
            try {
                child.exitValue();
                return result;
            } catch (IllegalThreadStateException running) {
                Thread.sleep(10);
            }
        }
        child.destroy();
        throw new AssertionError("child survived " + scenario);
    }

    private static void serve(String scenario) throws InterruptedException {
        if ("hang".equals(scenario)) {
            System.out.print(SAME);
            System.out.flush();
            Thread.sleep(12000);
        } else if ("failed".equals(scenario)) {
            System.out.print(SAME);
            System.exit(3);
        } else if ("flood".equals(scenario)) {
            for (int i = 0; i < 5000; ++i) System.out.print(SAME);
        } else {
            System.out.print(SAME);
        }
    }

    private static Hashtable reply(String text, String expectedPid, String expectedStart) throws Exception {
        return reply(text, expectedPid, expectedStart, false);
    }

    private static Hashtable reply(String text, String expectedPid, String expectedStart,
                                   final boolean oneByteAvailable) throws Exception {
        final boolean[] closed = new boolean[3];
        final InputStream out = new ByteArrayInputStream(text.getBytes("US-ASCII")) {
            public synchronized int available() {
                int remaining = super.available();
                return oneByteAvailable ? Math.min(1, remaining) : remaining;
            }
            public void close() { closed[0] = true; }
        };
        final InputStream err = new ByteArrayInputStream(new byte[0]) {
            public void close() { closed[1] = true; }
        };
        final OutputStream in = new ByteArrayOutputStream() {
            public void close() { closed[2] = true; }
        };
        Process process = new Process() {
            public InputStream getInputStream() { return out; }
            public InputStream getErrorStream() { return err; }
            public OutputStream getOutputStream() { return in; }
            public int exitValue() { return 0; }
            public int waitFor() { throw new AssertionError("blocking wait"); }
            public void destroy() { throw new AssertionError("already exited"); }
        };
        Hashtable result = MenuProcessProbe.collect(process, expectedPid, expectedStart);
        if (!closed[0] || !closed[1] || !closed[2]) throw new AssertionError("unclosed stream");
        return result;
    }

    private static void expectClock(Hashtable values, String expected) {
        Object actual = values.get("_clock_ms");
        if (expected == null ? actual != null : !expected.equals(actual))
            throw new AssertionError("clock: expected " + expected + ", got " + actual + " in " + values);
    }

    private static void expect(Hashtable values, String state, String pid, String match) {
        Object actualPid = values.get("service.projection.process_pid");
        if (!state.equals(values.get("service.projection.process")) ||
                !match.equals(values.get("service.projection.process_match")) ||
                (pid == null ? actualPid != null : !pid.equals(actualPid)))
            throw new AssertionError(values.toString());
    }
}
