package de.vw.mib.modmenu;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.Hashtable;

public final class MenuServiceTest {
    private static final long NOW = 30000;
    private static final String BOOT = "0123456789abcdef";
    private static final String OLD_BOOT = "abcdef0123456789";
    private static final String START = "000000000000bcde";
    private static final String ZERO = "0000000000000000";
    private static final String PREFIX = "service.projection.";
    private static final String END = " end=1\n";
    private static final String STATE = " state=playing generation=17 blocks=3";
    private static final String CONTROLLER = "boot=" + BOOT + STATE + " parent=991 start=" + START;
    private static final String MEDIA = "boot=" + BOOT + " leg=17 source=aa";
    private static final MenuInformation.FileRead IDENTITY = new MenuInformation.FileRead(BOOT + "\n", null);
    private static final MenuInformation.FileRead MISSING = new MenuInformation.FileRead(null, "missing-file");

    public static void main(String[] args) throws IOException {
        testFreshness();
        testPendingClock();
        testMonotonicAge();
        testInvalidClockFields();
        testCapturedFiles();
        testInvalidIdentity();
        testInvalidController();
        testMedia();
        testOwnerFields();
        System.out.println("MenuServiceTest passed");
    }

    private static void testFreshness() {
        Hashtable fresh = project(status(CONTROLLER, NOW - 5000), status(MEDIA, NOW));
        fields(fresh, "legacy_file_recent", "5000", "playing", "17", "3", "aa");
        owner(fresh, "991", START);
        equal(fresh, "_legacy_age", "1");
        Hashtable stale = project(status(CONTROLLER, NOW - 5001), status(MEDIA, NOW));
        fields(stale, "!controller/stale", "5001", "playing", "17", "3", "aa");
        owner(stale, "991", START);

        Hashtable future = project(status(CONTROLLER, NOW + 1), status(MEDIA, NOW));
        unavailable(future, "!controller/future", "!controller/future");
        owner(future, "991", START);
        Hashtable ageUnknown = project(status(CONTROLLER, 0), status(MEDIA, NOW));
        unavailable(ageUnknown, "!controller/age_unknown", "!controller/age_unknown");
        owner(ageUnknown, "991", START);
    }

    private static void testPendingClock() {
        Hashtable pending = project(status(CONTROLLER + " sample_ms=1000 loop_seq=1", NOW),
                status(MEDIA, NOW));
        unavailable(pending, "!controller/clock_checking", "!controller/clock_checking");
        owner(pending, "991", START);
    }

    private static void testMonotonicAge() {
        MenuInformation.FileRead delayed = status(CONTROLLER + " sample_ms=1000 loop_seq=1", NOW);
        Hashtable stale = MenuService.projection(IDENTITY, delayed, status(MEDIA, NOW), NOW, observation("11000"));
        statusFields(stale, "!controller/stale", "10000", "playing", "17", "3", "aa");
        equal(stale, "_legacy_age", null);
        equal(stale, PREFIX + "process", "running");
        equal(stale, PREFIX + "process_pid", "991");
        equal(stale, PREFIX + "process_match", "same");

        Hashtable wrap = MenuService.projection(IDENTITY,
                status(CONTROLLER + " sample_ms=4294967290 loop_seq=4294967295", NOW + 100000),
                status(MEDIA, NOW), NOW, observation("4"));
        statusFields(wrap, "fresh", "10", "playing", "17", "3", "aa");
        Hashtable zero = MenuService.projection(IDENTITY, status(CONTROLLER + " sample_ms=0 loop_seq=1", 0),
                status(MEDIA, NOW), NOW, observation("0"));
        statusFields(zero, "fresh", "0", "playing", "17", "3", "aa");

        String[] now = {"999", "2147484648", null, "4294967296"};
        String[] reason = {"!controller/future", "!controller/future",
                "!controller/clock_unavailable", "!controller/clock_unavailable"};
        for (int i = 0; i < now.length; ++i) {
            Hashtable rejected = MenuService.projection(IDENTITY, delayed, status(MEDIA, NOW), NOW,
                    observation(now[i]));
            statusFields(rejected, reason[i], reason[i], reason[i], reason[i], reason[i], reason[i]);
            equal(rejected, "_legacy_age", null);
        }
    }

