package aidnav.guidance;

import de.vw.mib.bap.marshalling.BAPService;
import de.vw.mib.bap.mqbab2.generated.navsd.NavSDMarshaller;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.ManeuverDescriptor_Status.Maneuver_1;
import de.vw.mib.bap.stream.BitStreamTransformer;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.zip.CRC32;

/** Exercise the real OEM serializer under substitute authority and BAPService. */
public final class GuidanceTraceTest implements GuidanceOutput.Authority, BAPService {
    private static final String HISTORY = "aa-native-guidance.history";
    private static final String STATUS = "aa-native-guidance.status";
    private static final String STATE = "aaGuide[reason=inactive at=20]";
    private long admitted = 2;
    private int fid20;
    private boolean throwOnce;
    private byte[] wire;

    public long runningEpoch(long generation) { return admitted; }
    public void request(int f, int t, int r, int v) { }
    public void requestVoid(int f, int r) { }
    public void requestError(int f, int e) { }

    public void requestByteSequence(int fid, int operation, byte[] payload) {
        if (fid != 20) return;
        ++fid20;
        if (throwOnce) {
            throwOnce = false;
            throw new IllegalStateException("test failure");
        }
        wire = payload;
    }

    private GuidanceOutput output(GuidanceTrace trace) {
        return new GuidanceOutput(GuidanceOutput.Profile.NATIVE_GUIDANCE,
                new NavSDMarshaller(this, new BitStreamTransformer()), this, trace);
    }

    private static void check(boolean passed, String message) {
        if (!passed) throw new AssertionError(message);
    }

    private static File directory(File root, String name) {
        File path = new File(root, name);
        check(path.mkdir(), path.toString());
        return path;
    }

    private static void includes(String text, String expected) { check(text.indexOf(expected) >= 0, expected); }

    private static String read(File dir, String name) throws IOException {
        FileInputStream in = new FileInputStream(new File(dir, name));
        try {
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            byte[] buffer = new byte[1024];
            for (int n; (n = in.read(buffer)) != -1;) bytes.write(buffer, 0, n);
            return checked(new String(bytes.toByteArray(), "UTF-8"));
        } finally {
            in.close();
        }
    }

    static String checked(String framed) throws IOException {
        int begin = 0;
        while (begin < framed.length()) {
            int stop = framed.indexOf('\n', begin);
            check(stop >= 0, "missing trace line terminator");
            int separator = framed.indexOf(" crc32=", begin);
            check(separator > begin && separator < stop, "missing trace CRC");
            CRC32 checksum = new CRC32();
            byte[] line = framed.substring(begin, separator).getBytes("UTF-8");
            checksum.update(line, 0, line.length);
            check(checksum.getValue() == Long.parseLong(framed.substring(separator + 7, stop), 16), "trace CRC");
            begin = stop + 1;
        }
        return framed;
    }

    private static GuidanceSnapshot step(long revision, boolean active, String road, String instruction, int element) {
        return new GuidanceSnapshot(5, revision, 1, active, 42, road, instruction,
                element, 4, Destination.UNKNOWN);
    }

    private static void prepared(GuidanceTrace trace, long time, boolean owns, boolean running, GuidanceSnapshot snap) {
        trace.prepared(time, CarPlayGuidanceInput.AA, 2, owns, running, snap, STATE);
    }

    private static String hex(byte[] data, int offset, int length) {
        StringBuffer out = new StringBuffer();
        for (int i = offset; i < offset + length; ++i) {
            int b = data[i] & 255;
            if (b < 16) out.append('0');
            out.append(Integer.toHexString(b));
        }
        return out.toString();
    }

