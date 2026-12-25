package de.vw.mib.modmenu;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.HashSet;

public final class MenuInformationTest {
    private static final String PROFILE = "delphi-mst2-eu-vw-p0879d-std2plus-variant-17263";
    private static final String HMI = "H29.319.115-201909261449";
    private static final String MARKER = "schema=1\nprofile=" + PROFILE + "\nversion=1.0.3\n";
    private static final String APPS = "Target = EXTBIN_APPS\r\nVersion = 2041\r\n" +
            "Variant = ZR_BASE4_STD2Plus_EU_VW_AP_20191212_SOP4.1\r\nDate = 2019.12.12\r\nTime = 17:03:39\r\n";
    private static final String[] NO_IDENTITY = new String[5];

    public static void main(String[] args) throws Exception {
        File root = new File(args[0]).getCanonicalFile();
        File settings = new File(root, "settings");
        File marker = new File(root, "marker");
        File apps = new File(root, "apps");
        File absent = new File(root, "absent");
        write(marker, MARKER);
        write(apps, APPS);
        byte[] settingsBytes = Files.readAllBytes(settings.toPath());
        String canonical = new String(settingsBytes, StandardCharsets.US_ASCII);
        long settingsMtime = settings.lastModified();
        long markerMtime = marker.lastModified();
        long appsMtime = apps.lastModified();
        String[] before = root.list();
        String[] identity = {"MST2_EU_VW_P0879D\0", "0879", "3Q0035874C", "H41", HMI, "5"};
        MenuInformation.Snapshot snapshot = read(settings, marker, apps, identity);

        eq("MST2_EU_VW_P0879D", snapshot.value("identity.firmware_train"), "observed train");
        eq("0879", snapshot.value("identity.mu_version"), "independent observed MU");
        eq("3Q0035874C", snapshot.value("identity.part_number"), "observed PN");
        eq("H41", snapshot.value("identity.hw_version"), "observed HW");
        eq(HMI, snapshot.value("identity.hmi_version"), "observed base HMI");
        eq("5", snapshot.value("identity.skin_id"), "observed skin ID");
        eq("ConfigurationManager/SkinID [observed]", snapshot.detail("identity.skin_id"), "skin source");
        eq("STD2Plus", snapshot.value("identity.variant_class"), "OEM apps class");
        eq("17263", snapshot.value("identity.software_variant"), "matched EU MU0879 release Variant");
        eq("STD2Plus_EU_VW/metainfo2.txt [matched-release]", snapshot.detail("identity.software_variant"),
                "numeric software Variant provenance");
        eq(null, snapshot.value("identity.factory_variant_id"), "factory variant never inferred from profile");
        eq(PROFILE, snapshot.value("installed.profile"), "installed profile");
        eq("Delphi MST2 Volkswagen EU, STD2Plus, P0879D / MU0879, Variant 17263",
                snapshot.value("installed.profile_name"), "full profile display name");
        eq("1.0.3", snapshot.value("installed.version"), "installed version");
        eq("aid-12", snapshot.value("settings.active_video_profile"), "configured layout");
        eq("false", snapshot.value("settings.android-auto.aid-10.show_street_name"), "AA10 configured false");
        eq("222", snapshot.value("settings.android-auto.aid-10.safe_area_left"), "AA10 independent inset");
        eq("false", snapshot.value("settings.android-auto.aid-12.hide_app_turn_card"), "AA12 explicit false");
        eq("142", snapshot.value("settings.android-auto.aid-12.dpi"), "AA12 custom DPI");
        eq("map-only-legacy", snapshot.value("settings.carplay.aid-10.scene"), "CP10 legacy scene");
        eq("auto", snapshot.value("settings.carplay.aid-10.maneuver_layout"), "CP10 legacy layout");
        eq("app-ui", snapshot.value("settings.carplay.aid-12.scene"), "CP12 app scene");
        eq("leftAligned", snapshot.value("settings.carplay.aid-12.maneuver_layout"), "CP12 custom layout");
        eq("true", snapshot.value("settings.carplay.aid-12.show_speed_limit"), "CP12 enabled speed limit");
        String[] keys = MenuInformation.keys();
        eq(44, keys.length, "complete catalog");
        eq(keys.length, new HashSet<String>(Arrays.asList(keys)).size(), "unique catalog IDs");
        for (String key : keys) {
            chk(snapshot.detail(key) != null, "detail for " + key);
            if (!key.equals("identity.factory_variant_id") && !key.equals("identity.alps_part_number"))
                chk(snapshot.value(key) != null, "value for " + key);
            if (key.startsWith("settings.")) chk(snapshot.detail(key).endsWith(" [configured]"), "configured status");
        }
        keys[0] = "changed";
        eq("identity.firmware_train", MenuInformation.keys()[0], "catalog is defensive");
        eq(null, snapshot.detail("unknown"), "unknown detail");
        eq(null, snapshot.value(null), "null lookup");
        chk(MenuInformation.enabled(marker, HMI), "exact marker and running HMI enable menu");
        chk(!MenuInformation.enabled(marker, "H29.319.123-202001010000"), "other HMI does not enable");
        chk(!MenuInformation.enabled(marker, null), "missing HMI does not enable");
        chk(!MenuInformation.enabled(absent, HMI), "missing marker does not enable");
        eq(settingsMtime, settings.lastModified(), "settings mtime unchanged");
        eq(markerMtime, marker.lastModified(), "marker mtime unchanged");
        eq(appsMtime, apps.lastModified(), "apps mtime unchanged");
        chk(Arrays.equals(settingsBytes, Files.readAllBytes(settings.toPath())), "settings bytes unchanged");
        eq(MARKER, readText(marker), "marker bytes unchanged");
        eq(APPS, readText(apps), "apps bytes unchanged");
        eq(new HashSet<String>(Arrays.asList(before)), new HashSet<String>(Arrays.asList(root.list())),
                "no files created or removed");

        File alps = new File(root, "ALPS_PartNo");
        String[][] modules = {{"4138", "0x102A"}, {"6682", "0x1A1A"}, {"65535", "0xFFFF"}, {"0", "0x0000"},
                {"1", "0x0001"}, {" 4138\n", "0x102A"}};
        for (String[] module : modules) {
            write(alps, module[0]);
            long modified = alps.lastModified();
            MenuInformation.Snapshot moduleInfo = MenuInformation.read(settings, marker, apps, identity, alps);
            eq(module[1], moduleInfo.value("identity.alps_part_number"), "decimal module PartNo");
            eq("/persistence/phone/ALPS_PartNo [recorded-by-phoneserver]",
                    moduleInfo.detail("identity.alps_part_number"), "module identifier source");
            eq(module[0], readText(alps), "module identity is read-only");
            eq(modified, alps.lastModified(), "module identity mtime unchanged");
        }
        String[] invalidModules = {"", "65536", "-1", "+4138", "0x102A", "4138 2", "1\0", "9999999999999999999999999999999999"};
        for (String invalid : invalidModules) {
            write(alps, invalid);
            eq(null, MenuInformation.read(settings, marker, apps, identity, alps)
                    .value("identity.alps_part_number"), "reject invalid module identifier");
        }
        eq(null, MenuInformation.read(settings, marker, apps, identity, absent)
                .value("identity.alps_part_number"), "missing module identifier stays absent");
        File alpsLink = new File(root, "alps-link");
        Files.createSymbolicLink(alpsLink.toPath(), alps.toPath());
        chk(MenuInformation.read(settings, marker, apps, identity, alpsLink)
                .detail("identity.alps_part_number").endsWith(" [unsafe-file]"), "no module symlink traversal");

        File next = new File(root, "next");
        write(next, canonical.replace("active_video_profile=aid-12", "active_video_profile=aid-10")
                .replace("dpi=142", "dpi=190"));
        MenuInformation.Snapshot updated = read(next, marker, absent, NO_IDENTITY);
        eq("aid-10", updated.value("settings.active_video_profile"), "new configured layout read on each open");
        eq("190", updated.value("settings.android-auto.aid-12.dpi"), "new configured DPI read on each open");
        eq("142", snapshot.value("settings.android-auto.aid-12.dpi"), "previous snapshot retained");

        File alternate = new File(root, "alternate");
        write(alternate, canonical.replace("active_video_profile=aid-12\n\n", ""));
        MenuInformation.Snapshot withoutActiveProfile = read(alternate, marker, apps, identity);
        for (String key : MenuInformation.keys()) {
            if (key.equals("settings.active_video_profile")) {
                eq(null, withoutActiveProfile.value(key), "unspecified active profile stays absent");
                chk(withoutActiveProfile.detail(key).endsWith(" [missing-setting]"), "unspecified profile status");
            } else if (key.startsWith("settings.")) {
                eq(snapshot.value(key), withoutActiveProfile.value(key), "preserve configured " + key);
                chk(withoutActiveProfile.detail(key).endsWith(" [configured]"), "configured without active profile");
            }
        }

        String[] rejected = {
            canonical.replace("hide_app_turn_card=false", "hide_app_turn_card=false\nhide_app_turn_card=true"),
            canonical.replace("[android-auto.aid-12]", "[android-auto.aid-10]"),
            canonical.replace("[carplay.aid-12]", "[foreign]"),
            canonical.replace("dpi=142", "dpi=142 # inline comment"),
            canonical.replace("dpi=142", "dpi=79"),
            canonical.replace("dpi=142", "dpi=321"),
            canonical.replace("dpi=142\n", ""),
            canonical.replace("safe_area_left=222", "safe_area_left=704"),
            canonical.replace("safe_area_left=222", "safe_area_left=-1"),
            canonical.replace("maneuver_layout=auto", "maneuver_layout=topAligned"),
            canonical.replace("active_video_profile=aid-12", "active_video_profile=aid-09"),
            canonical.replace("active_video_profile=aid-12", " active_video_profile=aid-12"),
            canonical.replace("active_video_profile=aid-12", "active_video_profile=aid-12\nactive_video_profile=aid-12"),
            canonical.replace("aid-12\n\n", "aid-12\nactive_video_profile_source=coding\n\n"),
            canonical.replace("aid-12\n\n", "aid-12\nactive_video_profile_coding=resolution_1\n\n"),
            canonical.replace("aid-12\n\n", "aid-12\nactive_video_profile_source=auto\nactive_video_profile_coding=resolution_1\n\n"),
            canonical.replace("aid-12\n\n", "aid-12\nactive_video_profile_source=config\nactive_video_profile_coding=0\n\n")
        };
        for (String invalid : rejected) {
            write(alternate, invalid);
            expectSettingsStatus(alternate, marker, apps, "invalid-settings");
        }
        expectSettingsStatus(absent, marker, apps, "missing-file");
        write(alternate, canonical + "\0");
        expectSettingsStatus(alternate, marker, apps, "invalid-file");
        write(alternate, "");
        expectSettingsStatus(alternate, marker, apps, "invalid-file");
        write(alternate, canonical + canonical + canonical);
        expectSettingsStatus(alternate, marker, apps, "invalid-file");
        expectSettingsStatus(root, marker, apps, "invalid-file");
        File link = new File(root, "link");
        Files.createSymbolicLink(link.toPath(), settings.toPath());
        expectSettingsStatus(link, marker, apps, "unsafe-file");
        File changed = new File(settings.getPath()) {
            private int reads;
            public long lastModified() { return super.lastModified() + reads++; }
        };
        expectSettingsStatus(changed, marker, apps, "changed-file");
        File grows = new File(settings.getPath()) {
            public long length() { return super.length() - 1; }
        };
        expectSettingsStatus(grows, marker, apps, "changed-file");
        File shrinks = new File(settings.getPath()) {
            public long length() { return super.length() + 1; }
        };
        expectSettingsStatus(shrinks, marker, apps, "changed-file");

        String legacy = canonical.substring(0, canonical.indexOf("[carplay.aid-12]"))
                .replaceAll("show_street_name=(true|false)\n", "").replace("\n", "\r\n");
        write(alternate, legacy);
        MenuInformation.Snapshot old = read(alternate, marker, absent, NO_IDENTITY);
        eq("aid-12", old.value("settings.active_video_profile"), "older normalized layout is retained");
        eq(null, old.value("settings.carplay.aid-12.scene"), "legacy missing section stays absent");
        eq(null, old.value("settings.android-auto.aid-12.show_street_name"), "legacy absent value stays absent");
        chk(old.detail("settings.carplay.aid-12.scene").endsWith(" [missing-setting]"), "legacy missing status");
        eq("142", old.value("settings.android-auto.aid-12.dpi"), "legacy present value displayed");

        for (String invalid : new String[] {
                MARKER.replace("schema=1", "schema=2"), MARKER.replace("p0879d", "p0883d"),
                MARKER.replace("1.0.3", "1.03.0"), MARKER.replace("1.0.3", "1.0.3.4"),
                MARKER.replace("1.0.3", "4294967296.0.3"), MARKER.replace("1.0.3", "1.4294967296.3"),
                MARKER.replace("1.0.3", "9.0.4294967296"), MARKER.replace("1.0.3", "1.0.10000000000"),
                MARKER + "version=9.0.4\n", MARKER.substring(0, MARKER.length() - 1)}) {
            write(alternate, invalid);
            chk(!MenuInformation.enabled(alternate, HMI), "invalid marker rejected");
            eq(null, read(settings, alternate, apps, identity).value("installed.version"), "no invalid installed version");
        }
        write(alternate, MARKER.replace("1.0.3", "9.0.4"));
        chk(MenuInformation.enabled(alternate, HMI), "a newer valid version in the same schema works");
        eq("9.0.4", read(settings, alternate, apps, identity).value("installed.version"), "new installed version");
        String maxVersion = "4294967295.4294967295.4294967295";
        write(alternate, MARKER.replace("1.0.3", maxVersion));
        chk(MenuInformation.enabled(alternate, HMI), "all canonical uint32 components are allowed");
        eq(maxVersion, read(settings, alternate, apps, identity).value("installed.version"), "largest version components");
        String observedMarker = MARKER.replace("schema=1", "schema=2") + "factory_variant_id=17263\n";
        write(alternate, observedMarker);
        MenuInformation.Snapshot installed = read(settings, alternate, apps, identity);
        chk(MenuInformation.enabled(alternate, HMI), "installed observation enables the menu");
        eq("17263", installed.value("identity.factory_variant_id"), "factory variant recorded by installer");
        eq("APUpdateLight -i / Board variant [recorded-at-install]", installed.detail("identity.factory_variant_id"),
                "factory variant provenance");
        for (String invalid : new String[] { observedMarker.replace("17263\n", "\n"),
                observedMarker.replace("17263\n", "EU\n"),
                observedMarker + "factory_variant_id=17264\n" }) {
            write(alternate, invalid);
            chk(!MenuInformation.enabled(alternate, HMI), "invalid observation rejected");
        }

        MenuInformation.Snapshot missing = read(settings, marker, absent, NO_IDENTITY);
        for (String key : MenuInformation.keys()) {
            if (key.startsWith("identity.")) eq(null, missing.value(key), "no identity guessed from installed marker");
        }
        MenuInformation.Snapshot invalid = read(settings, marker, absent,
                new String[] {"DIAG ERROR", "n/a", "DIAG INVALID", "N/A\nH41", "MISSING"});
        for (String key : MenuInformation.keys()) {
            if (key.startsWith("identity.")) eq(null, invalid.value(key), "bad OEM value rejected");
        }
        write(alternate, APPS + "Variant = ZR_BASE4_STD2Nav_EU_VW_AP_example\n");
        eq(null, read(settings, marker, alternate, NO_IDENTITY).value("identity.variant_class"),
                "duplicate apps version field rejected");
        String[] eu0883 = {"MST2_EU_VW_P0883D", "0883", null, null, null};
        eq("17263", read(settings, absent, apps, eu0883).value("identity.software_variant"),
                "EU MU0883 release Variant is separate from factory and installer data");
        String[] mismatched = {"MST2_EU_VW_P0883D", "0879", null, null, HMI};
        eq(null, read(settings, marker, apps, mismatched).value("identity.software_variant"),
                "unknown train/MU pair has no numeric mapping");
        write(alternate, APPS.replace("STD2Plus_EU_VW", "STD2Plus_NAR_VW"));
        eq(null, read(settings, marker, alternate, identity).value("identity.software_variant"),
                "EU train without matching EU applications has no numeric mapping");
        write(alternate, APPS.replace("STD2Plus_EU_VW", "STD2Nav_EU_VW"));
        eq(null, read(settings, marker, alternate, eu0883).value("identity.software_variant"),
                "same train with NAV applications must not claim STD2 Plus Variant");
        System.out.println("MenuInformation host behavior PASS");
    }

    private static MenuInformation.Snapshot read(File settings, File marker, File apps, String[] identity) {
        return MenuInformation.read(settings, marker, apps, identity);
    }

    private static void expectSettingsStatus(File settings, File marker, File apps, String status) {
        MenuInformation.Snapshot snapshot = read(settings, marker, apps, NO_IDENTITY);
        chk(snapshot.diagnostic().startsWith("settings=" + status + " "), "expected " + status + ", got " + snapshot.diagnostic());
        for (String key : MenuInformation.keys()) {
            if (key.startsWith("settings.")) eq(null, snapshot.value(key), "no value from invalid settings for " + key);
        }
        eq("1.0.3", snapshot.value("installed.version"), "settings failure preserves installed facts");
    }

    private static void write(File file, String text) throws Exception {
        Files.write(file.toPath(), text.getBytes(StandardCharsets.US_ASCII));
    }

    private static String readText(File file) throws Exception {
        return new String(Files.readAllBytes(file.toPath()), StandardCharsets.US_ASCII);
    }

    private static void chk(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
    }

    private static void eq(Object expected, Object actual, String message) {
        chk(expected == null ? actual == null : expected.equals(actual), message + ": wanted " + expected + ", got " + actual);
    }
}
