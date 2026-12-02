package aidnav.guidance;

/** Bounded handoff from a verified, ordered native producer to the existing HMI timer. */
public final class GuidanceIngress {
    public static final int OPEN = 1, CLOSE = 2, GAP = 3;
    public static final int STATUS = 0x8003, TURN = 0x8004, DISTANCE = 0x8005;
    public static final int MAX_BODY = 8192;
    private static final int LIMIT = 8;
    private static final Packet[] queued = new Packet[LIMIT];
    private static long generation, openedAt = -1, lastReceivedAt = -1;
    private static int channel, size;
    private static boolean open, gap;

    private GuidanceIngress() {}

    public static final class Packet {
        public final int kind;
        public final byte[] body;
        public final long at;

        private Packet(int kind, byte[] body, long at) {
            this.kind = kind;
            this.body = body;
            this.at = at;
        }
    }

    public static final class Batch {
        public final long generation, openedAt;
        public final int channel;
        public final boolean open, gap;
        public final Packet[] packets;

        private Batch(Packet[] packets) {
            this.generation = GuidanceIngress.generation;
            this.openedAt = GuidanceIngress.openedAt;
            this.channel = GuidanceIngress.channel;
            this.open = GuidanceIngress.open;
            this.gap = GuidanceIngress.gap;
            this.packets = packets;
        }
    }

    /** For a direct, already ordered handoff. Prefer offerAt after any intermediate queue. */
    public static boolean offer(long generation, int channel, int kind, byte[] payload) {
        return offerAt(generation, channel, kind, payload, -1);
    }

    /** Timestamp is CLOCK_MONOTONIC milliseconds in the same boot as the owner clock. */
    public static synchronized boolean offerAt(long next, int wire, int kind, byte[] body, long at) {
        if (next <= 0 || wire < 1 || wire > 255 || at < -1) return false;
        boolean control = kind == OPEN || kind == CLOSE || kind == GAP;
        if (control && body != null && body.length != 0) return false;
        if (kind == OPEN) {
            if (next <= generation) return false;
            clearPackets();
            generation = next;
            channel = wire;
            openedAt = lastReceivedAt = at;
            open = true;
            gap = false;
            return true;
        }
        if (!open || next != generation || wire != channel) return false;
        if (kind == CLOSE) {
            clearPackets();
            open = false;
            gap = false;
            return true;
        }
        if (kind == GAP) {
            markGap();
            return true;
        }
        if (kind < STATUS || kind > DISTANCE) return false;
        if (body == null || body.length > MAX_BODY || size == LIMIT ||
                at >= 0 && at < lastReceivedAt) {
            markGap();
            return false;
        }
        if (at >= 0) lastReceivedAt = at;
        byte[] copy = new byte[body.length];
        System.arraycopy(body, 0, copy, 0, body.length);
        queued[size++] = new Packet(kind, copy, at);
        return true;
    }

    private static void clearPackets() {
        for (int i = 0; i < size; ++i) queued[i] = null;
        size = 0;
    }

    private static void markGap() {
        clearPackets();
        gap = true;
    }

    /** Called only on the single current NavSD owner thread. */
    public static synchronized Batch drain() {
        Packet[] packets = new Packet[size];
        System.arraycopy(queued, 0, packets, 0, size);
        Batch batch = new Batch(packets);
        clearPackets();
        gap = false;
        return batch;
    }

    /** Revokes active publication immediately upon replacement, loss or an input gap. */
    public static synchronized boolean current(long observed, boolean active) {
        return generation == observed && (!active || open && !gap);
    }
}
