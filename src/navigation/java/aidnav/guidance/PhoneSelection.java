package aidnav.guidance;

/** CPB2 heartbeat of a secure CarPlay session and its confirmed iAP2 route link. */
final class PhoneSelection {
    static final int SIZE = 100, NONE = 0, AA = 1, CARPLAY = 2;
    private static final long LEASE_MS = 3000;
    final long boot, receiverPid, receiverStart, session, openedAt, serial, publishedAt;
    final long routePid, routeStart, routeGeneration, routeOpened, routeAt;
    final boolean live;

    private PhoneSelection(byte[] bytes) {
        boot = CarPlayRoute.u64(bytes, 8);
        publishedAt = CarPlayRoute.u64(bytes, 16);
        receiverStart = CarPlayRoute.u64(bytes, 24);
        session = CarPlayRoute.u64(bytes, 32);
        openedAt = CarPlayRoute.u64(bytes, 40);
        routeStart = CarPlayRoute.u64(bytes, 48);
        routeGeneration = CarPlayRoute.u64(bytes, 56);
        routeOpened = CarPlayRoute.u64(bytes, 64);
        receiverPid = CarPlayRoute.u32(bytes, 72);
        routePid = CarPlayRoute.u32(bytes, 76);
        serial = CarPlayRoute.u32(bytes, 80);
        live = (CarPlayRoute.u32(bytes, 84) & 1) != 0;
        routeAt = CarPlayRoute.u64(bytes, 88);
    }

    static PhoneSelection decode(byte[] bytes, long boot) {
        if (bytes.length != SIZE || CarPlayRoute.u32(bytes, 0) != 0x43504232L ||
                CarPlayRoute.u32(bytes, 4) != SIZE || boot == 0 || CarPlayRoute.u64(bytes, 8) != boot ||
                !CarPlayRoute.crcValid(bytes)) return null;
        PhoneSelection v = new PhoneSelection(bytes);
        long flags = CarPlayRoute.u32(bytes, 84);
        boolean bound = (flags & 2) != 0;
        if (v.receiverPid == 0 || v.receiverStart <= 0 || v.session <= 0 || v.serial == 0 ||
                v.openedAt <= 0 || v.publishedAt < v.openedAt || (flags & ~3L) != 0 ||
                bound && (!v.live || v.routePid == 0 || v.routeStart <= 0 || v.routeGeneration <= 0 ||
                          v.routeOpened <= 0 || v.routeAt < v.routeOpened || !v.routeFresh(v.publishedAt)) ||
                !bound && (v.routePid | v.routeStart | v.routeGeneration | v.routeOpened | v.routeAt) != 0)
            return null;
        return v;
    }

    boolean fresh(long now) {
        return now >= publishedAt && now - publishedAt < LEASE_MS;
    }

    private boolean routeFresh(long now) {
        return routeAt > 0 && now >= routeAt && now - routeAt < LEASE_MS;
    }

    boolean sameContext(PhoneSelection v) {
        return v != null && boot == v.boot &&
                receiverPid == v.receiverPid && receiverStart == v.receiverStart &&
                session == v.session && openedAt == v.openedAt && live == v.live &&
                routePid == v.routePid && routeStart == v.routeStart &&
                routeGeneration == v.routeGeneration && routeOpened == v.routeOpened;
    }

    boolean supersedes(PhoneSelection last) {
        if (last == null) return true;
        if (receiverStart != last.receiverStart || receiverPid != last.receiverPid)
            return openedAt > last.openedAt && publishedAt > last.publishedAt;
        if (serial <= last.serial || publishedAt < last.publishedAt || session < last.session)
            return false;
        if (session != last.session) return openedAt >= last.openedAt;
        return openedAt == last.openedAt && (!live || last.live);
    }

    boolean matches(CarPlayRoute route, long now) {
        return route != null && routePid != 0 && live && fresh(now) && routeFresh(now) && boot == route.boot &&
                routePid == route.pid && routeStart == route.processStart &&
                routeGeneration == route.generation && routeOpened == route.openedAt;
    }
}
