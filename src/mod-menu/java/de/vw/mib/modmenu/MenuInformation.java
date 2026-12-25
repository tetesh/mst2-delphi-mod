package de.vw.mib.modmenu;

import de.vw.mib.asl.internal.download.transformer.SwdlUpdateDataCollector;
import de.vw.mib.asl.internal.list.impl.GenericASLList;
import de.vw.mib.configuration.ConfigurationManager;
import de.vw.mib.datapool.ASLDatapool;
import de.vw.mib.widgets.internal.ServiceManager;
import generated.de.vw.mib.asl.internal.ListManager;
import generated.de.vw.mib.asl.internal.system.ASLSystemPropertyManager;
import org.osgi.framework.BundleContext;
import org.osgi.framework.ServiceReference;

import java.io.DataInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.util.Hashtable;

/** Read-only snapshot of handset-independent information for the MOD menu. */
public final class MenuInformation {
    private static final String SETTINGS = "/extbin/apps/mst2-projection.conf";
    private static final String MARKER = "/extbin/apps/mst2-menu-info.conf";
    private static final String APPS_VERSION = "/extbin/apps/cfg/version.txt";
    private static final String ALPS_PART_NO = "/persistence/phone/ALPS_PartNo";
    private static final String RELEASE_VARIANT_SOURCE = "STD2Plus_EU_VW/metainfo2.txt";
    static final String HMI_0879 = "H29.319.115-201909261449";
    static final String HMI_0883 = "H29.319.120-202003251528";
    private static final Target[] TARGETS = {
        new Target("delphi-mst2-eu-vw-p0879d-std2plus-variant-17263", HMI_0879, "17263",
                "Delphi MST2 Volkswagen EU, STD2Plus, P0879D / MU0879, Variant 17263"),
        new Target("delphi-mst2-eu-vw-p0883d-std2plus-variant-17263", HMI_0883, "17263",
                "Delphi MST2 Volkswagen EU, STD2Plus, P0883D / MU0883, Variant 17263"),
        new Target("delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264", HMI_0883, "17264",
                "Delphi MST2 Volkswagen NAR to EU, STD2Plus, P0883D / MU0883, Variant 17264")
    };
    private static final String ACTIVE_PROFILE = "active_video_profile";
    private static final String PROFILE_SOURCE = "active_video_profile_source";
    private static final String PROFILE_CODING = "active_video_profile_coding";
    private static final String[] PROFILE_SOURCES = {"coding", "config", "manual", "legacy"};
    private static final String[] PROFILE_CODINGS = {"unknown", "resolution_1", "resolution_2", "resolution_3"};
    private static final String[] IDENTITY = {
        "identity.firmware_train", "identity.mu_version", "identity.part_number",
        "identity.hw_version", "identity.hmi_version", "identity.variant_class",
        "identity.factory_variant_id", "identity.skin_id", "identity.software_variant",
        "identity.alps_part_number"
    };
    private static final String[] OEM_SOURCES = {
        "SWDL/ASL list 402", "ConfigurationManager/MU", "ConfigurationManager/PN",
        "ASL datapool/1606", "ConfigurationManager/HMI"
    };
    static final String[] SECTIONS = {
        "android-auto.aid-10", "android-auto.aid-12", "carplay.aid-10", "carplay.aid-12"
    };
    private static final String[] COMMON = {
        "show_street_name", "safe_area_left", "safe_area_right", "safe_area_top", "safe_area_bottom"
    };
    private static final String[] AA_KEYS = {"hide_app_turn_card", "dpi"};
    private static final String[] CP_KEYS = {"scene", "maneuver_layout", "show_speed_limit"};
    private static final String[] SCENES = {"map-only", "app-ui", "map-only-legacy"};
    private static final String[] LAYOUTS = {"topAligned", "leftAligned", "rightAligned", "auto"};
    private static final int[] WIDTH = {704, 800, 1010, 800};
    private static final int[] HEIGHT = {298, 480, 376, 480};

    private MenuInformation() {}

    public static boolean enabled() {
        return enabled(new File(MARKER), readConfiguration(4));
    }

