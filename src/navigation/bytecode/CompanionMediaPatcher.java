import java.nio.file.Files;
import java.nio.file.Paths;
import org.objectweb.asm.ClassReader;
import org.objectweb.asm.ClassVisitor;
import org.objectweb.asm.ClassWriter;
import org.objectweb.asm.MethodVisitor;
import org.objectweb.asm.Opcodes;

/** Narrow epilogues from the existing reviewed OwnMediaPatcher. */
public final class CompanionMediaPatcher {
    private static final String BRIDGE = "de/vw/mib/aid/CompanionMedia";
    private static final String HANDLE_MARK = "de/vw/mib/aid/CompanionMediaHandle";
    private static final String COVER_MARK = "de/vw/mib/aid/CompanionMediaCover";
    private static final String BAP = "de/vw/mib/bap/mqbab2/generated/audiosd/serializer/";
    private static final String LISTENER = "Lde/vw/mib/bap/functions/PropertyListener;";
    private static final String SOUND = "de/vw/mib/bap/mqbab2/common/api/sound/SoundService";
    private static final String MEDIA =
        "Lde/vw/mib/asl/internal/kombipictureserver/common/api/media/asl/MediaCoverArtService;";
    private static final String DSI_COVER = "org/dsi/ifc/kombipictureserver/DSIKombiPictureServer";
    private static final String COVER = "Lorg/dsi/ifc/global/ResourceLocator;";
    private static final String TRANSMIT_COVER = "(JIII" + COVER + ")V";
    private static final String TRANSMIT_COVER_ORIGIN = "(JIII" + COVER + "I)V";
    private static final String SMART =
        "de/vw/mib/bap/mqbab2/common/api/smartphoneintegration/SmartphoneIntegrationService";
    private static final String TEXT =
        "Lde/vw/mib/bap/mqbab2/generated/audiosd/serializer/CurrentStationInfo_Status;";

