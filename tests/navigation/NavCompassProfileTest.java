package aidnav;

import de.vw.mib.asl.api.bap.dispatcher.BAPDispatcher;
import de.vw.mib.asl.api.bap.timer.Timer;
import de.vw.mib.bap.internal.dispatcher.BAPDispatcherTarget;
import de.vw.mib.bap.mqbab2.common.api.APIFactory;
import de.vw.mib.bap.mqbab2.common.api.APIFactoryInterface;
import de.vw.mib.bap.mqbab2.common.api.car.CarService;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.FSG_Setup_Status;
import de.vw.mib.bap.stream.BitStreamTransformer;
import de.vw.mib.format.FixFormat;
import de.vw.mib.genericevents.AbstractTarget;
import de.vw.mib.genericevents.EventFactory;
import de.vw.mib.genericevents.EventGeneric;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.genericevents.TimerServer;
import de.vw.mib.log4mib.Logger;
import java.io.File;
import java.lang.reflect.Field;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.zip.CRC32;
import org.dsi.ifc.bap.DSIBAP;

/** Exact OEM serializer and normal HMI entry points with substitute service inputs. */
public final class NavCompassProfileTest {
    private static final String DSIBAP_NAME = "org.dsi.ifc.bap.DSIBAP";
    private static final long NONCE = 0x1122334455667788L;
    private static final byte[] LIST_WITHOUT_COMPASS = {0x38, 1, 0x6f, 0, 3, 0, 4, 0};
    private static final byte[] LIST_WITH_COMPASS = {0x38, 1, (byte) 0xef, 0, 3, 0, 4, 0};

    static final class Harness implements InvocationHandler, NavSession.Clock,
            NavEndpoint.MapControl, NavRamTransport.Sink, NavRamTransport.Readiness, NavRamTransport.RouteGuidance {
        final Object[] lastStatus = new Object[256];
        final int[] statusCount = new int[256], queries = new int[51], hmi = new int[3];
        final List<Integer> commands = new ArrayList<Integer>();
        final File directory;
        NavRamTransport ram;
        NavHmiUnit unit;
        BAPDispatcher dispatcher;
        long time;
        int angle = 90, direction = 4, providerLookups, compassReads, errors;
        boolean carUnavailable, formatterUnavailable, lookupFails, readFails, refuseCommand;
        boolean linkageFails, nativeNotStarted, publicationFails, publicationLinkageFails;
        boolean transportUnavailable;
        Runnable duringOperationStatus;
        int compassAttempts, compassRejectedPublications;

        Harness(File directory) { this.directory = directory; }

        void attach() throws Exception {
            attachTo(proxy(BAPDispatcher.class, this));
            unit.setService(proxy(DSIBAP.class, this));
            phase("RESET_ACK");
        }

        void attachTo(BAPDispatcher target) throws Exception {
            NavEndpoint.MapControl control = this;
            if (directory != null) {
                ram = new NavRamTransport(directory, NONCE, this, this);
                ram.requireNativeClock();
                ram.configurePersistent(this);
                control = ram;
            }
            dispatcher = target;
            unit = NavHmiUnit.attach(dispatcher, control, this, 8000);
            unit.bindVideoSession(NONCE);
            unit.enableTrialAutoMap(1000);
        }

        public long now() { return time; }
        public boolean ready() { return unit.readyForSource(); }
        public long routeGuidanceSnapshot() { return unit.routeGuidanceSnapshot(); }
        public boolean offer(byte[] bytes, long at) { return unit.acceptVideoAt(bytes, at); }
        public boolean request(int command) { commands.add(command); return !refuseCommand; }

        public Object invoke(Object proxy, Method method, Object[] args) {
            String name = method.getName();
            if (name.equals("getLogicalControlUnit")) return unit;
            if (name.equals("registerLogicalControlUnits")) {
                unit = (NavHmiUnit) ((List<?>) args[0]).get(0);
                return null;
            }
            if (name.equals("createTimer")) return proxy(Timer.class, this);
            if (name.equals("stop") || name.equals("retrigger")) return null;
            if (name.equals("getCarService") || name.equals("getFixFormatter") ||
                    name.equals("getCarCompassInfoAngle") || name.equals("cnv2Orientation"))
                return HeadingDouble.invoke(this, name, args);
            check(!transportUnavailable, "DSI call attempted through custom LCU while stock proxy unavailable");
            int lcu = (Integer) args[0];
            if (name.equals("getBAPState")) ++queries[lcu];
            else if (name.equals("setHMIState")) {
                check(lcu == 50, "HMI LCU");
                ++hmi[(Integer) args[1]];
            } else if (name.equals("requestError")) {
                check(lcu == 50 && (Integer) args[1] == 39 && (Integer) args[2] == 65, "selection error shape");
                ++errors;
            } else {
                int fid = (Integer) args[1];
                if (fid == 15 && duringOperationStatus != null) {
                    Runnable callback = duringOperationStatus;
                    duringOperationStatus = null;
                    callback.run();
                }
                if (fid == 16) {
                    ++compassAttempts;
                    if (publicationLinkageFails) {
                        ++compassRejectedPublications;
                        throw new NoClassDefFoundError("test CompassInfo publication linkage");
                    }
                    if (publicationFails) {
                        ++compassRejectedPublications;
                        throw new IllegalStateException("test CompassInfo publication unavailable");
                    }
                }
                check(lcu == 50, "status LCU");
                if (name.equals("request")) {
                    check((Integer) args[3] == 7, "scalar status operation");
                    lastStatus[fid] = args[4];
                } else if (name.equals("requestByteSequence")) {
                    check((Integer) args[2] == 7, "sequence status operation");
                    lastStatus[fid] = ((byte[]) args[3]).clone();
                } else throw new AssertionError("Unexpected call " + method);
                ++statusCount[fid];
            }
            return null;
        }

        void phase(String expected) { check(expected.equals(unit.phase()), unit.diagnostic()); }
        void ack(int function, int type) { ++time; unit.acknowledge(50, function, type); }
        void nativeState(int state) { ++time; unit.bapStateStatus(50, state); }
        void get(int lcu, int function, int type) { ++time; unit.indicationVoid(lcu, function, type); }
        void choose(int value) { ++time; unit.indication(50, 39, 0, 0, value); }
        void tick(long elapsed) { time += elapsed; unit.timerFired(0); }
        void audioToList() {
            phase("AUDIO_READY");
            ++time; unit.state(1);
            ack(0, 20);
            phase("LIST_ACK");
            ack(3, 0);
            phase("LIST_READY");
        }
        void running() {
            audioToList();
            nativeState(1);
            phase("HMI2_ACK");
            ack(0, 20);
            phase("RUNNING");
        }
        void state(int operation, int rg, boolean video) {
            check(Integer.valueOf(operation).equals(lastStatus[15]), "operation " + operation);
            check(Integer.valueOf(rg).equals(lastStatus[39]), "RG " + rg + ", got " + lastStatus[39]);
            FSG_Setup_Status setup = new FSG_Setup_Status();
            setup.functionSupport.activationDeactivationOfTheVideoNavigationSupported = video;
            bytes(53, new BitStreamTransformer().toByteArray(setup));
        }
        void bytes(int fid, byte[] expected) {
            byte[] actual = (byte[]) lastStatus[fid];
            check(Arrays.equals(expected, actual), "FID " + fid + " got " + Arrays.toString(actual));
        }
        void status(long serial) throws Exception {
            writeStatus(serial, 1);
            ram.pollOnce();
        }
        void writeStatus(long serial, int token) throws Exception {
            writeStatus(serial, token, 17, 1);
        }
        void writeStatus(long serial, int token, int flags, int epoch) throws Exception {
            ByteBuffer record = ByteBuffer.allocate(48);
            record.putInt(0x414e5633).putInt(flags << 24).putLong(NONCE);
            record.putInt((int) serial).putInt(token).putShort((short) (token == 0 ? 0 : 1));
            record.putShort((short) (token == 0 ? 0 : 32));
            record.putShort((short) 1500).putShort((short) 0).putLong(time).putInt(epoch);
            CRC32 crc = new CRC32();
            crc.update(record.array(), 0, 44);
            record.putInt((int) crc.getValue());
            Files.write(new File(directory, "status.bin").toPath(), record.array());
        }
    }

