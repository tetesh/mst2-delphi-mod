package de.vw.mib.modmenu;

import java.io.File;
import java.util.Hashtable;
import java.util.StringTokenizer;
import java.util.zip.CRC32;

/** Read the controller's existing diagnostic snapshots without changing them. */
final class MenuService {
    static final String PROJECTION = "service-projection";
    static final String FAILURE = "service-failure";
    private static final String FAULT_HEADER = "MST2_RECOVERY_1\n";
    private static final File SHM = new File("/dev/shmem");
    private static final File PERSISTENCE = new File("/persistence/mst2-delphi-mod");
    // The MOST runtime refreshes controller.status twice a second.
    private static final long CONTROLLER_MAX_AGE_MS = 5000;

    private MenuService() {}

    static boolean detailPage(String id) {
        return PROJECTION.equals(id) || FAILURE.equals(id);
    }

    static final class ProjectionSnapshot {
        private final MenuInformation.FileRead identity, controller, media;
        private final long wallClockMs;

        ProjectionSnapshot(MenuInformation.FileRead identity, MenuInformation.FileRead controller,
                           MenuInformation.FileRead media, long wallClockMs) {
            this.identity = identity;
            this.controller = controller;
            this.media = media;
            this.wallClockMs = wallClockMs;
        }

        Hashtable values(Hashtable observation) {
            return projection(identity, controller, media, wallClockMs, observation);
        }
    }

    static ProjectionSnapshot readProjection() {
        return readProjection(SHM);
    }

    static ProjectionSnapshot readProjection(File shm) {
        return new ProjectionSnapshot(readSnapshot(shm, "aa-permanent-boot.identity", 18),
                readSnapshot(shm, "aa-permanent-native-controller.status", 2049),
                readSnapshot(shm, "aa-permanent-native-media.status", 2049), System.currentTimeMillis());
    }

    static Hashtable readFailure() {
        return readFailure(PERSISTENCE, bootId(readSnapshot(SHM, "aa-permanent-boot.identity", 18).text));
    }

    private static String bootId(String identity) {
        return identity != null && identity.length() == 17 && identity.charAt(16) == '\n'
                && hex(identity.substring(0, 16), 16) && !"0000000000000000\n".equals(identity)
                ? identity.substring(0, 16) : null;
    }

    static Hashtable checkingProjection() {
        Hashtable values = new Hashtable();
        values.put("service.projection.process", "checking");
        values.put("service.projection.process_pid", "!process/not_checked");
        values.put("service.projection.process_match", "unknown");
        return values;
    }

