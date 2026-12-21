package aidnav;

import aidnav.guidance.AaGuidance;
import aidnav.guidance.CarPlayGuidanceInput;
import aidnav.guidance.GuidanceFileInput;
import aidnav.guidance.GuidanceIngress;
import aidnav.guidance.GuidanceSnapshot;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.DistanceToNextManeuver_Status;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.TimeToDestination_Status;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.TurnToInfo_Status;
import de.vw.mib.bap.stream.BitStreamTransformer;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.nio.file.attribute.FileTime;
import java.util.Arrays;
import java.util.zip.CRC32;

/** Native TurnToInfo Status/Get with the OEM serializer and substituted phone inputs. */
public final class NavGuidanceTextTest {
    private static final long BOOT = 0x1122334455667788L;
    private static final String INSETS =
            "safe_area_left=0\nsafe_area_right=0\nsafe_area_top=0\nsafe_area_bottom=0\n";
    private static final String AA = "hide_app_turn_card=true\ndpi=130\n" + INSETS;
    private static final String CP = "scene=map-only\nmaneuver_layout=topAligned\nshow_speed_limit=false\n" + INSETS;
    private static final String MATRIX =
            "[android-auto.aid-10]\n" + AA + "show_street_name=false\n" +
            "[android-auto.aid-12]\n" + AA + "show_street_name=true\n" +
            "[carplay.aid-10]\n" + CP + "show_street_name=true\n" +
            "[carplay.aid-12]\n" + CP + "show_street_name=false\n";

    private static void check(boolean ok, String detail) {
        if (!ok) throw new AssertionError(detail);
    }

    private static NavGuidanceSettings config(File file, String text) throws Exception {
        Files.write(file.toPath(), text.getBytes(StandardCharsets.UTF_8));
        return NavGuidanceSettings.read(file);
    }

    private static void expects(NavGuidanceSettings settings, boolean aa, boolean cp, String reason) {
        check(settings.showStreetName(CarPlayGuidanceInput.AA) == aa, settings.diagnostic);
        check(settings.showStreetName(CarPlayGuidanceInput.CARPLAY) == cp, settings.diagnostic);
        check(!settings.showStreetName(CarPlayGuidanceInput.NONE), settings.diagnostic);
        check(settings.diagnostic.contains(reason), settings.diagnostic);
    }

    private static void settings(File root) throws Exception {
        File file = new File(root, "projection.conf");
        expects(NavGuidanceSettings.read(file), true, true, "missing-file");
        expects(config(file, "active_video_profile=aid-10\n" + MATRIX), false, true, "configured");
        expects(config(file, "active_video_profile=aid-12\r\n" + MATRIX.replace("\n", "\r\n")),
                true, false, "profile=aid-12");
        expects(config(file, "active_video_profile=aid-10\nactive_video_profile_source=config\n"
                + "active_video_profile_coding=unknown\n\n" + MATRIX), false, true, "configured");
        expects(config(file, "active_video_profile=aid-12\nactive_video_profile_source=coding\n"
                + "active_video_profile_coding=resolution_3\n\n" + MATRIX), true, false, "configured");
        expects(config(file, "active_video_profile=aid-12\nactive_video_profile_coding=resolution_1\n" + MATRIX),
                true, true, "invalid-settings");
        String old = MATRIX.replaceAll("show_street_name=(true|false)\n", "");
        expects(config(file, old), true, true, "missing-profile");
        expects(config(file, old.substring(0, old.indexOf("[carplay.aid-12]"))), true, true, "missing-profile");
        expects(config(file, "active_video_profile=aid-10\n" + old), true, true, "missing-setting");
        expects(config(file, MATRIX), true, true, "missing-profile");
        expects(config(file, "active_video_profile=auto\n" + MATRIX), true, true, "invalid-profile");
        expects(config(file, "active_video_profile=aid-10\nactive_video_profile=aid-12\n" + MATRIX),
                true, true, "invalid-settings");
        expects(config(file, "active_video_profile=aid-10\n" + MATRIX + "show_street_name=true\n"),
                true, true, "invalid-settings");
        expects(config(file, "active_video_profile=aid-10\n" + MATRIX + "unknown=false\n"),
                true, true, "invalid-settings");
        expects(config(file, "active_video_profile=aid-10\n" + MATRIX.replace("dpi=130", "dpi=500")),
                true, true, "invalid-settings");
        expects(config(file, "active_video_profile=aid-10\n" + MATRIX + "#" + repeated("a", 1536)),
                true, true, "invalid-file");
        config(file, "active_video_profile=aid-10\n" + MATRIX);
        File link = new File(root, "projection.link");
        Files.createSymbolicLink(link.toPath(), file.toPath());
        expects(NavGuidanceSettings.read(link), true, true, "unsafe-file");
    }

    private static String repeated(String text, int count) {
        StringBuilder out = new StringBuilder();
        for (int i = 0; i < count; ++i) out.append(text);
        return out.toString();
    }

    private static byte[] concat(byte[]... parts) {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        for (byte[] part : parts) out.write(part, 0, part.length);
        return out.toByteArray();
    }

    private static byte[] text(int field, String value) {
        return message(field, value.getBytes(StandardCharsets.UTF_8));
    }

    private static byte[] message(int field, byte[] body) {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        out.write(field << 3 | 2);
        int length = body.length;
        while (length >= 128) {
            out.write((length & 127) | 128);
            length >>>= 7;
        }
        out.write(length);
        out.write(body, 0, body.length);
        return out.toByteArray();
    }

    private static byte[] step(int type, String road, String instruction) {
        return message(1, concat(message(1, new byte[] {8, (byte)type}),
                instruction == null ? new byte[0] : message(2, text(1, instruction)),
                road == null ? new byte[0] : message(4, text(1, road))));
    }

    private static byte[] rawStep(byte[] instructionField, byte[] roadNames) {
        return message(1, concat(message(1, new byte[] {8, 7}),
                message(2, instructionField), message(4, roadNames)));
    }

    private static byte[] position() {
        return concat(message(1, message(1, new byte[] {8, 70})), message(3, text(1, "Current Road")));
    }

