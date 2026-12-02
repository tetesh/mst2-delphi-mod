package de.vw.mib.aid;

import java.io.DataInputStream;
import java.io.FileInputStream;
import java.io.IOException;
import org.dsi.ifc.global.ResourceLocator;
import org.dsi.ifc.androidauto2.TrackData;
import org.dsi.ifc.androidauto2.PlaybackInfo;
import de.vw.mib.asl.internal.impl.system.SystemServicesProvider;
import de.vw.mib.genericevents.EventGeneric;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.genericevents.ThreadSwitchingTarget;
import de.vw.mib.bap.mqbab2.audiosd.functions.CurrentStationInfo;
import de.vw.mib.bap.mqbab2.audiosd.functions.ActiveSource;
import de.vw.mib.bap.mqbab2.audiosd.functions.CurrentStationHandle;
import de.vw.mib.bap.mqbab2.generated.audiosd.serializer.ActiveSource_Status;
import de.vw.mib.bap.mqbab2.generated.audiosd.serializer.CurrentStation_Handle_Status;
import de.vw.mib.bap.functions.PropertyListener;
import de.vw.mib.bap.datatypes.BAPEntity;
import de.vw.mib.asl.internal.kombipictureserver.usecaces.CoverArt;
import de.vw.mib.asl.internal.kombipictureserver.common.api.media.MediaCoverArtAdapter;
import de.vw.mib.asl.internal.kombipictureserver.common.api.media.asl.MediaCoverArtService;
import de.vw.mib.bap.mqbab2.generated.audiosd.serializer.CurrentStationInfo_Status;

/** Joins a worker-owned snapshot to the existing AudioSD and PictureServer owners. */
public final class CompanionMedia {
    private static final AaMetadata DATA = new AaMetadata();
    // Serializes the outbound cover refresh with owner attachment and teardown.
    private static final Object COVER_LIFECYCLE = new Object();
    private static final int AA_SOURCE = 39, USB_SOURCE = 19, PROJECTED_HANDLE = 1;
    private static final String DEFAULT_ROOT = "/dev/shmem/aa-companion-media";
    private static final long UINT32 = 0xffffffffL;

    private static CurrentStationInfo owner;
    private static ActiveSource sourceOwner;
    private static CurrentStationHandle handleOwner;
    private static CoverArt coverOwner;
    private static int stockSource, observedHandle = -1;
    private static long sourceSerial;
    private static boolean projectionAllowed = true, wireProjected, wireHandle;
    private static String lastPushedCover;
    private static CurrentStationInfo_Status ownedText;
    private static AaMetadata.Session session;
    private static long epoch, sequence, generation;
    private static int rawSource, dispatchFailures, pictureGate;
    private static boolean started, posted, refreshNeeded, managedPicture, missing;
    private static final Runnable REFRESH = new Runnable() {
        public void run() {
            CurrentStationInfo text;
            ActiveSource source;
            CurrentStationHandle handle;
            CoverArt cover;
            long before;
            synchronized (CompanionMedia.class) {
                posted = false;
                refreshNeeded = false;
                text = owner;
                source = sourceOwner;
                handle = handleOwner;
                cover = coverOwner;
                before = sourceSerial;
            }
            if (source != null) source.process(-1);
            if (handle != null && sourcePublishedSince(before)) handle.process(-1);
            if (text != null) text.process(-1);
            refreshCover(cover);
        }
    };

    private CompanionMedia() {}

