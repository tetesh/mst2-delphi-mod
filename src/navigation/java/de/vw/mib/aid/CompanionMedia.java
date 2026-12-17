package de.vw.mib.aid;

import java.io.DataInputStream;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.zip.CRC32;
import aidnav.NavMonotonicClock;
import org.dsi.ifc.global.ResourceLocator;
import org.dsi.ifc.kombipictureserver.DSIKombiPictureServer;
import org.dsi.ifc.androidauto2.TrackData;
import org.dsi.ifc.androidauto2.PlaybackInfo;
import de.vw.mib.asl.internal.impl.system.SystemServicesProvider;
import de.vw.mib.genericevents.EventGeneric;
import de.vw.mib.genericevents.EventFactory;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.genericevents.GenericEventException;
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
    private static final Media AA = new Media(false);
    private static final Media CARPLAY = new Media(true);
    // Serializes the outbound cover refresh with owner attachment and teardown.
    private static final Object COVER_LIFECYCLE = new Object();
    private static final int AA_CONNECTION = 3, CARPLAY_CONNECTION = 2;
    private static final int AA_SOURCE = 39, CARPLAY_SOURCE = 37, USB_SOURCE = 19;
    private static final int PHONE_COMPONENT = 6;
    private static final int PROJECTED_HANDLE = 1, PLAYING = 2, COVER_CLEAR_LIMIT = 4;
    private static final String DEFAULT_ROOT = "/dev/shmem/aa-companion-media";
    private static final String CARPLAY_ROOT = "/dev/shmem/cp-companion-media";
    private static final long CARPLAY_TTL_MS = 3000;
    private static final long UINT32 = 0xffffffffL;

    private static CurrentStationInfo owner;
    private static ActiveSource sourceOwner;
    private static CurrentStationHandle handleOwner;
    private static CoverArt coverOwner;
    private static int stockSource, observedHandle = -1;
    private static long sourceSerial;
    private static boolean projectionAllowed = true, wireHandle;
    private static Media projectedMedia;
    private static String lastPushedCover;
    private static boolean coverReturned;
    private static CurrentStationHandle cpCoverHandleOwner;
    private static CoverArt cpCoverServiceOwner;
    private static ActiveSource cpCoverSourceOwner;
    private static ResourceLocator cpSentCover;
    private static long cpSentHandle;
    private static int cpSentSource, cpSentChannel, cpCoverClearAttempts;
    private static long cpSentEpoch, cpSentGeneration, cpSentOccurrence, cpSentRevision;
    // Origins passed by the CoverArt patch: regular update, rejected request, scoped clear.
    private static final int COVER_UPDATE = 0, COVER_CLEAR = 2;
    private static long cpScopeEpoch, cpScopeGeneration;
    private static volatile NavMonotonicClock mediaClock;
    private static boolean cpLastTextWasCarPlay, cpTextClearDone;
    private static CurrentStationHandle cpTextHandleOwner;
    private static long cpPublishedTextEpoch, cpPublishedTextGeneration;
    private static long cpDetachedEpoch, cpDetachedGeneration;
    private static long cpClearEpoch, cpClearGeneration, cpClearOccurrence, cpClearRevision, cpClearMono;
    private static long cpTextClearSequence, cpClearHandle;
    private static int cpClearSource, cpClearChannel, cpClearComponent, cpClearPhone, cpClearResult;
    private static int cpTextClearKind, cpTextClearLength, cpTextClearHash, cpTextClearResult;
    private static long cpTitleMono, cpTitleSequence;
    private static int cpTitleKind, cpTitleLength, cpTitleHash, cpTitleResult;
    private static long cpReadMono, cpSourceMono, cpHandleMono, cpDsiMono;
    private static long cpDsiEpoch, cpDsiGeneration, cpDsiOccurrence, cpDsiRevision, cpDsiHandle;
    private static int cpDsiSource, cpDsiStatus, cpDsiChannel, cpDsiComponent, cpDsiOrigin;
    private static int cpDsiCalls, cpDsiReturns, cpDsiStale, cpDsiClears, cpDsiFailures;
    private static int cpTextStale, cpTextDeferred, cpTextUnchanged, cpTextClears;
    private static int cpRefreshRetries;
    private static long cpRetryEpoch, cpRetrySequence;
    private static CurrentStationInfo_Status ownedText;
    private static Media ownedTextMedia;
    private static int rawSource, dispatchFailures;
    private static long retryAt, diagnosticAt;
    private static int refreshRuns, refreshFailures;
    private static int cpPolls, cpAccepted, cpRejected, cpFillCalls, cpFillApplied;
    private static int cpConnection, cpPhone, cpSourceCalls, cpProjected, cpHandleCalls, cpWireHandles;
    private static int cpCoverRequests, cpCoverDelivered;
    private static int cpTextSends, cpTextAccepted;
    private static long cpOccurrence, cpRevision, cpTextEpoch, cpTextGeneration, cpTextOccurrence, cpTextRevision;
    private static String cpRead = "not-polled", refreshError = "none";
    private static boolean started, posted, refreshNeeded;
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
                refreshRuns = count(refreshRuns);
            }
            boolean closingCover = cpClearPending(cover);
            if (closingCover) {
                String stage = "cover-clear-deferred";
                try { clearCarPlayCover(cover); }
                catch (RuntimeException unavailable) { stage = "cover-clear"; }
                if (cpClearPending(cover) && retryCarPlayCover(stage)) return;
            }
            boolean closingText = text != null && needsCarPlayTextClear();
            if (text != null && (closingCover || closingText)) {
                try { if (refreshText(text)) return; }
                catch (RuntimeException unavailable) {
                    if (retryCarPlay("text-clear")) return;
                }
            }

            boolean sourceOk = true, handleOk = true;
            try { if (source != null) source.process(-1); }
            catch (RuntimeException unavailable) { sourceOk = false; retry("source"); }
            try { if (sourceOk && handle != null && sourcePublishedSince(before)) handle.process(-1); }
            catch (RuntimeException unavailable) { handleOk = false; retry("handle"); }
            try { if (text != null && !closingCover && !closingText) refreshText(text); }
            catch (RuntimeException unavailable) { retry("text"); }
            try { if (sourceOk && handleOk && !closingCover) refreshCover(cover); }
            catch (RuntimeException unavailable) { retry("cover"); }
        }
    };

    private CompanionMedia() {}

    /** Hook on actual CurrentStationInfo.init. No datastore I/O on ASL. */
    public static synchronized void bind(CurrentStationInfo value) {
        if (owner != value) cpLastTextWasCarPlay = false;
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
                    try { mediaClock = new NavMonotonicClock("/extbin/apps/hmi/HMI/jar/aidnav-clock.so"); }
                    catch (RuntimeException unavailable) {}
                    catch (LinkageError unavailable) {}
                    int carPlayTick = 0;
                    for (;;) {
                        if (pollOnce(root, art)) requestRefresh();
                        if (carPlayTick == 0 && pollCarPlay(CARPLAY_ROOT, art, System.currentTimeMillis()))
                            requestRefresh();
                        if (++carPlayTick == 3) carPlayTick = 0;
                        refresh();
                        writeDiagnostic(System.currentTimeMillis());
                        Thread.sleep(80);
                    }
                } catch (InterruptedException stop) {
                    synchronized (CompanionMedia.class) {
                        if (AA.invalidate() | CARPLAY.invalidate()) requestRefresh();
                    }
                    refresh();
                }
            }
        }, "Phone media reader");
        reader.setDaemon(true);
        reader.start();
        started = true;
    }

    /** Hook on the original owner lifecycle. */
    public static synchronized void unbind(CurrentStationInfo value) {
        if (owner == value) {
            owner = null;
            cpLastTextWasCarPlay = false;
        }
    }

    private static synchronized void requestRefresh() {
        refreshNeeded = true;
    }

    private static void refresh() {
        synchronized (CompanionMedia.class) {
            if (posted || !refreshNeeded || owner == null) return;
            long now = System.currentTimeMillis();
            if (retryAt != 0 && now < retryAt && retryAt - now <= 1000) return;
            retryAt = 0;
            posted = true;
        }
        EventFactory factory = null;
        EventGeneric event = null;
        try {
            ThreadSwitchingTarget target = SystemServicesProvider.getSystemServices().getThreadSwitcher();
            // The OEM dispatcher logs and returns normally for the null target.
            // Treat initialization before registration as a retryable rejection.
            if (target.getTargetId() == 0) { dispatchFailed(); return; }
            GenericEvents events = target.getMainObject();
            factory = events.getEventFactory();
            event = factory.newEvent();
            event.setReceiverTargetId(target.getTargetId());
            event.setReceiverEventId(100000);
            event.setObject(0, REFRESH);
            // sendSafe swallows GenericEventException: a dropped event would
            // otherwise leave posted true forever, with no callback to clear it.
            events.getEventDispatcher().send(event);
        } catch (GenericEventException unavailable) {
            // With no router/service address, the OEM checked rejection is
            // before TaskInterface.dispatch. Return this fresh unsent event
            // to its factory; never reclaim on an ambiguous runtime failure.
            if (factory != null && event != null) {
                try { factory.freeEvent(event); } catch (RuntimeException ignored) {}
            }
            dispatchFailed();
        } catch (RuntimeException unavailable) {
            dispatchFailed();
        }
    }

    private static int count(int value) { return value < Integer.MAX_VALUE ? value + 1 : value; }

    private static synchronized void dispatchFailed() {
        posted = false;
        dispatchFailures = count(dispatchFailures);
        retry("dispatch");
    }

    private static synchronized void retry(String stage) {
        refreshNeeded = true;
        refreshFailures = count(refreshFailures);
        refreshError = stage;
        retryAt = System.currentTimeMillis() + 1000;
    }

    private static synchronized boolean retryCarPlay(String stage) {
        if (cpRetryEpoch != CARPLAY.epoch || cpRetrySequence != CARPLAY.sequence) {
            cpRetryEpoch = CARPLAY.epoch;
            cpRetrySequence = CARPLAY.sequence;
            cpRefreshRetries = 0;
        }
        if (cpRefreshRetries >= 3) return false;
        ++cpRefreshRetries;
        retry(stage);
        return true;
    }

    private static synchronized boolean retryCarPlayCover(String stage) {
        return cpCoverClearAttempts < COVER_CLEAR_LIMIT && retryCarPlay(stage);
    }

    private static boolean needsCarPlayTextClear() {
        CurrentStationHandle selected = activeHandleOwner();
        int component = activeComponent(selected), connection = phoneConnection(selected);
        synchronized (CompanionMedia.class) {
            return !cpTextClearDone && cpTextTransition(selected, connection, component);
        }
    }

    private static boolean refreshText(CurrentStationInfo text) {
        boolean clearing = needsCarPlayTextClear();
        text.process(-1);
        if (clearing && needsCarPlayTextClear()) {
            synchronized (CompanionMedia.class) { cpTextDeferred = count(cpTextDeferred); }
            return retryCarPlay("text-clear-deferred");
        }
        return false;
    }

    private static boolean cpDetached() {
        return CARPLAY.epoch == cpDetachedEpoch && CARPLAY.generation == cpDetachedGeneration;
    }

    private static boolean cpUsable() {
        return CARPLAY.presentable() && !cpDetached();
    }

    private static boolean cpContextClosing(int connection, int component, long epoch, long generation) {
        if ((component != 0 && component != PHONE_COMPONENT) ||
            (connection != 0 && connection != CARPLAY_CONNECTION)) return false;
        if (connection == CARPLAY_CONNECTION && CARPLAY.session != null &&
            (epoch != CARPLAY.epoch || generation != CARPLAY.generation)) return false;
        if (connection == 0) {
            cpDetachedEpoch = epoch;
            cpDetachedGeneration = generation;
        }
        // The OEM can withdraw the projected handle while phone connection still says
        // CarPlay. The previous projection is retiring, even if its page is still live.
        return component == 0 || connection == 0 || CARPLAY.session == null || cpDetached();
    }

    private static boolean cpTextTransition(CurrentStationHandle selected, int connection, int component) {
        return cpLastTextWasCarPlay && selected != null && selected == cpTextHandleOwner && selected == handleOwner &&
            cpContextClosing(connection, component, cpPublishedTextEpoch, cpPublishedTextGeneration);
    }

    private static long monotonicMs() {
        NavMonotonicClock clock = mediaClock;
        return clock == null ? -1 : clock.now();
    }

    public static void fill(CurrentStationInfo_Status value, int connection) {
        CurrentStationHandle selected = connection == CARPLAY_CONNECTION ? activeHandleOwner() : null;
        int phone = activePhone(selected);
        synchronized (CompanionMedia.class) {
            Media media = connection == AA_CONNECTION ? AA : null;
            if (connection == CARPLAY_CONNECTION) {
                cpFillCalls = count(cpFillCalls);
                cpConnection = connection;
                cpPhone = phone;
            }
            if (connection == CARPLAY_CONNECTION && phone == CARPLAY_CONNECTION &&
                selected == handleOwner && cpUsable())
                media = CARPLAY;
            // The OEM phone branch writes only primaryInformation and pi_Type.
            // Other fields can still belong to a prior use of this pooled entity.
            value.pi_Id = 0;
            if (media != null && media.data.fill(value)) {
                ownedText = value;
                ownedTextMedia = media;
                if (media == CARPLAY) {
                    cpFillApplied = count(cpFillApplied);
                    cpTextEpoch = CARPLAY.epoch;
                    cpTextGeneration = CARPLAY.generation;
                    cpTextOccurrence = cpOccurrence;
                    cpTextRevision = cpRevision;
                }
            } else {
                value.secondaryInformation.setContent(""); value.si_Type = 0;
                value.tertiaryInformation.setContent(""); value.ti_Type = 0;
                value.quaternaryInformation.setContent(""); value.qi_Type = 0;
                ownedText = null;
                ownedTextMedia = null;
            }
        }
    }

    /** Observe the original text-property send; return its exact result. */
    public static boolean sendText(PropertyListener listener, CurrentStationInfo_Status value,
                                   CurrentStationInfo text) {
        CurrentStationHandle selected = activeHandleOwner();
        int component = activeComponent(selected), connection = phoneConnection(selected);
        synchronized (CompanionMedia.class) {
            boolean carplay = text == owner && value == ownedText && ownedTextMedia == CARPLAY;
            if (carplay && (connection != CARPLAY_CONNECTION || component != PHONE_COMPONENT ||
                selected != handleOwner || !cpUsable() || cpTextEpoch != CARPLAY.epoch ||
                cpTextGeneration != CARPLAY.generation || cpTextOccurrence != cpOccurrence ||
                cpTextRevision != cpRevision)) {
                cpTextStale = count(cpTextStale);
                retryCarPlay("text-stale");
                return false;
            }
            boolean closing = !carplay && text == owner && cpTextTransition(selected, connection, component);
            if (carplay) cpTextSends = count(cpTextSends);
            if (closing) {
                // Match CurrentStationInfo.setStationInfoNoInformationAvailable, retaining
                // the OEM-computed switches and station properties on the pooled entity.
                value.primaryInformation.setContent(""); value.pi_Type = 0; value.pi_Id = 0;
                value.secondaryInformation.setContent(""); value.si_Type = 0;
                value.tertiaryInformation.setContent(""); value.ti_Type = 0;
                value.quaternaryInformation.setContent(""); value.qi_Type = 0;
            }
            boolean observe = text == owner && (closing || cpLastTextWasCarPlay || carplay ||
                (component == PHONE_COMPONENT && connection == CARPLAY_CONNECTION));
            if (observe) {
                String primary = value.primaryInformation.toString();
                cpTitleMono = monotonicMs();
                cpTitleSequence = CARPLAY.sequence;
                cpTitleLength = primary == null ? 0 : primary.length();
                cpTitleHash = primary == null ? 0 : primary.hashCode();
                cpTitleKind = cpTitleLength == 0 ? 1 : carplay ? 3 : 2;
                cpTitleResult = 0;
                if (closing) {
                    cpTextClearSequence = cpTitleSequence;
                    cpTextClearKind = cpTitleKind;
                    cpTextClearLength = cpTitleLength;
                    cpTextClearHash = cpTitleHash;
                    cpTextClearResult = 0;
                }
            }
            boolean accepted;
            try { accepted = listener.statusProperty(value, text); }
            catch (RuntimeException unavailable) {
                if (observe) cpTitleResult = 3;
                if (closing) cpTextClearResult = 3;
                throw unavailable;
            }
            if (observe) cpTitleResult = accepted ? 1 : 2;
            if (closing) {
                if (!cpTextClearDone) cpTextClears = count(cpTextClears);
                cpTextClearDone = true;
                cpTextClearResult = accepted ? 1 : 2;
                if (!accepted) cpTextUnchanged = count(cpTextUnchanged);
            } else if (text == owner) {
                // The exact OEM listener returns false when its pending/last value already
                // matches. Such a value still belongs to the currently selected connection.
                cpLastTextWasCarPlay = component == PHONE_COMPONENT && connection == CARPLAY_CONNECTION &&
                    CARPLAY.session != null && !cpDetached();
                if (cpLastTextWasCarPlay) {
                    cpTextClearDone = false;
                    cpTextHandleOwner = selected;
                    cpPublishedTextEpoch = CARPLAY.epoch;
                    cpPublishedTextGeneration = CARPLAY.generation;
                }
                if (carplay && accepted) cpTextAccepted = count(cpTextAccepted);
            }
            return accepted;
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
        projectedMedia = null;
        wireHandle = false;
        observedHandle = -1;
    }

    public static void bindCover(CoverArt cover, MediaCoverArtService getter) {
        if (!(getter instanceof MediaCoverArtAdapter)) return;
        synchronized (COVER_LIFECYCLE) {
            synchronized (CompanionMedia.class) {
                if (coverOwner != cover) {
                    lastPushedCover = null;
                    coverReturned = false;
                    clearCarPlayScope();
                }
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
                clearCarPlayScope();
                lastPushedCover = null;
                coverReturned = false;
                wireHandle = false;
                observedHandle = -1;
                // Keep the published source state until sendSource observes the
                // stock transition. A deferred AudioSD send must requeue rollback.
                requestRefresh();
            }
        }
    }

    private static boolean eligibleForProjection(Media media) {
        return media != null && (media != CARPLAY || cpUsable()) &&
               projectionAllowed && media.picture && media.gate == 1 &&
               sourceOwner != null && handleOwner != null && coverOwner != null && media.cover() != null;
    }

    private static synchronized boolean sourcePublishedSince(long before) {
        return sourceSerial != before;
    }

    private static void clearCarPlayScope() {
        cpCoverHandleOwner = null;
        cpCoverServiceOwner = null;
        cpCoverSourceOwner = null;
        cpSentCover = null;
        cpCoverClearAttempts = 0;
    }

    private static boolean cpSourceAlias(int source) {
        return source == CARPLAY_SOURCE || source == USB_SOURCE || source == 0;
    }

    private static boolean cpTransition(CurrentStationHandle selected, int connection, int component) {
        if (cpCoverHandleOwner == null) return false;
        if (selected != cpCoverHandleOwner || sourceOwner != cpCoverSourceOwner ||
            coverOwner != cpCoverServiceOwner || (connection != 0 && connection != CARPLAY_CONNECTION) ||
            (component > 0 && component != PHONE_COMPONENT) || !cpSourceAlias(stockSource) ||
            (connection == CARPLAY_CONNECTION && CARPLAY.session != null &&
             (CARPLAY.epoch != cpScopeEpoch || CARPLAY.generation != cpScopeGeneration))) {
            clearCarPlayScope();
            return false;
        }
        return cpContextClosing(connection, component, cpScopeEpoch, cpScopeGeneration) ||
            (component == PHONE_COMPONENT && connection == CARPLAY_CONNECTION && !CARPLAY.presentable());
    }

    private static boolean cpClearPending(CoverArt cover) {
        CurrentStationHandle selected = activeHandleOwner();
        int component = activeComponent(selected), connection = phoneConnection(selected);
        synchronized (CompanionMedia.class) {
            return cpClearPending(cover, selected, connection, component);
        }
    }

    private static boolean cpClearPending(CoverArt cover, CurrentStationHandle selected,
                                          int connection, int component) {
        return cpTransition(selected, connection, component) && cpSentCover != null &&
            cpCoverServiceOwner == cover && cover instanceof CompanionMediaCover &&
            observedHandle == cpSentHandle && rawSource == cpSentSource;
    }

    private static void clearCarPlayCover(CoverArt cover) {
        synchronized (COVER_LIFECYCLE) {
            CurrentStationHandle selected = activeHandleOwner();
            int component = activeComponent(selected), connection = phoneConnection(selected);
            synchronized (CompanionMedia.class) {
                if (cpCoverClearAttempts >= COVER_CLEAR_LIMIT || !cpClearPending(cover, selected, connection, component)) return;
                ((CompanionMediaCover)cover).mst2CompanionCoverClear(cpSentHandle, cpSentChannel, cpSentSource);
            }
        }
    }

    private static void clearCoverBeforeRollback() {
        CoverArt cover;
        synchronized (CompanionMedia.class) { cover = cpSentCover == null ? null : cpCoverServiceOwner; }
        if (cover == null) return;
        try { clearCarPlayCover(cover); }
        catch (RuntimeException unavailable) {
            // This OEM callback is about to retire the tuple. Revalidate it and try
            // once more here, since an asynchronous retry may find a different owner.
            try { clearCarPlayCover(cover); }
            catch (RuntimeException stillUnavailable) { retryCarPlayCover("cover-clear"); }
        }
    }

    /** The OEM response remains void. Count the call and its return separately. */
    public static void respondCover(DSIKombiPictureServer dsi, long handle, int channel, int source, int status,
                                   ResourceLocator locator, CoverArt responder) {
        respondCover(dsi, handle, channel, source, status, locator, responder, COVER_UPDATE);
    }

    public static void respondCover(DSIKombiPictureServer dsi, long handle, int channel, int source, int status,
                                   ResourceLocator locator, CoverArt responder, int origin) {
        CurrentStationHandle selected = activeHandleOwner();
        int component = activeComponent(selected), connection = phoneConnection(selected);
        int phone = component == PHONE_COMPONENT ? connection : 0;
        synchronized (CompanionMedia.class) {
            boolean transitioning = cpTransition(selected, connection, component);
            ResourceLocator current = coverMedia(selected, phone) == CARPLAY ? getCompanionCover(CARPLAY) : null;
            boolean cpLocator = locator != null && locator.url != null &&
                (locator.url.startsWith(CARPLAY_ROOT + "-r-") ||
                 (cpSentCover != null && locator.url.equals(cpSentCover.url)) ||
                 (current != null && locator.url.equals(current.url)));
            if (cpLocator || (responder == coverOwner && transitioning && locator != null)) {
                if (responder != coverOwner || current == null || !current.url.equals(locator.url) ||
                    handle != PROJECTED_HANDLE || source != USB_SOURCE) {
                    cpDsiStale = count(cpDsiStale);
                    return;
                }
            }
            boolean sameKey = cpSentCover != null && handle == cpSentHandle &&
                channel == cpSentChannel && source == cpSentSource;
            boolean clearing = transitioning && sameKey && responder == cpCoverServiceOwner &&
                status == 2 && locator == null && (origin == COVER_CLEAR || origin == COVER_UPDATE);
            if (origin == COVER_CLEAR && !clearing) return;
            if (clearing) {
                if (rawSource != source || observedHandle != handle || cpCoverClearAttempts >= COVER_CLEAR_LIMIT)
                    return;
                // The component can change during refresh, so OEM pushes and explicit clears
                // share this limit at the DSI call. Solicited error replies keep their own path.
                ++cpCoverClearAttempts;
            }
            boolean observe = responder == coverOwner && (cpLocator || transitioning || sameKey);
            if (observe) {
                cpDsiCalls = count(cpDsiCalls);
                cpDsiMono = monotonicMs();
                cpDsiSource = source;
                cpDsiStatus = status;
                cpDsiHandle = handle;
                cpDsiChannel = channel;
                cpDsiComponent = component;
                cpDsiOrigin = origin;
                cpDsiEpoch = cpLocator ? CARPLAY.epoch : cpSentEpoch;
                cpDsiGeneration = cpLocator ? CARPLAY.generation : cpSentGeneration;
                cpDsiOccurrence = cpLocator ? cpOccurrence : cpSentOccurrence;
                cpDsiRevision = cpLocator ? cpRevision : cpSentRevision;
            }
            if (clearing) {
                cpClearEpoch = cpSentEpoch;
                cpClearGeneration = cpSentGeneration;
                cpClearOccurrence = cpSentOccurrence;
                cpClearRevision = cpSentRevision;
                cpClearMono = cpDsiMono;
                cpClearSource = source;
                cpClearHandle = handle;
                cpClearChannel = channel;
                cpClearComponent = component;
                cpClearPhone = connection;
                cpClearResult = 0;
            }
            try { dsi.responseCoverArt(handle, channel, source, status, locator); }
            catch (RuntimeException unavailable) {
                if (observe) cpDsiFailures = count(cpDsiFailures);
                if (clearing) cpClearResult = 2;
                throw unavailable;
            }
            if (!observe) return;
            cpDsiReturns = count(cpDsiReturns);
            if (cpLocator) {
                cpSentCover = locator;
                cpSentHandle = handle;
                cpSentSource = source;
                cpSentChannel = channel;
                cpSentEpoch = cpDsiEpoch;
                cpSentGeneration = cpDsiGeneration;
                cpSentOccurrence = cpDsiOccurrence;
                cpSentRevision = cpDsiRevision;
                cpCoverClearAttempts = 0;
                lastPushedCover = locator.url;
                coverReturned = true;
            } else if (sameKey && status == 2 && locator == null &&
                       (clearing || (origin == COVER_UPDATE && !transitioning))) {
                cpSentCover = null;
                if (clearing) {
                    cpClearResult = 1;
                    cpDsiClears = count(cpDsiClears);
                }
                lastPushedCover = null;
                coverReturned = false;
            }
        }
    }

    private static void refreshCover(CoverArt cover) {
        if (!(cover instanceof CompanionMediaCover)) return;
        synchronized (COVER_LIFECYCLE) {
            CurrentStationHandle selected = activeHandleOwner();
            int phone = activePhone(selected);
            String next;
            synchronized (CompanionMedia.class) {
                if (coverOwner != cover) return;
                Media media = coverMedia(selected, phone);
                ResourceLocator locator = media == null ? null : getCompanionCover(media);
                next = locator == null ? null : locator.url;
                if (next == null ? lastPushedCover == null && !coverReturned : next.equals(lastPushedCover))
                    return;
            }
            // Force the OEM response even when the companion loses its source.
            // Keep the previous key until dispatch returns so removal can retry.
            ((CompanionMediaCover)cover).mst2CompanionCoverRefresh();
            synchronized (CompanionMedia.class) {
                if (coverOwner != cover) return;
                if (coverMedia(selected, phone) == CARPLAY) {
                    if (next != null && !next.equals(lastPushedCover)) retryCarPlay("cover-deferred");
                } else if (cpSentCover == null) {
                    lastPushedCover = next;
                    coverReturned = next != null;
                }
            }
        }
    }

    /** Replace only the entity handed to the stock property listener. */
    public static boolean sendSource(PropertyListener listener, ActiveSource_Status stock,
                                     ActiveSource source) {
        clearCoverBeforeRollback();
        ActiveSource_Status wire = stock;
        CurrentStationHandle selectedHandle = activeHandleOwner();
        int component = activeComponent(selectedHandle), connection = phoneConnection(selectedHandle);
        int phone = component == PHONE_COMPONENT ? connection : 0;
        synchronized (CompanionMedia.class) {
            if (source == sourceOwner) {
                if (stockSource != stock.sourceType &&
                    (stockSource == CARPLAY_SOURCE || stock.sourceType == CARPLAY_SOURCE))
                    requestRefresh();
                stockSource = stock.sourceType;
                cpTransition(selectedHandle, connection, component);
                ++sourceSerial;
                if (phone == CARPLAY_CONNECTION) cpSourceCalls = count(cpSourceCalls);
                Media media = projectionSource(selectedHandle, phone);
                Media project = eligibleForProjection(media) ? media : null;
                if (project != projectedMedia) {
                    projectedMedia = project;
                    wireHandle = false;
                    // The PictureServer adapter may still hold the previous handle
                    // until AudioSD processes the deferred property change.
                    requestRefresh();
                }
                if (media == CARPLAY && cpUsable() && projectionAllowed && CARPLAY.picture && coverOwner != null) {
                    cpCoverHandleOwner = selectedHandle;
                    cpCoverSourceOwner = source;
                    cpCoverServiceOwner = coverOwner;
                    cpScopeEpoch = CARPLAY.epoch;
                    cpScopeGeneration = CARPLAY.generation;
                }
                if (project != null) {
                    if (project == CARPLAY) cpProjected = count(cpProjected);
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
        clearCoverBeforeRollback();
        CurrentStation_Handle_Status wire = stock;
        int phone = activePhone(handle);
        synchronized (CompanionMedia.class) {
            if (handle == handleOwner) {
                if (phone == CARPLAY_CONNECTION) cpHandleCalls = count(cpHandleCalls);
                Media media = projectionSource(handle, phone);
                wireHandle = media != null && media == projectedMedia &&
                             phone == (media == AA ? AA_CONNECTION : CARPLAY_CONNECTION) &&
                             eligibleForProjection(media);
                if (wireHandle) {
                    if (media == CARPLAY) cpWireHandles = count(cpWireHandles);
                    wire = new CurrentStation_Handle_Status();
                    wire.fsgHandle = PROJECTED_HANDLE;
                    wire.fsgHandle_absolutePosition = PROJECTED_HANDLE;
                }
            }
        }
        return listener.statusProperty(wire, handle);
    }

    private static synchronized CurrentStationHandle activeHandleOwner() {
        return handleOwner;
    }

    private static int activePhone(CurrentStationHandle handle) {
        if (!(handle instanceof CompanionMediaHandle)) return 0;
        try { return ((CompanionMediaHandle)handle).mst2CompanionActivePhone(); }
        catch (RuntimeException unavailable) { return 0; }
    }

    private static int phoneConnection(CurrentStationHandle handle) {
        if (!(handle instanceof CompanionMediaHandle)) return -1;
        try { return ((CompanionMediaHandle)handle).mst2CompanionPhoneConnection(); }
        catch (RuntimeException unavailable) { return -1; }
    }

    private static int activeComponent(CurrentStationHandle handle) {
        if (!(handle instanceof CompanionMediaHandle)) return -1;
        try { return ((CompanionMediaHandle)handle).mst2CompanionAudioComponent(); }
        catch (RuntimeException unavailable) { return -1; }
    }

    private static Media projectionSource(CurrentStationHandle handle, int phone) {
        if ((stockSource == AA_SOURCE && phone != CARPLAY_CONNECTION) || (stockSource == USB_SOURCE &&
            handle == handleOwner && phone == AA_CONNECTION)) return AA;
        // Component 6 uses findFirstUSBSourceListReference in the OEM owner:
        // its stock source is 19 when USB exists, or 0 without a USB entry.
        // The independently checked component/connection identifies CarPlay.
        if ((stockSource == CARPLAY_SOURCE || stockSource == USB_SOURCE || stockSource == 0) &&
            handle == handleOwner && phone == CARPLAY_CONNECTION)
            return CARPLAY;
        return null;
    }

    /** Observe the stock BAP adapter mapping without changing it. */
    public static synchronized int mapSource(int mapped, int raw) {
        rawSource = raw;
        if (cpCoverHandleOwner != null) cpSourceMono = monotonicMs();
        return mapped;
    }

    public static synchronized boolean observeBap(boolean changed, int id, BAPEntity entity) {
        if (id == 22 && entity instanceof CurrentStation_Handle_Status) {
            observedHandle = ((CurrentStation_Handle_Status)entity).fsgHandle;
            if (cpCoverHandleOwner != null) cpHandleMono = monotonicMs();
            if (projectedMedia != CARPLAY && cpSentCover != null && observedHandle != cpSentHandle) {
                cpSentCover = null;
                lastPushedCover = null;
                coverReturned = false;
            }
        }
        return changed;
    }

    private static Media coverMedia(CurrentStationHandle selected, int phone) {
        if (rawSource == AA_SOURCE && AA.picture && phone != CARPLAY_CONNECTION &&
            stockSource != CARPLAY_SOURCE) return AA;
        if (coverOwner == null) return null;
        Media media = projectionSource(selected, phone);
        // A selected phone source owns the picture even before the next
        // generation has art. List 58 may still contain the prior picture.
        if (projectionAllowed && media != null && media.picture && selected == handleOwner &&
            (media == CARPLAY ? phone == CARPLAY_CONNECTION : phone == AA_CONNECTION))
            return media;
        return null;
    }

    private static ResourceLocator getCompanionCover(Media media) {
        if (media == AA && rawSource == AA_SOURCE) return AA.cover();
        if (rawSource != USB_SOURCE || media != projectedMedia ||
            !wireHandle || observedHandle != PROJECTED_HANDLE) return null;
        return media == CARPLAY && !cpUsable() ? null : media.cover();
    }

    /** The original methods first query list58, then pass that value here. */
    public static ResourceLocator coverArt(ResourceLocator stock) {
        CurrentStationHandle selected = activeHandleOwner();
        int component = activeComponent(selected), connection = phoneConnection(selected);
        int phone = component == PHONE_COMPONENT ? connection : 0;
        synchronized (CompanionMedia.class) {
            boolean transitioning = cpTransition(selected, connection, component);
            Media media = coverMedia(selected, phone);
            ResourceLocator result = media != null ? getCompanionCover(media) : transitioning ? null : stock;
            if (media != null && result != null) coverReturned = true;
            if (phone == CARPLAY_CONNECTION) {
                cpCoverRequests = count(cpCoverRequests);
                if (media == CARPLAY && result != null) cpCoverDelivered = count(cpCoverDelivered);
            }
            return result;
        }
    }

    public static boolean coverValid(boolean stock) {
        CurrentStationHandle selected = activeHandleOwner();
        int component = activeComponent(selected), connection = phoneConnection(selected);
        int phone = component == PHONE_COMPONENT ? connection : 0;
        synchronized (CompanionMedia.class) {
            boolean transitioning = cpTransition(selected, connection, component);
            Media media = coverMedia(selected, phone);
            return media != null ? getCompanionCover(media) != null : !transitioning && stock;
        }
    }

    public static int playback() {
        return AA.data.playback();
    }

    /** State observer. No data/locators in diagnostics. */
    public static synchronized int dispatchFailures() {
        return dispatchFailures;
    }

    public static synchronized int pictureGate() {
        return AA.gate;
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
        return poll(AA, root, picture, 0);
    }

    static boolean pollCarPlay(String root, boolean picture, long now) {
        synchronized (CompanionMedia.class) { cpPolls = count(cpPolls); }
        boolean changed = poll(CARPLAY, root, picture, now);
        synchronized (CompanionMedia.class) { if (changed) cpAccepted = count(cpAccepted); }
        return changed;
    }

    private static synchronized boolean reject(Media media, String reason) {
        if (media == CARPLAY) { cpRead = reason; cpRejected = count(cpRejected); }
        return media.invalidate();
    }

    private static boolean poll(Media media, String root, boolean picture, long now) {
        DataInputStream in = null;
        try {
            FilePage page = newestPage(root);
            if (page == null) return reject(media, "no-page");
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
                return reject(media, "header");
            if (media.carplay && live && !freshHeartbeat(root, boot, generation, now))
                return reject(media, "heartbeat");
            synchronized (CompanionMedia.class) {
                if (media == CARPLAY) cpRead = live ? "live" : "closed";
            }
            if (alreadySeen(media, boot, update, live)) return false;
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
            synchronized (CompanionMedia.class) {
                boolean changed = media.accept(boot, update, generation, live, picture, gate, item, locator, playback);
                if (media == CARPLAY && changed) {
                    cpOccurrence = occurrence;
                    cpRevision = revision;
                    cpReadMono = monotonicMs();
                }
                return changed;
            }
        } catch (IOException unavailable) {
            return reject(media, "io");
        } catch (SecurityException unavailable) {
            return reject(media, "security");
        } finally {
            if (in != null) try { in.close(); } catch (IOException ignored) {}
        }
    }

    private static synchronized boolean alreadySeen(Media media, long boot, long update, boolean live) {
        return media.alreadySeen(boot, update, live);
    }

    private static synchronized boolean invalidate(Media media) {
        return media.invalidate();
    }

    /** Worker-only, bounded RAM status. No titles, locators or artwork bytes. */
    private static void writeDiagnostic(long now) {
        String report;
        synchronized (CompanionMedia.class) {
            if (diagnosticAt != 0 && now >= diagnosticAt && now - diagnosticAt < 1000) return;
            diagnosticAt = now;
            StringBuffer text = new StringBuffer(1024);
            text.append("CP_MEDIA_JAVA_1\nreader=").append(started ? 1 : 0);
            text.append(" polls=").append(cpPolls).append(" changes=").append(cpAccepted);
            text.append(" rejects=").append(cpRejected).append(" read=").append(cpRead);
            text.append(" epoch=").append(CARPLAY.epoch).append(" sequence=").append(CARPLAY.sequence);
            text.append(" generation=").append(CARPLAY.generation).append(" live=").append(CARPLAY.session != null ? 1 : 0);
            text.append(" occurrence=").append(cpOccurrence).append(" revision=").append(cpRevision);
            text.append(" playback=").append(CARPLAY.data.playback()).append(" gate=").append(CARPLAY.gate);
            text.append(" heartbeat=").append(CARPLAY.heartbeatCounter).append(" expired=").append(CARPLAY.expired ? 1 : 0);
            text.append(" owners=").append(owner != null ? 1 : 0).append(sourceOwner != null ? 1 : 0);
            text.append(handleOwner != null ? 1 : 0).append(coverOwner != null ? 1 : 0);
            text.append(" fill=").append(cpFillCalls).append('/').append(cpFillApplied);
            text.append(" text_send=").append(cpTextSends).append('/').append(cpTextAccepted);
            text.append(" text_key=").append(cpTextEpoch).append('/').append(cpTextGeneration);
            text.append('/').append(cpTextOccurrence).append('/').append(cpTextRevision);
            text.append(" connection=").append(cpConnection).append(" phone=").append(cpPhone);
            text.append(" stock_source=").append(stockSource).append(" raw_source=").append(rawSource);
            text.append(" source=").append(cpSourceCalls).append('/').append(cpProjected);
            text.append(" handle=").append(cpHandleCalls).append('/').append(cpWireHandles);
            text.append(" observed_handle=").append(observedHandle);
            text.append(" cover=").append(cpCoverRequests).append('/').append(cpCoverDelivered);
            text.append(" posted=").append(posted ? 1 : 0).append(" needed=").append(refreshNeeded ? 1 : 0);
            text.append(" refresh_runs=").append(refreshRuns).append(" refresh_failures=").append(refreshFailures);
            text.append(" dispatch_failures=").append(dispatchFailures).append(" refresh_error=").append(refreshError);
            text.append(" mono=").append(cpReadMono).append('/').append(cpSourceMono);
            text.append('/').append(cpHandleMono).append('/').append(cpDsiMono);
            text.append(" dsi=").append(cpDsiCalls).append('/').append(cpDsiReturns);
            text.append('/').append(cpDsiClears).append('/').append(cpDsiStale).append('/').append(cpDsiFailures);
            text.append(" dsi_key=").append(cpDsiEpoch).append('/').append(cpDsiGeneration);
            text.append('/').append(cpDsiOccurrence).append('/').append(cpDsiRevision);
            text.append(" dsi_response=").append(cpDsiSource).append('/').append(cpDsiHandle).append('/').append(cpDsiStatus);
            text.append(" text_clear=").append(cpTextClears).append('/').append(cpTextUnchanged);
            text.append('/').append(cpTextDeferred).append('/').append(cpTextStale);
            text.append(" dsi_context=").append(cpDsiChannel).append('/').append(cpDsiComponent).append('/').append(cpDsiOrigin);
            text.append(" cover_clear_key=").append(cpClearEpoch).append('/').append(cpClearGeneration);
            text.append('/').append(cpClearOccurrence).append('/').append(cpClearRevision);
            text.append(" cover_clear=").append(cpClearMono).append('/').append(cpClearSource).append('/').append(cpClearHandle);
            text.append('/').append(cpClearChannel).append('/').append(cpClearComponent).append('/').append(cpClearPhone);
            text.append('/').append(cpClearResult);
            text.append(" clear_title=").append(cpTextClearSequence).append('/').append(cpTextClearKind);
            text.append('/').append(cpTextClearLength).append('/').append(cpTextClearHash).append('/').append(cpTextClearResult);
            text.append(" last_title=").append(cpTitleMono).append('/').append(cpTitleSequence).append('/').append(cpTitleKind);
            text.append('/').append(cpTitleLength).append('/').append(cpTitleHash).append('/').append(cpTitleResult);
            text.append(" end=1\n");
            report = text.toString();
        }
        FileOutputStream output = null;
        try {
            byte[] bytes = report.getBytes("UTF-8");
            if (bytes.length > 2048) return;
            output = new FileOutputStream("/dev/shmem/cp-media-java.status");
            output.write(bytes);
        } catch (IOException unavailable) {
            // Optional diagnostics never change publication or readiness.
        } catch (SecurityException unavailable) {
            // The producer and media path remain independent of diagnostics.
        } finally {
            if (output != null) try { output.close(); } catch (IOException ignored) {}
        }
    }

    private static long word(byte[] bytes, int offset) {
        return ((long)(bytes[offset] & 255) << 24) | ((long)(bytes[offset + 1] & 255) << 16) |
               ((bytes[offset + 2] & 255) << 8) | (bytes[offset + 3] & 255);
    }

    private static long readHeartbeat(String path, long boot, long generation) {
        DataInputStream input = null;
        try {
            input = new DataInputStream(new FileInputStream(path));
            byte[] wire = new byte[24];
            input.readFully(wire);
            long counter = word(wire, 12);
            if (input.read() != -1 || word(wire, 0) != 0x414d4831 || word(wire, 4) != boot ||
                word(wire, 8) != generation || counter == 0 || (counter ^ word(wire, 16)) != UINT32)
                return 0;
            CRC32 crc = new CRC32();
            crc.update(wire, 0, 20);
            return word(wire, 20) == crc.getValue() ? counter : 0;
        } catch (IOException unavailable) {
            return 0;
        } finally {
            if (input != null) try { input.close(); } catch (IOException ignored) {}
        }
    }

    private static boolean freshHeartbeat(String root, long boot, long generation, long now) {
        String path = root + (flatPrefix(root) ? "-heartbeat-" : "/heartbeat-");
        long counter = Math.max(readHeartbeat(path + "0", boot, generation),
                                readHeartbeat(path + "1", boot, generation));
        synchronized (CompanionMedia.class) {
            return counter != 0 && CARPLAY.heartbeat(boot, generation, counter, now);
        }
    }

    private static final class Media {
        final AaMetadata data = new AaMetadata();
        final boolean carplay;
        AaMetadata.Session session;
        long epoch, sequence, generation;
        long heartbeatEpoch, heartbeatGeneration, heartbeatCounter, heartbeatAt;
        int gate;
        boolean picture, missing, expired;

        Media(boolean carplay) { this.carplay = carplay; }

        boolean presentable() { return !carplay || data.playback() == PLAYING; }

        ResourceLocator cover() { return presentable() ? data.cover() : null; }

        boolean heartbeat(long boot, long generation, long counter, long now) {
            if (boot < heartbeatEpoch || (boot == heartbeatEpoch &&
                (generation < heartbeatGeneration ||
                 (generation == heartbeatGeneration && counter < heartbeatCounter)))) return false;
            if (boot != heartbeatEpoch || generation != heartbeatGeneration || counter != heartbeatCounter) {
                heartbeatEpoch = boot;
                heartbeatGeneration = generation;
                heartbeatCounter = counter;
                heartbeatAt = now;
                expired = false;
            }
            if (now < heartbeatAt || now - heartbeatAt >= CARPLAY_TTL_MS) expired = true;
            return !expired;
        }

        boolean alreadySeen(long boot, long update, boolean live) {
            return boot < epoch || (boot == epoch && (update < sequence || (update == sequence &&
                   (!carplay || !live || session != null))));
        }

        boolean accept(long boot, long update, long nextGeneration, boolean live, boolean picture,
                       int gate, TrackData track, ResourceLocator locator, int state) {
            if (alreadySeen(boot, update, live)) return false;
            if (boot != epoch || generation != nextGeneration || !live || session == null) {
                data.close();
                session = live ? data.open() : null;
            }
            epoch = boot;
            sequence = update;
            generation = nextGeneration;
            this.picture = picture;
            this.gate = gate;
            missing = false;
            if (session != null) {
                data.track(session, track, track != null ? 1 : 0);
                data.cover(session, locator, locator != null ? 1 : 0);
                data.playback(session, new PlaybackInfo(state, 0, 0, ""), state != 0 ? 1 : 0);
            }
            return true;
        }

        boolean invalidate() {
            if (missing) return false;
            missing = true;
            boolean wasLive = session != null;
            gate = 2;
            data.close();
            session = null;
            return wasLive;
        }
    }
}
