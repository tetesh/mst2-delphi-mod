package aidnav;
/** Passive observer seam. No readiness authority: the consumer must establish
 * query freshness, owner-thread execution and the supported VIP lifecycle.
 * Default OFF. No registry replacement, threads, file I/O, or native calls.
 */
public final class AudioNativeObserver {
 public interface Listener {void state(int value);void lost();}
 private static Object owner;
 private static volatile Listener listener;
 private AudioNativeObserver(){}
 public static synchronized boolean bind(Object who,Listener value){
  if(who==null||value==null||!"true".equals(System.getProperty("aidnav.negotiateFirst")))return false;
  if(owner!=null)return false;
  owner=who;listener=value;return true;
 }
 public static synchronized void unbind(Object who){if(who!=null&&owner==who){listener=null;owner=null;}}
 public static void observed(int lcu,int state){
  if(lcu!=49||(state!=0&&state!=1))return;
  Listener value=listener;if(value==null)return;
  try{value.state(state);}catch(Throwable ignored){/* Original stock dispatch must continue. */}
 }
 private static synchronized Listener take(){Listener value=listener;listener=null;owner=null;return value;}
 public static void serviceGone(){
  Listener value=take();
  if(value!=null)try{value.lost();}catch(Throwable ignored){/* Stock service handling must continue. */}
 }
}