    static boolean enabled(File marker, String hmi) {
        Marker installed = parseMarker(readFile(marker, 256).text);
        return installed != null && installed.target.hmi.equals(hmi);
    }

    public static Snapshot read() {
        return read(new File(SETTINGS), new File(MARKER), new File(APPS_VERSION),
                new String[] {readTrain(), readConfiguration(1), readConfiguration(2),
                        readHardware(), readConfiguration(4), readConfiguration(5)}, new File(ALPS_PART_NO));
    }

    public static String[] keys() {
        int settingsCount = 1 + COMMON.length * SECTIONS.length + 2 * (AA_KEYS.length + CP_KEYS.length);
        String[] result = new String[IDENTITY.length + 3 + settingsCount];
        System.arraycopy(IDENTITY, 0, result, 0, IDENTITY.length);
        int next = IDENTITY.length;
        result[next++] = "installed.profile";
        result[next++] = "installed.profile_name";
        result[next++] = "installed.version";
        result[next++] = settingsKey(null, ACTIVE_PROFILE);
        for (int section = 0; section < SECTIONS.length; ++section) {
            for (int field = 0; field < fieldCount(section); ++field)
                result[next++] = settingsKey(SECTIONS[section], fieldName(section, field));
        }
        return result;
    }

    public static final class Snapshot {
        private final Hashtable values = new Hashtable();
        private final Hashtable details = new Hashtable();
        private String diagnostic;
        private String settingsDocument;

        private Snapshot() {}

        public String value(String id) { return id == null ? null : (String)values.get(id); }
        public String detail(String id) { return id == null ? null : (String)details.get(id); }
        public String diagnostic() { return diagnostic; }
        String settingsDocument() { return settingsDocument; }

        private void put(String id, String value, String source, String status) {
            if (value != null) values.put(id, value);
            details.put(id, new StringBuffer(source).append(" [").append(status).append(']').toString());
        }
    }

    static Snapshot read(File settingsFile, File markerFile, File appsVersionFile, String[] observed) {
        return read(settingsFile, markerFile, appsVersionFile, observed, null);
    }

    static Snapshot read(File settingsFile, File markerFile, File appsVersionFile, String[] observed,
                         File alpsPartNoFile) {
        Snapshot snapshot = new Snapshot();
        for (int i = 0; i < OEM_SOURCES.length; ++i) {
            String value = identityValue(i, observed[i]);
            snapshot.put(IDENTITY[i], value, OEM_SOURCES[i], value == null ? "unavailable" : "observed");
        }
        FileRead apps = readFile(appsVersionFile, 1024);
        String appsBuild = appsVariant(apps.text);
        String softwareClass = appsClass(appsBuild);
        String appsStatus = appsBuild != null ? "observed" : apps.text == null ? apps.status : "unavailable";
        snapshot.put(IDENTITY[5], softwareClass, APPS_VERSION, appsStatus);
        String releaseVariant = releaseVariant(snapshot.value(IDENTITY[0]), snapshot.value(IDENTITY[1]), appsBuild);
        snapshot.put(IDENTITY[8], releaseVariant, RELEASE_VARIANT_SOURCE,
                releaseVariant == null ? "unavailable" : "matched-release");
        String skin = observed.length > 5 && number(observed[5], 255) > 0 ? observed[5] : null;
        snapshot.put(IDENTITY[7], skin, "ConfigurationManager/SkinID", skin == null ? "unavailable" : "observed");
        FileRead alps = alpsPartNoFile == null ? new FileRead(null, "unavailable") : readFile(alpsPartNoFile, 32);
        String alpsPartNo = alpsPartNumber(alps.text);
        snapshot.put(IDENTITY[9], alpsPartNo, ALPS_PART_NO,
                alpsPartNo != null ? "recorded-by-phoneserver" : alps.text == null ? alps.status : "invalid-part-number");

        FileRead marker = readFile(markerFile, 256);
        Marker installed = parseMarker(marker.text);
        String markerStatus = installed != null ? "declared" : marker.text == null ? marker.status : "invalid-marker";
        String factoryVariant = installed == null ? null : installed.factoryVariant;
        snapshot.put(IDENTITY[6], factoryVariant, "APUpdateLight -i / Board variant",
                factoryVariant == null ? "unavailable" : "recorded-at-install");
        snapshot.put("installed.profile", installed == null ? null : installed.target.id, MARKER, markerStatus);
        snapshot.put("installed.profile_name", installed == null ? null : installed.target.name, MARKER, markerStatus);
        snapshot.put("installed.version", installed == null ? null : installed.version, MARKER, markerStatus);

        String settingsStatus = readProjectionSettings(snapshot, settingsFile);
        snapshot.diagnostic = new StringBuffer("settings=").append(settingsStatus)
                .append(" installed=").append(markerStatus).append(" software_class=").append(appsStatus).toString();
        return snapshot;
    }

