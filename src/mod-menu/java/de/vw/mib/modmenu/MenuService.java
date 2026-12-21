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

    static Hashtable read(String id) {
        return read(id, SHM, PERSISTENCE);
    }

    static Hashtable read(String id, File shm, File persistence) {
        String identity = readText(shm, "aa-permanent-boot.identity", 18);
        String boot = identity != null && identity.length() == 17 && identity.charAt(16) == '\n'
                && hex(identity.substring(0, 16), 16) ? identity.substring(0, 16) : null;
        if ("0000000000000000".equals(boot)) boot = null;
        return FAILURE.equals(id) ? readFailure(persistence, boot) : readProjection(shm, boot);
    }

    private static Hashtable readProjection(File shm, String boot) {
        Hashtable values = new Hashtable();
        if (boot == null) return values;
        Hashtable controller = status(shm, "controller.status", boot, CONTROLLER_MAX_AGE_MS);
        if (controller == null) return values;
        String generation = decimal(controller, "generation");
        put(values, "service.projection.phase", word(controller, "state"));
        put(values, "service.projection.generation", generation);
        put(values, "service.projection.blocks", decimal(controller, "blocks"));

        Hashtable media = status(shm, "media.status", boot, 0);
        if (generation != null && media != null && generation.equals(decimal(media, "leg"))) {
            put(values, "service.projection.source", word(media, "source"));
        }
        return values;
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

    private static Hashtable status(File shm, String name, String boot, long maxAge) {
        MenuInformation.FileRead snapshot = MenuInformation.readFile(new File(shm, "aa-permanent-native-" + name), 2049);
        String text = snapshot.text;
        if (text == null || !text.endsWith(" end=1\n")) return null;
        if (maxAge > 0 && snapshot.modified > 0) {
            long age = System.currentTimeMillis() - snapshot.modified;
            if (age < 0 || age > maxAge) return null;
        }
        Hashtable fields = fields(text);
        return fields != null && boot.equals(fields.get("boot")) ? fields : null;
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