    private void publication(File dir) throws Exception {
        GuidanceTrace trace = new GuidanceTrace(dir, 512 * 1024);
        Thread writer = new Thread(trace);
        writer.setDaemon(true);
        writer.start();
        GuidanceOutput output = output(trace);
        GuidanceSnapshot step = step(1, true, " Road ", "instruction", Maneuver_1.MAIN_ELEMENT_TURN);
        prepared(trace, 100, false, false, step);
        admitted = 0;
        check(!output.flush(step) && fid20 == 0, "denied");
        for (int tick = 0; tick < 100; ++tick) {
            prepared(trace, 101 + tick, false, false, step);
            check(!output.flush(step), "stable denied");
        }
        prepared(trace, 201, true, true, step);
        admitted = 2;
        check(output.flush(step) && fid20 == 1, "road");
        check(wire.length == 6 && "526f6164".equals(hex(wire, 1, 4)), "OEM trim " + hex(wire, 0, wire.length));
        for (int tick = 0; tick < 100; ++tick) {
            prepared(trace, 202 + tick, true, true, step);
            check(output.flush(step) && fid20 == 1, "stable admitted");
        }

        GuidanceSnapshot arrived = step(2, true, "", "arrived", Maneuver_1.MAIN_ELEMENT_ARRIVED);
        prepared(trace, 302, true, true, arrived);
        throwOnce = true;
        check(!output.flush(arrived) && fid20 == 2, "failing status");
        check(output.flush(arrived) && fid20 == 3 && "0000".equals(hex(wire, 0, wire.length)), "clear retry");
        check(output.get(20, arrived) && fid20 == 4 && "0000".equals(hex(wire, 0, wire.length)), "clear get");

        StringBuffer longRoad = new StringBuffer();
        for (int i = 0; i < 38; ++i) longRoad.append('\u044e');
        GuidanceSnapshot cp = step(3, true, longRoad.toString(), "", Maneuver_1.MAIN_ELEMENT_TURN);
        trace.prepared(303, CarPlayGuidanceInput.CARPLAY, 3, true, true, cp, null);
        admitted = 3;
        check(output.flush(cp) && fid20 == 5, "CarPlay");
        int length = wire[0] & 255;
        String cpHex = hex(wire, 1, length);
        check(length <= 76 && length > 0 && length < 76, "OEM overflow marker bounds");

        GuidanceSnapshot hidden = cp.presented(4, false);
        trace.prepared(304, CarPlayGuidanceInput.CARPLAY, 3, true, true, hidden, null);
        check(output.flush(hidden) && fid20 == 6 && "0000".equals(hex(wire, 0, wire.length)), "hidden clear");

        trace.close();
        writer.join(5000);
        check(!writer.isAlive(), "worker completion");
        String history = read(dir, HISTORY);
        includes(history, "mono_ms=100 event=prepared op=- fid=20 call=0 detail=- phone=aa owner_epoch=2 admitted_epoch=0 owns=0 running=0");
        includes(history, "mono_ms=100 event=decision op=status fid=20 call=0 detail=not-admitted");
        includes(history, "mono_ms=201 event=prepared");
        includes(history, "road_chars=6 instruction_chars=11 aa_last_clear=inactive text_bytes=6 text_hex=20526f616420");
        includes(history, "road_chars=6 instruction_chars=11 aa_last_clear=inactive text_bytes=4 text_hex=526f6164");
        includes(history, "mono_ms=202 event=decision op=status fid=20 call=0 detail=unchanged");
        includes(history, "mono_ms=302 event=failure op=status fid=20 call=2 detail=java.lang.IllegalStateException");
        includes(history, "mono_ms=302 event=return op=status fid=20 call=3");
        includes(history, "mono_ms=302 event=return op=get fid=20 call=4");
        includes(history, "selection=empty reason=arrived road_chars=0 instruction_chars=7 aa_last_clear=inactive text_bytes=0 text_hex= crc32=");
        includes(history, "phone=carplay owner_epoch=3 admitted_epoch=3");
        includes(history, "text_bytes=" + length + " text_hex=" + cpHex + " crc32=");
        includes(history, "selection=hidden reason=disabled-by-setting road_chars=38 instruction_chars=0 text_bytes=0 text_hex= crc32=");
        includes(read(dir, STATUS), "offered=19 written=19 dropped_full=0 dropped_io=0 rotations=0 closed=1 writer_failures=0");
    }

    private static void bounded(File dir) throws Exception {
        GuidanceTrace trace = new GuidanceTrace(dir, 1024);
        for (int i = 0; i < 180; ++i) prepared(trace, 1000 + i, true, true, GuidanceSnapshot.cleared(i));
        trace.close();
        trace.run();
        File current = new File(dir, HISTORY);
        File previous = new File(dir, HISTORY + ".previous");
        check(current.length() > 0 && current.length() <= 1024, "current bound");
        check(previous.length() > 0 && previous.length() <= 1024, "previous bound");
        includes(read(dir, STATUS), "offered=180 written=128 dropped_full=52 dropped_io=0 rotations=");
        String recent = read(dir, HISTORY);
        includes(recent, "seq=128 mono_ms=1127");
        check(recent.endsWith("\n") && read(dir, HISTORY + ".previous").endsWith("\n"), "whole records");
    }

    private void ioFailure(File dir) throws Exception {
        GuidanceTrace trace = new GuidanceTrace(dir, 1024);
        GuidanceSnapshot step = step(1, true, "", "fallback", Maneuver_1.MAIN_ELEMENT_TURN);
        prepared(trace, 100, true, true, step);
        int before = fid20;
        check(output(trace).flush(step) && fid20 == before + 1, "publication despite writer path failure");
        trace.close();
        trace.run();
        includes(read(dir, STATUS), "offered=3 written=0 dropped_full=0 dropped_io=3 rotations=0 closed=1 writer_failures=1");
    }