    /** Hook on actual CurrentStationInfo.init. No datastore I/O on ASL. */
    public static synchronized void bind(CurrentStationInfo value) {
        owner = value;
        if (started) return;
        final String root;
        final boolean art;
        try {
            String override = System.getProperty("companion.media.root");
            root = override != null ? override : DEFAULT_ROOT;
            art = !"disabled".equals(System.getProperty("companion.media.picture"));
            projectionAllowed = !"false".equals(System.getProperty("companion.media.wireProjection"));
        } catch (SecurityException unavailable) {
            return;
        }
        if (root == null || root.length() == 0 || root.charAt(0) != '/' || root.length() > 150)
            return;
        Thread reader = new Thread(new Runnable() {
            public void run() {
                try {
                    for (;;) {
                        if (pollOnce(root, art)) requestRefresh();
                        refresh();
                        Thread.sleep(80);
                    }
                } catch (InterruptedException stop) {
                    if (invalidate()) requestRefresh();
                    refresh();
                }
            }
        }, "AA media reader");
        reader.setDaemon(true);
        reader.start();
        started = true;
    }

    /** Hook on the original owner lifecycle. */
    public static synchronized void unbind(CurrentStationInfo value) {
        if (owner == value) owner = null;
    }

    private static synchronized void requestRefresh() {
        refreshNeeded = true;
    }

    private static void refresh() {
        synchronized (CompanionMedia.class) {
            if (posted || !refreshNeeded || owner == null) return;
            posted = true;
        }
        try {
            ThreadSwitchingTarget target = SystemServicesProvider.getSystemServices().getThreadSwitcher();
            GenericEvents events = target.getMainObject();
            EventGeneric event = events.getEventFactory().newEvent();
            event.setReceiverTargetId(target.getTargetId());
            event.setReceiverEventId(100000);
            event.setObject(0, REFRESH);
            events.getEventDispatcher().sendSafe(event);
        } catch (RuntimeException unavailable) {
            synchronized (CompanionMedia.class) {
                posted = false;
                if (dispatchFailures < Integer.MAX_VALUE) ++dispatchFailures;
            }
        }
    }

    public static synchronized void fill(CurrentStationInfo_Status value, int connection) {
        if (DATA.fill(value, connection)) {
            ownedText = value;
        } else if (ownedText == value) {
            value.secondaryInformation.setContent(""); value.si_Type = 0;
            value.tertiaryInformation.setContent(""); value.ti_Type = 0;
            value.quaternaryInformation.setContent(""); value.qi_Type = 0;
            ownedText = null;
        }
    }

    public static synchronized void bindSource(ActiveSource source) {
        if (sourceOwner != source) {
            stockSource = 0;
            clearProjection();
        }
        sourceOwner = source;
        requestRefresh();
    }

    public static synchronized void unbindSource(ActiveSource source) {
        if (sourceOwner != source) return;
        sourceOwner = null;
        stockSource = 0;
        clearProjection();
    }

    public static synchronized void bindHandle(CurrentStationHandle handle) {
        if (handleOwner != handle) clearProjection();
        handleOwner = handle;
        requestRefresh();
    }

    public static synchronized void unbindHandle(CurrentStationHandle handle) {
        if (handleOwner == handle) {
            handleOwner = null;
            clearProjection();
            requestRefresh();
        }
    }

    private static void clearProjection() {
        wireProjected = wireHandle = false;
        observedHandle = -1;
    }

    public static void bindCover(CoverArt cover, MediaCoverArtService getter) {
        if (!(getter instanceof MediaCoverArtAdapter)) return;
        synchronized (COVER_LIFECYCLE) {
            synchronized (CompanionMedia.class) {
                if (coverOwner != cover) lastPushedCover = null;
                coverOwner = cover;
                requestRefresh();
            }
        }
    }

    /** Detach only the registered owner, before the stock responder is removed. */
    public static void unbindCover(CoverArt cover) {
        synchronized (COVER_LIFECYCLE) {
            synchronized (CompanionMedia.class) {
                if (coverOwner != cover) return;
                coverOwner = null;
                lastPushedCover = null;
                wireHandle = false;
                observedHandle = -1;
                // Keep the published source state until sendSource observes the
                // stock transition. A deferred AudioSD send must requeue rollback.
                requestRefresh();
            }
        }
    }