    /** PhoneServer writes its unsigned 16-bit AppInit PartNo as decimal text. */
    private static String alpsPartNumber(String text) {
        int part = number(text == null ? null : text.trim(), 65535);
        if (part < 0) return null;
        String hex = Integer.toHexString(part).toUpperCase(java.util.Locale.ENGLISH);
        return "0x" + "0000".substring(hex.length()) + hex;
    }

    static Snapshot readProjectionSettings() {
        Snapshot snapshot = new Snapshot();
        readProjectionSettings(snapshot, new File(SETTINGS));
        return snapshot;
    }

    private static String readProjectionSettings(Snapshot snapshot, File file) {
        FileRead settings = readFile(file, 1536);
        ParsedSettings parsed = parseSettings(settings.text);
        if (parsed != null) snapshot.settingsDocument = settings.text;
        String settingsStatus = parsed != null ? "configured" : settings.text == null ? settings.status : "invalid-settings";
        putSetting(snapshot, settingsKey(null, ACTIVE_PROFILE), parsed == null ? null : parsed.profile, settingsStatus);
        for (int section = 0; section < SECTIONS.length; ++section) {
            String[] fields = parsed == null ? null : parsed.fields[section];
            for (int field = 0; field < fieldCount(section); ++field)
                putSetting(snapshot, settingsKey(SECTIONS[section], fieldName(section, field)),
                        fields == null ? null : fields[field], settingsStatus);
        }
        return settingsStatus;
    }

    private static String readTrain() {
        try {
            GenericASLList versions = ListManager.getGenericASLList(402);
            if (versions == null || versions.getItemCount() == 0) return null;
            Object row = versions.getRowItemCacheOnly(0);
            return row instanceof SwdlUpdateDataCollector ? ((SwdlUpdateDataCollector)row).dataVersion : null;
        } catch (RuntimeException unavailable) {
            return null;
        } catch (LinkageError unavailable) {
            return null;
        }
    }

    private static String readConfiguration(int field) {
        try {
            ConfigurationManager configuration = ServiceManager.configurationManager;
            if (configuration == null) return null;
            switch (field) {
                case 1: return configuration.getSoftwareMuPartNumber();
                case 2: return configuration.getPartNumber();
                case 4: return configuration.getHmiSoftwareBaseVersion();
                case 5:
                    int skin = configuration.getCurrentSkinId();
                    return skin > 0 && skin <= 255 ? String.valueOf(skin) : null;
                default: return null;
            }
        } catch (RuntimeException unavailable) {
            return null;
        } catch (LinkageError unavailable) {
            return null;
        }
    }

    private static String readHardware() {
        try {
            BundleContext context = ServiceManager.bundleContext;
            if (context == null) return null;
            ServiceReference reference = context.getServiceReference("de.vw.mib.datapool.ASLDatapool");
            if (reference == null) return null;
            Object service = context.getService(reference);
            if (service == null) return null;
            try {
                return service instanceof ASLDatapool ? ((ASLDatapool)service)
                        .getString(ASLSystemPropertyManager.HARDWARE_PART_NUMBER) : null;
            } finally {
                context.ungetService(reference);
            }
        } catch (RuntimeException unavailable) {
            return null;
        } catch (LinkageError unavailable) {
            return null;
        }
    }

