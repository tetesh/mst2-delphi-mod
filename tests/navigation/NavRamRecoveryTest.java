package aidnav;

import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.zip.CRC32;

public final class NavRamRecoveryTest {
    private static final long NONCE = 0x133456789abcdef0L;

    private static final class Fixture implements NavSession.Clock, NavRamTransport.Readiness,
            NavRamTransport.Diagnostic, NavRamTransport.CoveredSink {
        final Path directory;
        final NavRamTransport transport;
        final List<Long> serials = new ArrayList<Long>();
        final CountDownLatch phaseEntered = new CountDownLatch(1);
        final CountDownLatch phaseRelease = new CountDownLatch(1);
        final long start = System.nanoTime();
        long time = 10000;
        boolean apply = true, live, blockPhase, lastBreak;
        long lastCoverage;
        Runnable clockStep;

        Fixture(Path root, String name) throws Exception {
            directory = Files.createDirectory(root.resolve(name));
            transport = new NavRamTransport(directory.toFile(), NONCE, this, this);
            transport.requireNativeClock();
            transport.configurePersistent(this);
        }

        public long now() {
            if (clockStep != null) clockStep.run();
            return live ? 10000 + (System.nanoTime() - start) / 1000000 : time;
        }
        public boolean ready() { return true; }
        public String phase() {
            if (blockPhase) {
                phaseEntered.countDown();
                try { check(phaseRelease.await(8, TimeUnit.SECONDS), "phase release"); }
                catch (InterruptedException stopped) { throw new AssertionError(stopped); }
            }
            return "RUNNING lease[fault-test]";
        }

        public boolean offer(byte[] record, long at) { return offerCovered(record, at, at, false); }

        public boolean offerCovered(byte[] record, long at, long from, boolean broken) {
            serials.add(NavVideoLease.serial(record));
            lastBreak = broken;
            lastCoverage = from;
            if (apply) transport.receiverObservationApplied(record, at, now());
            return true;
        }

        byte[] publish(int serial, int flags, int token, int epoch) throws Exception {
            time += 100;
            ByteBuffer record = ByteBuffer.allocate(48);
            record.putInt(0x414e5633).putInt(flags << 24).putLong(NONCE).putInt(serial).putInt(token);
            record.putShort((short) (token == 0 ? 0 : 101));
            record.putShort((short) (token == 0 ? 0 : 32)).putShort((short) 1500).putShort((short) 0);
            record.putLong(now()).putInt(epoch);
            CRC32 crc = new CRC32();
            crc.update(record.array(), 0, 44);
            record.putInt((int) crc.getValue());
            Path temporary = directory.resolve("next");
            Files.write(temporary, record.array());
            Files.move(temporary, directory.resolve("status.bin"), StandardCopyOption.REPLACE_EXISTING);
            return record.array();
        }

        int ref(String slot) throws Exception {
            return ByteBuffer.wrap(Files.readAllBytes(directory.resolve(slot))).getInt(20);
        }

        int type(String slot) throws Exception {
            return Files.readAllBytes(directory.resolve(slot))[4] & 255;
        }

        void expectMap(int reference) throws Exception {
            check(transport.request(3), "MAP request refused for " + reference);
            transport.publishOnce();
            check(ref("command.bin") == reference, "wrong MAP reference");
        }

        void awaitReady(int reference) throws Exception {
            long until = System.nanoTime() + 3000000000L;
            while (System.nanoTime() < until) {
                if (Files.exists(directory.resolve("ready.bin"))) {
                    byte[] ready = Files.readAllBytes(directory.resolve("ready.bin"));
                    if (ready.length == 32 && ByteBuffer.wrap(ready).getInt(20) == reference) return;
                }
                Thread.sleep(20);
            }
            throw new AssertionError("ready timed out");
        }
    }

    private static void check(boolean ok, String why) {
        if (!ok) throw new AssertionError(why);
    }