    // Kept outside Harness so the filtered loader can run MAP without
    // linking the optional classes that are used only by the heading doubles.
    private static final class HeadingDouble {
        static Object invoke(Harness test, String name, Object[] args) {
            if (name.equals("getCarService")) {
                ++test.providerLookups;
                if (test.nativeNotStarted) throw new UnsatisfiedLinkError("test compass service not started");
                if (test.linkageFails) throw new NoClassDefFoundError("test compass provider unavailable");
                if (test.lookupFails) throw new IllegalStateException("test provider unavailable");
                return test.carUnavailable ? null : proxy(CarService.class, test);
            }
            if (name.equals("getFixFormatter")) {
                ++test.providerLookups;
                return test.formatterUnavailable ? null : proxy(FixFormat.class, test);
            }
            if (name.equals("getCarCompassInfoAngle")) {
                ++test.compassReads;
                if (test.readFails) throw new IllegalStateException("test heading temporarily unavailable");
                return test.angle;
            }
            if (name.equals("cnv2Orientation")) {
                check((Integer) args[0] == test.angle % 360, "formatter receives normalized angle");
                return test.direction;
            }
            throw new AssertionError("Unexpected heading call " + name);
        }
    }

    private static <T> T proxy(Class<T> type, InvocationHandler handler) {
        return type.cast(Proxy.newProxyInstance(type.getClassLoader(), new Class<?>[] {type}, handler));
    }
    private static void check(boolean condition, String reason) {
        if (!condition) throw new AssertionError(reason);
    }
    private static void factory(Field field, Harness provider) throws Exception {
        field.set(null, proxy(APIFactoryInterface.class, provider));
    }


