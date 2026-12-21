package de.vw.mib.modmenu;

import java.io.File;
import java.io.IOException;
import java.util.Hashtable;

/** One settings draft. The installed transaction helper is the sole persistent writer. */
final class MenuSettings {
    static final String IDLE = "idle";
    static final String CHECKING = "checking";
    static final String SAVING = "saving";
    static final String STOPPING = "stopping";
    static final String APPLYING = "applying";
    static final String RESTARTING = "restarting";
    static final String STAGED = "staged";
    static final String APPLIED_PENDING = "applied-pending";
    static final String RESTART_REQUESTED = "restart-requested";
    static final String MANUAL = "manual";
    static final String RECOVERY = "recovery";
    static final String ERROR = "error";
    private static final String ENGINE = "/extbin/apps/mst2-menu-bank/installer-engine";
    private static final String ACTIVE_PROFILE = "settings.active_video_profile";
    private static final String YANDEX = "settings.carplay.aid-10.yandex_preset";
    private static final String[] PATCH_FIELDS = {"safe_area_left", "safe_area_right",
            "safe_area_top", "safe_area_bottom"};
    private static final String[] YANDEX_VALUES = {"490", "260", "38", "40"};
    private static final String[] CP10_DEFAULTS = {"0", "0", "38", "40"};
    private static final String[] CP12_DEFAULTS = {"true", "127", "127", "52", "82",
            "map-only", "topAligned", "false"};
    private static final int[] AA_WRITE_ORDER = {5, 6, 1, 2, 3, 4, 0};
    private static final int[] CP_WRITE_ORDER = {5, 6, 7, 1, 2, 3, 4, 0};
    private String before;
    private final boolean editable;
    private final Runner runner;
    private final ApplyRequest application;
    private final ProjectionReader projectionReader;
    private final Hashtable original = new Hashtable();
    private final Hashtable draft = new Hashtable();
    private final Hashtable beforePreset = new Hashtable();
    private String applyState = IDLE;
    private boolean savedAidChange;
    private String error;

    interface Runner {
        int run(String[] arguments) throws IOException, InterruptedException;
    }

    /** A trusted adapter stages a complete draft and applies it with the native hold token. */
    interface ApplyPlan {
        int stage() throws IOException, InterruptedException;
        int apply(String token) throws IOException, InterruptedException;
        int status() throws IOException, InterruptedException;
    }

    interface Progress {
        void phase(String state);
    }

    interface ApplyRequest {
        String execute(ApplyPlan plan, Progress progress, long requestedAt);
    }

    interface ProjectionReader {
        MenuInformation.Snapshot read();
    }

    static MenuSettings open(MenuInformation.Snapshot snapshot) {
        return new MenuSettings(snapshot, new File(ENGINE).isFile(), engineRunner(), MenuReboot.applyRequest(),
                new ProjectionReader() {
                    public MenuInformation.Snapshot read() { return MenuInformation.readProjectionSettings(); }
                });
    }

    static Runner engineRunner() {
        return new Runner() {
            public int run(String[] arguments) throws IOException, InterruptedException {
                String[] command = new String[1 + arguments.length];
                command[0] = ENGINE;
                System.arraycopy(arguments, 0, command, 1, arguments.length);
                Process process = Runtime.getRuntime().exec(command);
                try {
                    process.getOutputStream().close();
                    return process.waitFor();
                } finally {
                    process.getInputStream().close();
                    process.getErrorStream().close();
                }
            }
        };
    }

    MenuSettings(MenuInformation.Snapshot snapshot, boolean helper, Runner runner, ApplyRequest application) {
        this(snapshot, helper, runner, application, null);
    }

    MenuSettings(MenuInformation.Snapshot snapshot, boolean helper, Runner runner, ApplyRequest application,
                 ProjectionReader projectionReader) {
        this.runner = runner;
        this.application = application;
        this.projectionReader = projectionReader;
        editable = helper && snapshot.value("installed.profile") != null;
        load(snapshot);
        if (editable) checkStatus();
    }

