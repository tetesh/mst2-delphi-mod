package aidnav;

/** Exercises the released NavSD interface with scripted DSI callbacks and a monotonic clock. */
public final class NavSourceRecoveryTest {
    private static final long BUDGET = 8000;

    private static final class Port implements AudioAttachmentPort {
        int reset, configuring, running, lists, audioQueries, nativeQueries, stateWrites;
        boolean video;
        public void hmi(int value) {
            if (value == 0) { reset++; video = false; }
            else if (value == 1) configuring++;
            else if (value == 2) running++;
            else throw new AssertionError("Unexpected HMI state");
        }
        public void query() { nativeQueries++; }
        public void queryAudio() { audioQueries++; }
        public void functionList() { lists++; }
        public void initialize() {}
        public void state(int operation, int rg, boolean video) { stateWrites++; this.video = video; }
    }

    private static void expect(boolean condition, String reason) {
        if (!condition) throw new AssertionError(reason);
    }

    private static void phase(NavSource source, String expected) {
        if (!expected.equals(source.phase()))
            throw new AssertionError("Expected " + expected + ", got " + source.diagnostic());
    }

    private static NavSource start(Port port, boolean persistent) {
        NavSource source = new NavSource(port, BUDGET, persistent);
        expect(source.start(false, 0), "attach");
        source.acknowledge(50, 0, 20, 1);
        phase(source, "AUDIO_READY");
        return source;
    }

    private static void runningFromAudio(NavSource source, long now) {
        source.audioState(49, 1, now++);
        source.acknowledge(50, 0, 20, now++);
        source.acknowledge(50, 3, 0, now++);
        source.nativeState(50, 1, now++);
        source.acknowledge(50, 0, 20, now);
        phase(source, "RUNNING");
    }

    private static void delayedCleanup() {
        Port port = new Port();
        NavSource source = start(port, true);
        runningFromAudio(source, 2);
        source.sourceState(true, 2, false, 10);
        expect(port.video, "source published before loss");

        int writes = port.stateWrites;
        source.nativeState(50, 0, 20);
        phase(source, "STOP_ACK");
        expect(!port.video && source.awaitingReceiverCleanup(), "loss withdraws video");
        expect(port.stateWrites == writes, "explicitly unavailable NavSD receives only HMI0");
        source.tick(20 + BUDGET);
        source.tick(23000);
        source.acknowledge(49, 0, 20, 24000);
        source.acknowledge(50, 3, 0, 24001);
        source.acknowledge(50, 3, 20, 24002);
        source.nativeState(50, 1, 24003);
        source.sourceState(true, 2, false, 24004);
        phase(source, "STOP_ACK");
        expect(port.reset == 4 && !port.video && port.running == 1, "repeat only the pending reset");
        String trace = source.diagnostic();
        expect(trace.indexOf("receiver_cleanup_wait") >= 0 &&
               trace.indexOf("receiver_cleanup_wait") == trace.lastIndexOf("receiver_cleanup_wait"),
               "diagnose a stalled reset once");

        source.acknowledge(50, 0, 20, 30000);
        phase(source, "AUDIO_READY");
        source.acknowledge(50, 0, 20, 30001);
        source.acknowledge(50, 0, 20, 30002);
        phase(source, "AUDIO_READY");
        runningFromAudio(source, 30003);
        expect(!port.video, "do not replay the old video state");

        source.audioState(49, 0, 40000);
        source.tick(70000);
        source.acknowledge(50, 0, 20, 70001);
        source.acknowledge(50, 0, 20, 70002);
        runningFromAudio(source, 70003);
        expect(port.reset == 6 && port.running == 3, "second sleep/wake recovers");
    }

    private static void readinessLostWhileStarting(String at, boolean nativeLoss) {
        Port port = new Port();
        NavSource source = start(port, true);
        source.audioState(49, 1, 2);
        if (!at.equals("HMI1_ACK"))
            source.acknowledge(50, 0, 20, 3);
        if (at.equals("HMI2_ACK")) {
            source.acknowledge(50, 3, 0, 4);
            source.nativeState(50, 1, 5);
        }
        phase(source, at);
        int hmi2AtLoss = port.running;
        if (nativeLoss)
            source.nativeState(50, 0, 10);
        else
            source.audioState(49, 0, 10);
        source.tick(9000);
        phase(source, at);
        expect(port.reset == 1 && !port.video, "do not overlap the pending startup command");
        boolean list = at.equals("LIST_ACK");
        source.acknowledge(50, list ? 0 : 3, list ? 20 : 0, 9001);
        phase(source, at);
        source.acknowledge(50, list ? 3 : 0, list ? 0 : 20, 9002);
        phase(source, "STOP_ACK");
        expect(port.reset == 2 && port.running == hmi2AtLoss + (at.equals("HMI2_ACK") ? 1 : 0),
               "finish retries of the old command, then reset");
        source.tick(50000);
        source.acknowledge(50, 0, 20, 50001);
        source.acknowledge(50, 0, 20, 50002);
        source.acknowledge(50, list ? 3 : 0, list ? 0 : 20, 50003);
        runningFromAudio(source, 50004);
    }