    private static void fault(Harness test, String mode) {
        test.carUnavailable = mode.equals("no_car");
        test.formatterUnavailable = mode.equals("no_formatter");
        test.lookupFails = mode.equals("lookup_exception");
        test.readFails = mode.equals("heading_exception");
        test.nativeNotStarted = mode.equals("native_not_started");
        test.linkageFails = mode.equals("class_linkage");
        test.publicationFails = mode.equals("publish_exception");
        test.angle = mode.equals("unknown_heading") ? -1 : mode.equals("publish_exception") ? 180 : 90;
        test.direction = mode.equals("publish_exception") ? 8 : 4;
    }
    private static void mapPublished(Harness test) throws Exception {
        test.ram.publishOnce();
        byte[] record = Files.readAllBytes(new File(test.directory, "command.bin").toPath());
        check(record.length == 32 && record[4] == 3, "actual RAM MAP command");
        check(ByteBuffer.wrap(record).getLong(8) == NONCE, "MAP belongs to this session");
        CRC32 crc = new CRC32(); crc.update(record, 0, 28);
        check((int) crc.getValue() == ByteBuffer.wrap(record).getInt(28), "MAP checksum");
        byte[] rg = Files.readAllBytes(new File(test.directory, "rg-select.bin").toPath());
        check(rg.length == 32 && rg[4] == 3, "actual ANG1 RG3 handoff");
        check(ByteBuffer.wrap(rg).getInt(24) == 1, "RG3 binds the current source token");
        check(ByteBuffer.wrap(rg).getLong(8) == NONCE, "RG3 belongs to this session");
        crc.reset(); crc.update(rg, 0, 28);
        check((int) crc.getValue() == ByteBuffer.wrap(rg).getInt(28), "RG3 checksum");
        test.state(0, 3, true);
        check(test.ready(), "source readiness preserved");
        test.phase("RUNNING");
    }
    private static Harness startMap(Field instance, File directory, String mode) throws Exception {
        Harness test = new Harness(directory);
        fault(test, mode);
        instance.set(null, proxy(APIFactoryInterface.class, test));
        test.attach();
        test.ack(0, 20);
        test.running();
        check(test.providerLookups == 0, "heading not required for startup negotiation");
        test.bytes(3, LIST_WITH_COMPASS);
        test.tick(1001);
        test.status(1);
        mapPublished(test);
        check(test.hmi[0] == 1, "startup has exactly one initial reset");
        return test;
    }
    private static void keepMap(Harness test, long firstSerial, int turns) throws Exception {
        int resets = test.hmi[0];
        for (int turn = 0; turn < turns; ++turn) {
            test.time += 100;
            // Fresh ANV3 records are explicit synthetic native-source inputs.
            test.status(firstSerial + turn);
            test.tick(0);
            mapPublished(test);
            test.phase("RUNNING");
            test.state(0, 3, true);
            check(test.ready(), "heading failure must not revoke readiness");
            check(test.hmi[0] == resets, "heading failure must not reset NavSD");
            check(test.errors == 0, "MAP must not produce a BAP selection error");
        }
    }
    private static void cold(Field instance, File root, String mode) throws Exception {
        File directory = new File(root, "cold-" + mode);
        check(directory.mkdir(), "new scenario directory");
        Harness test = startMap(instance, directory, mode);
        try {
            int attemptsBeforeMap = test.compassAttempts;
            int rejectedBeforeMap = test.compassRejectedPublications;
            keepMap(test, 2, 20);
            check(test.compassAttempts > 0, "real compass polling path was exercised");
            if (mode.equals("publish_exception")) {
                check(test.compassAttempts > attemptsBeforeMap, "CompassInfo attempted during active MAP");
                check(test.compassRejectedPublications > rejectedBeforeMap, "publication exception thrown during active MAP");
            }
            if (mode.equals("healthy")) test.bytes(16, new byte[] {4, 90, 0});
            else if (!mode.equals("publish_exception"))
                test.bytes(16, new byte[] {(byte) 255, 0, 0});
            mapPublished(test);
            System.out.println("PASS cold MAP with " + mode);
        } finally { test.unit.stop(); }
    }
    private static void warm(Field instance, File root, String mode) throws Exception {
        File directory = new File(root, "warm-" + mode);
        check(directory.mkdir(), "new scenario directory");
        Harness test = startMap(instance, directory, "healthy");
        try {
            keepMap(test, 2, 10);
            test.bytes(16, new byte[] {4, 90, 0});
            int beforeFaultAttempts = test.compassAttempts;
            int beforeFaultRejects = test.compassRejectedPublications;
            int beforeFaultLookups = test.providerLookups;
            fault(test, mode);
            keepMap(test, 12, 20);
            check(test.providerLookups > beforeFaultLookups, "provider fault exercised while MAP active");
            check(test.compassAttempts > beforeFaultAttempts, "changed heading publication attempted while MAP active");
            if (mode.equals("publish_exception"))
                check(test.compassRejectedPublications > beforeFaultRejects, "actual warm publication exception thrown");
            if (!mode.equals("publish_exception")) test.bytes(16, new byte[] {(byte) 255, 0, 0});
            int beforeRecoveryAttempts = test.compassAttempts;
            if (mode.equals("publish_exception")) test.publicationFails = false;
            else fault(test, "healthy");
            keepMap(test, 32, 10);
            check(test.compassAttempts > beforeRecoveryAttempts, "heading status retried after failure");
            test.bytes(16, mode.equals("publish_exception") ? new byte[] {8, (byte) 180, 0} : new byte[] {4, 90, 0});
            mapPublished(test);
            System.out.println("PASS active MAP survives " + mode + " and heading recovery");
        } finally { test.unit.stop(); }
    }
    private static void negativeControl(Field instance, File root) throws Exception {
        File directory = new File(root, "negative-native-not-ready");
        check(directory.mkdir(), "new control directory");
        Harness test = new Harness(directory);
        instance.set(null, null);
        try {
            test.attach(); test.ack(0, 20); test.audioToList();
            test.nativeState(0);
            test.phase("ANNOUNCED");
            test.status(1);
            test.choose(3); test.ram.publishOnce();
            check(!new File(directory, "command.bin").exists(), "missing common NavSD cannot grant MAP");
            check(!test.ready(), "negative readiness remains negative");
            byte[] rg = Files.readAllBytes(new File(directory, "rg-select.bin").toPath());
            check(rg[4] != 3, "no RG3 handoff when common NavSD is unavailable");
            System.out.println("PASS negative control: unavailable common NavSD cannot grant MAP");
        } finally { test.unit.stop(); }
    }
    private static void lifecycleAndHeading(Field field) throws Exception {
        Harness test = new Harness(null);
        factory(field, test);
        try {
            test.attach();
            test.ack(0, 20);
            test.audioToList();
            test.bytes(3, LIST_WITH_COMPASS);
            test.nativeState(0);
            test.phase("ANNOUNCED");
            test.tick(1);
            test.get(50, 16, 2);
            test.get(50, 3, 2);
            check(test.statusCount[3] == 2, "FunctionList Get remains available in ANNOUNCED");
            check(test.statusCount[16] == 0 && test.statusCount[39] == 0, "ANNOUNCED publishes no state/FID16");
            test.nativeState(1);
            test.phase("HMI2_ACK");
            test.get(50, 16, 2);
            test.tick(1);
            test.state(3, 0, false);
            check(test.statusCount[16] == 0, "no heading before HMI2 ACK");
            test.ack(0, 20);
            test.state(0, 2, false);
            check(test.unit.routeGuidanceSnapshot() == -1, "RG2 is not a native MAP witness");
            test.get(49, 16, 2);
            test.get(50, 16, 0);
            check(test.statusCount[16] == 0, "FID16 accepts only NavSD Get");
            test.tick(1);
            test.bytes(16, new byte[] {4, 90, 0});
            test.tick(499);
            check(test.compassReads == 1, "500 ms polling cadence");
            test.tick(1);
            check(test.statusCount[16] == 1, "unchanged heading is deduplicated");
            test.get(50, 16, 2);
            check(test.statusCount[16] == 2, "Get forces a status response");
            test.angle = 359; test.direction = 14;
            test.tick(500);
            test.bytes(16, new byte[] {14, 103, 1});
            test.angle = 360; test.direction = 0;
            test.get(50, 16, 2);
            test.bytes(16, new byte[] {0, 0, 0});
            test.angle = -1;
            test.get(50, 16, 2);
            test.bytes(16, new byte[] {(byte) 255, 0, 0});
            test.angle = 90; test.readFails = true;
            test.get(50, 16, 2);
            test.bytes(16, new byte[] {(byte) 255, 0, 0});
            test.unit.indicationError(50, 16, 65);
            test.phase("RUNNING");
            test.bytes(3, LIST_WITH_COMPASS);
        } finally { if (test.unit != null) test.unit.stop(); }
    }

