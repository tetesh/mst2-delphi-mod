package aidnav;

import aidnav.guidance.CarPlayGuidanceInput;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;

/** Snapshot of the installer's normalized projection settings for guidance. */
final class NavGuidanceSettings {
    private static final String PATH = "/extbin/apps/mst2-projection.conf";
    private static final int CAPACITY = 1536;
    private static final String[] SECTIONS = {
        "[android-auto.aid-10]", "[android-auto.aid-12]", "[carplay.aid-10]", "[carplay.aid-12]"
    };
    private static final String[] COMMON = {
        "show_street_name", "safe_area_left", "safe_area_right", "safe_area_top", "safe_area_bottom"
    };
    private static final String[] AA_KEYS = {"hide_app_turn_card", "dpi"};
    private static final String[] CARPLAY_KEYS = {"scene", "maneuver_layout", "show_speed_limit"};
    private static final String[] SCENES = {"map-only", "app-ui", "map-only-legacy"};
    private static final String[] LAYOUTS = {"topAligned", "leftAligned", "rightAligned", "auto"};
    private static final String[] PROFILE_SOURCES = {"legacy", "coding", "config", "manual"};
    private static final String[] PROFILE_CODINGS = {"unknown", "resolution_1", "resolution_2", "resolution_3"};
    private static final int[] WIDTH = {704, 800, 1010, 800};
    private static final int[] HEIGHT = {298, 480, 376, 480};

    private final boolean aa, carPlay;
    private final boolean hasProfile;
    final String diagnostic;

    private NavGuidanceSettings(String profile, String aaValue, String carPlayValue, String fallback) {
        hasProfile = fallback == null;
        aa = !"false".equals(aaValue);
        carPlay = !"false".equals(carPlayValue);
        diagnostic = new StringBuffer("fid20[profile=").append(profile)
                .append(" aa.show_street_name=").append(aa)
                .append(" aa.reason=").append(reason(aaValue, fallback))
                .append(" carplay.show_street_name=").append(carPlay)
                .append(" carplay.reason=").append(reason(carPlayValue, fallback)).append(']').toString();
    }

    private static String reason(String value, String fallback) {
        return value != null ? "configured" : fallback != null ? fallback : "missing-setting";
    }

    boolean showStreetName(int source) {
        return source == CarPlayGuidanceInput.AA ? aa :
                source == CarPlayGuidanceInput.CARPLAY && carPlay;
    }

    static Monitor configured() {
        return new Monitor(new File(PATH));
    }

    /** A boot transaction can replace the file after the first NavSD attach. */
    static final class Monitor implements Runnable {
        private static final long POLL_MS = 1000;
        private volatile NavGuidanceSettings current = defaults("loading");
        private volatile boolean closed;
        private final File file;
        private Thread thread;

        Monitor(File file) {
            this.file = file;
            try {
                thread = new Thread(this, "Guidance settings");
                thread.setDaemon(true);
                thread.start();
            } catch (RuntimeException unavailable) {
                current = defaults("unreadable-file");
                thread = null;
            }
        }

        NavGuidanceSettings current() { return current; }

        void close() {
            closed = true;
            if (thread != null) {
                try { thread.interrupt(); } catch (SecurityException unavailable) {}
            }
        }

        public void run() {
            while (!closed) {
                NavGuidanceSettings next = read(file);
                if (!closed && (next.hasProfile || !current.hasProfile)
                        && !next.diagnostic.equals(current.diagnostic)) current = next;
                try { Thread.sleep(POLL_MS); } catch (InterruptedException closed) { return; }
            }
        }
    }

    private static NavGuidanceSettings defaults(String reason) {
        return new NavGuidanceSettings("unknown", null, null, reason);
    }

    static NavGuidanceSettings read(File file) {
        try {
            if (!file.getAbsolutePath().equals(file.getCanonicalPath())) return defaults("unsafe-file");
            if (!file.exists()) return defaults("missing-file");
            long length = file.length(), modified = file.lastModified();
            if (!file.isFile() || length <= 0 || length >= CAPACITY) return defaults("invalid-file");
            byte[] data = new byte[(int)length];
            DataInputStream input = new DataInputStream(new FileInputStream(file));
            try {
                input.readFully(data);
                if (input.read() != -1 || file.length() != length || file.lastModified() != modified ||
                        !file.getAbsolutePath().equals(file.getCanonicalPath())) return defaults("changed-file");
            } finally {
                input.close();
            }
            return parse(new String(data, "UTF-8"));
        } catch (IOException failure) {
            return defaults("unreadable-file");
        } catch (SecurityException failure) {
            return defaults("unreadable-file");
        }
    }

