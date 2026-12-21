package aidnav.guidance;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.util.zip.CRC32;

/** Bounded, best-effort record of FID20 publications and incoming FID39 SetGet. */
public final class GuidanceTrace implements Runnable {
    private static final String HISTORY = "aa-native-guidance.history";
    private static final String STATUS = "aa-native-guidance.status";
    private static final int CAPACITY = 128;
    private static final int FILE_LIMIT = 512 * 1024;
    private static final int LINE_LIMIT = 2048;
    private static final int STATUS_LIMIT = 512;
    private static final String HISTORY_HEADER = "v=1 origin=";
    private static final String STATUS_HEADER = "origin=";
    private static final String[] HISTORY_SEQUENCE = {HISTORY_HEADER, "-", " seq=", " mono_ms="};
    private static final String[] STATUS_NUMBERS = {
        " offered=", " written=", " dropped_full=", " dropped_io=", " rotations=", " closed=", " writer_failures="
    };
    private static final int POLL_MS = 200;
    private static final Object FILES = new Object();
    private static long instance;
    private static GuidanceTrace processTrace;

    private final File location;
    private final int fileLimit;
    private final boolean processLifetime;
    private final String origin;
    private final Entry[] queue = new Entry[CAPACITY];
    private int size;
    private long sequence, droppedFull;
    private volatile boolean closed;
    private volatile String diagnostic = "fid20Trace[writer=starting]";
    // Producer context belongs to the HMI owner. The worker uses copied fields.
    private long now, ownerEpoch, call, attachment = 1;
    private boolean owns, running;
    private int source;
    private String aaClear;
    private GuidanceSnapshot prepared;
    private GuidanceSnapshot statusDecision;
    private String lastStatusDecision;
    private long statusDecisionEpoch;
    // Writer counters belong to the daemon.
    private long written, droppedIo, writerFailures, rotations, tornBytesRemoved;

    public static synchronized GuidanceTrace configured() {
        try {
            String path = System.getProperty("aidnav.companionGuidanceDir");
            if (path != null && path.length() == 0) return null;
            if (path == null && processTrace != null) {
                // A new receiver on the dispatcher loop has a new local owner context.
                ++processTrace.attachment;
                processTrace.prepared = null;
                processTrace.statusDecision = null;
                return processTrace;
            }
            GuidanceTrace trace = new GuidanceTrace(new File(path == null ? "/dev/shmem" : path),
                    FILE_LIMIT, path == null);
            Thread writer = new Thread(trace, "NavSD FID20 history");
            writer.setDaemon(true);
            writer.start();
            if (path == null) processTrace = trace;
            return trace;
        } catch (RuntimeException unavailable) {
            return null;
        }
    }

    GuidanceTrace(File location, int fileLimit) {
        this(location, fileLimit, false);
    }

    private GuidanceTrace(File location, int fileLimit, boolean processLifetime) {
        this.location = location;
        this.fileLimit = fileLimit;
        this.processLifetime = processLifetime;
        origin = new StringBuffer().append(System.currentTimeMillis()).append('-').append(nextInstance()).toString();
    }

    private static synchronized long nextInstance() { return ++instance; }

    /** The default writer follows the JVM. A fixture writer drains and exits without blocking its caller. */
    public synchronized void close() {
        if (processLifetime) return;
        closed = true;
        notifyAll();
    }

    public String diagnostic() { return diagnostic; }

    public void prepared(long millis, int phone, long epoch, boolean ownsGuidance,
                         boolean phaseRunning, GuidanceSnapshot snapshot, String aaLifecycle) {
        now = millis;
        boolean changed = prepared != snapshot || ownerEpoch != epoch || owns != ownsGuidance ||
                running != phaseRunning || source != phone || aaClear != aaLifecycle;
        prepared = snapshot;
        ownerEpoch = epoch;
        owns = ownsGuidance;
        running = phaseRunning;
        source = phone;
        aaClear = aaLifecycle;
        if (changed) enqueue("prepared", "-", "-", snapshot, 0, 0, snapshot.turnToText);
    }

    void decision(boolean get, String reason, GuidanceSnapshot snapshot, long epoch) {
        if (!get) {
            if (statusDecision == snapshot && statusDecisionEpoch == ownerEpoch && lastStatusDecision == reason)
                return;
            statusDecision = snapshot;
            statusDecisionEpoch = ownerEpoch;
            lastStatusDecision = reason;
        }
        enqueue("decision", operation(get), reason, snapshot, epoch, 0, null);
    }

