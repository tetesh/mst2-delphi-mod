package aidnav.guidance;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.util.zip.CRC32;

/** One boot-bound AGD2 ring consumer. File reads and CRC execute on its worker. */
public final class GuidanceFileInput implements Runnable {
    private static final int SLOTS = 8, HEADER = 44;
    private static final int STRIDE = HEADER + GuidanceIngress.MAX_BODY + 4;
    private static final int MAGIC = 0x41474432;
    private static final long POLL_MS = 50;
    private final File directory, bootReceipt;
    private final Thread thread;
    private final byte[] receipt = new byte[17];
    private final byte[] before = new byte[HEADER], after = new byte[HEADER];
    private final CRC32 check = new CRC32();
    private static final long LIVE_MS = 3000;
    private volatile Live live;
    private volatile boolean stopped;
    private long boot, serial, generation;
    private int channel;

    public static GuidanceFileInput configured() {
        try {
            String location = System.getProperty("aidnav.companionGuidanceDir");
            if (location != null && location.length() == 0) return null;
            File directory = new File(location == null ? "/dev/shmem" : location);
            GuidanceFileInput input = new GuidanceFileInput(
                    directory, new File(directory, "aa-permanent-boot.identity"));
            input.thread.start();
            return input;
        } catch (RuntimeException unavailable) {
            return null;
        }
    }

    private GuidanceFileInput(File directory, File bootReceipt) {
        this.directory = directory;
        this.bootReceipt = bootReceipt;
        thread = new Thread(this, "AA guidance input");
        thread.setDaemon(true);
    }

    public void close() {
        stopped = true;
        live = null;
        try { thread.interrupt(); } catch (SecurityException ignored) {}
    }

    /** First observed heartbeat of the current uninterrupted lease, or zero when unavailable. */
    public long continuitySince(long generation, long opened, long now) {
        Live current = live;
        if (stopped || current == null || !current.open || current.generation != generation ||
                generation <= 0 || current.opened != opened) return 0;
        long evidence = current.heartbeat <= now ? current.heartbeat : current.previous;
        if (evidence <= 0 || evidence > now || now - evidence >= LIVE_MS) return 0;
        return current.heartbeat <= now ? current.continuousSince : current.previousContinuousSince;
    }

    public long observedOpen(long now) {
        Live current = live;
        return !stopped && current != null && current.opened <= now ? current.opened : 0;
    }

    private static final class Live {
        final long generation, opened, heartbeat, previous, continuousSince, previousContinuousSince;
        final boolean open;
        Live(long generation, long opened, long heartbeat, Live previous, boolean open) {
            this.generation = generation;
            this.opened = opened;
            this.heartbeat = heartbeat;
            this.previous = previous == null ? 0 : previous.heartbeat;
            this.previousContinuousSince = previous == null ? 0 : previous.continuousSince;
            this.continuousSince = previous != null && heartbeat - previous.heartbeat < LIVE_MS
                    ? previous.continuousSince : heartbeat;
            this.open = open;
        }
    }

    public void run() {
        while (!stopped) {
            try {
                poll();
            } catch (IOException pending) {
                // The owner expires the original timestamps, even if the producer is unavailable.
            } catch (SecurityException denied) {
                return;
            }
            try {
                Thread.sleep(POLL_MS);
            } catch (InterruptedException interrupted) {
                return;
            }
        }
    }

