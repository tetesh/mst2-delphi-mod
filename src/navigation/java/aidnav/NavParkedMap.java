package aidnav;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.util.zip.CRC32;

/** Explicit reselection after a clean opt-out. Only the normal MAP slot can request presentation. */
final class NavParkedMap {
    private static final long AGE_MS = 1500;
    private static final long MAX_REVISION = 0xffffffffL;
    private static final long PARK = 0x41504b31L; // APK1
    private static final long ACK = 0x41504131L;  // APA1
    private static final long INTENT = 0x41504931L; // API1
    private final File park, ack, intent;
    private final long nonce;
    private long revision, parkedLeg, acknowledgedToken, usedParkedLeg;
    private boolean wanted, queued, reselected;
    private int ioFailures;

    NavParkedMap(File directory, String prefix, long nonce) {
        this.nonce = nonce;
        park = slot(directory, prefix, "park.bin");
        ack = slot(directory, prefix, "park-ack.bin");
        intent = slot(directory, prefix, "park-intent.bin");
    }

    private static File slot(File directory, String prefix, String name) {
        return new File(directory, new StringBuffer(prefix).append(name).toString());
    }

    synchronized boolean request() {
        if (wanted) {
            reselected = parkedLeg != 0;
            return true;
        }
        if (revision >= MAX_REVISION - 1) return false;
        revision++;
        parkedLeg = 0;
        acknowledgedToken = 0;
        wanted = true;
        queued = false;
        reselected = false;
        return true;
    }

    synchronized void withdraw() {
        if (!wanted) return;
        wanted = false;
        queued = false;
        reselected = false;
        acknowledgedToken = 0;
        if (revision < MAX_REVISION) revision++;
    }

    synchronized boolean awaiting() { return wanted && !queued; }

    synchronized boolean hasRequest() { return wanted; }

    synchronized boolean readyForMap(long token) {
        return wanted && !queued && token != 0 && token == acknowledgedToken;
    }

    synchronized boolean queuedFor(long token) {
        return queued && token != 0 && token == acknowledgedToken;
    }

    synchronized boolean bound() { return wanted && parkedLeg != 0; }

    synchronized void queued(long token) {
        if (readyForMap(token)) queued = true;
    }

    synchronized void lostSource(long token) {
        if (queued && token != acknowledgedToken) withdraw();
    }

    synchronized String diagnostic() {
        return new StringBuffer(" parkMap[rev=").append(revision).append(" leg=").append(parkedLeg)
                .append(" ackToken=").append(acknowledgedToken).append(" wanted=").append(wanted)
                .append(" queued=").append(queued).append(" io=").append(ioFailures).append(']').toString();
    }

    /** Called on the RAM output worker; never hold a monitor across file I/O. */
    void publish(long token, long sampleAt, NavSession.Clock clock) {
        boolean readPark, readAck;
        synchronized (this) {
            if (parkedLeg == 0 && !wanted) return;
            readPark = wanted;
            readAck = wanted && parkedLeg != 0 && acknowledgedToken == 0 && token != 0;
        }
        byte[] ticket = readPark ? read(park, 32, PARK) : null;
        byte[] proof = readAck ? read(ack, 40, ACK) : null;
        long now = clock.now();
        byte[] output;
        synchronized (this) {
            long offered = ticket == null || u32(ticket, 24) != 0 || !fresh(u64(ticket, 16), now)
                    ? 0 : u32(ticket, 12);
            if (wanted && offered > usedParkedLeg) {
                if (parkedLeg == 0) parkedLeg = offered;
                else if (offered > parkedLeg) {
                    if (reselected && revision < MAX_REVISION - 1) {
                        revision++;
                        parkedLeg = offered;
                        acknowledgedToken = 0;
                        queued = false;
                        reselected = false;
                    } else withdraw();
                }
            }
            if (wanted && parkedLeg != 0 && token != 0 && proof != null &&
                    u32(proof, 12) == parkedLeg && u32(proof, 16) == token && token > parkedLeg &&
                    u32(proof, 20) == revision && u32(proof, 24) == token &&
                    u64(proof, 28) <= sampleAt && fresh(u64(proof, 28), now)) {
                acknowledgedToken = token;
                usedParkedLeg = parkedLeg;
            }
            if (parkedLeg == 0 || now < 0) return;
            output = new byte[40];
            w32(output, 0, INTENT);
            w64(output, 4, nonce);
            w32(output, 12, parkedLeg);
            w32(output, 16, revision);
            w32(output, 20, wanted ? 3 : 0);
            w64(output, 24, now);
            w32(output, 36, crc(output, 36));
        }
        try {
            writeIntent(output);
            synchronized (this) {
                if (!wanted && revision == u32(output, 16) && u32(output, 20) == 0) parkedLeg = 0;
            }
        } catch (IOException failure) {
            noteFailure();
        } catch (SecurityException unavailable) {
            noteFailure();
        }
    }

    private void writeIntent(byte[] output) throws IOException {
        // This nonce-private mailbox has exactly one writer. An interrupted
        // initial write can be repaired here. Readers reject partial records.
        RandomAccessFile file = new RandomAccessFile(intent, "rw");
        try {
            long size = file.length();
            if (size != 0 && size != output.length) file.setLength(0);
            file.seek(0);
            file.write(output);
        } finally {
            file.close();
        }
    }

    private synchronized void noteFailure() {
        if (ioFailures < 9999) ioFailures++;
    }

    void close() {
        try { intent.delete(); } catch (SecurityException unavailable) { noteFailure(); }
    }

    private byte[] read(File file, int length, long magic) {
        byte[] record = new byte[length];
        try {
            DataInputStream input = new DataInputStream(new FileInputStream(file));
            try {
                input.readFully(record);
                if (input.read() != -1) return null;
            } finally { input.close(); }
        } catch (IOException unavailable) {
            return null;
        } catch (SecurityException unavailable) {
            return null;
        }
        return u32(record, 0) == magic && u64(record, 4) == nonce &&
                u32(record, length - 4) == crc(record, length - 4) ? record : null;
    }

    private static boolean fresh(long stamp, long now) {
        return stamp > 0 && now >= stamp && now - stamp <= AGE_MS;
    }

    private static long crc(byte[] bytes, int length) {
        CRC32 crc = new CRC32();
        crc.update(bytes, 0, length);
        return crc.getValue();
    }

    private static long u32(byte[] bytes, int offset) {
        long value = 0;
        for (int i = 0; i < 4; i++) value = (value << 8) | (bytes[offset + i] & 255);
        return value;
    }

    private static long u64(byte[] bytes, int offset) {
        return u32(bytes, offset) << 32 | u32(bytes, offset + 4);
    }

    private static void w32(byte[] bytes, int offset, long value) {
        for (int i = 3; i >= 0; i--) {
            bytes[offset + i] = (byte) value;
            value >>>= 8;
        }
    }

    private static void w64(byte[] bytes, int offset, long value) {
        w32(bytes, offset, value >>> 32);
        w32(bytes, offset + 4, value);
    }
}