    private static void selections(Field field) throws Exception {
        Harness test = new Harness(null);
        factory(field, test);
        try {
            test.attach();
            test.ack(0, 20);
            test.running();
            test.choose(3);
            check(test.errors == 1 && test.commands.isEmpty(), "compass cannot grant MAP authority");
            test.choose(2);
            check(test.errors == 1 && test.commands.isEmpty(), "compass is local without video");
            test.state(0, 2, false);
            test.unit.videoState(true, false, false, false, true);
            test.choose(3);
            test.state(0, 3, true);
            test.refuseCommand = true;
            test.choose(2);
            check(test.errors == 2, "rejected native release rejects explicit RG2");
            test.state(0, 3, true);
            test.refuseCommand = false;
            test.choose(2);
            test.state(0, 2, true);
            check(test.commands.equals(Arrays.asList(3, 0, 0)), "compass uses only native release 0");
            test.choose(255);
            test.state(0, 0, true);
            test.unit.videoState(false, false, false, false, false);
            test.state(3, 0, false);
            test.unit.videoState(true, true, true, true, true);
            test.choose(3);
            check(test.errors == 3, "temporary state still rejects MAP");
            test.choose(2);
            test.state(0, 2, false);
        } finally { if (test.unit != null) test.unit.stop(); }
    }

    private static void permanentRecoveryAndAutoMap(Field field, File directory) throws Exception {
        Harness test = new Harness(directory);
        factory(field, test);
        try {
            test.attach();
            test.ack(0, 20);
            test.audioToList();
            test.nativeState(1);
            test.nativeState(0);
            test.tick(9000);
            test.phase("HMI2_ACK");
            check(test.hmi[0] == 1 && test.statusCount[16] == 0, "do not overlap startup ACK with HMI0");
            test.ack(3, 20);
            test.phase("HMI2_ACK");
            test.ack(0, 20);
            test.phase("STOP_ACK");
            check(test.hmi[0] == 2, "send HMI0 only after pending startup mutation");
            test.ack(0, 20);
            test.phase("STOP_ACK");
            test.ack(0, 20);
            test.running();
            test.state(0, 2, false);
            test.choose(2);
            test.tick(1001);
            test.status(1);
            test.state(0, 2, true);
            check(!new File(directory, "command.bin").exists(), "explicit Compass suppresses automatic MAP");
            test.choose(3);
            test.ram.publishOnce();
            byte[] map = Files.readAllBytes(new File(directory, "command.bin").toPath());
            check(map[4] == 3, "fresh source still accepts explicit MAP");
            test.state(0, 3, true);
            int beforeNative = test.queries[50], beforeAudio = test.queries[49];
            test.tick(9000);
            check(test.queries[50] == beforeNative + 1 && test.queries[49] == beforeAudio + 1,
                  "first wake tick still probes Native50 and Audio49");
            int stateWrites = test.statusCount[39], headingWrites = test.statusCount[16];
            test.nativeState(0);
            test.phase("STOP_ACK");
            check(test.statusCount[39] == stateWrites, "native loss sends no additional state tuple");
            test.get(50, 16, 2);
            test.tick(9000);
            check(test.statusCount[16] == headingWrites, "no FID16 during cleanup");
            test.ack(0, 20);
            test.ack(0, 20);
            test.running();
            test.state(0, 2, false);
            test.tick(1);
            check(test.statusCount[16] == headingWrites + 1, "recovery invalidates the old heading cache");
        } finally { if (test.unit != null) test.unit.stop(); }
    }