    private void load(MenuInformation.Snapshot snapshot) {
        before = snapshot.settingsDocument();
        original.clear();
        String active = snapshot.value(ACTIVE_PROFILE);
        if (active != null) original.put(ACTIVE_PROFILE, active);
        for (int section = 0; section < MenuInformation.SECTIONS.length; ++section) {
            for (int field = 0; field < MenuInformation.fieldCount(section); ++field) {
                String key = key(section, field);
                String value = snapshot.value(key);
                if (value == null && before != null) {
                    if (section == 3) value = CP12_DEFAULTS[field];
                    else if (field == 0) value = "true";
                }
                if (value != null) original.put(key, value);
            }
        }
        copy(original, draft);
    }

    private static String key(int section, int field) {
        return MenuInformation.settingsKey(MenuInformation.SECTIONS[section], MenuInformation.fieldName(section, field));
    }

    private static void copy(Hashtable from, Hashtable to) {
        to.clear();
        java.util.Enumeration keys = from.keys();
        while (keys.hasMoreElements()) {
            Object key = keys.nextElement();
            to.put(key, from.get(key));
        }
    }

    private static String cp10(String field) {
        return MenuInformation.settingsKey("carplay.aid-10", field);
    }

    private static boolean yandex(Hashtable values) {
        for (int i = 0; i < PATCH_FIELDS.length; ++i)
            if (!YANDEX_VALUES[i].equals(values.get(cp10(PATCH_FIELDS[i])))) return false;
        return true;
    }

    synchronized String get(String key) {
        if (key == null) return null;
        if (YANDEX.equals(key)) return yandex(draft) ? "true" : "false";
        return (String)draft.get(key);
    }

    synchronized boolean canEdit(String key) {
        return key != null && editable && before != null && original.containsKey(ACTIVE_PROFILE)
                && !locked() &&
                (draft.containsKey(key) || YANDEX.equals(key));
    }

    synchronized boolean set(String key, String value) {
        if (!canEdit(key) || value == null || value.length() > 24 ||
                value.indexOf('\n') >= 0 || value.indexOf('\r') >= 0) return false;
        Hashtable changed = new Hashtable();
        copy(draft, changed);
        if (YANDEX.equals(key)) {
            if (!"true".equals(value) && !"false".equals(value)) return false;
            boolean enable = "true".equals(value);
            if (enable == yandex(draft)) return true;
            for (int i = 0; i < PATCH_FIELDS.length; ++i) {
                String field = cp10(PATCH_FIELDS[i]);
                if (enable) {
                    beforePreset.put(field, draft.get(field));
                    changed.put(field, YANDEX_VALUES[i]);
                } else {
                    String previous = (String)beforePreset.get(field);
                    changed.put(field, previous == null ? CP10_DEFAULTS[i] : previous);
                }
            }
        } else {
            changed.put(key, value);
            String sceneSuffix = ".scene";
            if (key.endsWith(sceneSuffix) && "map-only-legacy".equals(value)) {
                String section = key.substring(0, key.length() - sceneSuffix.length());
                changed.put(section.concat(".maneuver_layout"), "auto");
                changed.put(section.concat(".show_speed_limit"), "false");
            }
        }
        if (!MenuInformation.validSettingsDocument(document(changed))) {
            error = "ui.settings_invalid";
            return false;
        }
        copy(changed, draft);
        error = null;
        if (ERROR.equals(applyState)) applyState = IDLE;
        return true;
    }

    private static String document(Hashtable values) {
        StringBuffer result = new StringBuffer("active_video_profile=").append(values.get(ACTIVE_PROFILE)).append('\n');
        for (int section = 0; section < MenuInformation.SECTIONS.length; ++section) {
            result.append('\n').append('[').append(MenuInformation.SECTIONS[section]).append("]\n");
            int[] order = section < 2 ? AA_WRITE_ORDER : CP_WRITE_ORDER;
            for (int i = 0; i < order.length; ++i) {
                int field = order[i];
                result.append(MenuInformation.fieldName(section, field)).append('=')
                        .append(values.get(key(section, field))).append('\n');
            }
        }
        return result.toString();
    }

    synchronized boolean isDirty() { return !draft.equals(original); }
    synchronized boolean aidChanged() {
        Object active = original.get(ACTIVE_PROFILE);
        return ("aid-10".equals(active) && "aid-12".equals(draft.get(ACTIVE_PROFILE)))
                || ("aid-12".equals(active) && "aid-10".equals(draft.get(ACTIVE_PROFILE)));
    }
    synchronized String error() { return error; }
    synchronized String applyState() { return applyState; }
    synchronized boolean savedAidChange() { return savedAidChange; }
    synchronized String installedProfile() { return (String)original.get(ACTIVE_PROFILE); }