    long attempt(boolean get, GuidanceSnapshot snapshot, long epoch, String text) {
        if (!get) statusDecision = null;
        long id = ++call;
        enqueue("attempt", operation(get), "-", snapshot, epoch, id, text);
        return id;
    }

    void outcome(boolean get, GuidanceSnapshot snapshot, long epoch, long id, String text, Throwable failure) {
        enqueue(failure == null ? "return" : id == 0 ? "entity_failure" : "failure",
                operation(get), failure == null ? "-" : failure.getClass().getName(), snapshot, epoch, id, text);
    }

    private static String operation(boolean get) { return get ? "get" : "status"; }

    public synchronized long selectionReceived(long time, int datatype, int value, long token) {
        long id = ++call;
        enqueueSelection(time, datatype, value, token, id, "receive", "-");
        return id;
    }

    public synchronized void selectionResult(long time, int datatype, int value, long token,
                                             long id, String result) {
        enqueueSelection(time, datatype, value, token, id, "result", result);
    }

    private void enqueueSelection(long time, int datatype, int value, long token,
                                  long id, String event, String result) {
        if (!reserve()) return;
        put(new Entry(sequence, time, ownerEpoch, 0, id, attachment, source, owns, running,
                      null, null, event, "setget", result, null, 39, datatype, value, token));
    }

    private synchronized void enqueue(String event, String op, String detail, GuidanceSnapshot snapshot,
                                      long epoch, long callId, String text) {
        if (!reserve()) return;
        put(new Entry(sequence, now, ownerEpoch, epoch, callId, attachment, source, owns, running,
                      snapshot, aaClear, event, op, detail, text, 20, 0, 0, 0));
    }

    private boolean reserve() {
        if (closed) return false;
        ++sequence;
        if (size == queue.length) {
            ++droppedFull;
            return false;
        }
        return true;
    }

    private void put(Entry entry) {
        queue[size++] = entry;
        if (size == 1) notifyAll();
    }

    public void run() {
        Entry[] batch = new Entry[CAPACITY];
        boolean ending;
        do {
            int count;
            long through, full;
            synchronized (this) {
                ending = closed;
                count = size;
                through = sequence;
                full = droppedFull;
                System.arraycopy(queue, 0, batch, 0, count);
                for (int i = 0; i < count; ++i) queue[i] = null;
                size = 0;
            }
            synchronized (FILES) {
                writeBatch(batch, count);
                writeStatus(through, full, ending);
            }
            if (!ending) {
                synchronized (this) {
                    while (size == 0 && !closed) {
                        try { wait(); }
                        catch (InterruptedException stopped) { closed = true; }
                    }
                }
                if (!closed) {
                    try { Thread.sleep(POLL_MS); }
                    catch (InterruptedException stopped) {
                        synchronized (this) { closed = true; }
                    }
                }
            }
        } while (!ending);
    }

    private void writeBatch(Entry[] batch, int count) {
        if (count == 0) return;
        RandomAccessFile out = null;
        int i = 0;
        try {
            File directory = location.getCanonicalFile();
            File current = new File(directory, HISTORY);
            boolean created = createIfMissing(current);
            out = new RandomAccessFile(current, "rw");
            long length = ownedHistory(out, created);
            if (out.length() != length) {
                long torn = out.length() - length;
                out.setLength(length);
                tornBytesRemoved += torn;
                ++writerFailures;
            }
            out.seek(length);
            for (; i < count; ++i) {
                byte[] line = framed(batch[i].line(origin));
                if (line.length > fileLimit || line.length > LINE_LIMIT)
                    throw new IOException("oversize event");
                if (length + line.length > fileLimit) {
                    copySegment(out, new File(directory, HISTORY + ".previous"), length);
                    out.setLength(0);
                    out.seek(0);
                    ++rotations;
                    length = 0;
                }
                out.write(line);
                ++written;
                length += line.length;
            }
        } catch (IOException failed) {
            ++writerFailures;
            droppedIo += count - i;
        } catch (RuntimeException failed) {
            ++writerFailures;
            droppedIo += count - i;
        } finally {
            if (out != null) {
                try { out.close(); }
                catch (IOException failed) { ++writerFailures; }
            }
            for (int j = 0; j < count; ++j) batch[j] = null;
        }
    }