    private static void aaIdentity() {
        AaGuidance aa = new AaGuidance((generation, service, channel) -> true, 12000, 900000);
        check(aa.begin(1, 16, true, 1) == AaGuidance.Result.ACCEPTED, "AA begin");
        check(aa.opened(1, 16, 16, 1) == AaGuidance.Result.ACCEPTED, "AA opened");
        aa.message(1, 16, GuidanceIngress.STATUS, new byte[] {8, 1}, 2);

        String prefix = repeated("Ж", 38);
        String first = prefix + " first";
        aa.message(1, 16, GuidanceIngress.STATE, step(7, "", first), 3);
        aa.message(1, 16, GuidanceIngress.POSITION, position(), 4);
        GuidanceSnapshot shown = aa.snapshot();
        check(shown.road.isEmpty() && first.equals(shown.instruction) && shown.distanceMeters == 70,
                "separate full next instruction and distance");
        GuidanceSnapshot hidden = shown.presented(1, false);
        check(first.equals(hidden.instruction) && hidden.distanceMeters == 70 && hidden.active,
                "presentation leaves input intact");
        aa.message(1, 16, GuidanceIngress.STATE, step(7, "", prefix + " second"), 5);
        check(aa.snapshot().distanceMeters == -1, "different instruction beyond display prefix clears distance");
        aa.message(1, 16, GuidanceIngress.STATE, step(7, "Road", first), 6);
        aa.message(1, 16, GuidanceIngress.POSITION, position(), 7);
        aa.message(1, 16, GuidanceIngress.STATE, step(7, "Road", null), 8);
        check(aa.snapshot().distanceMeters == 70 && aa.snapshot().instruction.isEmpty(),
                "optional text can disappear without changing a named step");
        aa.message(1, 16, GuidanceIngress.STATE, step(7, "Road", prefix + " second"), 9);
        check(aa.snapshot().distanceMeters == -1 && aa.snapshot().instruction.endsWith(" second"),
                "different instruction on the same road clears distance through text omission");
        aa.message(1, 16, GuidanceIngress.POSITION, position(), 10);
        aa.message(1, 16, GuidanceIngress.STATE, step(7, "Other", prefix + " second"), 11);
        check(aa.snapshot().distanceMeters == -1, "same arrow and instruction on another road clears distance");
        aa.message(1, 16, GuidanceIngress.STATE, step(7, "Road", first), 12);
        aa.message(1, 16, GuidanceIngress.POSITION, position(), 13);
        aa.expire(20008);
        check(aa.snapshot().distanceMeters == -1 && aa.snapshot().active && aa.snapshot().road.equals("Road"),
                "field expiry preserves the unchanged maneuver");
        aa.expire(60000, 2);
        check(aa.snapshot().active && aa.snapshot().distanceMeters == -1,
                "wrong generation cannot renew source authority");
        aa.expire(900013, 2);
        check(!aa.snapshot().active && aa.snapshot().instruction.isEmpty(), "AA route-idle without proof");
        aa.message(1, 16, GuidanceIngress.STATE, step(7, "Road", first), 900014, 1);
        aa.expire(900015, 1);
        check(!aa.snapshot().active, "fresh lease and STATE cannot revive a timed-out route");
    }

    private static byte[] angleStep(int type, int angle) {
        return message(1, concat(message(1, new byte[] {8, (byte)type, 16, 1, 24, (byte)angle}),
                message(4, text(1, "Alias Road"))));
    }

    private static void aaRawManeuverIdentity() {
        AaGuidance aa = new AaGuidance((generation, service, channel) -> true, 12000, 900000);
        check(aa.begin(1, 16, true, 1) == AaGuidance.Result.ACCEPTED, "AA begin wire identity");
        check(aa.opened(1, 16, 16, 1) == AaGuidance.Result.ACCEPTED, "AA opened wire identity");
        aa.message(1, 16, GuidanceIngress.STATUS, new byte[] {8, 1}, 2, 1);

        byte[] metres = message(1, message(1, new byte[] {8, (byte)250, 1}));
        long now = 3;
        byte[] first = step(5, "Alias Road", null);
        aa.message(1, 16, GuidanceIngress.STATE, first, now++, 1);
        AaGuidance.Snapshot descriptor = aa.snapshot();
        int[] aliases = {13, 21};
        for (int type : aliases) {
            aa.message(1, 16, GuidanceIngress.POSITION, metres, now++, 1);
            check(aa.snapshot().distanceMeters == 250, "estimate before same-symbol step");
            aa.message(1, 16, GuidanceIngress.STATE, step(type, "Alias Road", null), now++, 1);
            AaGuidance.Snapshot next = aa.snapshot();
            check(next.maneuver.mainElement == descriptor.maneuver.mainElement && next.maneuver.direction == descriptor.maneuver.direction,
                    "same displayed symbol at new wire type " + type);
            check(next.active && next.distanceMeters == -1, "new wire type clears distance " + type);
        }
        aa.message(1, 16, GuidanceIngress.POSITION, metres, now++, 1);
        aa.message(1, 16, GuidanceIngress.STATE,
                message(1, concat(message(1, new byte[] {8, 21, 24, 90}),
                        message(4, text(1, "Alias Road")))), now++, 1);
        check(aa.snapshot().distanceMeters == 250, "angle field is immaterial for a non-angle-bearing type");

        // Roundabout angle 90 rounds to the same display direction as 91.
        // Without an explicit angle, exit ordinal 1 also displays 90.
        aa.message(1, 16, GuidanceIngress.STATE,
                message(1, concat(message(1, new byte[] {8, 33, 16, 1}),
                        message(4, text(1, "Alias Road")))), now++, 1);
        AaGuidance.Snapshot ordinal = aa.snapshot();
        aa.message(1, 16, GuidanceIngress.POSITION, metres, now++, 1);
        aa.message(1, 16, GuidanceIngress.STATE, angleStep(33, 90), now++, 1);
        AaGuidance.Snapshot angle = aa.snapshot();
        check(angle.maneuver.direction == ordinal.maneuver.direction && angle.distanceMeters == -1,
                "absent to explicit roundabout angle changes identity behind the same arrow");
        aa.message(1, 16, GuidanceIngress.POSITION, metres, now++, 1);
        aa.message(1, 16, GuidanceIngress.STATE, angleStep(33, 91), now++, 1);
        check(aa.snapshot().maneuver.direction == angle.maneuver.direction && aa.snapshot().distanceMeters == -1,
                "changed roundabout angle clears distance before display rounding");
        aa.message(1, 16, GuidanceIngress.POSITION, metres, now++, 1);
        aa.message(1, 16, GuidanceIngress.STATE, angleStep(35, 91), now, 1);
        check(aa.snapshot().active && aa.snapshot().distanceMeters == -1,
                "other angle-bearing wire type clears the previous estimate");
    }

