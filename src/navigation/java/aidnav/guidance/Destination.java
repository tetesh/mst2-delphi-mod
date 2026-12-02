package aidnav.guidance;

/** The two independently reported FID 21/22 values and their OEM-scaled wire fields. */
final class Destination {
    static final Destination UNKNOWN = new Destination(-1, -1);

    final int distance;
    final int wholeMinutes;

    private Destination(int formattedDistance, int wholeMinutes) {
        this.distance = formattedDistance;
        this.wholeMinutes = wholeMinutes;
    }

    static Destination encode(int meters, long seconds) {
        int distance = -1;
        if (meters >= 0) {
            // Stock cnv2Distance1Kilometers (unit 1), including its rounded-range cap.
            if (meters < 9950) distance = (meters + 50) / 100;
            else if (meters <= 9999449) distance = (meters + 500) / 1000 * 10;
            else distance = 99990;
        }
        int minutes = seconds >= 0 && seconds < 256 * 3600L ? (int) (seconds / 60) : -1;
        return distance == -1 && minutes == -1 ? UNKNOWN : new Destination(distance, minutes);
    }
}