    public static void main(String[] args) throws Exception {
        final String kind = args[0];
        ClassReader reader = new ClassReader(Files.readAllBytes(Paths.get(args[1])));
        final String owner = reader.getClassName();
        if (!owner.equals(args[3])) throw new IllegalArgumentException("class identity");
        final int[] edits = {0};
        ClassWriter writer = new ClassWriter(ClassWriter.COMPUTE_MAXS);
        reader.accept(new ClassVisitor(Opcodes.ASM9, writer) {
            public void visit(int version, int access, String name, String sig,
                              String parent, String[] interfaces) {
                String mark = "cover".equals(kind) ? COVER_MARK :
                              "handle".equals(kind) ? HANDLE_MARK : null;
                if (mark != null) {
                    String[] expanded = new String[interfaces.length + 1];
                    System.arraycopy(interfaces, 0, expanded, 0, interfaces.length);
                    expanded[interfaces.length] = mark;
                    interfaces = expanded;
                }
                super.visit(Opcodes.V1_3, access, name, sig, parent, interfaces);
            }
            public MethodVisitor visitMethod(int access, final String name, final String desc,
                                             String sig, String[] exceptions) {
                boolean transmitCover = "cover".equals(kind) && "_transmitCoverArt".equals(name) && TRANSMIT_COVER.equals(desc);
                return new MethodVisitor(Opcodes.ASM9, super.visitMethod(access, name,
                        transmitCover ? TRANSMIT_COVER_ORIGIN : desc, sig, exceptions)) {
                    private void call(String method, String signature) {
                        super.visitMethodInsn(Opcodes.INVOKESTATIC, BRIDGE, method, signature, false);
                        ++edits[0];
                    }
                    public void visitCode() {
                        super.visitCode();
                        if ("cover".equals(kind) && "uninitialize".equals(name) && "()V".equals(desc)) {
                            super.visitVarInsn(Opcodes.ALOAD, 0);
                            call("unbindCover", "(L" + owner + ";)V");
                        }
                    }
                    public void visitMethodInsn(int op, String type, String target, String signature,
                                                boolean itf) {
                        boolean src = "source".equals(kind) && "sendActiveSourceStatus".equals(name);
                        boolean hnd = "handle".equals(kind) && "sendCurrentStationHandleStatus".equals(name);
                        boolean txt = "text".equals(kind) && "sendCurrentStationInfo".equals(name);
                        if ("cover".equals(kind) && "_transmitCoverArt".equals(name) &&
                            TRANSMIT_COVER.equals(desc) && op == Opcodes.INVOKEINTERFACE && DSI_COVER.equals(type) &&
                            "responseCoverArt".equals(target) && TRANSMIT_COVER.equals(signature)) {
                            super.visitVarInsn(Opcodes.ALOAD, 0);
                            super.visitVarInsn(Opcodes.ILOAD, 7);
                            call("respondCover", "(L" + DSI_COVER + ";JIII" + COVER + "L" + owner + ";I)V");
                        } else if ("cover".equals(kind) && owner.equals(type) && "_transmitCoverArt".equals(target) &&
                                   TRANSMIT_COVER.equals(signature) && op == Opcodes.INVOKESPECIAL) {
                            super.visitInsn("dsiKombiPictureServerIndicationCoverArt".equals(name) ?
                                            Opcodes.ICONST_1 : Opcodes.ICONST_0);
                            super.visitMethodInsn(op, type, target, TRANSMIT_COVER_ORIGIN, itf);
                            ++edits[0];
                        } else if ((src || hnd || txt) && op == Opcodes.INVOKEINTERFACE &&
                            "de/vw/mib/bap/functions/PropertyListener".equals(type) &&
                            "statusProperty".equals(target) &&
                            "(Lde/vw/mib/bap/datatypes/BAPEntity;Lde/vw/mib/bap/functions/Property;)Z".equals(signature)) {
                            String status = src ? "ActiveSource_Status" : txt ? "CurrentStationInfo_Status" : "CurrentStation_Handle_Status";
                            call(src ? "sendSource" : txt ? "sendText" : "sendHandle", "(" + LISTENER + "L" + BAP +
                                 status + ";L" + owner + ";)Z");
                        } else {
                            super.visitMethodInsn(op, type, target, signature, itf);
                        }
                    }
                    public void visitInsn(int op) {
                        if (("source".equals(kind) || "handle".equals(kind)) &&
                            (("init".equals(name) && op == Opcodes.ARETURN) ||
                             ("uninitialize".equals(name) && op == Opcodes.RETURN))) {
                            String lifecycle = "init".equals(name) ? "bind" : "unbind";
                            super.visitVarInsn(Opcodes.ALOAD, 0);
                            call(lifecycle + ("source".equals(kind) ? "Source" : "Handle"),
                                 "(L" + owner + ";)V");
                        }
                        if ("cover".equals(kind) && "executeSequence".equals(name) &&
                            "()V".equals(desc) && op == Opcodes.RETURN) {
                            super.visitVarInsn(Opcodes.ALOAD, 0);
                            super.visitVarInsn(Opcodes.ALOAD, 0);
                            super.visitFieldInsn(Opcodes.GETFIELD, owner, "_mediaCoverArtService", MEDIA);
                            call("bindCover", "(L" + owner + ";" + MEDIA + ")V");
                        }
                        if ("text".equals(kind) && "setStationInfoForMirrorLink".equals(name) &&
                                ("(" + TEXT + ")V").equals(desc) && op == Opcodes.RETURN) {
                            super.visitVarInsn(Opcodes.ALOAD, 1);
                            super.visitVarInsn(Opcodes.ALOAD, 0);
                            super.visitMethodInsn(Opcodes.INVOKEVIRTUAL, owner,
                                                  "getSmartphoneIntegrationService", "()L" + SMART + ";", false);
                            super.visitMethodInsn(Opcodes.INVOKEINTERFACE, SMART,
                                                  "getSmarphoneIntegrationActiveConnectionType", "()I", true);
                            call("fill", "(" + TEXT + "I)V");
                        }
                        if ("text".equals(kind) &&
                            (("init".equals(name) && op == Opcodes.ARETURN) ||
                             ("uninitialize".equals(name) && op == Opcodes.RETURN))) {
                            super.visitVarInsn(Opcodes.ALOAD, 0);
                            call("init".equals(name) ? "bind" : "unbind", "(L" + owner + ";)V");
                        }
                        if ("map".equals(kind) && "_storeBapInfoData".equals(name) &&
                                "(ILde/vw/mib/bap/datatypes/BAPEntity;)Z".equals(desc) &&
                                op == Opcodes.IRETURN) {
                            super.visitVarInsn(Opcodes.ILOAD, 1);
                            super.visitVarInsn(Opcodes.ALOAD, 2);
                            call("observeBap", "(ZILde/vw/mib/bap/datatypes/BAPEntity;)Z");
                        }
                        if ("map".equals(kind) && "_mapBapSourceTypePictureServerSourceType".equals(name) &&
                                "(I)I".equals(desc) && op == Opcodes.IRETURN) {
                            super.visitVarInsn(Opcodes.ILOAD, 0);
                            call("mapSource", "(II)I");
                        }
                        if ("getters".equals(kind) && "getCoverArt".equals(name) &&
                                ("()" + COVER).equals(desc) && op == Opcodes.ARETURN)
                            call("coverArt", "(" + COVER + ")" + COVER);
                        if ("getters".equals(kind) && "isCoverValid".equals(name) &&
                                "()Z".equals(desc) && op == Opcodes.IRETURN)
                            call("coverValid", "(Z)Z");
                        super.visitInsn(op);
                    }
                };
            }
            public void visitEnd() {
                if ("cover".equals(kind)) {
                    MethodVisitor method = super.visitMethod(Opcodes.ACC_PUBLIC,
                        "mst2CompanionCoverRefresh", "()V", null, null);
                    method.visitCode();
                    method.visitVarInsn(Opcodes.ALOAD, 0);
                    method.visitInsn(Opcodes.ICONST_1);
                    method.visitMethodInsn(Opcodes.INVOKESPECIAL, owner, "_updateCoverArt", "(Z)V", false);
                    method.visitInsn(Opcodes.RETURN);
                    method.visitMaxs(0, 0);
                    method.visitEnd();
                    MethodVisitor clear = super.visitMethod(Opcodes.ACC_PUBLIC,
                        "mst2CompanionCoverClear", "(JII)V", null, null);
                    clear.visitCode();
                    clear.visitVarInsn(Opcodes.ALOAD, 0);
                    clear.visitVarInsn(Opcodes.LLOAD, 1);
                    clear.visitVarInsn(Opcodes.ILOAD, 3);
                    clear.visitVarInsn(Opcodes.ILOAD, 4);
                    clear.visitInsn(Opcodes.ICONST_2);
                    clear.visitInsn(Opcodes.ACONST_NULL);
                    clear.visitInsn(Opcodes.ICONST_2);
                    clear.visitMethodInsn(Opcodes.INVOKESPECIAL, owner, "_transmitCoverArt", TRANSMIT_COVER_ORIGIN, false);
                    clear.visitInsn(Opcodes.RETURN);
                    clear.visitMaxs(0, 0);
                    clear.visitEnd();
                } else if ("handle".equals(kind)) {
                    MethodVisitor component = super.visitMethod(Opcodes.ACC_PUBLIC,
                        "mst2CompanionAudioComponent", "()I", null, null);
                    component.visitCode();
                    component.visitVarInsn(Opcodes.ALOAD, 0);
                    component.visitMethodInsn(Opcodes.INVOKEVIRTUAL, owner, "getSoundService",
                                              "()L" + SOUND + ";", false);
                    component.visitMethodInsn(Opcodes.INVOKEINTERFACE, SOUND, "getCurrentAudioComponent", "()I", true);
                    component.visitInsn(Opcodes.IRETURN);
                    component.visitMaxs(0, 0);
                    component.visitEnd();
                    MethodVisitor phone = super.visitMethod(Opcodes.ACC_PUBLIC,
                        "mst2CompanionPhoneConnection", "()I", null, null);
                    phone.visitCode();
                    phone.visitVarInsn(Opcodes.ALOAD, 0);
                    phone.visitMethodInsn(Opcodes.INVOKEVIRTUAL, owner, "getSmartphoneIntegrationService",
                                          "()L" + SMART + ";", false);
                    phone.visitMethodInsn(Opcodes.INVOKEINTERFACE, SMART, "getSmarphoneIntegrationActiveConnectionType", "()I", true);
                    phone.visitInsn(Opcodes.IRETURN);
                    phone.visitMaxs(0, 0);
                    phone.visitEnd();
                    MethodVisitor method = super.visitMethod(Opcodes.ACC_PUBLIC,
                        "mst2CompanionActivePhone", "()I", null, null);
                    method.visitCode();
                    org.objectweb.asm.Label no = new org.objectweb.asm.Label();
                    method.visitVarInsn(Opcodes.ALOAD, 0);
                    method.visitMethodInsn(Opcodes.INVOKEVIRTUAL, owner, "mst2CompanionAudioComponent", "()I", false);
                    method.visitIntInsn(Opcodes.BIPUSH, 6);
                    method.visitJumpInsn(Opcodes.IF_ICMPNE, no);
                    method.visitVarInsn(Opcodes.ALOAD, 0);
                    method.visitMethodInsn(Opcodes.INVOKEVIRTUAL, owner, "getSmartphoneIntegrationService",
                                           "()L" + SMART + ";", false);
                    method.visitMethodInsn(Opcodes.INVOKEINTERFACE, SMART,
                                           "getSmarphoneIntegrationActiveConnectionType", "()I", true);
                    method.visitInsn(Opcodes.IRETURN);
                    method.visitLabel(no);
                    method.visitInsn(Opcodes.ICONST_0);
                    method.visitInsn(Opcodes.IRETURN);
                    method.visitMaxs(0, 0);
                    method.visitEnd();
                }
                super.visitEnd();
            }
        }, ClassReader.SKIP_FRAMES);
        int expected = ("getters".equals(kind) || "map".equals(kind)) ? 2 :
                       "cover".equals(kind) ? 6 : "text".equals(kind) ? 4 : 3;
        if (edits[0] != expected) throw new IllegalArgumentException("edit count " + edits[0]);
        Files.write(Paths.get(args[2]), writer.toByteArray());
    }
}