    private static String identityValue(int field, String value) {
        if (value == null || value.length() > 64) return null;
        // The stock diagnostic API can return NUL-padded fixed-width fields.
        value = value.trim();
        if (value.length() == 0 || "n/a".equalsIgnoreCase(value) || "unknown".equalsIgnoreCase(value) ||
                "missing".equalsIgnoreCase(value) || value.startsWith("DIAG ")) return null;
        if (field == 0 && !value.startsWith("MST2_")) return null;
        if (field == 1) return value.length() == 4 && number(value, 9999) >= 0 ? value : null;
        boolean digit = false;
        for (int i = 0; i < value.length(); ++i) {
            char c = value.charAt(i);
            digit |= c >= '0' && c <= '9';
            if (!identifierChar(c) && c != '.' && c != ' ') return null;
        }
        return digit ? value : null;
    }

    private static String appsVariant(String text) {
        if (text == null) return null;
        String variant = null;
        boolean appsPartition = false;
        for (int at = 0; at < text.length();) {
            int end = lineEnd(text, at);
            String line = text.substring(at, end).trim();
            at = end + 1;
            int equals = line.indexOf('=');
            if (equals < 0) continue;
            String name = line.substring(0, equals).trim();
            String value = line.substring(equals + 1).trim();
            if ("Target".equals(name)) {
                if (appsPartition || !"EXTBIN_APPS".equals(value)) return null;
                appsPartition = true;
            } else if ("Variant".equals(name)) {
                if (variant != null) return null;
                variant = value;
            }
        }
        if (!appsPartition || variant == null || variant.length() > 96 || appsClass(variant) == null) return null;
        for (int i = 0; i < variant.length(); ++i) {
            char c = variant.charAt(i);
            if (!identifierChar(c) && c != '.') return null;
        }
        return variant;
    }

    private static String releaseVariant(String train, String mu, String appsBuild) {
        if (appsBuild == null || !appsBuild.startsWith("ZR_BASE4_STD2Plus_EU_VW_AP_")) return null;
        // Both Delphi factory releases declare Variant 17263 in the common
        // section of STD2Plus_EU_VW/metainfo2.txt. Match the installed software
        // independently of the board and the mod's package declaration.
        if (("MST2_EU_VW_P0879D".equals(train) && "0879".equals(mu)) ||
            ("MST2_EU_VW_P0883D".equals(train) && "0883".equals(mu))) return "17263";
        return null;
    }

    private static String appsClass(String variant) {
        if (variant == null) return null;
        String[] classes = {"STD2", "STD2Plus", "STD2Nav"};
        for (int i = 0; i < classes.length; ++i) {
            String prefix = new StringBuffer("ZR_BASE4_").append(classes[i]).append('_').toString();
            if (variant.startsWith(prefix)) return classes[i];
        }
        return null;
    }

    private static final class Target {
        final String id, hmi, factoryVariant, name;

        Target(String id, String hmi, String factoryVariant, String name) {
            this.id = id;
            this.hmi = hmi;
            this.factoryVariant = factoryVariant;
            this.name = name;
        }
    }

    private static final class Marker {
        final Target target;
        final String version;
        final String factoryVariant;

        Marker(Target target, String version, String factoryVariant) {
            this.target = target;
            this.version = version;
            this.factoryVariant = factoryVariant;
        }
    }

    private static Marker parseMarker(String text) {
        if (text == null) return null;
        boolean observed = text.startsWith("schema=2\n");
        String header = observed ? "schema=2\nprofile=" : "schema=1\nprofile=";
        if (!text.startsWith(header) || !text.endsWith("\n")) return null;
        int profileEnd = text.indexOf('\n', header.length());
        Target target = null;
        String profile = text.substring(header.length(), profileEnd);
        for (int i = 0; i < TARGETS.length; ++i) {
            if (TARGETS[i].id.equals(profile)) target = TARGETS[i];
        }
        String versionKey = "\nversion=";
        if (target == null || (!observed && target != TARGETS[0]) ||
                !text.startsWith(versionKey, profileEnd)) return null;
        int versionStart = profileEnd + versionKey.length();
        int versionEnd = text.indexOf('\n', versionStart);
        if (versionEnd < 0) return null;
        String version = text.substring(versionStart, versionEnd);
        int first = version.indexOf('.');
        int second = version.lastIndexOf('.');
        if (first < 1 || first == second) return null;
        if (!versionPart(version.substring(0, first)) || !versionPart(version.substring(first + 1, second)) ||
                !versionPart(version.substring(second + 1))) return null;
        if (!observed) return versionEnd == text.length() - 1 ? new Marker(target, version, null) : null;
        String field = "factory_variant_id=";
        int valueAt = versionEnd + 1 + field.length();
        if (!text.startsWith(field, versionEnd + 1) || valueAt >= text.length() - 1) return null;
        String variant = text.substring(valueAt, text.length() - 1);
        return target.factoryVariant.equals(variant) ? new Marker(target, version, variant) : null;
    }