    private static void coalesceAndExpire(Path root) throws Exception {
        Fixture f = new Fixture(root, "coalesce");
        for (int i = 1; i <= 12; i++) {
            f.publish(i, 17, 7, 2);
            f.transport.readOnce();
        }
        check(f.transport.request(3), "initial intent refused");
        f.transport.publishOnce();
        check(!Files.exists(f.directory.resolve("command.bin")), "MAP granted before HMI applied");
        f.transport.postOnce();
        check(f.serials.size() == 1 && f.serials.get(0) == 12 && f.lastCoverage == 10100 && !f.lastBreak,
                "same-source burst was not coalesced");
        f.expectMap(12);

        f.apply = false;
        for (int i = 13; i <= 27; i++) {
            f.publish(i, 17, 7, 2);
            f.transport.pollOnce();
        }
        check(f.ref("ready.bin") == 26 && f.type("ready.bin") == 3, "producer alone extended old HMI readiness");
        check(f.transport.request(3), "fresh intent refused during HMI lag");
        f.transport.publishOnce();
        check(f.ref("command.bin") == 12, "producer alone granted MAP");
        f.apply = true;
        f.publish(28, 17, 7, 2);
        f.transport.pollOnce();
        f.expectMap(28);
        System.out.println("PASS coalescing, held HMI, expiry at original deadline, same-source recovery");
    }

    private static void flagChangeAndWithdraw(Path root) throws Exception {
        Fixture f = new Fixture(root, "flags");
        f.publish(1, 17, 7, 2);
        f.transport.pollOnce();
        check(f.transport.request(3), "first intent refused");
        f.publish(2, 19, 7, 2);
        f.transport.readOnce();
        f.transport.publishOnce();
        check(!Files.exists(f.directory.resolve("command.bin")), "MAP reused proof from flag 17");
        f.transport.postOnce();
        f.transport.publishOnce();
        check(f.type("command.bin") == 3 && f.ref("command.bin") == 2, "MAP was lost on flag 19");

        check(f.transport.request(0), "explicit withdrawal refused");
        f.publish(3, 23, 7, 2);
        f.transport.pollOnce();
        check(f.type("command.bin") == 0 && f.ref("command.bin") == 3, "explicit withdrawal was lost on flag 23");

        check(f.transport.request(3), "second MAP refused");
        f.publish(4, 23, 7, 2);
        f.transport.readOnce();
        f.transport.postOnce();
        final Fixture current = f;
        f.clockStep = new Runnable() {
            public void run() {
                try {
                    if (current.ref("ready.bin") != 4) return;
                    current.clockStep = null;
                    check(current.transport.request(255), "newer withdraw after ready3 refused");
                } catch (Exception failure) {
                    throw new AssertionError(failure);
                }
            }
        };
        f.transport.publishOnce();
        check(f.type("command.bin") == 0, "older MAP written after newer intent");
        f.transport.publishOnce();
        check(f.type("command.bin") == 255, "newer withdrawal missing");
        System.out.println("PASS flag 17/19/23 application and withdrawal between ready3 and MAP");
    }

    private static void unreadableObservation(Path root) throws Exception {
        Fixture f = new Fixture(root, "unreadable");
        f.publish(1, 17, 7, 2);
        f.transport.pollOnce();
        check(f.transport.request(3), "valid MAP refused before torn slot");
        Files.write(f.directory.resolve("status.bin"), new byte[]{1, 2, 3});
        f.transport.pollOnce();
        check(!Files.exists(f.directory.resolve("command.bin")), "torn slot authorized MAP");
        f.publish(2, 17, 7, 2);
        f.transport.readOnce();
        f.transport.publishOnce();
        check(!Files.exists(f.directory.resolve("command.bin")), "recovered input reused older HMI proof");
        f.transport.postOnce();
        f.transport.publishOnce();
        check(f.type("command.bin") == 3 && f.ref("command.bin") == 2, "same-leg MAP lost after torn slot");

        Fixture withdrawn = new Fixture(root, "unreadable-withdraw");
        withdrawn.publish(1, 17, 7, 2);
        withdrawn.transport.pollOnce();
        check(withdrawn.transport.request(3), "valid MAP refused before torn slot");
        Files.write(withdrawn.directory.resolve("status.bin"), new byte[]{1, 2, 3});
        withdrawn.transport.pollOnce();
        check(withdrawn.transport.request(0), "explicit withdrawal refused during torn slot");
        withdrawn.transport.publishOnce();
        check(!Files.exists(withdrawn.directory.resolve("command.bin")), "unreadable slot authorized command");
        withdrawn.publish(2, 17, 7, 2);
        withdrawn.transport.pollOnce();
        check(withdrawn.type("command.bin") == 0 && withdrawn.ref("command.bin") == 2,
                "recovery resurrected MAP after explicit withdrawal");
        System.out.println("PASS torn input blocks MAP, preserves same-leg intent, honours newer withdrawal");
    }

