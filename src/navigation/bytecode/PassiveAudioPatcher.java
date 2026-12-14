import java.nio.file.*;
import org.objectweb.asm.*;
/** Observes Audio49 and the stock DSIBAP disconnect on the dispatcher task. */
public class PassiveAudioPatcher {
 public static void main(String[] args)throws Exception {
  ClassReader reader=new ClassReader(Files.readAllBytes(Paths.get(args[0])));
  final int[] count={0,0,0};ClassWriter writer=new ClassWriter(ClassWriter.COMPUTE_MAXS);
  ClassVisitor visitor=new ClassVisitor(Opcodes.ASM9,writer){
   // The converted stock JAR uses major49, but target J9 rejects that override.
   // The original startup patch already emits major47 for this same runtime.
   public void visit(int version,int access,String name,String signature,String parent,String[] interfaces){
    super.visit(Opcodes.V1_3,access,name,signature,parent,interfaces);
   }
   public MethodVisitor visitMethod(int access,String name,String descriptor,String signature,String[] exceptions){
    MethodVisitor original=super.visitMethod(access,name,descriptor,signature,exceptions);
    final int kind=name.equals("bapStateStatus")&&descriptor.equals("(II)V")?0:
     name.equals("unregistered")&&descriptor.equals("(Ljava/lang/String;I)V")?1:
     name.equals("asyncException")&&descriptor.equals("(ILjava/lang/String;I)V")?2:-1;
    if(kind<0)return original;count[kind]++;
    return new MethodVisitor(Opcodes.ASM9,original){
     public void visitCode(){super.visitCode();Label start=new Label(),end=new Label(),caught=new Label(),next=new Label();
      visitTryCatchBlock(start,end,caught,"java/lang/Throwable");visitLabel(start);
      if(kind==0){visitVarInsn(Opcodes.ILOAD,1);visitVarInsn(Opcodes.ILOAD,2);visitMethodInsn(Opcodes.INVOKESTATIC,"aidnav/AudioNativeObserver","observed","(II)V",false);}
      else if(kind==1){
       visitVarInsn(Opcodes.ALOAD,0);visitVarInsn(Opcodes.ALOAD,1);visitVarInsn(Opcodes.ILOAD,2);
       visitMethodInsn(Opcodes.INVOKESTATIC,"aidnav/NavHmiUnit","dispatcherServiceUnregistered",
        "(Lde/vw/mib/asl/api/bap/dispatcher/BAPDispatcher;Ljava/lang/String;I)V",false);
      }else visitMethodInsn(Opcodes.INVOKESTATIC,"aidnav/AudioNativeObserver","serviceGone","()V",false);
      visitLabel(end);visitJumpInsn(Opcodes.GOTO,next);visitLabel(caught);visitInsn(Opcodes.POP);visitLabel(next);
     }
    };
   }
  };
  reader.accept(visitor,0);for(int n:count)if(n!=1)throw new AssertionError("exact stock tap count");
  Files.write(Paths.get(args[1]),writer.toByteArray());System.out.println("PASSIVE_AUDIO_PATCH_PASS sites=3");
 }
}