    private static byte[] ready(Harness test, int type, int reference) throws Exception {
        byte[] record = Files.readAllBytes(new File(test.directory, "ready.bin").toPath());
        ByteBuffer bytes = ByteBuffer.wrap(record);
        CRC32 crc = new CRC32();
        crc.update(record, 0, 28);
        check(record.length == 32 && record[4] == type && bytes.getLong(8) == NONCE &&
              bytes.getInt(20) == reference && bytes.getInt(28) == (int) crc.getValue(),
              "current nonce, checksum and source reference on ready" + type);
        return record;
    }

    private static void freshTokenAfterRecovery(File directory) throws Exception {
        check(directory.mkdir(), "new token test directory");
        Harness test = new Harness(directory);
        try {
            test.attach();
            test.writeStatus(1, 5);
            test.ram.pollOnce();
            check(!new File(directory, "ready.bin").exists(), "startup waiting emits no explicit ready0");
            test.ack(0, 20);
            test.running();
            test.ram.publishOnce();
            ready(test, 3, 1);
            check(!new File(directory, "command.bin").exists(), "ready without MAP intent");

            test.writeStatus(2, 5);
            test.ram.readOnce();
            test.nativeState(0);
            test.phase("STOP_ACK");
            test.ram.publishOnce();
            ready(test, 0, 2);
            test.ack(0, 20);
            test.running();
            test.ram.postOnce();
            test.ram.publishOnce();
            byte[] withdrawn = ready(test, 0, 2);
            check(!test.ready(), "new HMI RUNNING alone cannot reactivate the old token");

            test.writeStatus(3, 6);
            test.ram.readOnce();
            test.ram.publishOnce();
            check(Arrays.equals(withdrawn, ready(test, 0, 2)), "unapplied token emits no new readiness");
            test.ram.postOnce();
            test.ram.publishOnce();
            ready(test, 3, 3);
            check(test.ready(), "owner applied the new native token after negotiation");
            check(!new File(directory, "command.bin").exists(), "no automatic selection during holdoff");
            test.choose(3);
            test.ram.publishOnce();
            byte[] map = Files.readAllBytes(new File(directory, "command.bin").toPath());
            check(map[4] == 3 && ByteBuffer.wrap(map).getInt(20) == 3, "new MAP references only the new leg");
        } finally { if (test.unit != null) test.unit.stop(); }
        System.out.println("PASS pre-MAP ready0 retires old ANV3 and ready3/MAP require a new applied token");
    }

    private static void serviceAndOwnership(File directory) throws Exception {
        check(directory.mkdir(), "new attachment test directory");
        Harness test = new Harness(directory);
        Harness next = new Harness(null);
        try {
            test.attach();
            test.unit.setService(null);
            test.phase("WAIT_SERVICE");
            test.tick(60000);
            check(test.hmi[0] == 1, "no submission to a known disconnected service");
            test.unit.setService(proxy(DSIBAP.class, next));
            test.phase("STOP_ACK");
            test.ack(0, 20);
            test.phase("STOP_ACK");
            check(next.hmi[0] == 1 && next.queries[49] == 0, "late old-service ACK cannot finish new reset");
            test.ack(0, 20);
            test.running();
            check(next.hmi[1] == 1 && next.hmi[2] == 1 && next.statusCount[3] == 1 &&
                  test.hmi[1] == 0 && test.statusCount[3] == 0, "replacement service receives every new operation");

            AudioNativeObserver.serviceGone();
            test.phase("RUNNING");
            test.tick(5100);
            check(next.queries[49] == 2 && next.queries[50] == 2, "observer rebind polls genuine services");
            AudioNativeObserver.observed(49, 0);
            test.phase("STOP_ACK");
            test.ack(0, 20);
            test.phase("AUDIO_READY");
            test.tick(100);
            AudioNativeObserver.observed(49, 1);
            test.phase("HMI1_ACK");
            NavHmiUnit.beforeRegistryPut(50, new Object(), test.dispatcher);
            test.phase("BLOCKED");
            test.ack(0, 20);
            test.tick(30000);
            check(next.statusCount[3] == 1 && !test.ready(), "retired owner cannot reuse a late ACK or restart");
        } finally { if (test.unit != null) test.unit.stop(); }
        System.out.println("PASS service replacement carries ACK debt and actual registry loss bars further sends");
    }

    private static void setField(Class<?> type, Object target, String name, Object value) throws Exception {
        Field field = type.getDeclaredField(name);
        field.setAccessible(true);
        field.set(target, value);
    }