    private static void overflowAcrossPhases(Path root) throws Exception {
        Fixture f = new Fixture(root, "same-leg-overflow");
        f.publish(1, 17, 7, 2);
        f.transport.pollOnce();
        check(f.transport.request(3), "valid MAP refused before overflow");
        for (int i = 2; i <= 10; i++) {
            f.publish(i, i % 2 == 0 ? 19 : 17, 7, 2);
            f.transport.readOnce();
        }
        f.transport.publishOnce();
        check(!Files.exists(f.directory.resolve("command.bin")), "overflow reused prior HMI proof");
        f.transport.postOnce();
        f.transport.publishOnce();
        check(f.lastBreak && f.ref("command.bin") == 10 && f.type("command.bin") == 3,
                "same-leg intent was lost or lacked a new proof");
        System.out.println("PASS same-leg overflow requires resync and preserves a valid pending MAP");
    }

    private static void overflowAndSwitch(Path root) throws Exception {
        Fixture f = new Fixture(root, "boundaries");
        byte[] old = f.publish(1, 17, 7, 2);
        f.transport.pollOnce();
        check(f.transport.request(3), "initial MAP not queued");
        for (int i = 2; i <= 10; i++) {
            int flags = i % 2 == 0 ? 0 : 17;
            f.publish(i, flags, flags == 0 ? 0 : i + 7, i + 1);
            f.transport.readOnce();
        }
        f.transport.receiverObservationApplied(old, NavVideoLease.observation(old), f.now());
        f.transport.postOnce();
        check(f.lastBreak && f.serials.get(1) == 10, "lost withdrawal at queue capacity");
        f.transport.publishOnce();
        check(!Files.exists(f.directory.resolve("command.bin")), "retired MAP written");
        f.publish(11, 17, 18, 12);
        f.transport.pollOnce();
        f.expectMap(11);
        System.out.println("PASS queue overflow, withdrawal, old completion, switch and next MAP");
    }

    private static void phaseIsolation(Path root) throws Exception {
        Fixture f = new Fixture(root, "phase");
        Path conflict = Files.createDirectory(f.directory.resolve("phase.txt"));
        f.transport.pollOnce();
        Files.delete(conflict);
        f.publish(1, 17, 7, 2);
        f.transport.pollOnce();
        f.expectMap(1);
        f.time += 1000;
        f.publish(2, 0, 0, 3);
        f.transport.pollOnce();
        f.transport.pollOnce();
        String phase = new String(Files.readAllBytes(conflict), "US-ASCII");
        check(phase.indexOf("phaseIoFailures=1") >= 0, "phase data did not recover: " + phase);

        Fixture worker = new Fixture(root, "phase-thread");
        worker.live = true;
        worker.blockPhase = true;
        worker.transport.start();
        try {
            check(worker.phaseEntered.await(3, TimeUnit.SECONDS), "actual writer did not enter");
            worker.publish(1, 17, 7, 2);
            worker.awaitReady(1);
            check(worker.transport.request(3), "blocked diagnostic denied MAP");
            // A second source reopens the command lane's normal polling cadence.
            long deadline = System.nanoTime() + 1000000000L;
            while (!Files.exists(worker.directory.resolve("command.bin")) && System.nanoTime() < deadline)
                Thread.sleep(10);
            check(worker.ref("command.bin") == 1, "blocked diagnostic stalled command");
        } finally {
            worker.transport.close();
            worker.phaseRelease.countDown();
        }
        System.out.println("PASS diagnostic I/O error, retry, and blocked live writer with independent ready/MAP");
    }

    public static void main(String[] args) throws Exception {
        Path root = Paths.get(args[0]);
        coalesceAndExpire(root);
        overflowAndSwitch(root);
        flagChangeAndWithdraw(root);
        unreadableObservation(root);
        overflowAcrossPhases(root);
        phaseIsolation(root);
    }
}
