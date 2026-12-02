package aidnav.guidance;

/** Pure MU0879 next-maneuver unit conversion and display validity. */
final class NextDistance {
    static final int METRIC = 0;
    static final int IMPERIAL = 1;
    static final NextDistance INVALID = new NextDistance(-1, 255);

    final int value;
    final int unit;
    final boolean valid;

    private NextDistance(int value, int unit) {
        this.value = value;
        this.unit = unit;
        valid = unit != 255;
    }

    static NextDistance encode(int meters, int configuredUnit) {
        if (meters <= 0) return INVALID;
        if (configuredUnit == IMPERIAL) {
            int miles = imperial(meters);
            return miles <= 125 ? new NextDistance(miles, 4) : INVALID;
        }
        int value = metric(meters);
        if (meters < 950) return new NextDistance(value, 0);
        return value <= 200 ? new NextDistance(value, 1) : INVALID;
    }

    private static int metric(int meters) {
        if (meters < 90) return (meters + 10) / 20 * 200;
        if (meters < 950) return (meters + 50) / 100 * 1000;
        if (meters < 9950) return (meters + 50) / 100;
        if (meters <= 9999449) return (meters + 500) / 1000 * 10;
        return 99990;
    }

    private static int imperial(int meters) {
        double miles = meters * 6.213711875E-4;
        if (miles > 9999.0) return 99990;
        if (miles < 0.05) return 1;
        miles += 0.05;
        return miles >= 10.0 ? (int) (miles + 0.45) * 10 : (int) (miles * 10.0);
    }

    boolean sameAs(NextDistance other) {
        return value == other.value && unit == other.unit;
    }
}