    private static NavGuidanceSettings parse(String text) {
        if (text.indexOf(0) >= 0) return defaults("invalid-settings");
        String[][] fields = new String[SECTIONS.length][];
        int section = -1, profile = -1;
        boolean sourceSeen = false, codingSeen = false;
        for (int at = 0; at < text.length();) {
            int end = text.indexOf('\n', at);
            if (end < 0) end = text.length();
            String raw = text.substring(at, end);
            at = end + 1;
            if (raw.endsWith("\r")) raw = raw.substring(0, raw.length() - 1);
            String line = trim(raw);
            if (line.length() == 0 || line.charAt(0) == '#' || line.charAt(0) == ';') continue;
            if (line.charAt(0) == '[') {
                section = indexOf(SECTIONS, line);
                if (section < 0 || fields[section] != null) return defaults("invalid-settings");
                fields[section] = new String[COMMON.length + sourceKeys(section).length];
                continue;
            }
            int equals = line.indexOf('=');
            if (equals < 0) return defaults("invalid-settings");
            if (section < 0) {
                if (!line.equals(raw)) return defaults("invalid-settings");
                String key = line.substring(0, equals);
                String value = line.substring(equals + 1);
                if ("active_video_profile".equals(key) && profile < 0) {
                    if ("aid-10".equals(value)) profile = 0;
                    else if ("aid-12".equals(value)) profile = 1;
                    else return defaults("invalid-profile");
                } else if ("active_video_profile_source".equals(key) && !sourceSeen
                        && indexOf(PROFILE_SOURCES, value) >= 0) {
                    sourceSeen = true;
                } else if ("active_video_profile_coding".equals(key) && !codingSeen
                        && indexOf(PROFILE_CODINGS, value) >= 0) {
                    codingSeen = true;
                } else {
                    return defaults("invalid-settings");
                }
                continue;
            }
            String key = trim(line.substring(0, equals));
            int field = indexOf(COMMON, key);
            if (field < 0) {
                field = indexOf(sourceKeys(section), key);
                if (field < 0) return defaults("invalid-settings");
                field += COMMON.length;
            }
            if (fields[section][field] != null) return defaults("invalid-settings");
            fields[section][field] = trim(line.substring(equals + 1));
        }

        for (int i = 0; i < fields.length; ++i) {
            // The older runtime format has no CarPlay AID12 section.
            if (i == 3 && fields[i] == null) continue;
            if (!valid(fields[i], i)) return defaults("invalid-settings");
        }
        if (sourceSeen != codingSeen || (sourceSeen && profile < 0)) return defaults("invalid-settings");
        if (profile < 0) return defaults("missing-profile");
        String[] cpFields = fields[2 + profile];
        return new NavGuidanceSettings(profile == 0 ? "aid-10" : "aid-12",
                fields[profile][0], cpFields == null ? null : cpFields[0], null);
    }

    private static boolean valid(String[] fields, int section) {
        if (fields == null || fields[0] != null && !isBoolean(fields[0])) return false;
        int left = number(fields[1], 1010), right = number(fields[2], 1010);
        int top = number(fields[3], 1010), bottom = number(fields[4], 1010);
        if (left < 0 || right < 0 || top < 0 || bottom < 0 ||
                left + right >= WIDTH[section] || top + bottom >= HEIGHT[section]) return false;
        if (section < 2) return isBoolean(fields[5]) && number(fields[6], 320) >= 80;
        return indexOf(SCENES, fields[5]) >= 0 && indexOf(LAYOUTS, fields[6]) >= 0 &&
                isBoolean(fields[7]) && (!"map-only-legacy".equals(fields[5]) ||
                        "auto".equals(fields[6]) && "false".equals(fields[7]));
    }

    private static String[] sourceKeys(int section) { return section < 2 ? AA_KEYS : CARPLAY_KEYS; }

    private static int indexOf(String[] values, String value) {
        for (int i = 0; i < values.length; ++i) if (values[i].equals(value)) return i;
        return -1;
    }

    private static boolean isBoolean(String value) {
        return "false".equals(value) || "true".equals(value);
    }

    private static int number(String value, int maximum) {
        if (value == null || value.length() == 0) return -1;
        int number = 0;
        for (int i = 0; i < value.length(); ++i) {
            int digit = value.charAt(i) - '0';
            if (digit < 0 || digit > 9) return -1;
            number = number * 10 + digit;
            if (number > maximum) return -1;
        }
        return number;
    }

    private static String trim(String value) {
        int start = 0, end = value.length();
        while (start < end && space(value.charAt(start))) ++start;
        while (start < end && space(value.charAt(end - 1))) --end;
        return value.substring(start, end);
    }

    private static boolean space(char c) { return c == ' ' || c == '\t'; }
}