    private static void aaFullRoadIdentity(boolean modern) {
        AaGuidance aa = new AaGuidance((generation, service, channel) -> true, 12000, 900000);
        check(aa.begin(1, 16, modern, 1) == AaGuidance.Result.ACCEPTED, "AA begin full road");
        check(aa.opened(1, 16, 16, 1) == AaGuidance.Result.ACCEPTED, "AA opened full road");
        aa.message(1, 16, GuidanceIngress.STATUS, new byte[] {8, 1}, 2, 1);

        String prefix = repeated("A", 72) + "🙂";
        String road1 = prefix + " East", road2 = prefix + " West";
        byte[] first = modern ? step(7, road1, null) : concat(text(1, road1), new byte[] {16, 1, 24, 4});
        byte[] next = modern ? step(7, road2, null) : concat(text(1, road2), new byte[] {16, 1, 24, 4});
        byte[] rawMetres = {8, (byte)250, 1};
        byte[] metres = modern ? message(1, message(1, rawMetres)) : rawMetres;
        int turnMessage = modern ? GuidanceIngress.STATE : GuidanceIngress.TURN;
        int distanceMessage = modern ? GuidanceIngress.POSITION : GuidanceIngress.DISTANCE;
        aa.message(1, 16, turnMessage, first, 3, 1);
        aa.message(1, 16, distanceMessage, metres, 4, 1);
        aa.message(1, 16, turnMessage, first, 5, 1);
        check(aa.snapshot().road.equals(prefix) && aa.snapshot().distanceMeters == 250,
                "same full road retains distance and the 76-byte prefix");
        aa.message(1, 16, turnMessage, next, 6, 1);
        check(aa.snapshot().active && aa.snapshot().road.equals(prefix) && aa.snapshot().distanceMeters == -1,
                "changed UTF-8 road after 76-byte display prefix clears distance");
    }

    private static void aaMalformedText() {
        AaGuidance aa = new AaGuidance((generation, service, channel) -> true, 12000, 900000);
        check(aa.begin(1, 16, true, 1) == AaGuidance.Result.ACCEPTED, "AA begin malformed text cases");
        check(aa.opened(1, 16, 16, 1) == AaGuidance.Result.ACCEPTED, "AA opened malformed text cases");
        aa.message(1, 16, GuidanceIngress.STATUS, new byte[] {8, 1}, 2);
        aa.message(1, 16, GuidanceIngress.STATE, step(7, "OK", "X"), 3);
        aa.message(1, 16, GuidanceIngress.POSITION, position(), 4);
        int descriptor = aa.snapshot().maneuver.mainElement;
        byte[] bad = message(1, new byte[] {(byte)0xff});
        byte[] shortScalar = message(1, new byte[] {(byte)0xe2, (byte)0x82});
        byte[] sample = rawStep(bad, text(1, "OK"));
        check(aa.message(1, 16, GuidanceIngress.STATE, sample, 5) == AaGuidance.Result.ACCEPTED,
                "invalid UTF-8 instruction does not reject the step");
        check(aa.snapshot().road.equals("OK") && aa.snapshot().instruction.isEmpty() &&
                aa.snapshot().maneuver.mainElement == descriptor && aa.snapshot().distanceMeters == 70,
                "same road preserves arrow and distance when instruction is malformed");

        sample = rawStep(text(1, "New Turn"), shortScalar);
        check(aa.message(1, 16, GuidanceIngress.STATE, sample, 6) == AaGuidance.Result.ACCEPTED &&
                aa.snapshot().road.isEmpty() && aa.snapshot().instruction.equals("New Turn") &&
                aa.snapshot().distanceMeters == -1 && aa.snapshot().maneuver.mainElement == descriptor,
                "incomplete scalar within a road field preserves new step and valid instruction");

        sample = rawStep(bad, concat(shortScalar, text(1, "Next Name")));
        check(aa.message(1, 16, GuidanceIngress.STATE, sample, 7) == AaGuidance.Result.ACCEPTED &&
                aa.snapshot().road.equals("Next Name") && aa.snapshot().instruction.isEmpty(),
                "valid repeated road follows a malformed optional name");

        byte[][] malformed = {
            rawStep(new byte[] {10, 4, 'x'}, text(1, "OK")),
            rawStep(concat(bad, text(1, "duplicate")), text(1, "OK")),
            rawStep(new byte[] {8, 12}, text(1, "OK"))
        };
        for (int i = 0; i < malformed.length; ++i) {
            check(aa.message(1, 16, GuidanceIngress.STATE, malformed[i], 8 + i) == AaGuidance.Result.MALFORMED &&
                    aa.snapshot().turnEvent == -1, "text framing, duplicate or wrong wire still reject the step");
        }

        check(aa.begin(2, 16, false, 11) == AaGuidance.Result.ACCEPTED, "legacy AA begin");
        check(aa.opened(2, 16, 16, 11) == AaGuidance.Result.ACCEPTED, "legacy AA opened");
        aa.message(2, 16, GuidanceIngress.STATUS, new byte[] {8, 1}, 12);
        sample = concat(bad, new byte[] {16, 1, 24, 4});
        check(aa.message(2, 16, GuidanceIngress.TURN, sample, 13) == AaGuidance.Result.ACCEPTED &&
                aa.snapshot().turnEvent == 4 && aa.snapshot().road.isEmpty(),
                "legacy bad optional road preserves the arrow");
    }

    private static void crc(ByteBuffer bytes) {
        CRC32 crc = new CRC32();
        crc.update(bytes.array(), 0, bytes.capacity() - 4);
        bytes.putInt(bytes.capacity() - 4, (int)crc.getValue());
    }