    private static String raw(File dir, String name) throws IOException {
        FileInputStream in = new FileInputStream(new File(dir, name));
        try {
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            byte[] buffer = new byte[1024];
            for (int n; (n = in.read(buffer)) != -1;) bytes.write(buffer, 0, n);
            return new String(bytes.toByteArray(), "US-ASCII");
        } finally {
            in.close();
        }
    }

    private static void write(File dir, String name, String value, boolean append) throws IOException {
        FileOutputStream out = new FileOutputStream(new File(dir, name), append);
        try { out.write(value.getBytes("US-ASCII")); }
        finally { out.close(); }
    }

    private static GuidanceTrace restart(File dir, int limit, long time, int count) {
        GuidanceTrace trace = new GuidanceTrace(dir, limit);
        for (int i = 0; i < count; ++i) prepared(trace, time + i, true, true, GuidanceSnapshot.cleared(i + 1));
        trace.close();
        trace.run();
        return trace;
    }

    static void clean(File dir) {
        String[] files = {HISTORY, HISTORY + ".previous", STATUS};
        for (int i = 0; i < files.length; ++i) {
            File path = new File(dir, files[i]);
            check(!path.exists() || path.delete(), "fixture cleanup " + files[i]);
        }
    }

    static void faults(File dir) throws Exception {
        String oldPrefix = "v=1 origin=100-1 seq=7 mono_ms=2 even";
        write(dir, HISTORY, oldPrefix, false);
        restart(dir, 1024, 100, 2);
        String intact = read(dir, HISTORY);
        includes(intact, "seq=1 mono_ms=100");
        includes(intact, "seq=2 mono_ms=101");
        check(intact.indexOf(oldPrefix) < 0, "recognized initial torn prefix removed");
        String status = read(dir, STATUS);
        includes(status, "offered=2 written=2 dropped_full=0 dropped_io=0");
        includes(status, "writer_failures=1 torn_bytes_removed=" + oldPrefix.length());

        // Stage a short write of the actual next record prefix before reopening this writer.
        String nextPrefix = intact.substring(0, intact.indexOf(" seq=") + 2);
        write(dir, HISTORY, nextPrefix, true);
        restart(dir, 4096, 200, 1);
        String extended = read(dir, HISTORY);
        check(extended.startsWith(intact), "committed records survive restart");
        includes(extended, "seq=1 mono_ms=200");
        includes(read(dir, STATUS), "writer_failures=1 torn_bytes_removed=" + nextPrefix.length());
        clean(dir);

        // Replace a real status between writer instances, then verify the foreign bytes survive.
        String foreign = "FOREIGN_SENTINEL abcdefghijklmnopqrstuvwxyz";
        restart(dir, 4096, 300, 1);
        write(dir, STATUS, foreign, false);
        GuidanceTrace protectedStatus = restart(dir, 4096, 301, 1);
        check(raw(dir, STATUS).equals(foreign), "foreign status preserved");
        includes(read(dir, HISTORY), "seq=1 mono_ms=301");
        includes(protectedStatus.diagnostic(), "offered=1 written=1 dropped_full=0 dropped_io=0");
        includes(protectedStatus.diagnostic(), "writer_failures=1");
        clean(dir);

        // Replace a genuine previous segment, then force another rollover without clobbering it.
        restart(dir, 512, 400, 2);
        check(read(dir, HISTORY + ".previous").length() > 0, "fixture previous segment");
        String current = read(dir, HISTORY);
        write(dir, HISTORY + ".previous", foreign, false);
        restart(dir, 512, 402, 1);
        check(raw(dir, HISTORY + ".previous").equals(foreign), "foreign previous preserved");
        check(read(dir, HISTORY).equals(current), "refused rollover retained current");
        includes(read(dir, STATUS), "offered=1 written=0 dropped_full=0 dropped_io=1");
        includes(read(dir, STATUS), "writer_failures=1 torn_bytes_removed=0");
        clean(dir);

        write(dir, HISTORY, foreign, false);
        restart(dir, 1024, 500, 1);
        check(raw(dir, HISTORY).equals(foreign), "foreign current preserved");
        clean(dir);
        System.out.println("GUIDANCE_TRACE_FAULT_PASS torn_restart partial_prefix foreign_status foreign_previous foreign_current");
    }

    public static void main(String[] args) throws Exception {
        File root = new File(args[0]);
        GuidanceTraceTest test = new GuidanceTraceTest();
        File broken = directory(root, "bad");
        directory(broken, HISTORY);
        test.publication(directory(root, "trace"));
        bounded(directory(root, "bounded"));
        faults(directory(root, "faults"));
        test.ioFailure(broken);
        if (args.length > 1) test.ioFailure(new File(args[1]));
        System.out.println("GUIDANCE_TRACE_PASS prepared owner get status throw retry exact_utf8 io_error bounded");
    }
}