    private static boolean eligibleForProjection() {
        return projectionAllowed && managedPicture && pictureGate == 1 &&
               sourceOwner != null && handleOwner != null && coverOwner != null && DATA.cover() != null;
    }

    private static synchronized boolean sourcePublishedSince(long before) {
        return sourceSerial != before;
    }

    private static void refreshCover(CoverArt cover) {
        if (!(cover instanceof CompanionMediaCover)) return;
        synchronized (COVER_LIFECYCLE) {
            if (coverChanged(cover, currentUsbAaHandle())) {
                ((CompanionMediaCover)cover).mst2CompanionCoverRefresh();
            }
        }
    }

    private static synchronized boolean coverChanged(CoverArt cover, CurrentStationHandle selected) {
        if (coverOwner != cover) return false;
        if (!usesCompanionCover(selected)) {
            lastPushedCover = null;
            return false;
        }
        ResourceLocator locator = getCompanionCover();
        String next = locator == null ? null : locator.url;
        boolean changed = lastPushedCover == null ? next != null : !lastPushedCover.equals(next);
        lastPushedCover = next;
        return changed;
    }

    /** Replace only the entity handed to the stock property listener. */
    public static boolean sendSource(PropertyListener listener, ActiveSource_Status stock,
                                     ActiveSource source) {
        ActiveSource_Status wire = stock;
        CurrentStationHandle selectedHandle = activeHandleOwner();
        boolean ownUsb = stock.sourceType == USB_SOURCE && isAaHandle(selectedHandle);
        synchronized (CompanionMedia.class) {
            if (source == sourceOwner) {
                stockSource = stock.sourceType;
                ++sourceSerial;
                boolean aaSource = stockSource == AA_SOURCE || (ownUsb && selectedHandle == handleOwner);
                boolean project = aaSource && eligibleForProjection();
                if (project != wireProjected) {
                    wireProjected = project;
                    wireHandle = false;
                    observedHandle = -1;
                    requestRefresh();
                }
                if (project) {
                    wire = new ActiveSource_Status();
                    wire.sourceType = USB_SOURCE;
                    wire.sourceList_Reference = 0;
                    wire.typeOfNumber = 5;
                    wire.list_State = 3;
                    wire.listAvailable.mediaBrowserListAvailable = true;
                    wire.listAvailable2.lastStationListAvailable = stock.listAvailable2.lastStationListAvailable;
                }
            }
        }
        return listener.statusProperty(wire, source);
    }

    /** Publish the matching handle after the source listener was entered. */
    public static boolean sendHandle(PropertyListener listener, CurrentStation_Handle_Status stock,
                                     CurrentStationHandle handle) {
        CurrentStation_Handle_Status wire = stock;
        boolean active = projectedHandleOwner(handle) && handle instanceof CompanionMediaHandle &&
                         activeAa((CompanionMediaHandle)handle);
        synchronized (CompanionMedia.class) {
            if (handle == handleOwner) {
                wireHandle = wireProjected && active && eligibleForProjection();
                if (wireHandle) {
                    wire = new CurrentStation_Handle_Status();
                    wire.fsgHandle = PROJECTED_HANDLE;
                    wire.fsgHandle_absolutePosition = PROJECTED_HANDLE;
                }
            }
        }
        return listener.statusProperty(wire, handle);
    }

    private static synchronized boolean projectedHandleOwner(CurrentStationHandle handle) {
        return handle == handleOwner && wireProjected;
    }

    private static synchronized CurrentStationHandle activeHandleOwner() {
        return handleOwner;
    }

    private static boolean isAaHandle(CurrentStationHandle handle) {
        return handle instanceof CompanionMediaHandle && activeAa((CompanionMediaHandle)handle);
    }

    private static boolean activeAa(CompanionMediaHandle handle) {
        try { return handle.mst2CompanionIsAaActive(); }
        catch (RuntimeException unavailable) { return false; }
    }

    /** Observe the stock BAP adapter mapping without changing it. */
    public static synchronized int mapSource(int mapped, int raw) {
        rawSource = raw;
        return mapped;
    }

