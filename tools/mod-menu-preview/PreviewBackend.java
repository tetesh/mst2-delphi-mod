package de.vw.mib.modmenu;

import java.io.File;
import java.io.IOException;

/** Ephemeral projection settings for the historical graphical stand. */
public final class PreviewBackend {
    private static final File SETTINGS = new File("/ifs2/modmenu-preview-settings.conf");
    private static final File MARKER = new File("/ifs2/modmenu-preview-marker.conf");
    private static final File VERSION = new File("/ifs2/modmenu-preview-version.txt");
    private static final File RUSSIAN = new File("/ifs2/modmenu-preview-russian");
    private static String settingsDocument;

    private PreviewBackend() {}

    static boolean ready() {
        return SETTINGS.isFile() && MARKER.isFile();
    }

    static String menuLocale(String locale) {
        String selection = RUSSIAN.isFile() ? "ru_RU" : locale;
        MenuDiagnostics.log("PREVIEW_MENU_LOCALE", String.valueOf(selection));
        return selection;
    }

    static synchronized MenuInformation.Snapshot read() {
        MenuInformation.Snapshot snapshot = MenuInformation.read(SETTINGS, MARKER, VERSION,
                new String[] {null, null, null, null, "H29.319.58-201801301818", "1"});
        if (settingsDocument == null) {
            settingsDocument = snapshot.settingsDocument();
        }
        return snapshot;
    }

    static MenuSettings open(MenuInformation.Snapshot snapshot) {
        return new MenuSettings(snapshot, true, new MenuSettings.Runner() {
            private String staged;

            public int run(String[] arguments) throws IOException {
                if (arguments.length == 1 && "--menu-status".equals(arguments[0])) {
                    return staged == null ? 0 : 10;
                }
                if (arguments.length != 3) throw new IOException("unsupported preview operation");
                if ("--menu-configure".equals(arguments[0])) {
                    synchronized (PreviewBackend.class) {
                        if (!arguments[1].equals(settingsDocument) || staged != null
                                || !MenuInformation.validSettingsDocument(arguments[2])) return 1;
                    }
                    staged = arguments[2];
                    return 0;
                }
                if ("--menu-reboot-apply".equals(arguments[0]) && staged != null) {
                    staged = null;
                    MenuDiagnostics.log("PREVIEW_APPLY", "simulated in guest memory");
                    return 12;
                }
                throw new IOException("unsupported preview operation");
            }
        }, new MenuSettings.ApplyRequest() {
            public String execute(MenuSettings.ApplyPlan plan, MenuSettings.Progress progress, long requestedAt) {
                try {
                    if (plan.stage() != 0) return MenuSettings.ERROR;
                    progress.phase(MenuSettings.APPLYING);
                    return plan.apply("preview") == 12 ? MenuSettings.MANUAL : MenuSettings.RECOVERY;
                } catch (IOException error) {
                    return MenuSettings.ERROR;
                } catch (InterruptedException interrupted) {
                    Thread.currentThread().interrupt();
                    return MenuSettings.ERROR;
                }
            }
        });
    }

    public static void poll() {
        MenuBootstrap.start();
    }
}