    private static ByteBuffer cpRoute(int version, int flags, int state, int index, String turn) {
        ByteBuffer bytes = ByteBuffer.allocate(636);
        bytes.putInt(0x43505131).putShort((short)version).putShort((short)636);
        bytes.putLong(BOOT).putLong(45).putLong(2).putLong(1).putLong(1);
        bytes.putLong(1).putLong(state == 0 ? 0 : 1).putInt(11).putInt(flags);
        bytes.putInt(state).putInt(index).putInt(80).putInt(1200).putInt(400);
        bytes.putInt(1).putInt(1000).putInt(-1).putInt(-1);
        byte[] current = "CP Current Road".getBytes(StandardCharsets.UTF_8);
        byte[] effective = turn.getBytes(StandardCharsets.UTF_8);
        bytes.putShort((short)current.length).putShort((short)effective.length).put(current);
        bytes.position(368);
        bytes.put(effective);
        bytes.putLong(624, 1);
        crc(bytes);
        return bytes;
    }

    private static GuidanceSnapshot cpDecode(ByteBuffer bytes, long boot) throws Exception {
        Class<?> routeClass = Class.forName("aidnav.guidance.CarPlayRoute");
        Method decode = routeClass.getDeclaredMethod("decode", byte[].class, long.class);
        decode.setAccessible(true);
        Object route = decode.invoke(null, bytes.array(), boot);
        if (route == null) return null;
        Method snapshot = routeClass.getDeclaredMethod("snapshot", long.class);
        snapshot.setAccessible(true);
        return (GuidanceSnapshot)snapshot.invoke(route, 100L);
    }

    private static void cpVersions() throws Exception {
        for (int version = 1; version <= 3; ++version) {
            int flags = version == 2 ? 7 : 3;
            GuidanceSnapshot snapshot = cpDecode(cpRoute(version, flags, 1, 0, "CP Road"), BOOT);
            check(snapshot != null && snapshot.road.equals("CP Road") && snapshot.instruction.isEmpty(),
                    "CP road version " + version);
        }
        GuidanceSnapshot fallback = cpDecode(cpRoute(3, 15, 1, 0, "CP Turn"), BOOT);
        check(fallback != null && fallback.road.isEmpty() && fallback.instruction.equals("CP Turn"),
                "CP v3 roundabout and instruction flags can coexist");
        check(cpDecode(cpRoute(3, 3, 2, 0, ""), BOOT).instruction.isEmpty(), "CP arrival clears");
        ByteBuffer[] bad = {
            cpRoute(1, 11, 1, 0, "CP Turn"), cpRoute(2, 15, 1, 0, "CP Turn"),
            cpRoute(3, 19, 1, 0, "CP Turn"), cpRoute(3, 11, 1, 0, ""),
            cpRoute(3, 11, 1, -1, "CP Turn"), cpRoute(3, 11, 2, 0, "CP Turn"),
            cpRoute(3, 9, 0, -1, "CP Turn"), cpRoute(3, 3, 1, -1, "CP Turn")
        };
        for (ByteBuffer bytes : bad) check(cpDecode(bytes, BOOT) == null, "malformed CP flags/text");
        ByteBuffer raw = cpRoute(3, 11, 1, 0, "CP Turn");
        check(cpDecode(raw, BOOT + 1) == null, "CP wrong boot rejected");
        raw.put(368, (byte)0xff);
        check(cpDecode(raw, BOOT) == null, "CP bad CRC rejected");
        crc(raw);
        check(cpDecode(raw, BOOT) == null, "CP malformed UTF-8 rejected with valid CRC");
        raw = cpRoute(3, 11, 1, 0, "CP Turn");
        raw.put(400, (byte)1);
        crc(raw);
        check(cpDecode(raw, BOOT) == null, "CP nonzero trailing padding rejected");
    }