    /** Interpret one captured snapshot against the subsequent process observation. */
    static Hashtable projection(MenuInformation.FileRead identity, MenuInformation.FileRead controllerFile,
                                MenuInformation.FileRead mediaFile, long wallClockMs, Hashtable observation) {
        Hashtable values = observation == null ? checkingProjection() : (Hashtable)observation.clone();
        if (!values.containsKey("service.projection.process_pid") && observation != null)
            values.put("service.projection.process_pid", "!process/no_pid");
        String boot = bootId(identity.text);
        put(values, "_boot", boot);

        String failure = boot == null ? problem("boot", identity, null) : null;
        if (boot == null && failure == null) failure = "!boot/malformed";
        Hashtable controller = parseStatus(controllerFile.text);
        if (failure == null) failure = problem("controller", controllerFile, controller);
        if (failure == null && !boot.equals(controller.get("boot"))) failure = "!controller/other_boot";
        if (failure == null && (word(controller, "state") == null || decimal(controller, "generation") == null
                || decimal(controller, "blocks") == null)) failure = "!controller/malformed";

        String sample = controller == null ? null : (String)controller.get("sample_ms");
        String sequence = controller == null ? null : (String)controller.get("loop_seq");
        boolean legacy = sample == null && sequence == null;
        if (failure == null && !legacy && (!MenuProcessProbe.decimalUint32(sample) ||
                !MenuProcessProbe.decimalUint32(sequence) || "0".equals(sequence)))
            failure = "!controller/malformed";

        // A stale but well-formed current-boot record can identify its former owner for the probe.
        if (failure == null) {
            String pid = decimal(controller, "parent"), start = (String)controller.get("start");
            if (pid != null && Long.parseLong(pid) > 0 && Long.parseLong(pid) <= 2147483647L
                    && pid.equals(Long.toString(Long.parseLong(pid)))
                    && hex(start, 16) && !"0000000000000000".equals(start)) {
                values.put("_process_pid", pid);
                values.put("_process_start", start);
            }
            long age = 0;
            if (legacy) {
                values.put("_legacy_age", "1");
                if (controllerFile.modified <= 0) failure = "!controller/age_unknown";
                else if (wallClockMs < controllerFile.modified) failure = "!controller/future";
                else age = wallClockMs - controllerFile.modified;
            } else if (observation == null) {
                failure = "!controller/clock_checking";
            } else {
                String clock = (String)observation.get(MenuProcessProbe.CLOCK_MS);
                if (!MenuProcessProbe.decimalUint32(clock)) {
                    failure = "!controller/clock_unavailable";
                } else {
                    age = (Long.parseLong(clock) - Long.parseLong(sample)) & 0xFFFFFFFFL;
                    // Half-range ordering supports one wrap and rejects future or ambiguous samples.
                    if (age >= 0x80000000L) failure = "!controller/future";
                }
            }
            if (failure == null) {
                values.put("service.projection.age", Long.toString(age));
                if (age > CONTROLLER_MAX_AGE_MS) failure = "!controller/stale";
            }
        }
        if (!values.containsKey("service.projection.age")) values.put("service.projection.age", failure);
        if (failure != null) {
            values.put("service.projection.health", failure);
            String[] names = {"phase", "source", "generation", "blocks"};
            for (int i = 0; i < names.length; ++i) values.put("service.projection." + names[i], failure);
            // Preserve a structurally valid LAST snapshot when its only fault is age.
            // The health/age rows explicitly mark it stale; this is not current readiness.
            if (!"!controller/stale".equals(failure)) return values;
        } else {
            values.put("service.projection.health", legacy ? "legacy_file_recent" : "fresh");
        }
        String generation = decimal(controller, "generation");
        put(values, "service.projection.phase", word(controller, "state"));
        put(values, "service.projection.generation", generation);
        put(values, "service.projection.blocks", decimal(controller, "blocks"));

        Hashtable media = parseStatus(mediaFile.text);
        String mediaFailure = problem("media", mediaFile, media);
        if (mediaFailure == null && !boot.equals(media.get("boot"))) mediaFailure = "!media/other_boot";
        if (mediaFailure == null && !generation.equals(decimal(media, "leg"))) mediaFailure = "!media/other_session";
        String source = media == null ? null : word(media, "source");
        if (mediaFailure == null && source == null) mediaFailure = "!media/malformed";
        values.put("service.projection.source", mediaFailure == null ? source : mediaFailure);
        return values;
    }

    private static MenuInformation.FileRead readSnapshot(File directory, String name, int maximum) {
        File file = new File(directory, name);
        MenuInformation.FileRead result = MenuInformation.readFile(file, maximum);
        // A writer may have replaced a short RAM record while it was being read. Retry once only.
        return "changed-file".equals(result.status) ? MenuInformation.readFile(file, maximum) : result;
    }

    private static Hashtable parseStatus(String text) {
        return text != null && text.endsWith(" end=1\n") ? fields(text) : null;
    }

    private static String problem(String file, MenuInformation.FileRead read, Hashtable parsed) {
        if (read.status != null) return "!" + file + "/" + read.status.replace('-', '_');
        if (read.text == null) return "!" + file + "/unreadable_file";
        if ("boot".equals(file)) return null;
        if (!read.text.endsWith(" end=1\n")) return "!" + file + "/incomplete";
        return parsed == null ? "!" + file + "/malformed" : null;
    }

