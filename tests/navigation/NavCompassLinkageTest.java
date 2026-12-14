package aidnav;

import java.io.File;
import java.net.URL;
import java.net.URLClassLoader;

/** Runs the exact built overlay in a fresh loader with optional OEM classes hidden. */
public final class NavCompassLinkageTest {
    private static final String API = "de.vw.mib.bap.mqbab2.common.api.";
    private static final String[] BLOCKED_CLASSES = {
        API + "APIFactory",
        API + "APIFactoryInterface",
        API + "car.CarService",
        "de.vw.mib.format.FixFormat",
        "de.vw.mib.bap.mqbab2.generated.navsd.serializer.CompassInfo_Status",
    };

    private static final class FilterLoader extends URLClassLoader {
        final String blocked;
        int deniedLoads;

        FilterLoader(URL[] urls, String blocked) {
            super(urls, null);
            this.blocked = blocked;
        }

        protected Class<?> loadClass(String name, boolean resolve) throws ClassNotFoundException {
            if (name.equals(blocked)) {
                ++deniedLoads;
                throw new ClassNotFoundException(name);
            }
            return super.loadClass(name, resolve);
        }
    }

    private static void run(URL[] urls, File root, String profile, String label, String blocked) throws Exception {
        File scenario = new File(root, label);
        try (FilterLoader loader = new FilterLoader(urls, blocked)) {
            Class<?> fixture = Class.forName("aidnav.NavCompassProfileTest", true, loader);
            fixture.getMethod("runLinkageCase", String[].class).invoke(null, (Object) new String[] {
                scenario.getPath(), profile, label,
            });
            boolean expectDeniedLoad = profile.equals("enabled") && !blocked.isEmpty();
            if ((loader.deniedLoads > 0) != expectDeniedLoad)
                throw new AssertionError("Unexpected optional class loading in " + profile + " / " + label);
            System.out.println("PASS " + profile + " / " + label + " / denied loads: " + loader.deniedLoads);
        }
    }

    public static void main(String[] args) throws Exception {
        // args: scenario output, enabled|disabled, compiled tests, target JAR, OEM API, jdsi, dsiifc.
        File root = new File(args[0]);
        if (!root.mkdir()) throw new IllegalArgumentException("Expected a new scenario output directory");
        URL[] urls = new URL[args.length - 2];
        for (int i = 0; i < urls.length; ++i) urls[i] = new File(args[i + 2]).toURI().toURL();
        run(urls, root, args[1], "control", "");
        for (String blocked : BLOCKED_CLASSES)
            run(urls, root, args[1], blocked.substring(blocked.lastIndexOf('.') + 1), blocked);
        run(urls, root, args[1], "publication_linkage", "");
    }
}