    private static void cleanupStopsWhenCancelled(boolean persistent, boolean transportError) {
        Port port = new Port();
        NavSource source = start(port, persistent);
        runningFromAudio(source, 2);
        source.nativeState(50, 0, 10);
        if (transportError) {
            source.transportError("transport lost", 11);
            source.tick(5010);
            phase(source, "STOP_ACK");
            expect(port.reset == 3, "transport error cannot permanently wedge pending recovery");
            source.acknowledge(50, 0, 20, 5011);
            source.acknowledge(50, 0, 20, 5012);
            runningFromAudio(source, 5013);
            return;
        } else if (persistent)
            source.stop(11);
        source.tick(16000);
        source.acknowledge(50, 0, 20, 17000);
        phase(source, "UNCERTAIN");
        expect(port.reset == 2 && port.running == 1, "no retry after cancel/error");
    }

    private static void cancellationBeforeStartupAck() {
        Port port = new Port();
        NavSource source = start(port, true);
        source.audioState(49, 1, 2);
        source.audioState(49, 0, 3);
        source.stop(4);
        source.acknowledge(50, 0, 20, 5);
        phase(source, "UNCERTAIN");
        expect(port.reset == 1, "cancel pending start without another command");
    }

    private static void firstTickAfterOwnerPause() {
        Port port = new Port();
        NavSource source = start(port, true);
        runningFromAudio(source, 2);
        int audioBefore = port.audioQueries;
        int nativeBefore = port.nativeQueries;
        source.tick(100);
        source.tick(200);
        expect(port.audioQueries == audioBefore && port.nativeQueries == nativeBefore, "no polling while active");

        source.tick(10000);
        phase(source, "RUNNING");
        expect(port.audioQueries == audioBefore + 1 && port.nativeQueries == nativeBefore + 1,
               "probe both native services after owner timer pause");
        source.tick(10100);
        expect(port.audioQueries == audioBefore + 1 && port.nativeQueries == nativeBefore + 1,
               "only one probe per timer gap");
        source.nativeState(50, 0, 10101);
        phase(source, "STOP_ACK");
        source.acknowledge(50, 0, 20, 20000);
        runningFromAudio(source, 20001);
    }

    private static void retryUnansweredWakeChecks() {
        Port port = new Port();
        NavSource source = start(port, true);
        runningFromAudio(source, 2);
        int audio = port.audioQueries;
        int nativeCount = port.nativeQueries;
        source.tick(10000);
        source.nativeState(50, 1, 10001);
        source.tick(14999);
        expect(port.audioQueries == audio + 1, "do not retry every tick");
        source.tick(15000);
        expect(port.nativeQueries == nativeCount + 1 && port.audioQueries == audio + 2,
               "retry the unanswered service only");
        source.tick(20000);
        expect(port.audioQueries == audio + 3, "continue after multiple unanswered observations");
        source.audioState(49, 1, 20100);
        source.acknowledge(50, 3, 0, 20101);
        source.tick(25000);
        expect(port.audioQueries == audio + 4 && port.nativeQueries == nativeCount + 2,
               "resume periodic queries of both services after both replies");
        phase(source, "RUNNING");

        source.tick(35000);
        expect(port.nativeQueries == nativeCount + 3 && port.audioQueries == audio + 5,
               "new wake starts a new check");
        source.nativeState(50, 0, 35001);
        phase(source, "STOP_ACK");
        source.tick(41000);
        expect(port.nativeQueries == nativeCount + 3 && port.audioQueries == audio + 5,
               "wake probes stop during ordered cleanup");
        source.acknowledge(50, 0, 20, 50000);
        source.acknowledge(50, 0, 20, 50001);
        runningFromAudio(source, 50002);
    }

    public static void main(String[] args) {
        System.setProperty("aidnav.negotiateFirst", "true");
        delayedCleanup();
        readinessLostWhileStarting("HMI1_ACK", true);
        readinessLostWhileStarting("LIST_ACK", false);
        readinessLostWhileStarting("HMI2_ACK", true);
        readinessLostWhileStarting("HMI2_ACK", false);
        cleanupStopsWhenCancelled(true, false);
        cleanupStopsWhenCancelled(true, true);
        cleanupStopsWhenCancelled(false, false);
        cancellationBeforeStartupAck();
        firstTickAfterOwnerPause();
        retryUnansweredWakeChecks();
        System.out.println("NavSource recovery: 11 cases passed");
    }
}