    private static Hashtable readFailure(File directory, String boot) {
        Hashtable values = new Hashtable();
        String first = readText(directory, "recovery-0.txt", 1025);
        String second = readText(directory, "recovery-1.txt", 1025);
        Hashtable a = fault(first);
        Hashtable b = fault(second);
        if (a == null && b == null) return values;
        Hashtable newest = a == null || b != null && ((String)b.get("seq")).compareTo((String)a.get("seq")) > 0
                ? b : a;
        put(values, "service.failure.reason", word(newest, "reason"));
        put(values, "service.failure.stage", word(newest, "stage"));
        put(values, "service.failure.generation", decimal(newest, "origin_leg"));
        if (boot != null) values.put("service.failure.boot", boot.equals(newest.get("boot")) ? "current" : "previous");
        return values;
    }

    private static Hashtable fault(String text) {
        if (text == null || !text.startsWith(FAULT_HEADER + "seq=") || !text.endsWith("\n")) return null;
        int trailer = text.length() - 15; // crc32=, eight hexadecimal digits, newline
        if (trailer <= FAULT_HEADER.length() + 20 || text.charAt(FAULT_HEADER.length() + 20) != '\n'
                || text.charAt(trailer - 1) != '\n'
                || !text.startsWith("crc32=", trailer)) return null;
        String checksum = text.substring(trailer + 6, text.length() - 1);
        if (!hex(checksum, 8)) return null;
        CRC32 crc = new CRC32();
        for (int i = 0; i < trailer; ++i) crc.update(text.charAt(i));
        if (crc.getValue() != Long.parseLong(checksum, 16)) return null;

        Hashtable record = fields(text.substring(FAULT_HEADER.length(), trailer));
        if (record == null || !"most-recovery".equals(record.get("component"))) return null;
        String sequence = (String)record.get("seq");
        String boot = (String)record.get("boot");
        return hex(sequence, 16) && !"0000000000000000".equals(sequence) && hex(boot, 16)
                && word(record, "reason") != null && word(record, "stage") != null
                && decimal(record, "origin_leg") != null ? record : null;
    }

    private static Hashtable fields(String text) {
        Hashtable result = new Hashtable();
        StringTokenizer tokens = new StringTokenizer(text);
        while (tokens.hasMoreTokens()) {
            String token = tokens.nextToken();
            int equals = token.indexOf('=');
            if (equals <= 0 || equals == token.length() - 1 || token.indexOf('=', equals + 1) >= 0
                    || result.put(token.substring(0, equals), token.substring(equals + 1)) != null) return null;
        }
        return result;
    }

    private static String readText(File directory, String name, int maximum) {
        return MenuInformation.readFile(new File(directory, name), maximum).text;
    }

    private static void put(Hashtable values, String key, String value) {
        if (value != null) values.put(key, value);
    }

    private static String word(Hashtable fields, String key) {
        String value = (String)fields.get(key);
        if (value == null || value.length() > 40) return null;
        for (int i = 0; i < value.length(); ++i) {
            char c = value.charAt(i);
            if (!(c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c == '_')) return null;
        }
        return value;
    }

    private static String decimal(Hashtable fields, String key) {
        String value = (String)fields.get(key);
        if (value == null || value.length() > 10) return null;
        for (int i = 0; i < value.length(); ++i) {
            char c = value.charAt(i);
            if (c < '0' || c > '9') return null;
        }
        return Long.parseLong(value) <= 4294967295L ? value : null;
    }

    private static boolean hex(String value, int length) {
        if (value == null || value.length() != length) return false;
        for (int i = 0; i < value.length(); ++i) {
            char c = value.charAt(i);
            if (!(c >= '0' && c <= '9' || c >= 'a' && c <= 'f')) return false;
        }
        return true;
    }
}