    private static boolean versionPart(String value) {
        int length = value.length();
        if (length == 0 || length > 10 || (length > 1 && value.charAt(0) == '0')) return false;
        long number = 0;
        for (int i = 0; i < length; ++i) {
            int digit = value.charAt(i) - '0';
            if (digit < 0 || digit > 9) return false;
            number = number * 10 + digit;
        }
        return number <= 4294967295L;
    }

    private static void putSetting(Snapshot snapshot, String key, String value, String status) {
        snapshot.put(key, value, SETTINGS, value == null && "configured".equals(status) ? "missing-setting" : status);
    }

    static String settingsKey(String section, String field) {
        StringBuffer key = new StringBuffer("settings.");
        if (section != null) key.append(section).append('.');
        return key.append(field).toString();
    }

    private static String[] sourceKeys(int section) { return section < 2 ? AA_KEYS : CP_KEYS; }
    static int fieldCount(int section) { return COMMON.length + sourceKeys(section).length; }
    static String fieldName(int section, int field) {
        return field < COMMON.length ? COMMON[field] : sourceKeys(section)[field - COMMON.length];
    }

    private static final class ParsedSettings {
        final String[][] fields = new String[SECTIONS.length][];
        String profile;
        String profileSource;
        String profileCoding;
    }

    private static ParsedSettings parseSettings(String text) {
        if (text == null) return null;
        ParsedSettings parsed = new ParsedSettings();
        int section = -1;
        for (int at = 0; at < text.length();) {
            int end = lineEnd(text, at);
            String raw = text.substring(at, end);
            at = end + 1;
            if (raw.endsWith("\r")) raw = raw.substring(0, raw.length() - 1);
            String line = raw.trim();
            if (line.length() == 0 || line.charAt(0) == '#' || line.charAt(0) == ';') continue;
            if (line.charAt(0) == '[' && line.endsWith("]")) {
                section = indexOf(SECTIONS, line.substring(1, line.length() - 1));
                if (section < 0 || parsed.fields[section] != null) return null;
                parsed.fields[section] = new String[fieldCount(section)];
            } else if (section < 0) {
                if (!readGlobalSetting(parsed, raw)) return null;
            } else if (!readSetting(parsed.fields[section], section, line)) {
                return null;
            }
        }
        if ((parsed.profileSource == null) != (parsed.profileCoding == null)
                || (parsed.profileSource != null && parsed.profile == null)) return null;
        // The native serializer omits active_video_profile when it is unspecified.
        for (int i = 0; i < parsed.fields.length; ++i) {
            // Older normalized files lack the CarPlay AID12 section and/or show_street_name.
            if (i == 3 && parsed.fields[i] == null) continue;
            if (!validSection(parsed.fields[i], i)) return null;
        }
        return parsed;
    }

    private static boolean readGlobalSetting(ParsedSettings parsed, String raw) {
        int equals = raw.indexOf('=');
        if (equals < 0) return false;
        String name = raw.substring(0, equals);
        String value = raw.substring(equals + 1);
        if (ACTIVE_PROFILE.equals(name) && parsed.profile == null
                && ("aid-10".equals(value) || "aid-12".equals(value))) {
            parsed.profile = value;
        } else if (PROFILE_SOURCE.equals(name) && parsed.profileSource == null
                && indexOf(PROFILE_SOURCES, value) >= 0) {
            parsed.profileSource = value;
        } else if (PROFILE_CODING.equals(name) && parsed.profileCoding == null
                && indexOf(PROFILE_CODINGS, value) >= 0) {
            parsed.profileCoding = value;
        } else {
            return false;
        }
        return true;
    }