    private static void write(File root, String name, byte[] bytes) throws Exception {
        File staging = new File(root, name + ".new");
        Files.write(staging.toPath(), bytes);
        Files.move(staging.toPath(), new File(root, name).toPath(),
                StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
    }

    private static void carPlaySession(File root, int serial, long securityAt, long now,
                                       byte[] route, int flags) throws Exception {
        ByteBuffer bytes = ByteBuffer.allocate(100);
        bytes.putInt(0x43504232).putInt(100).putLong(BOOT).putLong(now)
             .putLong(46).putLong(1).putLong(securityAt);
        if ((flags & 2) != 0) {
            ByteBuffer cp = ByteBuffer.wrap(route);
            bytes.putLong(cp.getLong(16)).putLong(cp.getLong(24)).putLong(cp.getLong(624))
                 .putInt(21).putInt(cp.getInt(64)).putInt(serial).putInt(flags).putLong(now);
        } else {
            bytes.position(72);
            bytes.putInt(21).putInt(0).putInt(serial).putInt(flags);
        }
        crc(bytes);
        write(root, "cp-route.session", bytes.array());
    }

    private static void aaSession(File root, long generation, long opened, long now,
                                  boolean active) throws Exception {
        ByteBuffer bytes = ByteBuffer.allocate(40);
        bytes.putInt(active ? 0x41414c31 : 0x41414c30).putLong(BOOT)
             .putLong(generation).putLong(opened).putLong(now);
        crc(bytes);
        write(root, "aa-companion-guidance-1122334455667788.live", bytes.array());
    }

    private static void aaOpen(File root, long generation, long now, int kind) throws Exception {
        check(GuidanceIngress.offerAt(generation, 16, kind, null, now), "AA OPEN");
        aaSession(root, generation, now, now, true);
    }

    private static byte[] fid18(int value, int unit) {
        DistanceToNextManeuver_Status field = new DistanceToNextManeuver_Status();
        field.distanceToNextManeuver.distance = value;
        field.distanceToNextManeuver.unit = unit;
        field.validityInformation.distanceToNextManeuverValid = unit != 255;
        return new BitStreamTransformer().toByteArray(field);
    }

    private static void checkDistance(NavCompassProfileTest.Harness test, int value, int unit) {
        byte[] expected = fid18(value, unit);
        test.bytes(18, expected);
        int sequence = test.statusCount[18];
        test.get(50, 18, 2);
        check(test.statusCount[18] == sequence + 1, "FID18 Get replied");
        test.bytes(18, expected);
    }

    private static Object field(Class<?> owner, Object instance, String name) throws Exception {
        Field field = owner.getDeclaredField(name);
        field.setAccessible(true);
        return field.get(instance);
    }

    private static final class AaFileFixture {
        final File root;
        final byte[] ring = new byte[8 * (44 + GuidanceIngress.MAX_BODY + 4)];
        long serial;

        AaFileFixture(File root) { this.root = root; }

        void record(long generation, long at, int kind, byte[] body) throws Exception {
            ByteBuffer record = ByteBuffer.allocate(44 + body.length + 4);
            record.putInt(0x41474432).putLong(BOOT).putLong(generation).putLong(++serial).putLong(at)
                    .putShort((short)16).putShort((short)kind).putInt(body.length).put(body);
            crc(record);
            int offset = (int)((serial - 1) % 8) * (44 + GuidanceIngress.MAX_BODY + 4);
            System.arraycopy(record.array(), 0, ring, offset, record.capacity());
            write(root, "aa-companion-guidance-1122334455667788.bin", ring);
        }

        void heartbeat(GuidanceFileInput input, long generation, long opened, long at) throws Exception {
            aaSession(root, generation, opened, at, true);
            // Probe the new heartbeat's lease at a time when the preceding stamp is stale.
            for (int retry = 0; retry < 200; ++retry) {
                if (input.continuitySince(generation, opened, at + 2999) != 0) return;
                Thread.sleep(5);
            }
            throw new AssertionError("Navigation heartbeat was not consumed at " + at);
        }
    }

    private static void distanceLifetime(File root) throws Exception {
        check(root.mkdir(), "new AA lifetime directory");
        System.setProperty("aidnav.companionGuidanceDir", root.getAbsolutePath());
        write(root, "aa-permanent-boot.identity", "1122334455667788\n".getBytes(StandardCharsets.US_ASCII));
        NavCompassProfileTest.Harness test = new NavCompassProfileTest.Harness(null);
        try {
            test.attach();
            test.ack(0, 20);
            test.running();
            NavSession session = (NavSession)field(NavHmiUnit.class, test.unit, "session");
            NavGuidance guidance = (NavGuidance)field(NavSession.class, session, "guidance");
            GuidanceFileInput input = (GuidanceFileInput)field(NavGuidance.class, guidance, "input");
            AaFileFixture file = new AaFileFixture(root);
            long generation = 30, opened = test.time;
            byte[] empty = new byte[0];
            file.record(generation, opened, GuidanceIngress.OPEN_MODERN, empty);
            file.record(generation, opened, GuidanceIngress.STATUS, new byte[] {8, 1});
            file.record(generation, opened, GuidanceIngress.STATE, concat(step(7, "Stationary", null),
                    message(2, text(1, "Goal"))));
            byte[] metres250 = message(1, message(1, new byte[] {8, (byte)250, 1}));
            file.record(generation, opened, GuidanceIngress.POSITION, concat(metres250,
                    message(2, concat(message(1, new byte[] {8, 100}), new byte[] {24, 120}))));
            file.heartbeat(input, generation, opened, opened);
            await(test, "Stationary", "routeAuthority=aa-live");
            checkDistance(test, 2500, 0);
            byte[] itinerary = ((byte[])test.lastStatus[22]).clone();
            byte[] unknownEta = new BitStreamTransformer().toByteArray(new TimeToDestination_Status());
            check(!Arrays.equals(itinerary, unknownEta), "destination ETA initially valid");
            int distanceStatuses = test.statusCount[18];
            for (int passed = 2500; passed <= 905000; passed += 2500) {
                file.heartbeat(input, generation, opened, opened + passed);
                test.time = opened + passed;
                test.tick(0);
                if (passed == 15000 || passed == 62500 || passed == 905000) {
                    check(test.statusCount[18] == distanceStatuses, "silent same step does not resend FID18");
                    checkDistance(test, 2500, 0);
                    distanceStatuses = test.statusCount[18];
                    test.bytes(22, unknownEta);
                }
            }

            // Exercise the new decoder distinctions through the live HMI owner.
            offer(generation, GuidanceIngress.POSITION, message(3, text(1, "Current Road")));
            offer(generation, GuidanceIngress.POSITION, message(1, new byte[] {16, 20}));
            test.tick(1);
            check(test.statusCount[18] == distanceStatuses, "missing distance leaves FID18 alone");
            offer(generation, GuidanceIngress.POSITION, metres250);
            test.tick(1);
            check(test.statusCount[18] == distanceStatuses, "repeated distance leaves FID18 alone");
            checkDistance(test, 2500, 0);
            offer(generation, GuidanceIngress.POSITION, message(1, message(1, new byte[] {8, (byte)0xce, 9})));
            test.tick(1);
            checkDistance(test, 12, 1);
            offer(generation, GuidanceIngress.POSITION, message(1, message(1, empty)));
            test.tick(1);
            checkDistance(test, -1, 255);
            offer(generation, GuidanceIngress.POSITION, metres250);
            test.tick(1);
            checkDistance(test, 2500, 0);
            offer(generation, GuidanceIngress.POSITION, message(1, message(1, new byte[] {8, 0})));
            test.tick(1);
            checkDistance(test, -1, 255);

            offer(generation, GuidanceIngress.POSITION, metres250);
            test.tick(1);
            long breakAt = test.time + 3500;
            file.heartbeat(input, generation, opened, breakAt);
            test.time = breakAt;
            test.tick(0);
            checkDistance(test, -1, 255);
            test.bytes(20, fid20(""));
            // A real ACTIVE can recover. A heartbeat or ordinary step alone cannot.
            offer(generation, GuidanceIngress.STATE, step(7, "After gap", null));
            offer(generation, GuidanceIngress.POSITION, metres250);
            test.tick(1);
            checkDistance(test, -1, 255);
            offer(generation, GuidanceIngress.STATUS, new byte[] {8, 1});
            offer(generation, GuidanceIngress.STATE, step(7, "After gap", null));
            offer(generation, GuidanceIngress.POSITION, metres250);
            test.tick(1);
            checkDistance(test, 2500, 0);
            test.tick(3000);
            checkDistance(test, -1, 255);
            test.bytes(20, fid20(""));
            file.heartbeat(input, generation, opened, test.time);
            test.tick(1);
            checkDistance(test, -1, 255);

            offer(generation, GuidanceIngress.STATUS, new byte[] {8, 1});
            offer(generation, GuidanceIngress.STATE, step(7, "Before stop", null));
            offer(generation, GuidanceIngress.POSITION, metres250);
            test.tick(1);
            checkDistance(test, 2500, 0);
            offer(generation, GuidanceIngress.STATUS, new byte[] {8, 2});
            file.heartbeat(input, generation, opened, test.time);
            test.tick(1);
            checkDistance(test, -1, 255);
            offer(generation, GuidanceIngress.STATE, step(7, "Pending", null));
            offer(generation, GuidanceIngress.POSITION, metres250);
            test.tick(1);
            checkDistance(test, -1, 255);
            offer(generation, GuidanceIngress.STATUS, new byte[] {8, 1});
            test.tick(1);
            checkDistance(test, 2500, 0);
            offer(generation, GuidanceIngress.GAP, null);
            test.tick(1);
            checkDistance(test, -1, 255);
            offer(generation, GuidanceIngress.STATE, step(7, "After input gap", null));
            offer(generation, GuidanceIngress.POSITION, metres250);
            test.tick(1);
            checkDistance(test, -1, 255);
            offer(generation, GuidanceIngress.STATUS, new byte[] {8, 1});
            offer(generation, GuidanceIngress.STATE, step(7, "Before disconnect", null));
            offer(generation, GuidanceIngress.POSITION, metres250);
            test.tick(1);
            checkDistance(test, 2500, 0);
            offer(generation, GuidanceIngress.CLOSE, null);
            test.tick(1);
            checkDistance(test, -1, 255);

            ++generation;
            opened = ++test.time;
            aaOpen(root, generation, opened, GuidanceIngress.OPEN);
            file.heartbeat(input, generation, opened, opened);
            offer(generation, GuidanceIngress.TURN, concat(text(1, "New phone"), new byte[] {16, 1, 24, 4}));
            offer(generation, GuidanceIngress.DISTANCE, new byte[] {8, (byte)250, 1});
            test.tick(1);
            checkDistance(test, -1, 255);
            offer(generation, GuidanceIngress.STATUS, new byte[] {8, 1});
            test.tick(1);
            checkDistance(test, 2500, 0);
            offer(generation, GuidanceIngress.DISTANCE, new byte[] {16, 20});
            test.tick(1);
            checkDistance(test, -1, 255);
            aaSession(root, generation, opened, test.time, false);
            await(test, "", "routeAuthority=aa-session-unavailable");
            checkDistance(test, -1, 255);
        } finally {
            test.unit.stop();
        }
    }

    private static void checkStatusAndGet(NavCompassProfileTest.Harness test, byte[] expected) {
        test.bytes(20, expected);
        int sequence = test.statusCount[20];
        test.get(50, 20, 2);
        check(test.statusCount[20] == sequence + 1, "FID20 Get replied");
        test.bytes(20, expected);
    }

    private static byte[] fid20(String text) {
        TurnToInfo_Status field = new TurnToInfo_Status();
        field.turnToInfo.setContent(text);
        field.signPost.setContent("");
        return new BitStreamTransformer().toByteArray(field);
    }

    private static void offer(long generation, int kind, byte[] data) {
        check(GuidanceIngress.offer(generation, 16, kind, data), "AA ingress " + kind);
    }

    private static void await(NavCompassProfileTest.Harness test, String expected,
                              String diagnostic) throws Exception {
        byte[] payload = fid20(expected);
        for (int retry = 0; retry < 100; ++retry) {
            test.tick(1);
            if (test.unit.diagnostic().contains(diagnostic) && Arrays.equals(payload, (byte[])test.lastStatus[20])) {
                checkStatusAndGet(test, payload);
                return;
            }
            Thread.sleep(10);
        }
        throw new AssertionError("Native guidance was not published " + diagnostic + " " + test.unit.diagnostic());
    }

    private static void awaitAuthority(NavCompassProfileTest.Harness test, String diagnostic) throws Exception {
        for (int retry = 0; retry < 100; ++retry) {
            test.tick(1);
            if (test.unit.diagnostic().contains(diagnostic)) return;
            Thread.sleep(10);
        }
        throw new AssertionError("Metadata heartbeat was not consumed " + diagnostic);
    }

    private static NavGuidanceSettings.Monitor attachSettings(NavHmiUnit unit, File file) throws Exception {
        Field sessionField = NavHmiUnit.class.getDeclaredField("session");
        Field guidanceField = NavSession.class.getDeclaredField("guidance");
        Field monitorField = NavGuidance.class.getDeclaredField("settingsMonitor");
        sessionField.setAccessible(true);
        guidanceField.setAccessible(true);
        monitorField.setAccessible(true);
        Object guidance = guidanceField.get(sessionField.get(unit));
        ((NavGuidanceSettings.Monitor)monitorField.get(guidance)).close();
        NavGuidanceSettings.Monitor monitor = new NavGuidanceSettings.Monitor(file);
        monitorField.set(guidance, monitor);
        return monitor;
    }

    private static void awaitProfile(NavGuidanceSettings.Monitor settings, String profile) throws Exception {
        long deadline = System.currentTimeMillis() + 4000;
        String expected = "profile=" + profile;
        while (!settings.current().diagnostic.contains(expected) && System.currentTimeMillis() < deadline) {
            Thread.sleep(10);
        }
        check(settings.current().diagnostic.contains(expected), settings.current().diagnostic);
    }

    private static void atomicSettings(File file, String text, FileTime modified) throws Exception {
        File next = File.createTempFile("projection-", ".tmp", file.getParentFile());
        Files.write(next.toPath(), text.getBytes(StandardCharsets.UTF_8));
        Files.setLastModifiedTime(next.toPath(), modified);
        Files.move(next.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
    }

    private static void matrix(File root, boolean aid10, long generation, byte[] cpFixture) throws Exception {
        check(root.mkdir(), "new projection directory");
        System.setProperty("aidnav.companionGuidanceDir", root.getAbsolutePath());
        String profile = aid10 ? "aid-10" : "aid-12";
        File settingsFile = new File(root, "projection.conf");
        String original = "active_video_profile=" + profile + "\nactive_video_profile_source=config\n"
                + "active_video_profile_coding=unknown\n\n" + MATRIX;
        config(settingsFile, original);
        write(root, "aa-permanent-boot.identity", "1122334455667788\n".getBytes(StandardCharsets.US_ASCII));
        write(root, "cp-route.snapshot", cpFixture);

        NavCompassProfileTest.Harness test = new NavCompassProfileTest.Harness(null);
        try {
            test.attach();
            NavGuidanceSettings.Monitor monitor = attachSettings(test.unit, settingsFile);
            awaitProfile(monitor, profile);
            test.ack(0, 20);
            test.running();
            aaOpen(root, generation, test.time, GuidanceIngress.OPEN_MODERN);
            offer(generation, GuidanceIngress.STATUS, new byte[] {8, 1});
            offer(generation, GuidanceIngress.STATE, concat(step(7, "Next Road", "First Turn"),
                    step(8, "Later Road", "Later Turn")));
            await(test, aid10 ? "" : "Next Road", "routeAuthority=aa-live");
            check(test.unit.diagnostic().contains(aid10 ? "phone=aa source=hidden active=true reason=disabled-by-setting" :
                    "phone=aa source=road active=true reason=available"), "AA road visibility diagnostic");
            check(test.unit.diagnostic().contains("roadChars=9 instructionChars=10"),
                    "AA candidate lengths are logged");

            if (aid10) {
                FileTime unchangedTime = Files.getLastModifiedTime(settingsFile.toPath());
                String updated = original.replace("active_video_profile=aid-10", "active_video_profile=aid-12");
                atomicSettings(settingsFile, updated, unchangedTime);
                awaitProfile(monitor, "aid-12");
                await(test, "Next Road", "routeAuthority=aa-live");
                atomicSettings(settingsFile, updated.replace("dpi=130", "dpi=500"), unchangedTime);
                Thread.sleep(1200);
                check(monitor.current().diagnostic.contains("profile=aid-12"),
                        "a transient invalid replacement keeps the last valid projection settings");
                checkStatusAndGet(test, fid20("Next Road"));
                atomicSettings(settingsFile, original, unchangedTime);
                awaitProfile(monitor, "aid-10");
                await(test, "", "routeAuthority=aa-live");
            }

            offer(generation, GuidanceIngress.STATE, concat(step(7, "", "First Turn"),
                    step(8, "Later Road", "Later Turn")));
            offer(generation, GuidanceIngress.POSITION, position());
            test.tick(1);
            checkStatusAndGet(test, fid20(aid10 ? "" : "First Turn"));

            offer(generation, GuidanceIngress.STATE,
                    rawStep(text(1, "First Turn"), message(1, new byte[] {(byte)0xff})));
            test.tick(1);
            checkStatusAndGet(test, fid20(aid10 ? "" : "First Turn"));

            long cpOpened = ++test.time;
            carPlaySession(root, 1, cpOpened, test.time, cpFixture, 3);
            await(test, aid10 ? "CP Turn" : "", "routeAuthority=carplay-bound");
            check(test.unit.diagnostic().contains(aid10 ?
                    "phone=carplay source=instruction active=true reason=available" :
                    "phone=carplay source=hidden active=true reason=disabled-by-setting"),
                    "CarPlay visibility diagnostic follows selected source");
            carPlaySession(root, 2, cpOpened, test.time, cpFixture, 0);
            await(test, "", "routeAuthority=carplay-session-unavailable");
            offer(generation, GuidanceIngress.CLOSE, null);
            ++generation;
            aaOpen(root, generation, ++test.time, GuidanceIngress.OPEN_MODERN);
            offer(generation, GuidanceIngress.STATUS, new byte[] {8, 1});
            offer(generation, GuidanceIngress.STATE, step(7, "", "First Turn"));
            await(test, aid10 ? "" : "First Turn", "routeAuthority=aa-live");
            check(test.unit.diagnostic().contains("profile=" + profile) &&
                  !test.unit.diagnostic().contains("First Turn") &&
                  !test.unit.diagnostic().contains("CP Turn"), "diagnostic excludes phone text");

            offer(generation, GuidanceIngress.STATE, step(7, "", repeated("Ж", 37) + "🙂suffix"));
            test.tick(1);
            checkStatusAndGet(test, fid20(aid10 ? "" : repeated("Ж", 37)));

            offer(generation, GuidanceIngress.STATE, step(7, "", null));
            offer(generation, GuidanceIngress.POSITION, position());
            test.tick(1);
            checkStatusAndGet(test, fid20(""));

            offer(generation, GuidanceIngress.STATE, step(7, null, "Before arrival"));
            test.tick(1);
            checkStatusAndGet(test, fid20(aid10 ? "" : "Before arrival"));
            offer(generation, GuidanceIngress.STATE, step(39, null, "Arrived"));
            test.tick(1);
            checkStatusAndGet(test, fid20(""));
            check(test.unit.diagnostic().contains("phone=aa source=empty active=true reason=arrived"),
                    "arrival diagnostic records the reason for clearing native text");

            offer(generation, GuidanceIngress.STATE, step(7, "", "Before stop"));
            offer(generation, GuidanceIngress.STATUS, new byte[] {8, 2});
            test.tick(1);
            checkStatusAndGet(test, fid20(""));
            offer(generation, GuidanceIngress.CLOSE, null);
            aaOpen(root, generation + 1, ++test.time, GuidanceIngress.OPEN);
            offer(generation + 1, GuidanceIngress.STATUS, new byte[] {8, 1});
            offer(generation + 1, GuidanceIngress.TURN,
                    concat(text(1, "Legacy Road"), new byte[] {16, 1, 24, 4}));
            await(test, aid10 ? "" : "Legacy Road", "routeAuthority=aa-live");
            offer(generation + 1, GuidanceIngress.CLOSE, null);
            test.tick(1);
            checkStatusAndGet(test, fid20(""));
        } finally {
            test.unit.stop();
        }
    }

    private static void offView(File root) throws Exception {
        check(root.mkdir(), "new off-view directory");
        System.setProperty("aidnav.companionGuidanceDir", root.getAbsolutePath());
        File settingsFile = new File(root, "projection.conf");
        config(settingsFile, "active_video_profile=aid-10\n" +
                MATRIX.replace("show_street_name=false", "show_street_name=true"));
        write(root, "aa-permanent-boot.identity", "1122334455667788\n".getBytes(StandardCharsets.US_ASCII));
        NavCompassProfileTest.Harness test = new NavCompassProfileTest.Harness(null);
        try {
            test.attach();
            awaitProfile(attachSettings(test.unit, settingsFile), "aid-10");
            test.ack(0, 20);
            test.running();
            long opened = test.time, aa = 20;
            aaOpen(root, aa, opened, GuidanceIngress.OPEN_MODERN);
            offer(aa, GuidanceIngress.STATUS, new byte[] {8, 1});
            offer(aa, GuidanceIngress.STATE, concat(step(7, "AA first while hidden", null),
                    message(2, text(1, "Goal"))));
            offer(aa, GuidanceIngress.POSITION, concat(position(), message(2,
                    concat(message(1, new byte[] {8, 100}), new byte[] {24, 120}))));
            await(test, "AA first while hidden", "routeAuthority=aa-live");
            Object activeAA = test.lastStatus[17];
            byte[] etaAA = ((byte[])test.lastStatus[22]).clone();
            test.unit.videoState(true, true, true, false, true);
            test.choose(3);
            test.choose(0);
            test.unit.videoState(false, false, false, false, false);
            test.tick(1);
            check(java.util.Objects.deepEquals(activeAA, test.lastStatus[17]) &&
                  Arrays.equals(etaAA, (byte[])test.lastStatus[22]), "hide video preserves AA route and ETA");
            checkStatusAndGet(test, fid20("AA first while hidden"));
            // Advance beyond every old video/metadata lease without another OPEN.
            test.time += 60000;
            aaSession(root, aa, opened, test.time, true);
            awaitAuthority(test, "routeAuthority=aa-live");
            offer(aa, GuidanceIngress.STATUS, new byte[] {8, 1});
            offer(aa, GuidanceIngress.STATE, step(8, "AA changed while hidden", null));
            await(test, "AA changed while hidden", "routeAuthority=aa-live");
            aaSession(root, aa, opened, test.time, false);
            await(test, "", "routeAuthority=aa-session-unavailable");
            offer(aa, GuidanceIngress.CLOSE, null);

            long cpOpened = ++test.time;
            ByteBuffer cp = cpRoute(3, 11, 1, 0, "CP first while hidden");
            cp.putLong(48, cpOpened).putLong(56, cpOpened).putLong(624, cpOpened - 1);
            crc(cp);
            write(root, "cp-route.snapshot", cp.array());
            carPlaySession(root, 1, cpOpened, test.time, cp.array(), 3);
            await(test, "CP first while hidden", "routeAuthority=carplay-bound");
            int eta = test.statusCount[22];

            test.time += 60000;
            ByteBuffer reauth = cpRoute(3, 11, 1, 0, "CP reauth while hidden");
            reauth.putLong(32, 2).putLong(40, 2).putLong(48, test.time).putLong(56, test.time)
                 .putInt(88, 705).putLong(624, test.time - 1);
            crc(reauth);
            // CPB2 now names the new iAP2 authorization. The old CPQ1 cannot answer Gets.
            carPlaySession(root, 2, cpOpened, test.time, reauth.array(), 3);
            await(test, "", "routeAuthority=carplay-route-unavailable");
            write(root, "cp-route.snapshot", reauth.array());
            await(test, "CP reauth while hidden", "routeAuthority=carplay-bound");
            check(test.statusCount[22] > eta, "ETA follows the rebound authenticated route");
            Object activeCP = test.lastStatus[17];
            byte[] etaCP = ((byte[])test.lastStatus[22]).clone();
            test.unit.videoState(true, true, true, false, true);
            test.choose(3);
            await(test, "CP reauth while hidden", "routeAuthority=carplay-bound");
            check(java.util.Objects.deepEquals(activeCP, test.lastStatus[17]) &&
                  Arrays.equals(etaCP, (byte[])test.lastStatus[22]), "return to video preserves CP route and ETA");

            carPlaySession(root, 3, cpOpened, test.time, reauth.array(), 0);
            await(test, "", "routeAuthority=carplay-session-unavailable");
            carPlaySession(root, 2, cpOpened, test.time, reauth.array(), 3);
            await(test, "", "routeAuthority=carplay-session-unavailable");
            check(test.unit.phase().equals("RUNNING") && test.hmi[0] == 1,
                    "phone metadata and view changes leave BAP service running");
        } finally {
            test.unit.stop();
        }
    }

    public static void main(String[] args) throws Exception {
        System.setProperty("aidnav.negotiateFirst", "true");
        File root = new File(args[0]).getCanonicalFile();
        check(root.mkdir(), "new test directory");
        byte[] cpFixture = args.length == 1 ? cpRoute(3, 11, 1, 0, "CP Turn").array() :
                Files.readAllBytes(new File(args[1]).toPath());
        settings(root);
        aaIdentity();
        aaRawManeuverIdentity();
        aaFullRoadIdentity(true);
        aaFullRoadIdentity(false);
        aaMalformedText();
        cpVersions();
        matrix(new File(root, "aid-10"), true, 1, cpFixture);
        matrix(new File(root, "aid-12"), false, 10, cpFixture);
        offView(new File(root, "off-view"));
        distanceLifetime(new File(root, "aa-distance-lifetime"));
        System.out.println("PASS FID18 Status/Get, 15-minute continuous AA, lease/input loss and next-step boundaries");
        System.out.println("PASS FID20 Status/Get, AA/CarPlay off-view metadata, opposite AID10/AID12 settings, AA step identity, CPQ1 v1/v2/v3 and malformed input");
    }
}