    private long ownedHistory(RandomAccessFile file, boolean created) throws IOException {
        long size = file.length();
        if (size > fileLimit || size == 0 && !created) throw new IOException("unknown history");
        byte[] chunk = new byte[4096];
        byte[] line = new byte[LINE_LIMIT];
        CRC32 crc = new CRC32();
        long complete = 0;
        int used = 0;
        file.seek(0);
        for (long read = 0; read < size;) {
            int n = file.read(chunk, 0, (int)Math.min(chunk.length, size - read));
            if (n <= 0) throw new IOException("short history segment");
            for (int i = 0; i < n; ++i) {
                if (chunk[i] == '\n') {
                    if (!ownedRecord(line, used, crc)) throw new IOException("unknown history record");
                    complete = read + i + 1;
                    used = 0;
                } else {
                    if (used == line.length - 1) throw new IOException("oversize history line");
                    if (chunk[i] < 32 || chunk[i] > 126) throw new IOException("non-ASCII history");
                    line[used++] = chunk[i];
                }
            }
            read += n;
        }
        if (used != 0) {
            String prefix = ascii(line, used);
            boolean ownTail = historyHeader(prefix) || complete > 0 && possibleHistoryPrefix(prefix);
            if (!ownTail) throw new IOException("unknown history suffix");
        }
        return complete;
    }

    private static boolean possibleHistoryPrefix(String body) {
        int start = 0;
        for (int i = 0; i < HISTORY_SEQUENCE.length; ++i) {
            String field = HISTORY_SEQUENCE[i];
            if (body.length() - start < field.length()) return field.startsWith(body.substring(start));
            if (!body.startsWith(field, start)) return false;
            start += field.length();
            if (start == body.length()) return true;
            start = digitsEnd(body, start);
            if (start < 0) return false;
        }
        return true;
    }

    private static boolean ownedRecord(byte[] line, int size, CRC32 crc) throws IOException {
        int end = verifiedSize(line, size, crc);
        for (int i = 0, field = 0; field < HISTORY_SEQUENCE.length; ++field) {
            String prefix = HISTORY_SEQUENCE[field];
            if (!matches(line, end, i, prefix)) return false;
            i += prefix.length();
            int first = i;
            while (i < end && line[i] >= '0' && line[i] <= '9') ++i;
            if (i == first || i - first > 19) return false;
        }
        for (int i = HISTORY_HEADER.length(); i < end; ++i) {
            if (line[i] == ' ' && (matches(line, end, i, " fid=20 ") ||
                                  matches(line, end, i, " op=setget fid=39 "))) return true;
        }
        return false;
    }

    private static boolean matches(byte[] line, int end, int offset, String token) {
        if (offset < 0 || offset + token.length() > end) return false;
        for (int i = 0; i < token.length(); ++i) {
            if (line[offset + i] != token.charAt(i)) return false;
        }
        return true;
    }

    private static boolean historyHeader(String body) {
        if (!body.startsWith(HISTORY_HEADER)) return false;
        int end = originEnd(body, HISTORY_HEADER.length());
        if (end < 0 || !body.startsWith(" seq=", end)) return false;
        end = digitsEnd(body, end + " seq=".length());
        return end >= 0 && body.startsWith(" mono_ms=", end);
    }

    private static int originEnd(String body, int start) {
        int end = digitsEnd(body, start);
        return end >= 0 && end < body.length() && body.charAt(end) == '-' ? digitsEnd(body, end + 1) : -1;
    }

    private static int digitsEnd(String body, int start) {
        int end = start;
        while (end < body.length() && body.charAt(end) >= '0' && body.charAt(end) <= '9') ++end;
        return end > start && end - start <= 19 ? end : -1;
    }

    private static String ascii(byte[] bytes, int size) throws IOException {
        for (int i = 0; i < size; ++i) {
            if (bytes[i] < 32 || bytes[i] > 126) throw new IOException("non-ASCII trace record");
        }
        return new String(bytes, 0, size, "US-ASCII");
    }