    private void poll() throws IOException {
        FileInputStream token = new FileInputStream(bootReceipt);
        try {
            for (int i = 0; i < receipt.length; ++i) {
                int c = token.read();
                if (c < 0) return;
                receipt[i] = (byte)c;
            }
            if (receipt[16] != '\n' || token.read() != -1) return;
        } finally {
            token.close();
        }
        long selectedBoot = 0;
        StringBuffer name = new StringBuffer("aa-companion-guidance-");
        for (int i = 0; i < 16; ++i) {
            int c = receipt[i];
            int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digit < 0) return;
            selectedBoot = (selectedBoot << 4) | digit;
            name.append((char)c);
        }
        if (selectedBoot == 0) return;
        if (boot != 0 && boot != selectedBoot) {
            if (generation > 0) GuidanceIngress.offer(generation, channel, GuidanceIngress.CLOSE, null);
            stopped = true;
            live = null;
            return;
        }
        boot = selectedBoot;
        String base = name.toString();
        applyAnchor(new File(directory, base + ".anchor"));
        readLive(new File(directory, base + ".live"));
        RandomAccessFile file = new RandomAccessFile(new File(directory, base + ".bin"), "r");
        try {
            if (file.length() != SLOTS * STRIDE) return;
            Record[] records = new Record[SLOTS];
            for (int i = 0; i < SLOTS; ++i) records[i] = readRecord(file, i);
            for (int i = 0; i < SLOTS && !stopped; ++i) {
                Record next = null;
                for (int j = 0; j < SLOTS; ++j) {
                    Record r = records[j];
                    if (r != null && r.serial > serial && (next == null || r.serial < next.serial))
                        next = r;
                }
                if (next == null) return;
                if (next.serial != serial + 1 && generation > 0)
                    GuidanceIngress.offer(generation, channel, GuidanceIngress.GAP, null);
                apply(next);
            }
        } finally {
            file.close();
        }
    }

    private void readLive(File path) {
        byte[] record = new byte[40];
        try {
            DataInputStream input = new DataInputStream(new FileInputStream(path));
            try {
                input.readFully(record);
                if (input.read() != -1) return;
            } finally { input.close(); }
        } catch (IOException unavailable) { return; }
        long magic = u32(record, 0);
        if (stopped || magic != 0x41414c31L && magic != 0x41414c30L || u64(record, 4) != boot) return;
        boolean open = magic == 0x41414c31L;
        check.reset();
        check.update(record, 0, 36);
        if (u32(record, 36) != check.getValue()) return;
        long observed = u64(record, 12), opened = u64(record, 20), heartbeat = u64(record, 28);
        if (observed <= 0 || opened <= 0 || heartbeat < opened) return;
        Live prior = live;
        if (prior == null || heartbeat >= prior.heartbeat &&
                (observed > prior.generation && opened >= prior.opened || observed == prior.generation &&
                 opened == prior.opened && prior.open && (!open || heartbeat > prior.heartbeat))) {
            Live previous = prior != null && prior.open && open && observed == prior.generation
                    ? prior : null;
            live = new Live(observed, opened, heartbeat, previous, open);
        }
    }

    private void applyAnchor(File path) throws IOException {
        RandomAccessFile anchor;
        try {
            anchor = new RandomAccessFile(path, "r");
        } catch (FileNotFoundException pending) {
            return; // The ring also carries original OPEN/CLOSE.
        }
        try {
            if (anchor.length() != HEADER + 4 || stopped) return;
            Record r = readRecord(anchor, -1);
            if (r == null) return;
            if (r.kind == GuidanceIngress.CLOSE && generation > 0 && r.generation > generation)
                GuidanceIngress.offer(generation, channel, GuidanceIngress.CLOSE, null);
            apply(r);
        } finally {
            anchor.close();
        }
    }

    private void apply(Record next) {
        serial = next.serial;
        boolean accepted = GuidanceIngress.offerAt(next.generation, next.channel, next.kind, next.payload, next.at);
        if (GuidanceIngress.isOpen(next.kind) && (accepted ||
                GuidanceIngress.sameOpen(next.generation, next.channel, next.at))) {
            generation = next.generation;
            channel = next.channel;
        }
    }

    private Record readRecord(RandomAccessFile file, int slot) throws IOException {
        int offset = slot < 0 ? 0 : slot * STRIDE;
        file.seek(offset);
        file.readFully(before);
        if (u32(before, 0) != MAGIC || u64(before, 4) != boot) return null;
        long generation = u64(before, 12), number = u64(before, 20), at = u64(before, 28);
        int wire = u16(before, 36), kind = u16(before, 38);
        long length = u32(before, 40);
        if (generation <= 0 || number <= serial || at <= 0 || wire < 1 || wire > 255 ||
                length > GuidanceIngress.MAX_BODY || !validKind(kind, length)) return null;
        if (slot < 0 ? !GuidanceIngress.isOpen(kind) && kind != GuidanceIngress.CLOSE
                     : slot != (number - 1) % SLOTS) return null;
        byte[] payload = new byte[(int)length];
        file.readFully(payload);
        int crc = file.readInt();
        file.seek(offset);
        file.readFully(after);
        for (int i = 0; i < HEADER; ++i)
            if (before[i] != after[i]) return null;
        check.reset();
        check.update(before, 0, before.length);
        check.update(payload, 0, payload.length);
        return crc == (int)check.getValue() ? new Record(generation, number, at, wire, kind, payload) : null;
    }

    private static boolean validKind(int kind, long length) {
        return kind >= GuidanceIngress.OPEN && kind <= GuidanceIngress.OPEN_MODERN && length == 0 ||
               kind >= GuidanceIngress.STATUS && kind <= GuidanceIngress.POSITION;
    }

    private static int u16(byte[] b, int i) {
        return (b[i] & 255) << 8 | b[i + 1] & 255;
    }

    private static long u32(byte[] b, int i) {
        return (long)u16(b, i) << 16 | u16(b, i + 2);
    }

    private static long u64(byte[] b, int i) {
        return u32(b, i) << 32 | u32(b, i + 4);
    }

    private static final class Record {
        final long generation, serial, at;
        final int channel, kind;
        final byte[] payload;

        Record(long generation, long serial, long at, int channel, int kind, byte[] payload) {
            this.generation = generation;
            this.serial = serial;
            this.at = at;
            this.channel = channel;
            this.kind = kind;
            this.payload = payload;
        }
    }
}