    public static synchronized boolean observeBap(boolean changed, int id, BAPEntity entity) {
        if (id == 22 && entity instanceof CurrentStation_Handle_Status)
            observedHandle = ((CurrentStation_Handle_Status)entity).fsgHandle;
        return changed;
    }

    private static synchronized CurrentStationHandle projectedUsbHandle() {
        return rawSource == USB_SOURCE && stockSource == USB_SOURCE && wireProjected ? handleOwner : null;
    }

    private static CurrentStationHandle currentUsbAaHandle() {
        CurrentStationHandle selected = projectedUsbHandle();
        return isAaHandle(selected) ? selected : null;
    }

    private static boolean usesCompanionCover(CurrentStationHandle selected) {
        return managedPicture && (rawSource == AA_SOURCE ||
               (rawSource == USB_SOURCE && wireProjected && coverOwner != null &&
                (stockSource == AA_SOURCE || (selected != null && selected == handleOwner))));
    }

    private static ResourceLocator getCompanionCover() {
        if (rawSource == USB_SOURCE && (!wireHandle || observedHandle != PROJECTED_HANDLE)) return null;
        return DATA.cover();
    }

    /** The original methods first query list58, then pass that value here. */
    public static ResourceLocator coverArt(ResourceLocator stock) {
        CurrentStationHandle selected = currentUsbAaHandle();
        synchronized (CompanionMedia.class) {
            return usesCompanionCover(selected) ? getCompanionCover() : stock;
        }
    }

    public static boolean coverValid(boolean stock) {
        CurrentStationHandle selected = currentUsbAaHandle();
        synchronized (CompanionMedia.class) {
            return usesCompanionCover(selected) ? getCompanionCover() != null : stock;
        }
    }

    public static int playback() {
        return DATA.playback();
    }

    /** State observer. No data/locators in diagnostics. */
    public static synchronized int dispatchFailures() {
        return dispatchFailures;
    }

    public static synchronized int pictureGate() {
        return pictureGate;
    }

    private static String text(DataInputStream in, int length) throws IOException {
        byte[] bytes = new byte[length];
        in.readFully(bytes);
        String value = new String(bytes, "UTF-8");
        StringBuffer cleaned = new StringBuffer(value.length());
        for (int i = 0; i < value.length(); i++) {
            char c = value.charAt(i);
            cleaned.append(c < 32 || c == 127 ? ' ' : c);
        }
        return cleaned.toString();
    }

    private static void hexWord(StringBuffer out, long value) {
        String hex = "0123456789abcdef";
        for (int bit = 28; bit >= 0; bit -= 4) out.append(hex.charAt((int)(value >> bit) & 15));
    }

    private static boolean flatPrefix(String root) {
        return root.startsWith("/dev/shmem/") || root.endsWith(".flat");
    }

    static String artPrefix(String root) {
        return root + (flatPrefix(root) ? "-r-" : "/r-");
    }

    private static final class FilePage {
        DataInputStream input;
        long epoch, sequence;
    }

    private static FilePage readPage(String file) {
        DataInputStream input = null;
        try {
            input = new DataInputStream(new FileInputStream(file));
            FilePage page = new FilePage();
            if (input.readInt() == 0x41414d34) {
                page.epoch = input.readInt() & UINT32;
                page.sequence = input.readInt() & UINT32;
                if (page.epoch != 0 && page.sequence != 0) {
                    page.input = input;
                    input = null;
                    return page;
                }
            }
        } catch (IOException missing) {
            // The other flat bank can remain committed during replacement.
        } finally {
            if (input != null) try { input.close(); } catch (IOException ignored) {}
        }
        return null;
    }