    private static int verifiedSize(byte[] line, int size, CRC32 crc) throws IOException {
        int separator = size - 8;
        while (separator > 0 && size - separator <= 15 && !matches(line, size, separator, " crc32="))
            --separator;
        if (separator <= 0 || size - separator > 15) throw new IOException("missing trace CRC");
        long checksum = 0;
        for (int i = separator + 7; i < size; ++i) {
            int c = line[i];
            int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digit < 0) throw new IOException("invalid trace CRC");
            checksum = (checksum << 4) + digit;
        }
        crc.reset();
        crc.update(line, 0, separator);
        if (crc.getValue() != checksum) throw new IOException("bad trace CRC");
        return separator;
    }

    private void copySegment(RandomAccessFile current, File previous, long length) throws IOException {
        // QNX 6 /dev/shmem does not support rename. Verify and replace via one open descriptor.
        boolean created = createIfMissing(previous);
        RandomAccessFile copy = new RandomAccessFile(previous, "rw");
        try {
            long valid = ownedHistory(copy, created);
            long torn = copy.length() - valid;
            copy.setLength(0);
            if (torn > 0) {
                tornBytesRemoved += torn;
                ++writerFailures;
            }
            copy.seek(0);
            current.seek(0);
            byte[] buffer = new byte[4096];
            CRC32 copied = new CRC32();
            for (long left = length; left > 0;) {
                int n = current.read(buffer, 0, (int)Math.min(buffer.length, left));
                if (n <= 0) throw new IOException("short history segment");
                copied.update(buffer, 0, n);
                copy.write(buffer, 0, n);
                left -= n;
            }
            // Keep the source intact until the bounded copy is read back and closed.
            CRC32 readBack = new CRC32();
            copy.seek(0);
            for (long left = length; left > 0;) {
                int n = copy.read(buffer, 0, (int)Math.min(buffer.length, left));
                if (n <= 0) throw new IOException("short previous history segment");
                readBack.update(buffer, 0, n);
                left -= n;
            }
            if (copy.read() != -1 || copied.getValue() != readBack.getValue())
                throw new IOException("history copy verification failed");
        } finally {
            copy.close();
        }
    }

    private static byte[] framed(String value) throws IOException {
        CRC32 checksum = new CRC32();
        byte[] bytes = value.getBytes("UTF-8");
        checksum.update(bytes, 0, bytes.length);
        return new StringBuffer(value).append(" crc32=").append(Long.toHexString(checksum.getValue()))
                .append('\n').toString().getBytes("UTF-8");
    }

    private void writeStatus(long through, long full, boolean ending) {
        String counters = new StringBuffer("origin=").append(origin).append(" offered=").append(through)
                .append(" written=").append(written).append(" dropped_full=").append(full)
                .append(" dropped_io=").append(droppedIo).append(" rotations=").append(rotations)
                .append(" closed=").append(ending ? 1 : 0).toString();
        String status = withFailures(counters);
        if (!status.equals(diagnostic)) {
            try {
                File directory = location.getCanonicalFile();
                File target = new File(directory, STATUS);
                boolean created = createIfMissing(target);
                RandomAccessFile out = new RandomAccessFile(target, "rw");
                try {
                    if (!created || out.length() != 0) checkStatus(out);
                    out.setLength(0);
                    out.seek(0);
                    out.write(framed(status));
                } finally {
                    out.close();
                }
            } catch (IOException failed) {
                ++writerFailures;
            } catch (RuntimeException failed) {
                ++writerFailures;
            }
        }
        diagnostic = withFailures(counters);
    }

    private String withFailures(String counters) {
        return new StringBuffer(counters).append(" writer_failures=").append(writerFailures)
                .append(" torn_bytes_removed=").append(tornBytesRemoved).toString();
    }

    private static void checkStatus(RandomAccessFile file) throws IOException {
        long length = file.length();
        if (length <= 0 || length > STATUS_LIMIT) throw new IOException("unknown trace status");
        byte[] line = new byte[(int)length];
        file.readFully(line);
        if (line[line.length - 1] != '\n') throw new IOException("incomplete trace status");
        String body = ascii(line, verifiedSize(line, line.length - 1, new CRC32()));
        int end = body.startsWith(STATUS_HEADER) ? originEnd(body, STATUS_HEADER.length()) : -1;
        for (int i = 0; i < STATUS_NUMBERS.length; ++i) end = numberEnd(body, STATUS_NUMBERS[i], end);
        if (end >= 0 && end < body.length()) end = numberEnd(body, " torn_bytes_removed=", end);
        if (end != body.length()) throw new IOException("unknown trace status fields");
    }

    private static int numberEnd(String value, String field, int start) {
        return start >= 0 && value.startsWith(field, start) ? digitsEnd(value, start + field.length()) : -1;
    }

    private static boolean createIfMissing(File path) throws IOException {
        if (!path.equals(path.getCanonicalFile()) || path.exists() && !path.isFile())
            throw new IOException("unsafe trace path");
        boolean created = !path.isFile();
        // Exclusive creation rejects dangling links whose canonical name may be unchanged.
        if (created && !path.createNewFile()) throw new IOException("trace creation failed");
        if (!path.equals(path.getCanonicalFile()) || !path.isFile()) throw new IOException("unsafe trace path");
        return created;
    }

    private static final class Entry {
        private static final String HEX = "0123456789abcdef";
        final long seq, now, ownerEpoch, epoch, callId, attachment, sourceToken;
        final int source, fid, datatype, value;
        final boolean owns, running;
        final GuidanceSnapshot snapshot;
        final String aaClear, event, op, detail, text;

        Entry(long seq, long now, long ownerEpoch, long epoch, long callId, long attachment, int source, boolean owns,
              boolean running, GuidanceSnapshot snapshot, String aaClear, String event,
              String op, String detail, String text, int fid, int datatype, int value, long sourceToken) {
            this.seq = seq;
            this.now = now;
            this.ownerEpoch = ownerEpoch;
            this.epoch = epoch;
            this.callId = callId;
            this.attachment = attachment;
            this.source = source;
            this.owns = owns;
            this.running = running;
            this.snapshot = snapshot;
            this.aaClear = aaClear;
            this.event = event;
            this.op = op;
            this.detail = detail;
            this.text = text;
            this.fid = fid;
            this.datatype = datatype;
            this.value = value;
            this.sourceToken = sourceToken;
        }

        String line(String origin) throws IOException {
            StringBuffer row = new StringBuffer("v=1 origin=").append(origin).append(" seq=").append(seq)
                    .append(" mono_ms=").append(now).append(" event=").append(event).append(" op=").append(op)
                    .append(" fid=").append(fid).append(" call=").append(callId).append(" detail=").append(detail)
                    .append(" phone=").append(source == CarPlayGuidanceInput.AA ? "aa" :
                            source == CarPlayGuidanceInput.CARPLAY ? "carplay" : "none")
                    .append(" owner_epoch=").append(ownerEpoch).append(" admitted_epoch=").append(epoch)
                    .append(" owns=").append(owns ? 1 : 0).append(" running=").append(running ? 1 : 0)
                    .append(" attachment=").append(attachment);
            if (fid == 39) {
                row.append(" flow=aid_to_hu datatype=").append(datatype).append(" value=").append(value)
                        .append(" source_token=").append(sourceToken);
            }
            if (snapshot != null) {
                row.append(" generation=").append(snapshot.generation).append(" revision=").append(snapshot.revision)
                        .append(" route_epoch=").append(snapshot.routeEpoch).append(" active=").append(snapshot.active ? 1 : 0)
                        .append(" maneuver=").append(snapshot.mainElement).append(" direction=").append(snapshot.direction)
                        .append(" distance_m=").append(snapshot.distanceMeters)
                        .append(" selection=").append(snapshot.textSource).append(" reason=").append(snapshot.textReason)
                        .append(" road_chars=").append(snapshot.road.length())
                        .append(" instruction_chars=").append(snapshot.instruction.length());
            }
            if (aaClear != null) {
                int end = aaClear.indexOf(' ');
                if (end < 0) end = aaClear.indexOf(']');
                int begin = "aaGuide[reason=".length();
                if (end > begin) row.append(" aa_last_clear=").append(aaClear.substring(begin, end));
            }
            if (text != null) {
                byte[] bytes = text.getBytes("UTF-8");
                int length = Math.min(bytes.length, AaGuidance.MAX_ROAD_BYTES);
                row.append(" text_bytes=").append(bytes.length).append(" text_hex=");
                for (int i = 0; i < length; ++i) {
                    row.append(HEX.charAt((bytes[i] & 255) >> 4)).append(HEX.charAt(bytes[i] & 15));
                }
            }
            return row.toString();
        }
    }
}