    static boolean validSettingsDocument(String text) {
        ParsedSettings parsed = parseSettings(text);
        return parsed != null && parsed.profile != null && parsed.fields[3] != null;
    }

    private static boolean readSetting(String[] fields, int section, String line) {
        int equals = line.indexOf('=');
        if (equals < 0) return false;
        String name = line.substring(0, equals).trim();
        for (int field = 0; field < fields.length; ++field) {
            if (fieldName(section, field).equals(name)) {
                if (fields[field] != null) return false;
                fields[field] = line.substring(equals + 1).trim();
                return true;
            }
        }
        return false;
    }

    private static boolean validSection(String[] fields, int section) {
        if (fields == null || (fields[0] != null && !isBoolean(fields[0]))) return false;
        int left = number(fields[1], 1010), right = number(fields[2], 1010);
        int top = number(fields[3], 1010), bottom = number(fields[4], 1010);
        if (left < 0 || right < 0 || top < 0 || bottom < 0 ||
                left + right >= WIDTH[section] || top + bottom >= HEIGHT[section]) return false;
        if (section < 2) return isBoolean(fields[5]) && number(fields[6], 320) >= 80;
        return indexOf(SCENES, fields[5]) >= 0 && indexOf(LAYOUTS, fields[6]) >= 0 &&
                isBoolean(fields[7]) && (!"map-only-legacy".equals(fields[5]) ||
                        ("auto".equals(fields[6]) && "false".equals(fields[7])));
    }

    private static boolean isBoolean(String value) { return "false".equals(value) || "true".equals(value); }

    private static int indexOf(String[] values, String value) {
        for (int i = 0; i < values.length; ++i) if (values[i].equals(value)) return i;
        return -1;
    }

    private static boolean identifierChar(char c) {
        return c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || c == '_' || c == '-';
    }

    private static int number(String value, int maximum) {
        if (value == null || value.length() == 0 || value.length() > 9) return -1;
        int result = 0;
        for (int i = 0; i < value.length(); ++i) {
            int digit = value.charAt(i) - '0';
            if (digit < 0 || digit > 9) return -1;
            result = result * 10 + digit;
            if (result > maximum) return -1;
        }
        return result;
    }

    private static int lineEnd(String text, int start) {
        int end = text.indexOf('\n', start);
        return end < 0 ? text.length() : end;
    }

    static final class FileRead {
        final String text, status;
        final long modified;
        FileRead(String text, String status) { this(text, status, 0); }
        FileRead(String text, String status, long modified) {
            this.text = text;
            this.status = status;
            this.modified = modified;
        }
    }

    static FileRead readFile(File file, int maximum) {
        try {
            String path = file.getAbsolutePath();
            if (!path.equals(file.getCanonicalPath())) return new FileRead(null, "unsafe-file");
            if (!file.exists()) return new FileRead(null, "missing-file");
            long length = file.length(), modified = file.lastModified();
            if (!file.isFile() || length <= 0 || length >= maximum) return new FileRead(null, "invalid-file");

            byte[] data = new byte[(int)length];
            DataInputStream input = new DataInputStream(new FileInputStream(file));
            try {
                input.readFully(data);
                if (input.read() != -1) return new FileRead(null, "changed-file");
            } finally {
                input.close();
            }
            if (!path.equals(file.getCanonicalPath()) || !file.isFile() ||
                    file.length() != length || file.lastModified() != modified) return new FileRead(null, "changed-file");

            for (int i = 0; i < data.length; ++i) {
                int b = data[i] & 0xFF;
                if ((b < 32 || b > 126) && b != '\n' && b != '\r' && b != '\t')
                    return new FileRead(null, "invalid-file");
            }
            return new FileRead(new String(data, "US-ASCII"), null, modified);
        } catch (EOFException changed) {
            return new FileRead(null, "changed-file");
        } catch (IOException unavailable) {
            return new FileRead(null, "unreadable-file");
        } catch (SecurityException unavailable) {
            return new FileRead(null, "unreadable-file");
        }
    }
}
