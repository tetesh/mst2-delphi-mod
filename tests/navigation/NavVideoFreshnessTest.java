package aidnav;

import java.nio.ByteBuffer;
import java.util.zip.CRC32;

/** Exercises the owner-side lease with scripted observations and clock readings. */
public final class NavVideoFreshnessTest {
    private static final long NONCE = 0x133456789abcdef0L;
    private static final int CAPABLE = 17;
    private static final int TEMPORARY = 25;

    private static final class Output implements NavVideoLease.Output {
        boolean available;
        int withdrawals;

        public void state(boolean allocated, boolean connected, boolean mapped,
                          boolean temporary, boolean capable) {
            boolean next = allocated && !temporary && (capable || connected && mapped);
            if (available && !next)
                withdrawals++;
            available = next;
        }
    }

    private static final class Fixture {
        final Output output = new Output();
        final NavVideoLease lease = new NavVideoLease(NONCE, output);

        void start() {
            expect(lease.acceptAt(positive(1, 1000), 1000, 1000), "accept first observation");
            expect(output.available, "publish first observation");
        }
    }

    private static byte[] record(long nonce, int serial, int token, int flags,
                                 int ttl, long at, int epoch) {
        boolean timed = epoch != 0;
        ByteBuffer b = ByteBuffer.allocate(timed ? 48 : 36);
        b.putInt(timed ? 0x414e5633 : 0x414e5631).putInt(flags << 24);
        b.putLong(nonce).putInt(serial).putInt(token);
        b.putShort((short) (token == 0 ? 0 : 101)).putShort((short) (token == 0 ? 0 : 32));
        b.putShort((short) ttl).putShort((short) 0);
        if (timed)
            b.putLong(at).putInt(epoch);
        CRC32 crc = new CRC32();
        crc.update(b.array(), 0, b.position());
        b.putInt((int) crc.getValue());
        return b.array();
    }

    private static byte[] positive(int serial, long at) {
        return record(NONCE, serial, 7, CAPABLE, 1500, at, 2);
    }

    private static void expect(boolean condition, String reason) {
        if (!condition)
            throw new AssertionError(reason);
    }

    private static void delayedThenExpired() {
        for (long age : new long[] {500, 1499}) {
            Fixture f = new Fixture();
            expect(f.lease.acceptAt(positive(1, 1000), 1000, 1000 + age),
                   "accept ANV3 at age " + age);
            f.lease.tick(2499);
            expect(f.output.available, "producer stall keeps lease live at age 1499");
            f.lease.tick(2500);
            expect(!f.output.available && f.output.withdrawals == 1, "expire at age 1500");
        }
        Fixture f = new Fixture();
        expect(!f.lease.acceptAt(positive(1, 1000), 1000, 2500),
               "reject first delivery at age 1500");
    }

    private static void retransmissionRetainsAnchor() {
        Fixture f = new Fixture();
        f.start();
        expect(!f.lease.acceptAt(positive(1, 1000), 1000, 2498), "reject duplicate serial");
        expect(f.lease.acceptAt(positive(2, 1000), 1000, 2499),
               "same timestamp can still be within its original window");
        expect(!f.lease.acceptAt(positive(3, 1000), 1000, 2500),
               "new serial does not revive expired observation");
        expect(!f.lease.acceptAt(positive(4, 1000), 2500, 2500),
               "read timestamp cannot substitute for producer timestamp");
        expect(!f.output.available && f.output.withdrawals == 1, "old timestamp expires once");
    }

    private static void coalescedHandoff() {
        Fixture f = new Fixture();
        f.start();
        byte[] latest = positive(4, 3900);
        f.lease.tickCoveredAt(latest, 3900, 2400, false, 5399);
        expect(f.output.available && f.output.withdrawals == 0,
               "fresh same-owner chain shields the pending handoff");
        expect(f.lease.acceptCoveredAt(latest, 3900, 2400, false, 5399),
               "accept the coalesced handoff");
        f.lease.tick(5400);
        expect(!f.output.available && f.output.withdrawals == 1,
               "coalescing does not extend the latest observation");
    }