    private static void testInvalidClockFields() {
        String[] invalid = {" sample_ms=1", " loop_seq=1", " sample_ms=1 loop_seq=0",
                " sample_ms=01 loop_seq=1", " sample_ms=1 loop_seq=01",
                " sample_ms=4294967296 loop_seq=1", " sample_ms=1 loop_seq=4294967296",
                " sample_ms=x loop_seq=1", " sample_ms=1 loop_seq=1 sample_ms=1", " sample_ms= loop_seq=1"};
        for (int i = 0; i < invalid.length; ++i) {
            Hashtable values = project(status(CONTROLLER + invalid[i], NOW), status(MEDIA, NOW));
            unavailable(values, "!controller/malformed", "!controller/malformed");
            owner(values, null, null);
            equal(values, "_legacy_age", null);
        }
        Hashtable incomplete = project(new MenuInformation.FileRead(CONTROLLER + " sample_ms=1 loop_seq=1",
                null, NOW), status(MEDIA, NOW));
        unavailable(incomplete, "!controller/incomplete", "!controller/incomplete");
    }

    private static void testCapturedFiles() throws IOException {
        File dir = File.createTempFile("controller-status", ".test").getCanonicalFile();
        if (!dir.delete() || !dir.mkdir()) throw new IOException("cannot create status fixture");
        File identity = new File(dir, "aa-permanent-boot.identity");
        File controller = new File(dir, "aa-permanent-native-controller.status");
        File media = new File(dir, "aa-permanent-native-media.status");
        try {
            write(identity, BOOT + "\n");
            write(controller, CONTROLLER + " sample_ms=1000 loop_seq=1" + END);
            write(media, MEDIA + END);
            MenuService.ProjectionSnapshot first = MenuService.readProjection(dir);
            write(controller, CONTROLLER + " sample_ms=3000 loop_seq=2" + END);
            statusFields(first.values(observation("2000")), "fresh", "1000", "playing", "17", "3", "aa");
            Hashtable second = MenuService.readProjection(dir).values(observation("3000"));
            statusFields(second, "fresh", "0", "playing", "17", "3", "aa");
        } finally {
            identity.delete();
            controller.delete();
            media.delete();
            dir.delete();
        }
    }

    private static void write(File file, String text) throws IOException {
        FileOutputStream out = new FileOutputStream(file);
        try {
            out.write(text.getBytes("US-ASCII"));
        } finally {
            out.close();
        }
    }

    private static Hashtable observation(String clock) {
        Hashtable result = new Hashtable();
        result.put(PREFIX + "process", "running");
        result.put(PREFIX + "process_pid", "991");
        result.put(PREFIX + "process_match", "same");
        if (clock != null) result.put("_clock_ms", clock);
        return result;
    }

    private static void testInvalidIdentity() {
        MenuInformation.FileRead[] identities = {
            MISSING, new MenuInformation.FileRead(BOOT, null),
            new MenuInformation.FileRead(ZERO + "\n", null)
        };
        String[] failures = {"!boot/missing_file", "!boot/malformed", "!boot/malformed"};
        for (int i = 0; i < identities.length; ++i) {
            Hashtable values = MenuService.projection(identities[i], status(CONTROLLER, NOW),
                    status(MEDIA, NOW), NOW, null);
            unavailable(values, failures[i], failures[i]);
            equal(values, "_boot", null);
            owner(values, null, null);
        }
    }

