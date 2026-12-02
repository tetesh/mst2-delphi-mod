import java.nio.file.Files;
import java.nio.file.Paths;
import org.objectweb.asm.ClassReader;
import org.objectweb.asm.ClassVisitor;
import org.objectweb.asm.ClassWriter;
import org.objectweb.asm.Label;
import org.objectweb.asm.MethodVisitor;
import org.objectweb.asm.Opcodes;

/** Notify a displaced NavSD owner before the dispatcher makes the new registration visible. */
public final class RegistryOwnerPatcher {
    public static void main(String[] args) throws Exception {
        ClassReader archive = new ClassReader(Files.readAllBytes(Paths.get(args[0])));
        final int[] sites = {0};
        ClassWriter output = new ClassWriter(archive, ClassWriter.COMPUTE_MAXS);
        archive.accept(new ClassVisitor(Opcodes.ASM9, output) {
            public MethodVisitor visitMethod(int access, String name, String descriptor, String signature, String[] exceptions) {
                MethodVisitor base = super.visitMethod(access, name, descriptor, signature, exceptions);
                if (!"registerBAPLogicalControlUnits".equals(name) || !"(Ljava/util/ArrayList;)V".equals(descriptor)) return base;
                return new MethodVisitor(Opcodes.ASM9, base) {
                    public void visitMethodInsn(int opcode, String owner, String name, String descriptor, boolean itf) {
                        if (opcode == Opcodes.INVOKEVIRTUAL && "de/vw/mib/collections/ints/IntObjectOptHashMap".equals(owner) &&
                                "put".equals(name) && "(ILjava/lang/Object;)Ljava/lang/Object;".equals(descriptor)) {
                            ++sites[0];
                            // Stack is map, lcu, incoming. Preserve it for the original put.
                            Label put = new Label();
                            visitInsn(Opcodes.DUP2);
                            visitInsn(Opcodes.POP);
                            visitIntInsn(Opcodes.BIPUSH, 50);
                            visitJumpInsn(Opcodes.IF_ICMPNE, put);
                            visitInsn(Opcodes.DUP2);
                            visitVarInsn(Opcodes.ALOAD, 0);
                            super.visitMethodInsn(Opcodes.INVOKESTATIC, "aidnav/NavHmiUnit", "beforeRegistryPut",
                                    "(ILjava/lang/Object;Lde/vw/mib/asl/api/bap/dispatcher/BAPDispatcher;)V", false);
                            visitLabel(put);
                        }
                        super.visitMethodInsn(opcode, owner, name, descriptor, itf);
                    }
                };
            }
        }, 0);
        if (sites[0] != 1) throw new IllegalStateException("expected exactly one original LCU registry write");
        Files.write(Paths.get(args[1]), output.toByteArray());
    }
}