    synchronized boolean busy() {
        return CHECKING.equals(applyState) || SAVING.equals(applyState) || STOPPING.equals(applyState)
                || APPLYING.equals(applyState) || RESTARTING.equals(applyState);
    }

    synchronized boolean locked() {
        return !IDLE.equals(applyState) && !ERROR.equals(applyState);
    }

    synchronized void discard() {
        if (locked()) return;
        copy(original, draft);
        beforePreset.clear();
        error = null;
        applyState = IDLE;
    }

    synchronized boolean requestApply() {
        if (!canEdit(ACTIVE_PROFILE) || !isDirty()) return false;
        final String proposed = document(draft);
        if (!MenuInformation.validSettingsDocument(proposed)) {
            error = "ui.settings_invalid";
            return false;
        }
        final String expected = before;
        final long started = System.currentTimeMillis();
        final ApplyPlan plan = new ApplyPlan() {
            public int stage() throws IOException, InterruptedException {
                return runner.run(new String[] {"--menu-configure", expected, proposed});
            }
            public int apply(String token) throws IOException, InterruptedException {
                return runner.run(new String[] {"--menu-reboot-apply", "1", token});
            }
            public int status() throws IOException, InterruptedException { return rawStatus(); }
        };
        final Progress progress = new Progress() {
            public void phase(String state) { setPhase(state); }
        };
        error = null;
        return startWorker(SAVING, new Runnable() {
            public void run() {
                String terminal = RECOVERY;
                try {
                    terminal = application.execute(plan, progress, started);
                } catch (RuntimeException failure) {
                    MenuDiagnostics.failure("MENU_APPLY_FAILED", failure);
                } catch (LinkageError failure) {
                    MenuDiagnostics.failure("MENU_APPLY_FAILED", failure);
                }
                finishApply(terminal);
            }
        });
    }

    private void checkStatus() {
        startWorker(CHECKING, new Runnable() {
            public void run() {
                String state = RECOVERY;
                MenuInformation.Snapshot verified = null;
                try {
                    state = verifiedState(rawStatus());
                    if ((IDLE.equals(state) || APPLIED_PENDING.equals(state)) && projectionReader != null) {
                        verified = projectionReader.read();
                    }
                } catch (IOException unavailable) {
                    MenuDiagnostics.failure("MENU_STATUS_FAILED", unavailable);
                } catch (InterruptedException interrupted) {
                    Thread.currentThread().interrupt();
                } catch (RuntimeException unavailable) {
                    state = RECOVERY;
                    MenuDiagnostics.failure("MENU_STATUS_FAILED", unavailable);
                } catch (LinkageError unavailable) {
                    state = RECOVERY;
                    MenuDiagnostics.failure("MENU_STATUS_FAILED", unavailable);
                }
                finishStatus(state, verified);
            }
        });
    }

    private int rawStatus() throws IOException, InterruptedException {
        return runner.run(new String[] {"--menu-status"});
    }

    static String verifiedState(int status) {
        if (status == 0) return IDLE;
        if (status == 10) return STAGED;
        if (status == 12) return APPLIED_PENDING;
        return RECOVERY;
    }

    private synchronized boolean startWorker(String state, Runnable work) {
        applyState = state;
        try {
            new Thread(work, "mst2-menu-settings").start();
            return true;
        } catch (SecurityException unavailable) {
            finishApply(ERROR);
            return false;
        }
    }

    private synchronized void setPhase(String state) { applyState = state; }

    private synchronized void finishStatus(String state, MenuInformation.Snapshot verified) {
        if (verified != null) load(verified);
        applyState = state;
    }

    private synchronized void finishApply(String state) {
        if (RESTART_REQUESTED.equals(state) || MANUAL.equals(state)) {
            savedAidChange = aidChanged();
            copy(draft, original);
        } else if (IDLE.equals(state)) {
            copy(draft, original);
        }
        error = ERROR.equals(state) ? "ui.settings_apply_error" : null;
        applyState = state;
    }
}
