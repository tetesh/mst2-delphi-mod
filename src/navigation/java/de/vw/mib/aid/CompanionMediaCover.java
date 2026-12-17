package de.vw.mib.aid;

/** Invoke the original CoverArt update in its existing ASL dispatcher. */
public interface CompanionMediaCover {
    void mst2CompanionCoverRefresh();
    void mst2CompanionCoverClear(long handle, int channel, int source);
}