    private static void exactDispatcherRecovery(File directory) throws Exception {
        check(directory.mkdir(), "new exact dispatcher test directory");
        Harness test = new Harness(directory);
        BAPDispatcherTarget dispatcher = new BAPDispatcherTarget();
        BAPDispatcherTarget foreign = new BAPDispatcherTarget();
        DSIBAP service = proxy(DSIBAP.class, test);
        Logger logger = proxy(Logger.class, (object, method, args) ->
            method.getReturnType() == Boolean.TYPE ? Boolean.FALSE : null);
        TimerServer timers = proxy(TimerServer.class, (object, method, args) -> null);
        setField(AbstractTarget.class, dispatcher, "logger", logger);
        setField(AbstractTarget.class, dispatcher, "mEventContext", proxy(GenericEvents.class,
            (object, method, args) -> method.getName().equals("getTimerServer") ? timers : null));
        setField(BAPDispatcherTarget.class, dispatcher, "genericEventFactory",
                 proxy(EventFactory.class, (object, method, args) -> new EventGeneric()));
        setField(BAPDispatcherTarget.class, dispatcher, "dsibap", service);
        try {
            test.attachTo(dispatcher);
            test.phase("WAIT_SERVICE");
            dispatcher.registered(DSIBAP_NAME, 0);
            test.phase("RESET_ACK");
            test.ack(0, 20);
            test.running();
            test.writeStatus(1, 5);
            test.ram.pollOnce();
            ready(test, 3, 1);
            check(test.unit.getService() == service, "stock first registration passes exact proxy");

            dispatcher.asyncException(1, "generic test exception", 0);
            test.phase("RUNNING");
            foreign.unregistered(DSIBAP_NAME, 0);
            dispatcher.unregistered("org.dsi.ifc.other.DSITest", 0);
            dispatcher.unregistered(DSIBAP_NAME, 1);
            test.phase("RUNNING");
            check(test.ready() && test.hmi[0] == 1, "generic exception and other service identities preserve healthy MAP");

            test.transportUnavailable = true;
            dispatcher.unregistered(DSIBAP_NAME, 0);
            test.phase("WAIT_SERVICE");
            check(!test.ready(), "genuine callback withdraws readiness before stock registration returns");
            dispatcher.unregistered(DSIBAP_NAME, 0);
            test.ram.publishOnce();
            ready(test, 0, 1);
            test.tick(60000);
            check(test.hmi[0] == 1, "no HMI mutation while disconnected");

            test.transportUnavailable = false;
            dispatcher.registered(DSIBAP_NAME, 0);
            test.phase("STOP_ACK");
            check(test.unit.getService() == service && test.hmi[0] == 2, "same stock proxy starts real recovery");
            check(!test.ready(), "registered alone cannot publish ready3");
            test.ack(0, 20);
            test.running();
            test.writeStatus(2, 5);
            test.ram.pollOnce();
            ready(test, 0, 2);
            check(!test.ready(), "previous positive token remains revoked after complete new HMI handshake");
            test.writeStatus(3, 6);
            test.ram.pollOnce();
            ready(test, 3, 3);
            check(test.ready(), "new applied token is ready");

            dispatcher.unregistered(DSIBAP_NAME, 0);
            dispatcher.registered(DSIBAP_NAME, 0);
            test.ack(0, 20);
            test.audioToList();
            int starts = test.hmi[2], info = test.statusCount[38];
            test.duringOperationStatus = () -> {
                dispatcher.unregistered(DSIBAP_NAME, 0);
                dispatcher.registered(DSIBAP_NAME, 0);
            };
            test.nativeState(1);
            test.phase("STOP_ACK");
            check(test.hmi[2] == starts && test.statusCount[38] == info,
                  "outer initialization cannot send another status or HMI2 after same-proxy reentry");
            test.ack(0, 20);
            test.running();
        } finally {
            test.transportUnavailable = false;
            if (test.unit != null) test.unit.stop();
        }
        System.out.println("PASS exact dispatcher unregister/registered(same DSIBAP) and isolated generic exception");
    }

    private static void withoutCompass(Field field, File directory) throws Exception {
        check(directory.mkdir(), "new test directory");
        Harness test = new Harness(directory);
        factory(field, test);
        try {
            test.attach();
            test.ack(0, 20);
            test.running();
            test.bytes(3, LIST_WITHOUT_COMPASS);
            test.state(3, 0, false);
            test.get(50, 16, 2);
            test.tick(1001);
            test.status(1);
            mapPublished(test);
            test.choose(2);
            check(test.errors == 1, "unsupported Compass selection is rejected");
            mapPublished(test);
            check(test.providerLookups == 0 && test.compassAttempts == 0, "heading unused");
            System.out.println("PASS ordinary MAP with compass disabled");
        } finally { test.unit.stop(); }
    }

    private static void uninitializedOemServices(Field field, File directory) throws Exception {
        check(directory.mkdir(), "new test directory");
        Harness test = new Harness(directory);
        // Let the real OEM singleton initialize with its regular services unstarted.
        field.set(null, null);
        try {
            test.attach();
            test.ack(0, 20);
            test.running();
            test.bytes(3, LIST_WITH_COMPASS);
            test.tick(1001);
            test.status(1);
            mapPublished(test);
            test.bytes(16, new byte[] {(byte) 255, 0, 0});
            keepMap(test, 2, 20);
            System.out.println("PASS MAP with real OEM factory and uninitialized heading services");
        } finally { test.unit.stop(); }
    }

    /** Entry point used only via NavCompassLinkageTest's isolated loader. */
    public static void runLinkageCase(String[] args) throws Exception {
        System.setProperty("aidnav.negotiateFirst", "true");
        check(new File(System.getProperty("java.library.path")).list().length == 0, "empty added-native-library directory");
        File directory = new File(args[0]);
        check(directory.mkdir(), "new test directory");
        boolean compass = args[1].equals("enabled");
        String scenario = args[2];
        Harness test = new Harness(directory);
        test.publicationLinkageFails = scenario.equals("publication_linkage");
        test.attach();
        try {
            test.ack(0, 20);
            test.running();
            byte[] capabilities = compass ? LIST_WITH_COMPASS : LIST_WITHOUT_COMPASS;
            test.tick(1001);
            test.status(1);
            mapPublished(test);
            int rejected = test.compassRejectedPublications;
            if (compass && test.publicationLinkageFails) check(rejected > 0, "FID16 timer publication failed");
            test.get(50, 16, 2);
            if (compass && test.publicationLinkageFails) {
                check(test.compassRejectedPublications == rejected + 1, "FID16 Get publication failed");
                test.publicationLinkageFails = false;
                test.get(50, 16, 2);
            }
            if (compass && !scenario.equals("CompassInfo_Status")) test.bytes(16, new byte[] {(byte) 255, 0, 0});
            else check(test.compassAttempts == 0, "unavailable or disabled FID16 never reaches DSIBAP");
            test.bytes(3, capabilities);
            test.get(50, 3, 2);
            test.bytes(3, capabilities);
            keepMap(test, 2, 10);
            check(test.hmi[0] == 1, "no extra NavSD reset");
        } finally { test.unit.stop(); }
    }

