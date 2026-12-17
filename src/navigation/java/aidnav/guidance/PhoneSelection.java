package aidnav.guidance;

/** CPS1 publication of the Most controller's current selected input and route-link binding. */
final class PhoneSelection {
    static final int SIZE = 104, NONE = 0, AA = 1, CARPLAY = 2;
    final long boot, controllerPid, controllerStart, mostGeneration, serial, publishedAt;
    final long videoPid, videoStart, videoGeneration, routePid, routeStart, routeGeneration, routeOpened;
    final int source;

    private PhoneSelection(byte[] bytes) {
        boot = CarPlayRoute.u64(bytes, 8);
        controllerPid = CarPlayRoute.u32(bytes, 16);
        source = (int)CarPlayRoute.u32(bytes, 20);
        controllerStart = CarPlayRoute.u64(bytes, 24);
        mostGeneration = CarPlayRoute.u32(bytes, 32);
        videoPid = CarPlayRoute.u32(bytes, 36);
        videoStart = CarPlayRoute.u64(bytes, 40);
        videoGeneration = CarPlayRoute.u32(bytes, 48);
        serial = CarPlayRoute.u32(bytes, 52);
        publishedAt = CarPlayRoute.u64(bytes, 56);
        routePid = CarPlayRoute.u32(bytes, 68);
        routeStart = CarPlayRoute.u64(bytes, 72);
        routeGeneration = CarPlayRoute.u64(bytes, 80);
        routeOpened = CarPlayRoute.u64(bytes, 88);
    }

    static PhoneSelection decode(byte[] bytes, long boot) {
        if (bytes.length != SIZE || CarPlayRoute.u32(bytes, 0) != 0x43505331L ||
                CarPlayRoute.u32(bytes, 4) != SIZE || boot == 0 || CarPlayRoute.u64(bytes, 8) != boot ||
                CarPlayRoute.u32(bytes, 96) != 0 || !CarPlayRoute.crcValid(bytes)) return null;
        PhoneSelection v = new PhoneSelection(bytes);
        long flags = CarPlayRoute.u32(bytes, 64);
        boolean noVideo = (v.videoPid | v.videoStart | v.videoGeneration) == 0;
        boolean noBinding = (v.routePid | v.routeStart | v.routeGeneration | v.routeOpened) == 0;
        // Process start stamps identify processes. Only publication and link open use the lease clock.
        if (v.controllerPid == 0 || v.controllerStart <= 0 || v.serial == 0 || v.publishedAt <= 0 ||
                v.source < NONE || v.source > CARPLAY ||
                flags != (v.source == NONE ? 0 : 1) || v.source != NONE && v.mostGeneration == 0 ||
                v.source != CARPLAY && (!noVideo || !noBinding) ||
                v.source == CARPLAY && (v.videoPid == 0 || v.videoStart <= 0 || v.videoGeneration == 0) ||
                !noBinding && (v.routePid == 0 || v.routeStart <= 0 || v.routeGeneration <= 0 ||
                       v.routeOpened <= 0 || v.routeOpened > v.publishedAt)) return null;
        return v;
    }

    boolean fresh(long now) {
        return now >= publishedAt && now - publishedAt < 3000;
    }

    boolean sameContext(PhoneSelection v) {
        return v != null && boot == v.boot &&
                controllerPid == v.controllerPid && controllerStart == v.controllerStart &&
                mostGeneration == v.mostGeneration && source == v.source &&
                videoPid == v.videoPid && videoStart == v.videoStart && videoGeneration == v.videoGeneration &&
                routePid == v.routePid && routeStart == v.routeStart && routeGeneration == v.routeGeneration &&
                routeOpened == v.routeOpened;
    }

    boolean matches(CarPlayRoute route) {
        return route != null && source == CARPLAY && routePid != 0 && boot == route.boot &&
                routePid == route.pid && routeStart == route.processStart &&
                routeGeneration == route.generation && routeOpened == route.openedAt;
    }
}
