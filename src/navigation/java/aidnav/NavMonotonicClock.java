package aidnav;

/** QNX native clock, shared with gfxclient. No wall/TSD fallback. */
public final class NavMonotonicClock implements NavSession.Clock {
 private static native long readMillis();
 public NavMonotonicClock(String exactLibrary){
  System.load(exactLibrary);
  if(readMillis()<0)throw new IllegalStateException("monotonic_unavailable");
 }
 public long now(){return readMillis();}
}