    private static void onlyFreshMatchingPositiveShieldsExpiry() {
        byte[][] blocked = {
            record(NONCE + 1, 2, 7, CAPABLE, 1500, 2000, 2),
            record(NONCE, 2, 8, CAPABLE, 1500, 2000, 2),
            record(NONCE, 2, 7, CAPABLE, 1500, 2000, 1),
            record(NONCE, 2, 7, CAPABLE, 1500, 2000, 3),
            record(NONCE, 2, 7, TEMPORARY, 1500, 2000, 2),
            positive(2, 1000),
            positive(2, 2000)
        };
        String[] cases = {"foreign owner", "wrong token", "regressive epoch", "new epoch",
                          "explicit negative", "exact deadline", "broken coverage"};
        for (int i = 0; i < blocked.length; i++) {
            Fixture f = new Fixture();
            f.start();
            long at = i == 5 ? 1000 : 2000;
            f.lease.tickCoveredAt(blocked[i], at, at, i == 6, 2500);
            expect(!f.output.available && f.output.withdrawals == 1,
                   cases[i] + " cannot shield old lease");
        }

        Fixture f = new Fixture();
        f.start();
        expect(!f.lease.acceptAt(blocked[2], 2000, 2000), "reject older epoch with newer serial");
        expect(f.output.available && f.output.withdrawals == 0,
               "old epoch leaves the current positive lease intact");
        expect(f.lease.acceptAt(blocked[3], 2000, 2000), "accept new epoch as a discontinuity");
        expect(f.output.available && f.output.withdrawals == 1, "withdraw across producer stall");
    }

    private static void explicitNegativeWithdrawsNow() {
        for (int flags : new int[] {0, TEMPORARY}) {
            Fixture f = new Fixture();
            f.start();
            byte[] negative = record(NONCE, 2, flags == 0 ? 0 : 7, flags, 1500, 1010, 3);
            expect(f.lease.acceptCoveredAt(negative, 1010, 1000, true, 1010),
                   "accept explicit negative");
            expect(!f.output.available && f.output.withdrawals == 1,
                   "negative withdraws before the deadline");
        }
    }

    private static void clockAndLegacyLimits() {
        Fixture f = new Fixture();
        byte[] oldTimed = record(NONCE, 1, 7, CAPABLE, 500, 1000, 2);
        expect(!f.lease.acceptAt(oldTimed, 1000, 1000), "reject mismatched timed TTL");
        expect(!f.lease.acceptAt(positive(1, 1001), 1001, 1000), "reject future sample");

        long maximumAnchor = Long.MAX_VALUE - 1500;
        expect(!NavVideoLease.validRecord(positive(1, maximumAnchor + 1), NONCE),
               "reject timed expiry overflow");
        expect(f.lease.acceptAt(positive(1, maximumAnchor), maximumAnchor, Long.MAX_VALUE - 1),
               "accept last representable expiry");
        f.lease.tick(Long.MAX_VALUE);
        expect(!f.output.available, "expire at the last representable instant");

        Fixture legacy = new Fixture();
        byte[] untimed = record(NONCE, 1, 7, CAPABLE, 500, 0, 0);
        expect(legacy.lease.acceptAt(untimed, 1000, 1000), "accept legacy lease");
        legacy.lease.tick(1500);
        expect(!legacy.output.available, "legacy expiry still follows the advertised TTL");

        Fixture rollback = new Fixture();
        rollback.start();
        rollback.lease.tick(999);
        expect(!rollback.output.available &&
               !rollback.lease.acceptAt(positive(2, 1001), 1001, 1001),
               "clock rollback withdraws and blocks renewals");
    }

    public static void main(String[] args) {
        delayedThenExpired();
        retransmissionRetainsAnchor();
        coalescedHandoff();
        onlyFreshMatchingPositiveShieldsExpiry();
        explicitNegativeWithdrawsNow();
        clockAndLegacyLimits();
        System.out.println("PASS ANV3 Java expiry, retransmission, coalescing, owner and clock gates");
    }
}