    private static void writeParking(Harness test, int leg, long stamp) throws Exception {
        ByteBuffer record = ByteBuffer.allocate(32);
        record.putInt(0x41504b31).putLong(NONCE).putInt(leg).putLong(stamp).putInt(0);
        writeBridge(test, "park.bin", record);
    }

    private static void writeParkAck(Harness test, int leg, int next, int token, int revision) throws Exception {
        ByteBuffer record = ByteBuffer.allocate(40);
        record.putInt(0x41504131).putLong(NONCE).putInt(leg).putInt(next).putInt(revision).putInt(token).putLong(test.time);
        writeBridge(test, "park-ack.bin", record);
    }

    private static void writeBridge(Harness test, String name, ByteBuffer record) throws Exception {
        CRC32 crc = new CRC32();
        crc.update(record.array(), 0, record.position());
        record.putInt((int) crc.getValue());
        Files.write(new File(test.directory, name).toPath(), record.array());
    }

    private static ByteBuffer bridge(Harness test, String name) throws Exception {
        return ByteBuffer.wrap(Files.readAllBytes(new File(test.directory, name).toPath()));
    }

    private static void parkedMap(Field instance, File directory, boolean early, int cancel) throws Exception {
        check(directory.mkdir(), "new parked MAP fixture directory");
        Harness test = new Harness(directory);
        factory(instance, test);
        try {
            test.attach();
            test.ack(0, 20);
            test.running();
            test.tick(1001);
            test.status(1);
            mapPublished(test);

            test.choose(0);
            test.choose(3);
            test.ram.publishOnce();
            check(bridge(test, "command.bin").get(4) == 3, "rapid MAP replaces an unissued withdrawal");
            test.choose(0);
            test.ram.publishOnce();
            ByteBuffer withdrawal = bridge(test, "command.bin");
            check(withdrawal.get(4) == 0, "native withdrawal");
            if (early) test.choose(3);

            test.time += 280;
            test.status(2);
            test.ram.publishOnce();
            ByteBuffer resend = bridge(test, "command.bin");
            check(resend.get(4) == 0 && resend.getInt(16) > withdrawal.getInt(16) &&
                    resend.getInt(20) == 2, "missed withdrawal replayed against the same fresh leg");
            test.time += 100;
            test.writeStatus(3, 0, 0, 2);
            test.ram.pollOnce();
            File intent = new File(directory, "park-intent.bin");
            writeParking(test, 1, test.time - 1501);
            if (!early) test.choose(3);
            test.ram.publishOnce();
            check(!intent.exists(), "stale or absent CLEAN granted a new request");
            check(bridge(test, "command.bin").get(4) == 0, "MAP was issued while parked");
            writeParking(test, 1, test.time);
            Files.write(intent.toPath(), new byte[] {1, 2, 3});
            test.ram.publishOnce();
            ByteBuffer input = bridge(test, "park-intent.bin");
            check(input.capacity() == 40, "truncated intent mailbox repaired");
            int revision = input.getInt(16);
            check(input.getInt(12) == 1 && revision != 0 && input.getInt(20) == 3, "new request for the clean leg");

            if (cancel == 5) {
                test.choose(3);
                writeParking(test, 2, test.time);
                test.ram.publishOnce();
                ByteBuffer retry = bridge(test, "park-intent.bin");
                check(retry.getInt(12) == 2 && retry.getInt(16) > revision && retry.getInt(20) == 3,
                        "repeat choice before the newer CLEAN is read binds that new leg");
                return;
            }
            if (cancel == 6) {
                test.time += 100;
                ByteBuffer replug = ByteBuffer.allocate(52);
                replug.putInt(0x41505231).putLong(NONCE).putLong(1).putInt(101).putInt(102)
                        .putInt(2).putInt(16).putInt(17).putLong(test.time);
                writeBridge(test, "recovery.bin", replug);
                test.writeStatus(4, 2, 17, 3);
                test.ram.pollOnce();
                test.tick(0);
                test.ram.publishOnce();
                ByteBuffer command = bridge(test, "command.bin");
                check(command.get(4) == 3 && command.getInt(20) == 4,
                        "confirmed replug replaced the waiting parked negotiation");
                return;
            }
            if (cancel == 1) {
                test.choose(0);
                test.ram.publishOnce();
                ByteBuffer revoked = bridge(test, "park-intent.bin");
                check(revoked.getInt(20) == 0 && revoked.getInt(16) > revision, "cancel overtakes the parked request");
            }
            test.time += 100;
            writeParkAck(test, 1, 2, 2, revision + 7);
            test.writeStatus(4, 2, 17, 3);
            test.ram.pollOnce();
            test.tick(0);
            test.ram.publishOnce();
            check(bridge(test, "command.bin").get(4) == 0, "wrong revision granted MAP");

            test.time += 100;
            writeParkAck(test, 1, 3, 2, revision);
            test.writeStatus(5, 2, 17, 3);
            test.ram.pollOnce();
            test.tick(0);
            test.ram.publishOnce();
            check(bridge(test, "command.bin").get(4) == 0, "wrong generation granted MAP");

            test.time += 100;
            writeParkAck(test, 1, 2, 2, revision);
            test.writeStatus(6, 2, 17, 3);
            test.ram.readOnce();
            test.ram.publishOnce();
            check(bridge(test, "command.bin").get(4) == 0, "new MAP before HMI applied this source");
            test.ram.postOnce();
            test.tick(0);
            if (cancel == 2) test.choose(0);
            int reference = 6;
            if (cancel == 7) {
                Files.write(new File(directory, "status.bin").toPath(), new byte[] {1, 2, 3});
                test.ram.readOnce();
                test.choose(3);
                test.time += 100;
                reference = 7;
                test.writeStatus(reference, 2, 17, 3);
                test.ram.pollOnce();
                test.tick(0);
            }
            test.ram.publishOnce();
            ByteBuffer command = bridge(test, "command.bin");
            if (cancel == 0 || cancel == 3 || cancel == 4 || cancel == 7) {
                check(command.get(4) == 3 && command.getInt(20) == reference, "manual return uses the fresh new leg");
                test.tick(0);
                test.ram.publishOnce();
                check(bridge(test, "command.bin").getInt(16) == command.getInt(16), "park ACK reused");
            } else {
                check(command.get(4) == 0, "old user request survived cancellation");
            }
            if (cancel == 3 || cancel == 4) {
                test.time += 100;
                test.writeStatus(7, 0, 0, 4);
                test.ram.pollOnce();
                if (cancel == 3) {
                    test.choose(3);
                    writeParking(test, 2, test.time);
                    test.ram.publishOnce();
                    ByteBuffer retry = bridge(test, "park-intent.bin");
                    check(retry.getInt(12) == 2 && retry.getInt(16) > revision && retry.getInt(20) == 3,
                            "new manual choice after failed reentry binds the next clean leg");
                    test.time += 100;
                    writeParkAck(test, 2, 3, 3, retry.getInt(16));
                }
                test.writeStatus(8, 3, 17, 5);
                test.ram.pollOnce();
                if (cancel == 4) test.choose(3);
                test.tick(0);
                test.ram.publishOnce();
                check(bridge(test, "command.bin").getInt(20) == 8,
                        cancel == 3 ? "fresh MAP after second clean leg" : "ordinary recovery after manual return");
            }
            check(test.hmi[0] == 1, "raw source return must not reset NavSD");
        } finally { test.unit.stop(); }
    }

