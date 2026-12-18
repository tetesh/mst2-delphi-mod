package aidnav.guidance;

/** Boundary checks for metre precision without changing kilometre output. */
public final class NextDistanceTest {
    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }

    private static void metric(int meters, int value, int unit, boolean valid) {
        NextDistance actual = NextDistance.encode(meters, NextDistance.METRIC);
        check(actual.value == value && actual.unit == unit && actual.valid == valid,
                "distance " + meters);
    }

    public static void main(String[] args) throws Exception {
        metric(-1, -1, 255, false);
        metric(0, -1, 255, false);
        metric(1, 0, 0, true);
        metric(4, 0, 0, true);
        metric(5, 100, 0, true);
        metric(24, 200, 0, true);
        metric(25, 300, 0, true);
        metric(89, 900, 0, true);
        metric(90, 900, 0, true);
        metric(94, 900, 0, true);
        metric(95, 1000, 0, true);
        metric(244, 2400, 0, true);
        metric(245, 2500, 0, true);
        metric(249, 2500, 0, true);
        metric(250, 2500, 0, true);
        metric(254, 2500, 0, true);
        metric(255, 2600, 0, true);
        metric(786, 7900, 0, true);
        metric(944, 9400, 0, true);
        metric(945, 9500, 0, true);
        metric(949, 9500, 0, true);

        // Frozen outputs of the previous release, including validity limits.
        metric(950, 10, 1, true);
        metric(1049, 10, 1, true);
        metric(1050, 11, 1, true);
        metric(1200, 12, 1, true);
        metric(1290, 13, 1, true);
        metric(9949, 99, 1, true);
        metric(9950, 100, 1, true);
        metric(10499, 100, 1, true);
        metric(10500, 110, 1, true);
        metric(20499, 200, 1, true);
        metric(20500, -1, 255, false);
        metric(Integer.MAX_VALUE, -1, 255, false);

        int previous = -1;
        for (int meters = 1; meters < 950; ++meters) {
            NextDistance encoded = NextDistance.encode(meters, NextDistance.METRIC);
            int rounded = encoded.value / 10;
            check(encoded.valid && encoded.unit == 0 && encoded.value % 100 == 0,
                    "10 metre step");
            check(rounded >= previous && Math.abs(rounded - meters) <= 5,
                    "monotonic nearest step");
            previous = rounded;
        }
        check(NextDistance.encode(249, 0).sameAs(NextDistance.encode(254, 0)),
                "same displayed step suppresses duplicate publication");
        check(!NextDistance.encode(254, 0).sameAs(NextDistance.encode(255, 0)),
                "crossing the half step changes publication");
        System.out.println("NEXT_DISTANCE_PASS metres=949 kilometre-boundaries=12");
    }
}
