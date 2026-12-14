package aidnav;

/** Loss injection at the serialized callback boundary. The receiver may process a
 * command and deliver its single response immediately, later, or never. */
public final class NavReceiverRecoveryTest {
    private static final long BUDGET = 8000;

    private static final class Receiver implements AudioAttachmentPort {
        Runnable duringInitialize;
        int resets, configures, runs, lists, audioQueries, nativeQueries, writes;
        boolean video;

        public void hmi(int value) {
            if (value == 0) { resets++; video = false; }
            else if (value == 1) configures++;
            else if (value == 2) runs++;
            else throw new AssertionError("HMI " + value);
        }

        public void query() { nativeQueries++; }
        public void queryAudio() { audioQueries++; }
        public void functionList() { lists++; }
        public void initialize() { if (duringInitialize != null) duringInitialize.run(); }
        public void state(int operation, int rg, boolean value) { writes++; video = value; }
    }

    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }

    private static void phase(NavSource source, String expected) {
        check(expected.equals(source.phase()), "Expected " + expected + ", got " + source.diagnostic());
    }

    private static NavSource start(Receiver receiver) {
        NavSource source = new NavSource(receiver, BUDGET, true);
        check(source.start(false, 0), "attach");
        return source;
    }

    private static void hmiAck(NavSource source, long now) { source.acknowledge(50, 0, 20, now); }
    private static void listAck(NavSource source, long now) { source.acknowledge(50, 3, 0, now); }

    private static void finish(NavSource source, long now) {
        source.audioState(49, 1, now++);
        hmiAck(source, now++);
        listAck(source, now++);
        source.nativeState(50, 1, now++);
        hmiAck(source, now);
        phase(source, "RUNNING");
    }

    private static NavSource running(Receiver receiver) {
        NavSource source = start(receiver);
        hmiAck(source, 1);
        finish(source, 2);
        source.sourceState(true, 2, false, 10);
        check(receiver.video, "map advertised before interruption");
        return source;
    }

    private static void timer(NavSource source, long from, long to) {
        for (long now = from; now <= to; now += 100) source.tick(now);
    }

    private static void uninterruptedTimer() {
        Receiver receiver = new Receiver();
        NavSource source = running(receiver);
        int audio = receiver.audioQueries, nativeQueries = receiver.nativeQueries;
        timer(source, 100, 5100);
        check(receiver.audioQueries == audio + 1 && receiver.nativeQueries == nativeQueries + 1,
              "both services reprobed with no timer gap");
        source.nativeState(50, 0, 5101);
        phase(source, "STOP_ACK");
        check(!receiver.video, "withdraw lost session");
        hmiAck(source, 5102);
        finish(source, 5103);
        check(!receiver.video, "discard previous map when recipient recovers");
        source.sourceState(true, 2, false, 5110);
        check(receiver.video, "fresh source can publish");
    }

    private static void lostStartupAck() {
        Receiver receiver = new Receiver();
        NavSource source = start(receiver);
        timer(source, 100, 4900);
        check(receiver.resets == 1, "no early retry");
        source.tick(5000);
        check(receiver.resets == 2, "retry missing startup reset ACK");
        hmiAck(source, 5001);
        source.audioState(49, 1, 5002);
        phase(source, "HMI1_ACK");
        hmiAck(source, 5003);
        phase(source, "HMI1_ACK");
        check(receiver.lists == 0, "a possibly old HMI0 response must not advance HMI1");
        source.tick(10002);
        check(receiver.configures == 2, "repeat the current command after possible stale reply");
        hmiAck(source, 10003);
        phase(source, "LIST_ACK");
        listAck(source, 10004);
        source.nativeState(50, 1, 10005);
        hmiAck(source, 10006);
        phase(source, "HMI2_ACK");
        source.tick(15005);
        check(receiver.runs == 2, "new pending HMI2 requires enough real replies");
        hmiAck(source, 15006);
        phase(source, "RUNNING");
    }

    private static void silentRecipientLoss() {
        Receiver receiver = new Receiver();
        NavSource source = running(receiver);
        receiver.video = false; // Recipient forgets the declaration while VIP remains ready.
        int writes = receiver.writes, lists = receiver.lists;
        timer(source, 100, 5100);
        source.nativeState(50, 1, 5101);
        source.audioState(49, 1, 5102);
        timer(source, 5200, 10100);
        source.audioState(49, 1, 10101);
        source.nativeState(50, 1, 10102);
        check(receiver.writes == writes && receiver.lists == lists, "no declaration burst");
        timer(source, 10200, 15100);
        source.audioState(49, 1, 15101);
        source.nativeState(50, 1, 15102);
        check(receiver.video && receiver.writes == writes + 1 && receiver.lists == lists + 1,
              "unchanged ready bits still refresh the forgotten live declaration");
        check(receiver.resets == 1 && receiver.runs == 1, "refresh keeps the existing session");
        phase(source, "RUNNING");
    }

    private static void delayedStopAndAnotherWake() {
        Receiver receiver = new Receiver();
        NavSource source = running(receiver);
        source.audioState(49, 0, 20);
        phase(source, "STOP_ACK");
        source.tick(5020);
        check(receiver.resets == 3, "retry missing STOP_ACK after five seconds");
        source.sourceState(true, 2, false, 5021);
        check(!receiver.video, "phone replug alone must not advance cleanup");
        source.acknowledge(49, 0, 20, 5022);
        listAck(source, 5023);
        phase(source, "STOP_ACK");
        hmiAck(source, 5024);
        phase(source, "AUDIO_READY");
        source.audioState(49, 1, 5025);
        hmiAck(source, 5026);
        phase(source, "HMI1_ACK");
        hmiAck(source, 5027);
        listAck(source, 5028);
        source.nativeState(50, 1, 5029);
        hmiAck(source, 5030);
        phase(source, "RUNNING");
        check(!receiver.video, "no restored state from the retired lease");
        source.nativeState(50, 0, 6020);
        hmiAck(source, 6021);
        finish(source, 6022);
        source.sourceState(true, 2, false, 6030);
        check(receiver.video, "second recovery allows a fresh source");
    }

    private static void lostListAndHmiDuringWake() {
        Receiver receiver = new Receiver();
        NavSource source = start(receiver);
        hmiAck(source, 1);
        source.audioState(49, 1, 2);
        hmiAck(source, 3);
        source.tick(5003);
        check(receiver.lists == 2, "retry same list after lost list ACK");
        listAck(source, 5004);
        source.nativeState(50, 1, 5005);
        source.nativeState(50, 0, 5006);
        source.tick(10005);
        check(receiver.runs == 2, "drain the outstanding HMI2 mutation before HMI0");
        hmiAck(source, 10006);
        phase(source, "STOP_ACK");
        hmiAck(source, 10007);
        phase(source, "STOP_ACK");
        source.tick(15006);
        hmiAck(source, 15007);
        phase(source, "AUDIO_READY");
        source.audioState(49, 1, 15008);
        hmiAck(source, 15009);
        phase(source, "HMI1_ACK");
        source.tick(20008);
        hmiAck(source, 20009);
        listAck(source, 20010);
        phase(source, "LIST_ACK");
        source.tick(25009);
        listAck(source, 25010);
        phase(source, "LIST_READY");
    }

    private static void prolongedLoss() {
        Receiver receiver = new Receiver();
        NavSource source = running(receiver);
        source.nativeState(50, 0, 100);
        timer(source, 200, 125000);
        phase(source, "STOP_ACK");
        check(receiver.resets == 7 && receiver.configures == 1 && receiver.runs == 1,
              "rate limited after more than two minutes without any reset ACK");

        hmiAck(source, 125001);
        source.audioState(49, 1, 125002);
        phase(source, "HMI1_ACK");
        long now = 125003;
        // Five replies could have belonged to the old reset. A sixth reply
        // is genuine proof of at least one current HMI1 completion.
        for (int i = 0; i < 5; i++) {
            hmiAck(source, now);
            phase(source, "HMI1_ACK");
            source.tick(now += 5000);
            now++;
        }
        hmiAck(source, now++);
        listAck(source, now++);
        source.nativeState(50, 1, now++);
        for (int i = 0; i < 5; i++) {
            hmiAck(source, now);
            phase(source, "HMI2_ACK");
            source.tick(now += 5000);
            now++;
        }
        hmiAck(source, now);
        phase(source, "RUNNING");
        check(receiver.configures == 7 && receiver.runs == 7,
              "recovery finishes after permanently missing replies without assuming delivery");
    }

    private static void reentrantServiceLoss() {
        Receiver receiver = new Receiver();
        final NavSource source = start(receiver);
        hmiAck(source, 1);
        source.audioState(49, 1, 2);
        hmiAck(source, 3);
        listAck(source, 4);
        receiver.duringInitialize = new Runnable() {
            public void run() { source.serviceChanged(false, 5); }
        };
        source.nativeState(50, 1, 5);
        phase(source, "WAIT_SERVICE");
        check(receiver.runs == 0, "retired initialization cannot send HMI2 after reentry");
        hmiAck(source, 6);
        phase(source, "WAIT_SERVICE");
        receiver.duringInitialize = null;
        source.serviceChanged(true, 7);
        hmiAck(source, 8);
        finish(source, 9);
    }

    private static void reentrantSamePhase() {
        final Receiver receiver = new Receiver();
        final NavSource source = start(receiver);
        hmiAck(source, 1);
        source.audioState(49, 1, 2);
        hmiAck(source, 3);
        listAck(source, 4);
        receiver.duringInitialize = new Runnable() {
            public void run() {
                receiver.duringInitialize = null;
                source.serviceChanged(false, 5);
                source.serviceChanged(true, 5);
                hmiAck(source, 6);
                source.audioState(49, 1, 7);
                hmiAck(source, 8);
                listAck(source, 9);
                source.nativeState(50, 1, 10);
            }
        };
        source.nativeState(50, 1, 5);
        phase(source, "HMI2_ACK");
        check(receiver.runs == 1, "only new initialization can submit HMI2 even in the same phase");
        hmiAck(source, 11);
        phase(source, "RUNNING");
    }

    public static void main(String[] args) {
        System.setProperty("aidnav.negotiateFirst", "true");
        String test = args[0];
        if (test.equals("timer")) uninterruptedTimer();
        else if (test.equals("silent")) silentRecipientLoss();
        else if (test.equals("startup")) lostStartupAck();
        else if (test.equals("stop")) delayedStopAndAnotherWake();
        else if (test.equals("list")) lostListAndHmiDuringWake();
        else if (test.equals("prolonged")) prolongedLoss();
        else if (test.equals("reentry")) reentrantServiceLoss();
        else if (test.equals("reentry-same-phase")) reentrantSamePhase();
        else throw new IllegalArgumentException(test);
        System.out.println("PASS NavSource " + test);
    }
}