    private static FilePage newestPage(String root) {
        if (!flatPrefix(root)) return readPage(root + "/state");
        FilePage first = readPage(root + "-state-0");
        FilePage second = readPage(root + "-state-1");
        if (first == null || second == null) return first != null ? first : second;
        boolean newer = second.epoch > first.epoch ||
                        (second.epoch == first.epoch && second.sequence > first.sequence);
        FilePage selected = newer ? second : first;
        try { (newer ? first : second).input.close(); } catch (IOException ignored) {}
        return selected;
    }

    static boolean pollOnce(String root, boolean picture) {
        DataInputStream in = null;
        try {
            FilePage page = newestPage(root);
            if (page == null) return invalidate();
            in = page.input;
            long boot = page.epoch;
            long update = page.sequence;
            long generation = in.readInt() & UINT32;
            long occurrence = in.readInt() & UINT32;
            long revision = in.readInt() & UINT32;
            long playbackRevision = in.readInt() & UINT32;
            int flags = in.readUnsignedByte();
            int gate = in.readUnsignedByte();
            int reserved = in.readUnsignedShort();
            int playback = in.readInt();
            int title = in.readUnsignedShort();
            int artist = in.readUnsignedShort();
            int album = in.readUnsignedShort();
            reserved |= in.readUnsignedShort();
            int size = in.readInt();
            int crc = in.readInt();
            int format = in.readInt();
            boolean live = (flags & 1) != 0;
            boolean track = (flags & 2) != 0;
            boolean art = (flags & 4) != 0;
            if (boot == 0 || update == 0 || reserved != 0 || flags > 7 ||
                gate > 5 || (art && gate != 1) || (live && generation == 0) || playback < 0 || playback > 3 ||
                ((playbackRevision == 0) != (playback == 0)) ||
                (track && (!live || occurrence == 0 || revision == 0 || title == 0)) ||
                (!track && (title | artist | album) != 0) ||
                title > 512 || artist > 512 || album > 512 ||
                (art && (!track || size <= 0 || size > 524288 || format < 1 || format > 2)) ||
                (!art && (size | crc | format) != 0))
                return invalidate();
            if (alreadySeen(boot, update)) return false;
            TrackData item = null;
            ResourceLocator locator = null;
            if (track) {
                String name = text(in, title);
                String by = text(in, artist);
                String record = text(in, album);
                item = new TrackData(name, 0, record, by, "", "");
            }
            if (art && picture) {
                StringBuffer key = new StringBuffer(artPrefix(root));
                hexWord(key, boot); key.append('-');
                hexWord(key, generation); key.append('-');
                hexWord(key, occurrence); key.append('-');
                hexWord(key, revision);
                locator = new ResourceLocator(0, key.toString());
            }
            return accept(boot, update, generation, live, picture, gate, item, locator, playback);
        } catch (IOException unavailable) {
            return invalidate();
        } finally {
            if (in != null) try { in.close(); } catch (IOException ignored) {}
        }
    }

    private static synchronized boolean alreadySeen(long boot, long update) {
        return boot < epoch || (boot == epoch && update <= sequence);
    }

    private static synchronized boolean accept(long boot, long update, long nextGeneration,
                                                boolean live, boolean picture, int gate, TrackData track,
                                                ResourceLocator locator, int state) {
        if (alreadySeen(boot, update)) return false;
        if (boot != epoch || generation != nextGeneration || !live || session == null) {
            DATA.close();
            session = live ? DATA.open() : null;
        }
        epoch = boot;
        sequence = update;
        generation = nextGeneration;
        managedPicture = picture;
        pictureGate = gate;
        missing = false;
        if (session != null) {
            DATA.track(session, track, track != null ? 1 : 0);
            DATA.cover(session, locator, locator != null ? 1 : 0);
            DATA.playback(session, new PlaybackInfo(state, 0, 0, ""), state != 0 ? 1 : 0);
        }
        return true;
    }

    private static synchronized boolean invalidate() {
        if (missing) return false;
        missing = true;
        boolean wasLive = session != null;
        pictureGate = 2;
        DATA.close();
        session = null;
        return wasLive;
    }
}