    private static void testInvalidController() {
        MenuInformation.FileRead[] controllers = {
            MISSING,
            new MenuInformation.FileRead(CONTROLLER, null, NOW),
            status(CONTROLLER + " =broken", NOW),
            status(CONTROLLER + " state=idle_clean", NOW),
            status(CONTROLLER + " parent=1000", NOW),
            status("boot=" + BOOT + " state=playing generation=17 parent=991 start=" + START, NOW),
            status("boot=" + OLD_BOOT + STATE + " parent=991 start=" + START, NOW)
        };
        String[] failures = {
            "!controller/missing_file", "!controller/incomplete", "!controller/malformed",
            "!controller/malformed", "!controller/malformed", "!controller/malformed",
            "!controller/other_boot"
        };
        for (int i = 0; i < controllers.length; ++i) {
            Hashtable values = project(controllers[i], status(MEDIA, NOW));
            unavailable(values, failures[i], failures[i]);
            equal(values, "_boot", BOOT);
            owner(values, null, null);
        }
    }

    private static void testMedia() {
        MenuInformation.FileRead[] media = {
            MISSING,
            new MenuInformation.FileRead(MEDIA, null, NOW),
            status(MEDIA + " source=carplay", NOW),
            status("boot=" + OLD_BOOT + " leg=17 source=aa", NOW),
            status("boot=" + BOOT + " leg=18 source=aa", NOW)
        };
        String[] failures = {
            "!media/missing_file", "!media/incomplete", "!media/malformed",
            "!media/other_boot", "!media/other_session"
        };
        for (int i = 0; i < media.length; ++i) {
            Hashtable values = project(status(CONTROLLER, NOW), media[i]);
            fields(values, "legacy_file_recent", "0", "playing", "17", "3", failures[i]);
            owner(values, "991", START);
        }
    }

    private static void testOwnerFields() {
        String[] invalidOwners = {
            "", " parent=991", " start=" + START,
            " parent=0 start=" + START, " parent=0991 start=" + START,
            " parent=2147483648 start=" + START,
            " parent=991 start=" + ZERO, " parent=991 start=" + START.toUpperCase(),
            " parent=991 start=1234"
        };
        for (int i = 0; i < invalidOwners.length; ++i) {
            Hashtable values = project(status("boot=" + BOOT + STATE + invalidOwners[i], NOW), status(MEDIA, NOW));
            fields(values, "legacy_file_recent", "0", "playing", "17", "3", "aa");
            owner(values, null, null);
        }
    }

    private static Hashtable project(MenuInformation.FileRead controller, MenuInformation.FileRead media) {
        return MenuService.projection(IDENTITY, controller, media, NOW, null);
    }

    private static MenuInformation.FileRead status(String record, long modified) {
        return new MenuInformation.FileRead(record + END, null, modified);
    }

    private static void fields(Hashtable values, String health, String age, String phase,
                               String generation, String blocks, String source) {
        statusFields(values, health, age, phase, generation, blocks, source);
        equal(values, PREFIX + "process", "checking");
        equal(values, PREFIX + "process_pid", "!process/not_checked");
        equal(values, PREFIX + "process_match", "unknown");
    }

    private static void statusFields(Hashtable values, String health, String age, String phase,
                                     String generation, String blocks, String source) {
        equal(values, PREFIX + "health", health);
        equal(values, PREFIX + "age", age);
        equal(values, PREFIX + "phase", phase);
        equal(values, PREFIX + "generation", generation);
        equal(values, PREFIX + "blocks", blocks);
        equal(values, PREFIX + "source", source);
    }

    private static void unavailable(Hashtable values, String failure, String age) {
        fields(values, failure, age, failure, failure, failure, failure);
    }

    private static void owner(Hashtable values, String pid, String start) {
        equal(values, "_process_pid", pid);
        equal(values, "_process_start", start);
    }

    private static void equal(Hashtable values, String field, String expected) {
        Object actual = values.get(field);
        if (expected == null ? actual != null : !expected.equals(actual))
            throw new AssertionError(field + ": expected " + expected + ", got " + actual + " in " + values);
    }
}
