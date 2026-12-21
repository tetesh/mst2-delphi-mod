package de.vw.mib.modmenu;

import java.util.HashSet;

final class MenuDiagnostics {
    private static final HashSet loggedFailures = new HashSet();

    private MenuDiagnostics() {}

    static void log(String event) {
        log(event, null);
    }

    static void log(String event, String detail) {
        StringBuffer message = new StringBuffer("MST2-NATIVE-MODMENU: ").append(event);
        if (detail != null) {
            message.append(' ').append(detail);
        }
        System.out.println(message.toString());
    }

    static synchronized void failure(String event, Throwable error) {
        if (loggedFailures.add(event)) {
            log(event, error.getClass().getName());
        }
    }
}
