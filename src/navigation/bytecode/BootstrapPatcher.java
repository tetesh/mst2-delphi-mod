import java.nio.file.*;
import org.objectweb.asm.*;
/** Pinned-input orchestrator supplies original class. Refuses unexpected shape.
 * Only the added hook is caught; original startup exceptions remain untouched. */
public final class BootstrapPatcher {
 private static final String ROOT="de/vw/mib/asl/internal/bap/BAPStartUpTarget";
 private static final String CLASS=ROOT+"$BapStartupState";
 private static final String HANDLE="(Lde/vw/mib/genericevents/EventGeneric;)Lde/vw/mib/genericevents/hsm/HsmState;";
 private static final String HOOK="aidnav/NavStartupHook";
 public static void main(String[] args)throws Exception {
  if(args.length!=2&&args.length!=3)throw new IllegalArgumentException("input output [--mod-menu]");
  final boolean menu=args.length==3;
  if(menu&&!args[2].equals("--mod-menu"))throw new IllegalArgumentException("unknown startup option");
  ClassReader reader=new ClassReader(Files.readAllBytes(Paths.get(args[0])));
  if(!reader.getClassName().equals(CLASS))throw new IllegalArgumentException("class identity");
  final int[] sites=new int[1],existing=new int[1];
  ClassWriter writer=new ClassWriter(ClassWriter.COMPUTE_MAXS);
  reader.accept(new ClassVisitor(Opcodes.ASM5,writer){
   public void visit(int version,int access,String name,String signature,String parent,String[] interfaces){super.visit(Opcodes.V1_3,access,name,signature,parent,interfaces);}
   public MethodVisitor visitMethod(int access,String name,String descriptor,String signature,String[] exceptions){
    MethodVisitor downstream=super.visitMethod(access,name,descriptor,signature,exceptions);
    final boolean handle=name.equals("handle")&&descriptor.equals(HANDLE);
    return new MethodVisitor(Opcodes.ASM5,downstream){
     public void visitMethodInsn(int opcode,String owner,String method,String desc,boolean isInterface){
      if(owner.equals(HOOK)||owner.equals("de/vw/mib/modmenu/MenuBootstrap"))existing[0]++;
      super.visitMethodInsn(opcode,owner,method,desc,isInterface);
      if(handle&&opcode==Opcodes.INVOKESTATIC&&owner.equals(ROOT)&&method.equals("access$000")&&desc.equals("(L"+ROOT+";)V")){
       sites[0]++;
       // Independent hook: an unavailable menu must not suppress navigation startup.
       if(menu){
        Label mb=new Label(),me=new Label(),mh=new Label(),mr=new Label();
        super.visitTryCatchBlock(mb,me,mh,"java/lang/Throwable");
        super.visitLabel(mb);super.visitMethodInsn(Opcodes.INVOKESTATIC,"de/vw/mib/modmenu/MenuBootstrap","start","()V",false);super.visitLabel(me);
        super.visitJumpInsn(Opcodes.GOTO,mr);super.visitLabel(mh);super.visitInsn(Opcodes.POP);super.visitLabel(mr);
       }
       Label begin=new Label(),end=new Label(),handler=new Label(),resume=new Label();
       super.visitTryCatchBlock(begin,end,handler,"java/lang/Throwable");
       super.visitLabel(begin);super.visitMethodInsn(Opcodes.INVOKESTATIC,HOOK,"afterStartup","()V",false);super.visitLabel(end);
       super.visitJumpInsn(Opcodes.GOTO,resume);super.visitLabel(handler);super.visitInsn(Opcodes.POP);super.visitLabel(resume);
      }
     }
    };
   }
  },ClassReader.SKIP_FRAMES);
  if(sites[0]!=1||existing[0]!=0)throw new IllegalArgumentException("expected one unpatched startup site");
  Files.write(Paths.get(args[1]),writer.toByteArray());
  System.out.println("STARTUP_PATCH_PASS sites=1 major=47 catch=added-hook-only");
 }
}