    private static void coldMap(Field instance, File directory) throws Exception {
        check(directory.mkdir(), "new cold MAP fixture directory");
        Harness test = new Harness(directory);
        factory(instance, test);
        try {
            test.attach();
            test.ack(0, 20);
            test.running();
            test.tick(1001);
            test.choose(0);
            test.choose(3);
            test.status(1);
            mapPublished(test);
            check(!new File(directory, "park-intent.bin").exists(), "no CLEAN dependency at startup");
        } finally { test.unit.stop(); }
    }

    public static void main(String[] args) throws Exception {
        System.setProperty("aidnav.negotiateFirst", "true");
        check(new File(System.getProperty("java.library.path")).list().length == 0, "empty added-native-library directory");
        Field instance = APIFactory.class.getDeclaredField("INSTANCE"); instance.setAccessible(true);
        Object original = instance.get(null);
        try {
            String[] modes = {"healthy", "no_car", "no_formatter", "unknown_heading",
                "lookup_exception", "heading_exception", "native_not_started", "class_linkage", "publish_exception"};
            File root = new File(args[0]); check(root.mkdir(), "new test root");
            if (args[1].equals("parked")) {
                parkedMap(instance, new File(root, "late-return"), false, 0);
                parkedMap(instance, new File(root, "early-return"), true, 0);
                parkedMap(instance, new File(root, "cancel-parked"), true, 1);
                parkedMap(instance, new File(root, "cancel-before-map"), true, 2);
                parkedMap(instance, new File(root, "repeated-clean"), true, 3);
                parkedMap(instance, new File(root, "ordinary-new-source"), true, 4);
                parkedMap(instance, new File(root, "reselect-before-parking-is-read"), true, 5);
                parkedMap(instance, new File(root, "ordinary-replug-wins"), true, 6);
                parkedMap(instance, new File(root, "reselect-during-torn-status"), true, 7);
                coldMap(instance, new File(root, "cold-map"));
                System.out.println("PASS: first and repeated CLEAN, cancellation, stale proof, delayed withdrawal, normal return and cold MAP");
                return;
            }
            exactDispatcherRecovery(new File(root, "dispatcher"));
            if (args[1].equals("dispatcher")) return;
            if (args[1].equals("recovery")) {
                freshTokenAfterRecovery(new File(root, "new-token"));
                serviceAndOwnership(new File(root, "owner"));
                return;
            }
            freshTokenAfterRecovery(new File(root, "new-token"));
            serviceAndOwnership(new File(root, "owner"));
            if (args[1].equals("disabled")) {
                withoutCompass(instance, new File(root, "profile-disabled"));
                return;
            }
            lifecycleAndHeading(instance);
            selections(instance);
            File explicit = new File(root, "explicit-and-recovery");
            check(explicit.mkdir(), "new explicit-case directory");
            permanentRecoveryAndAutoMap(instance, explicit);
            uninitializedOemServices(instance, new File(root, "uninitialized-oem-services"));
            for (String mode : modes) cold(instance, root, mode);
            for (String mode : modes) if (!mode.equals("healthy")) warm(instance, root, mode);
            negativeControl(instance, root);
            System.out.println("PASS compass lifecycle, selection, recovery and 18 heading/MAP scenarios; fresh native-source and DSI inputs are substituted, added NAV libraries absent");
        } finally { instance.set(null, original); }
    }
}
