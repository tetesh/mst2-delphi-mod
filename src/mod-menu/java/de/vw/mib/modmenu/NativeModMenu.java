package de.vw.mib.modmenu;

import de.vw.mib.animation.easing.EasingParams;
import de.vw.mib.cio.CioActionParameters;
import de.vw.mib.cio.CioDispatcher;
import de.vw.mib.cio.CioExecutor;
import de.vw.mib.cio.CioFactory;
import de.vw.mib.cio.ContentInformationObject;
import de.vw.mib.desktop.internal.DesktopManagerImpl;
import de.vw.mib.configuration.ConfigurationManager;
import de.vw.mib.event.dispatcher.FrameworkEventDispatcher;
import de.vw.mib.graphics.Color;
import de.vw.mib.graphics.Insets;
import de.vw.mib.graphics.font.FontAttribs;
import de.vw.mib.graphics.image.BufferImage;
import de.vw.mib.graphics.image.Image;
import de.vw.mib.graphics.image.ImageManager;
import de.vw.mib.graphics.image.ScaleImage;
import de.vw.mib.viewmanager.internal.ViewHandler;
import de.vw.mib.widgets.AbstractTemplateList;
import de.vw.mib.widgets.AbstractWidget;
import de.vw.mib.widgets.Button;
import de.vw.mib.widgets.FlowList;
import de.vw.mib.widgets.ListItem;
import de.vw.mib.widgets.Scrollbar;
import de.vw.mib.widgets.StaticImage;
import de.vw.mib.widgets.TextArea;
import de.vw.mib.widgets.View;
import de.vw.mib.widgets.WidgetList;
import de.vw.mib.widgets.controller.DefaultListItemController;
import de.vw.mib.widgets.controller.DefaultPushButtonController;
import de.vw.mib.widgets.controller.DefaultWidgetListController;
import de.vw.mib.widgets.event.OutEventAdapter;
import de.vw.mib.widgets.event.ViewChangedListener;
import de.vw.mib.widgets.interfaces.WidgetCloneFactory;
import de.vw.mib.widgets.interfaces.WidgetCloneable;
import de.vw.mib.widgets.internal.ServiceManager;
import de.vw.mib.widgets.list.ListValidationControl;
import de.vw.mib.widgets.models.AbstractButtonModel;
import de.vw.mib.widgets.models.AbstractTextModel;
import de.vw.mib.widgets.models.ButtonModel;
import de.vw.mib.widgets.models.ContainerModel;
import de.vw.mib.widgets.models.ListItemModel;
import de.vw.mib.widgets.models.StaticImageModel;
import de.vw.mib.widgets.models.TextAreaModel;
import de.vw.mib.widgets.models.TemplateListModel;
import de.vw.mib.widgets.models.ViewModel;
import de.vw.mib.widgets.models.WidgetModel;
import de.vw.mib.widgets.models.WidgetListModel;
import de.vw.mib.widgets.ui.ButtonUI;
import de.vw.mib.widgets.ui.ListItemUI;
import de.vw.mib.widgets.ui.StaticImageUI;
import de.vw.mib.widgets.ui.TextAreaUI;
import de.vw.mib.widgets.ui.WidgetListUI;
import java.io.IOException;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Hashtable;
import java.util.Locale;
import org.osgi.framework.BundleContext;
import org.osgi.framework.ServiceReference;

/** Extends the active MU0879 Grid or FlowList using its existing list and widget factory. */
final class NativeModMenu implements ViewChangedListener {
    static final String TITLE = "mst2-delphi-mod";
    private static final String INTENT_CLASS = "Mst2DelphiModMenuAction";
    private static final String ACTIVE_VIDEO_PROFILE = "settings.active_video_profile";
    private static final int AID_INSTRUCTIONS_HEIGHT = 66;
    private static final int MARGIN = 22;
    private static final int RIGHT_MARGIN = 43;
    private static final int FIRST_ROW = 74;
    private static final int ROW_HEIGHT = StockSettingsStyle.ROW_HEIGHT;
    private static final int ROW_PANEL_TOP = StockSettingsStyle.ROW_PANEL_TOP;
    private static final int ROW_PANEL_HEIGHT = StockSettingsStyle.ROW_PANEL_HEIGHT;
    private static final int FOOTER_PADDING = 8;
    private static final Color TRANSPARENT = new Color(0);
    private static final Color CANVAS = new Color(0xff141517);
    private static final Color PANEL = new Color(0xffb7b9bc);
    private static final Color SELECTED = new Color(0xffc7d1dc);
    private static final Color RULE = new Color(0xff6a7179);
    private static final Color TEXT = new Color(0xff1a1d21);
    private static final Color MUTED = new Color(0xff414951);
    private static final Color HEADER = new Color(0xfff0f1f3);
    private static final Color ACCENT = new Color(0xff91add3);
    private static final Color INK = new Color(0xff20374e);
    private static final Color DISABLED = new Color(0xff303336);
    private static final Color DISABLED_TEXT = new Color(0xff9ca2a8);
    private static final Color WARNING = new Color(0xffe6be83);
    private static final int ICON_NONE = 0;
    private static final int ICON_BACK = 1;
    private static final int ICON_CHECK = 2;
    private static final int ICON_NEXT = 3;
    private static Method registerChildren;

    private final Desktop host;
    private final DesktopManagerImpl desktop;
    private final ViewModel root;
    private final AbstractTemplateList list;
    private final WidgetModel[] stockItems;
    private final WidgetModel[] nativeItems;
    private final ListItemModel itemTemplate;
    private final Button buttonTemplate;
    private final StockSettingsStyle settingsStyle;
    private final Image[] entryIconStates;
    private final ModItem entry;
    private final WidgetCloneFactory stockFactory;
    private final WidgetCloneFactory cloneFactory;
    private final ArrayList clones = new ArrayList();
    private WidgetModel[] menuChildren;
    private WidgetModel[] pageChildren;
    private final ArrayList history = new ArrayList();
    private MenuInformation.Snapshot snapshot;
    private MenuSettings settings;
    private String observedApplyState;
    private Hashtable serviceProjectionValues;
    private boolean serviceProcessPending;
    private boolean serviceProcessRequested;
    private Object serviceProcessRequest;
    private Page page;
    private String language;

    private boolean detaching;
    private boolean listenerAttached;
    private boolean entryDisposed;
    private boolean listRestorePending;
    private boolean pageRestorePending;
    private String closeReason;
    private volatile Object openToken;

    static final class Desktop {
        private final BundleContext context;
        private final FrameworkEventDispatcher queue;
        private DesktopManagerImpl desktop;
        private ServiceReference desktopReference;
        private ServiceReference dispatcherReference;
        private CioDispatcher dispatcher;
        private ContentInformationObject action;
        private NativeModMenu active;
        private ViewModel failedView;
        private volatile NativeModMenu visiblePage;
        private MenuSettings interruptedSettings;
        private String bootProfile;

        Desktop(BundleContext context, FrameworkEventDispatcher queue) {
            this.context = context;
            this.queue = queue;
        }

        void refresh() {
            if (desktop == null) {
                ServiceReference reference = context.getServiceReference("de.vw.mib.desktop.DesktopManager");
                if (reference == null) {
                    return;
                }
                Object service = context.getService(reference);
                if (!(service instanceof DesktopManagerImpl)) {
                    if (service != null) {
                        release(context, reference);
                    }
                    return;
                }
                desktopReference = reference;
                desktop = (DesktopManagerImpl) service;
            }
            ViewModel root = desktop.isSkinChanging() ? null : menuView(desktop);
            if (active != null) {
                if (active.detaching || root != active.root) {
                    detachActive();
                } else if (active.closeReason != null) {
                    active.closeMenu(active.closeReason);
                } else {
                    active.refreshSaveState();
                }
            }
            if (root != failedView) {
                failedView = null;
            }
            if (root != null && active == null && root != failedView) {
                install(root);
            }
        }

        void menuKeyPressed() {
            final NativeModMenu page = visiblePage;
            if (page == null) {
                return;
            }
            final Object token = page.openToken;
            enqueue(new Runnable() {
                public void run() {
                    if (visiblePage == page && page.openToken == token) {
                        page.requestExit("menu");
                    }
                }
            });
        }

        void enqueue(final Runnable work) {
            try {
                queue.invoke(new Runnable() {
                    public void run() {
                        try {
                            work.run();
                        } catch (RuntimeException error) {
                            pageFailed(error);
                        } catch (LinkageError error) {
                            pageFailed(error);
                        }
                    }
                });
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("MAIN_QUEUE_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("MAIN_QUEUE_FAILED", error);
            }
        }

        private void pageFailed(Throwable error) {
            MenuDiagnostics.failure("PAGE_FAILED", error);
            if (active != null) {
                failedView = active.root;
                detachActive();
            }
        }

        private void detachActive() {
            if (active == null) {
                return;
            }
            try {
                active.detach();
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("ENTRY_DETACH_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("ENTRY_DETACH_FAILED", error);
            }
        }

        private boolean registerAction() {
            if (action != null) {
                return action.isRegistered();
            }
            ServiceReference factoryRef = context.getServiceReference("de.vw.mib.cio.CioFactory");
            ServiceReference dispatchRef = context.getServiceReference("de.vw.mib.cio.CioDispatcher");
            if (factoryRef == null || dispatchRef == null) {
                return false;
            }
            Object factory = context.getService(factoryRef);
            Object candidate = null;
            try {
                candidate = context.getService(dispatchRef);
                if (!(factory instanceof CioFactory) || !(candidate instanceof CioDispatcher)) {
                    return false;
                }
                ContentInformationObject registered = ((CioFactory) factory).createCio(TITLE, "")
                        .setCioName("mod-menu").setCioIntentName("open")
                        .register(INTENT_CLASS, "Open", new CioExecutor() {
                            public boolean onCioIntentRegistration(ContentInformationObject value) {
                                return CioExecutor.ALLOW_REGISTRATION;
                            }

                            public void execute(ContentInformationObject value, CioActionParameters args) {
                                if (value == action && active != null) {
                                    try {
                                        active.openMenu();
                                    } catch (RuntimeException error) {
                                        pageFailed(error);
                                    } catch (LinkageError error) {
                                        pageFailed(error);
                                    }
                                }
                            }
                        });
                if (registered == null || !registered.isRegistered()) {
                    return false;
                }
                action = registered;
                dispatcher = (CioDispatcher) candidate;
                dispatcherReference = dispatchRef;
                return true;
            } finally {
                if (factory != null) {
                    release(context, factoryRef);
                }
                if (candidate != null && dispatcherReference != dispatchRef) {
                    release(context, dispatchRef);
                }
            }
        }

        private void install(ViewModel root) {
            String view = desktop.getCurrentViewName();
            String listName = "Sgm".equals(view) ? "WidgetList" : "Fds".equals(view) ? "FlowList 2" : "FlowList";
            AbstractTemplateList list = findMenuList(root, listName);
            if (list == null || list.isDynamic() || list.get_itemCount() == 0) {
                return;
            }
            NativeModMenu menu = null;
            ConfigurationManager configuration = ServiceManager.configurationManager;
            if (configuration == null) {
                return;
            }
            String skinBuild = configuration.getSkinBuildHmiSoftwareVersion();
            boolean skin0879 = "B".concat(MenuInformation.HMI_0879).equals(skinBuild);
            boolean skin0883 = "B".concat(MenuInformation.HMI_0883).equals(skinBuild);
            if (!skin0879 && !skin0883) return;
            SkinResources resources = SkinResources.forId(configuration.getCurrentSkinId());
            if (resources == null) {
                return;
            }
            try {
                // HMI115 has a verified generated resource table. HMI120
                // takes its launcher styling from the active stock item.
                StockSettingsStyle style = skin0879
                        ? StockSettingsStyle.from(desktop.getCurrentViewHandler(), resources) : null;
                if (root.get_width() != 800 || root.get_height() != 480 || !registerAction()) {
                    return;
                }
                menu = new NativeModMenu(this, desktop, root, list, style);
                active = menu;
                int stockEnabled = list.get_itemCount();
                list.setWidgetCloneFactory(menu.cloneFactory);
                menu.replaceListChildren(menu.nativeItems);
                int nativeIndex = list instanceof FlowList
                        ? ((FlowList) list).getAbsIndexByEnabledIndex(stockEnabled) : stockEnabled;
                if (list.get_itemCount() != stockEnabled + 1
                        || list.getItemMaster(nativeIndex) != menu.entry) {
                    throw new IllegalStateException("mod item did not append to the stock list");
                }
                menu.listenerAttached = true;
                root.addViewChangedListener(menu);
                root.repaint();
                MenuDiagnostics.log("ENTRY_ATTACHED", desktop.getCurrentViewName());
            } catch (Exception error) {
                entryFailed(root, menu, error);
            } catch (LinkageError error) {
                entryFailed(root, menu, error);
            }
        }

        private void entryFailed(ViewModel root, NativeModMenu menu, Throwable error) {
            failedView = root;
            MenuDiagnostics.failure("ENTRY_FAILED", error);
            if (menu != null) {
                detachActive();
            }
        }

        void shutdown() {
            try {
                // Retry a failed widget restoration once while the original
                // services are still available. Normal refresh has been stopped.
                detachActive();
                detachActive();
            } finally {
                try {
                    if (action != null) {
                        action.unregister();
                    }
                } catch (RuntimeException error) {
                    MenuDiagnostics.failure("CIO_UNREGISTER_FAILED", error);
                } catch (LinkageError error) {
                    MenuDiagnostics.failure("CIO_UNREGISTER_FAILED", error);
                } finally {
                    action = null;
                    release(context, dispatcherReference);
                    release(context, desktopReference);
                }
            }
        }
    }

    static void release(BundleContext context, ServiceReference reference) {
        if (reference != null) {
            try {
                context.ungetService(reference);
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("SERVICE_RELEASE_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("SERVICE_RELEASE_FAILED", error);
            }
        }
    }

    private static ViewModel menuView(DesktopManagerImpl desktop) {
        String name = desktop.getCurrentViewName();
        if (!"Sgm".equals(name) && !"Fd".equals(name) && !"Fds".equals(name)) {
            return null;
        }
        ViewHandler handler = desktop.getCurrentViewHandler();
        ViewModel root = handler == null ? null : handler.getView();
        return root != null && root.is_activated() && root.is_visible() ? root : null;
    }

    private static AbstractTemplateList findMenuList(WidgetModel widget, String listName) {
        if ((widget instanceof WidgetList || widget instanceof FlowList)
                && listName.equals(widget.get_name())) {
            return (AbstractTemplateList) widget;
        }
        if (widget instanceof ContainerModel) {
            WidgetModel[] children = ((ContainerModel) widget).getChildren();
            for (int i = 0; i < children.length; i++) {
                AbstractTemplateList found = findMenuList(children[i], listName);
                if (found != null) {
                    return found;
                }
            }
        }
        return null;
    }

    private NativeModMenu(Desktop host, DesktopManagerImpl desktop, ViewModel root,
            AbstractTemplateList list, StockSettingsStyle style) {
        this.host = host;
        this.desktop = desktop;
        this.root = root;
        this.list = list;
        this.settingsStyle = style;
        stockItems = list.getChildren();

        ListItemModel template = null;
        int insertion = -1;
        for (int index = 0; index < stockItems.length; index++) {
            WidgetModel item = stockItems[index];
            if (item instanceof ListItemModel) {
                insertion = index + 1;
                if (TITLE.equals(item.get_name())) {
                    throw new IllegalStateException("duplicate mod item");
                }
                if (template == null || "Settings".equals(item.get_name())
                        || "ListItemSetup".equals(item.get_name())) {
                    template = (ListItemModel) item;
                }
            }
        }
        if (template == null) {
            throw new IllegalStateException("stock menu has no item template");
        }
        itemTemplate = template;
        buttonTemplate = findButton(template);
        if (buttonTemplate == null) {
            throw new IllegalStateException("stock item has no Button");
        }
        stockFactory = list.getWidgetCloneFactory();
        if (stockFactory == null) {
            throw new IllegalStateException("stock menu has no widget clone factory");
        }
        entryIconStates = loadEntryIconStates(buttonTemplate, list instanceof FlowList);
        entry = new ModItem();
        entry.init(root);
        entry.activate();

        // The skin factory only recognizes its own generated CloneData. The list still
        // controls clone count, parent, init/activate, layout and normal deactivation.
        cloneFactory = new WidgetCloneFactory() {
            public WidgetCloneable createWidgetCloneable(WidgetCloneable master) {
                if (master != entry) {
                    return stockFactory.createWidgetCloneable(master);
                }
                ModItem clone = new ModItem();
                clones.add(clone);
                return clone;
            }

            public void destroyWidgetCloneable(WidgetCloneable clone) {
                if (clones.remove(clone)) {
                    ((ModItem) clone).setParent(null);
                } else {
                    stockFactory.destroyWidgetCloneable(clone);
                }
            }
        };

        nativeItems = new WidgetModel[stockItems.length + 1];
        System.arraycopy(stockItems, 0, nativeItems, 0, insertion);
        nativeItems[insertion] = entry;
        System.arraycopy(stockItems, insertion, nativeItems, insertion + 1,
                stockItems.length - insertion);
    }

    private final class ModItem extends ListItem {
        private final TextArea caption;
        private final DefaultListItemController controller;
        private final OutEventAdapter listener = new OutEventAdapter() {
            public void outListItemEventFired(String name, int absoluteIndex, int actionIndex,
                    int destinationIndex, int dropDownIndex, String sender, long objectId) {
                if ("buttonReleased".equals(name)) {
                    host.enqueue(new Runnable() {
                        public void run() {
                            if (host.active == NativeModMenu.this && !detaching && pageChildren == null
                                    && menuView(desktop) == root
                                    && host.action != null && host.action.isRegistered()) {
                                host.dispatcher.dispatch(host.action);
                            }
                        }
                    });
                }
            }
        };

        ModItem() {
            geometry(this, TITLE, itemTemplate.get_x(), itemTemplate.get_y(),
                    itemTemplate.get_width(), itemTemplate.get_height());
            // The common widget initializer omits the transform fields set by skin code.
            set_scalingX(1.0f);
            set_scalingY(1.0f);
            set_scalingZ(1.0f);
            if (list instanceof FlowList) {
                // FlowList remaps release coordinates using the touched item's perspective.
                set_projectionFOV(itemTemplate.get_projectionFOV());
                set_projectionNear(itemTemplate.get_projectionNear());
                set_projectionFar(itemTemplate.get_projectionFar());
                set_projectionType(itemTemplate.get_projectionType());
            }
            setUI(new ListItemUI());
            set_selectable(true);
            controller = new DefaultListItemController();
            setController(controller);
            Button button = styledEntryButton(buttonTemplate, list instanceof FlowList);
            caption = (TextArea) button.getChild(button.getChildCount() - 1);
            set_selectedButtonRefs(new AbstractButtonModel[] {button});
            setChildren(new WidgetModel[] {button});
        }

        public void init(ViewModel view) {
            super.init(view);
            caption.set_text(TITLE);
            controller.addOutEventListener(listener);
        }

        public void deInit() {
            controller.removeOutEventListener(listener);
            super.deInit();
        }
    }

    private void replaceListChildren(WidgetModel[] children) throws Exception {
        if (registerChildren == null) {
            Class owner = Class.forName("de.vw.mib.widgets.AbstractTemplateList");
            registerChildren = owner.getDeclaredMethod("registerListItemChangedHandler",
                    new Class[] {children.getClass()});
            registerChildren.setAccessible(true);
        }
        list.setChildren(children);
        registerChildren.invoke(list, new Object[] {children});
        list.validateListImmediately(ListValidationControl.INVALID_LIST_LUT
                | ListValidationControl.INVALID_LIST_VIEWPORT
                | ListValidationControl.INVALID_LIST_NO_ANIMATIONS);
    }

    private static Button findButton(WidgetModel widget) {
        if (widget instanceof Button) {
            return (Button) widget;
        }
        if (widget instanceof ContainerModel) {
            WidgetModel[] children = ((ContainerModel) widget).getChildren();
            for (int i = 0; i < children.length; i++) {
                Button button = findButton(children[i]);
                if (button != null) {
                    return button;
                }
            }
        }
        return null;
    }

    private Button styledEntryButton(Button style, boolean flow) {
        int width = style.get_width();
        int height = style.get_height();
        Button button = pushButton(TITLE, style.get_x(), style.get_y(), width, height);
        StaticImage background = copyImage(style.get_imageBackgroundRef(), false, width, height);
        StaticImage icon = copyImage(style.get_imageStateRef(),
                entryIconStates != style.get_imagesState(), width, height);
        StaticImage secondary = copyImage(style.get_imageStateSecondaryRef(), false, width, height);
        StaticImage foreground = copyImage(style.get_imageForegroundRef(), false, width, height);
        button.set_imageBackgroundRef(background);
        button.set_imageStateRef(icon);
        button.set_imageStateSecondaryRef(secondary);
        button.set_imageForegroundRef(foreground);
        button.set_imagesBackground(style.get_imagesBackground());
        button.set_colorsBackground(style.get_colorsBackground());
        button.set_imagesState(entryIconStates);
        button.set_imagesStateSecondary(style.get_imagesStateSecondary());
        button.set_imageStateColors(style.get_imageStateColors());
        button.set_imagesForeground(style.get_imagesForeground());
        button.set_colorsForeground(style.get_colorsForeground());
        button.set_glowColors(style.get_glowColors());
        button.set_textGlowColors(style.get_textGlowColors());
        button.set_easingStates(style.get_easingStates());

        TextArea title = launcherCaption(style, width, height, flow);
        WidgetModel[] children = new WidgetModel[] {background, icon, secondary, foreground, title};
        int count = 0;
        for (int i = 0; i < children.length; i++) {
            if (children[i] != null) {
                children[count++] = children[i];
            }
        }
        WidgetModel[] owned = new WidgetModel[count];
        System.arraycopy(children, 0, owned, 0, count);
        button.setChildren(owned);
        return button;
    }

    private static TextArea launcherCaption(Button style, int width, int height, boolean flow) {
        TextAreaModel[] refs = style.get_textAreaRefs();
        TextAreaModel stock = null;
        if (refs != null) {
            for (int i = 0; i < refs.length; i++) {
                if (refs[i] != null && refs[i].get_font() != null
                        && refs[i].get_font().getSize() > 0) {
                    stock = refs[i];
                    break;
                }
            }
        }
        // The complete project name fits on one line at these measured sizes.
        int maxSize = flow ? 25 : 19;
        int y = height - 31;
        int captionHeight = 31;
        FontAttribs font;
        if (stock == null) {
            font = new FontAttribs("VWThesis_MIB_Regular.ttf", maxSize);
        } else {
            font = new FontAttribs(stock.get_font());
            font.setSize(Math.min(font.getSize(), maxSize));
            if (stock.get_y() >= 0 && stock.get_height() > 0
                    && stock.get_y() + stock.get_height() <= height) {
                y = stock.get_y();
                captionHeight = stock.get_height();
            }
        }
        TextArea title = textArea(0, y, width, captionHeight, font.getSize(), new Color(0), true);
        title.set_font(font);
        if (stock != null) {
            title.set_colorForeground(stock.get_colorForeground());
            title.set_alignmentVertical(stock.get_alignmentVertical());
        }
        MenuDiagnostics.log("ENTRY_FONT", new StringBuffer(flow ? "FlowList" : "Grid")
                .append(" stock=").append(stock == null ? "missing" : stock.get_font().toString())
                .append(" chosen=").append(font.toString()).toString());
        return title;
    }

    private static Image[] loadEntryIconStates(Button style, boolean flow) {
        Image[] stock = style.get_imagesState();
        ImageManager manager = ServiceManager.imageManager;
        if (stock == null || style.get_imageStateRef() == null || manager == null) {
            throw new IllegalStateException("missing menu icon service or template");
        }
        String filename = flow ? "mst2-delphi-mod-flow.png" : "mst2-delphi-mod-grid.png";
        ScaleImage resource = new ScaleImage(filename, new Insets(), ScaleImage.SCALEMODE_NOSCALE_CENTER);
        StringBuffer details = new StringBuffer(filename);
        StaticImageModel template = style.get_imageStateRef();
        details.append(" stock=").append(template.get_width()).append("x").append(template.get_height())
                .append(" canvas=").append(style.get_width()).append("x").append(style.get_height());
        try {
            // Validate through the same cached skin lookup used by StaticImageUI.
            BufferImage decoded = manager.getImageFromCurrentSkin(resource);
            if (decoded == null) {
                details.append(" decoded=null");
            } else {
                details.append(" decoded=").append(decoded.getWidth()).append("x").append(decoded.getHeight());
                if (decoded.getWidth() == style.get_width() && decoded.getHeight() == style.get_height()) {
                    Image image = new Image(resource);
                    Image[] states = new Image[stock.length];
                    for (int i = 0; i < stock.length; i++) {
                        if (stock[i] != null) {
                            states[i] = image;
                        }
                    }
                    logIcon("ICON_LOADED", details);
                    return states;
                }
            }
        } catch (IOException absent) {
            details.append(" error=").append(absent.getClass().getName());
        } catch (RuntimeException unavailable) {
            details.append(" error=").append(unavailable.getClass().getName());
        }
        throw new IllegalStateException("missing or incompatible current-skin menu icon");
    }

    private static void logIcon(String state, StringBuffer details) {
        MenuDiagnostics.log(state, details.toString());
    }

    private static StaticImage copyImage(StaticImageModel source, boolean fullCanvas,
            int width, int height) {
        if (source == null) {
            return null;
        }
        StaticImage image = new StaticImage();
        // The skin initializer retains the Color objects themselves, including dynamic colors.
        image.init(source.is_activated(), source.get_alpha(), source.is_availableInVariant(),
                source.get_blendColor(), source.get_blendMode(), source.get_color(),
                source.is_colorEnabled(), source.get_easing(), source.is_enabled(),
                source.get_glowColor(), source.get_glowType(), source.is_glowVisible(),
                source.get_gradient(), source.get_gradientColors(),
                fullCanvas ? height : source.get_height(), source.get_image(),
                source.is_layoutable(), source.get_name(), source.get_targetId(),
                source.get_touchInsets(), source.is_visible(),
                fullCanvas ? width : source.get_width(), fullCanvas ? 0 : source.get_x(),
                fullCanvas ? 0 : source.get_y());
        image.setUI(new StaticImageUI());
        return image;
    }

    private static final class Page {
        final String id;
        final String label;
        final String[] item;
        int scrollPosition;

        Page(String id, String label, String[] item) {
            this.id = id;
            this.label = label;
            this.item = item;
        }
    }

    private void openMenu() {
        if (detaching || pageChildren != null || menuView(desktop) != root) {
            return;
        }
        ConfigurationManager configuration = ServiceManager.configurationManager;
        String locale = configuration == null ? null : configuration.getCurrentGuiLanguage();
        language = MenuCatalog.language(locale);
        snapshot = MenuInformation.read();
        serviceProjectionValues = null;
        if (host.interruptedSettings != null) {
            settings = host.interruptedSettings;
            host.interruptedSettings = null;
        } else {
            settings = MenuSettings.open(snapshot);
        }
        observedApplyState = settings.applyState();
        rememberBootProfile();
        menuChildren = root.getChildren();
        page = new Page(MenuCatalog.ROOT, MenuCatalog.title(MenuCatalog.ROOT), null);
        renderPage();
        openToken = new Object();
        host.visiblePage = this;
    }

    private String text(String key) {
        return MenuCatalog.text(key, language);
    }

    private String profile() {
        return settings.get(ACTIVE_VIDEO_PROFILE);
    }

    private String size(String id) {
        return "aid-10".equals(id) || "aid-12".equals(id) ? text(key("size.", id)) : text("ui.no_data");
    }

    private static boolean settingRow(String type) {
        return "toggle".equals(type) || "number".equals(type) || "choice".equals(type);
    }

    private String value(String id) {
        String actual = snapshot.value(id);
        return actual == null ? text("ui.no_data") : actual;
    }

    private String displayValue(String[] item) {
        String id = item[3];
        String actual = settings.get(id);
        if (actual == null) {
            return text("ui.no_data");
        }
        if ("toggle".equals(item[2])) {
            return text("true".equals(actual) ? "ui.on" : "ui.off");
        }
        if ("number".equals(item[2])) {
            return numberLabel(id, Integer.parseInt(actual));
        }
        return ACTIVE_VIDEO_PROFILE.equals(id) ? size(actual) : choiceLabel(actual);
    }

    private String pageTitle() {
        String heading = text(page.label);
        if ("projection".equals(page.id) || page.id.startsWith("aa") || page.id.startsWith("cp")) {
            String selected = profile();
            if (selected != null) {
                if ("aa10".equals(page.id) || "aa12".equals(page.id)) heading = text("link.android-auto");
                if ("cp10".equals(page.id) || "cp12".equals(page.id)) heading = text("link.carplay");
                return new StringBuffer(heading).append(" · ").append(size(selected)).toString();
            }
        }
        return heading;
    }

    private String breadcrumb() {
        StringBuffer path = new StringBuffer();
        for (int i = 0; i < history.size(); i++) {
            Page previous = (Page) history.get(i);
            if (path.length() != 0) path.append("  /  ");
            path.append(text(previous.label));
        }
        return path.toString();
    }

    private boolean saving() {
        return settings.busy();
    }

    private boolean presetLocks(String id) {
        return id.startsWith("settings.carplay.aid-10.safe_area_")
                && "true".equals(settings.get("settings.carplay.aid-10.yandex_preset"));
    }

    private boolean editable(String id) {
        return !presetLocks(id) && settings.canEdit(id);
    }

    private void rememberBootProfile() {
        // A fresh HMI can start during a staged update. The saved file is then
        // the next-boot configuration, so its profile is not active evidence.
        if (MenuSettings.IDLE.equals(observedApplyState)) {
            host.bootProfile = settings.installedProfile();
        }
    }

    private void refreshSaveState() {
        if (pageChildren == null || closeReason != null || settings == null || menuView(desktop) != root) {
            return;
        }
        String state = settings.applyState();
        if (!state.equals(observedApplyState)) {
            observedApplyState = state;
            rememberBootProfile();
            renderPage();
        }
    }

    private void renderPage() {
        if (pageChildren != null) {
            for (int i = 0; i < pageChildren.length; i++) {
                if (pageChildren[i] instanceof PageList) {
                    PageList previous = (PageList) pageChildren[i];
                    previous.owner.scrollPosition = previous.getValue();
                }
            }
        }
        final ArrayList widgets = new ArrayList();
        WidgetModel[] replacement;
        try {
            int width = root.get_width();
            int height = root.get_height();
            label(widgets, "ModMenuBackground", " ", 0, 0, width, height, 15, HEADER, CANVAS);
            String crumb = breadcrumb();
            if (crumb.length() != 0) {
                label(widgets, "ModMenuPath", crumb, MARGIN, 1, width - 210, 15, 13, ACCENT, CANVAS);
            }
            label(widgets, "ModMenuTitle", pageTitle(), MARGIN, crumb.length() == 0 ? 2 : 16,
                    width - MARGIN - 190, crumb.length() == 0 ? 32 : 25,
                    crumb.length() == 0 ? 25 : 21, HEADER, CANVAS);
            String status = settingsStatus();
            if (status.length() != 0) {
                label(widgets, "ModMenuStatus", status, MARGIN, 40, width - 190, 18, 14, WARNING, CANVAS);
            }
            label(widgets, "AccentLine", " ", MARGIN, 60, width - MARGIN * 2, 2, 1, ACCENT, ACCENT);

            if ("confirm".equals(page.id)) {
                renderConfirm(widgets, width);
            } else if ("help".equals(page.id)) {
                renderHelp(widgets, width);
            } else if (page.item != null) {
                renderEditor(widgets, width);
                renderError(widgets, width - MARGIN - RIGHT_MARGIN, 392);
            } else if (MenuCatalog.ROOT.equals(page.id)) {
                renderRoot(widgets, width);
            } else if ("identity".equals(page.id) || "installed".equals(page.id) || MenuService.detailPage(page.id)) {
                renderSummary(widgets, width);
            } else {
                renderCatalog(widgets, width);
            }

            if (!"confirm".equals(page.id) && !"help".equals(page.id)) {
                button(widgets, "Help", text("ui.help"), "", "", width - 183, 9, 100, 39,
                        ICON_NONE, false, !saving(), new Runnable() {
                            public void run() { open(new Page("help", "ui.instructions", page.item)); }
                        });
            }
            button(widgets, "Back", text("ui.back"), "", "", width - 74, 9, 50, 39,
                    ICON_BACK, false, !saving(), new Runnable() {
                        public void run() { back(); }
                    });
            replacement = (WidgetModel[]) widgets.toArray(new WidgetModel[widgets.size()]);
        } catch (RuntimeException error) {
            disposePage((WidgetModel[]) widgets.toArray(new WidgetModel[widgets.size()]));
            throw error;
        } catch (LinkageError error) {
            disposePage((WidgetModel[]) widgets.toArray(new WidgetModel[widgets.size()]));
            throw error;
        }
        WidgetModel[] previous = pageChildren;
        try {
            root.setChildren(replacement);
        } finally {
            if (root.getChildren() == replacement) {
                pageChildren = replacement;
                disposePage(previous);
            } else {
                disposePage(replacement);
            }
        }
        root.repaint();
        MenuDiagnostics.log("PAGE_OPEN", page.id);
    }

    private void renderRoot(ArrayList widgets, int width) {
        int footer = root.get_height() - FOOTER_PADDING - ROW_HEIGHT;
        String error = settingsError();
        int bottom = footer - FOOTER_PADDING - (error == null ? 0 : 27);
        int content = listWidth(width);
        String state = settings.applyState();
        boolean afterRestart = settings.savedAidChange() || MenuSettings.STAGED.equals(state)
                || MenuSettings.RESTARTING.equals(state);
        boolean aidInstructions = settings.savedAidChange()
                || (settings.aidChanged() && !MenuSettings.RECOVERY.equals(state)
                    && !MenuSettings.APPLIED_PENDING.equals(state));
        if (aidInstructions) bottom -= AID_INSTRUCTIONS_HEIGHT;
        ArrayList rows = new ArrayList();
        String group = "";
        for (int i = 0; i < MenuCatalog.ITEMS.length; i++) {
            String[] item = MenuCatalog.ITEMS[i];
            if (!MenuCatalog.ROOT.equals(item[0])) continue;
            if (!group.equals(item[5])) {
                group = item[5];
                boolean settingsGroup = "settings".equals(group);
                rows.add(new PageRow(settingsGroup ? "SettingsGroup" : "InformationGroup",
                        text(settingsGroup ? "ui.settings" : "ui.information"), content, 27, 17, ACCENT));
            }
            rows.add(catalogRow(item, content));
        }
        rows.add(new PageRow("ProjectCredit", text("ui.project_credit"), content, 27, 15, DISABLED_TEXT));
        scrollList(widgets, rows, width, bottom);
        if (aidInstructions) {
            renderAidInstructions(widgets, content, bottom, afterRestart);
            bottom += AID_INSTRUCTIONS_HEIGHT;
        }
        renderError(widgets, content, bottom);

        int half = (content - 10) / 2;
        boolean changes = settings.isDirty() && !settings.locked();
        button(widgets, "Save", text("ui.save"), "", "", MARGIN, footer, half, ROW_HEIGHT,
                ICON_NONE, false, changes, new Runnable() { public void run() { apply(); } });
        button(widgets, "Discard", text("ui.discard"), "", "", MARGIN + half + 10, footer, half, ROW_HEIGHT,
                ICON_NONE, false, changes, new Runnable() {
                    public void run() {
                        settings.discard();
                        renderPage();
                    }
                });
    }

    private String settingsStatus() {
        String state = settings.applyState();
        if (MenuSettings.CHECKING.equals(state)) return text("ui.checking");
        if (MenuSettings.SAVING.equals(state)) return text("ui.saving");
        if (MenuSettings.STOPPING.equals(state)) return text("ui.stopping_projection");
        if (MenuSettings.APPLYING.equals(state)) return text("ui.applying");
        if (MenuSettings.RESTARTING.equals(state)) return text("ui.restarting");
        if (MenuSettings.STAGED.equals(state)) return text("ui.apply_staged");
        if (MenuSettings.RECOVERY.equals(state)) return text("ui.apply_recovery");
        if (MenuSettings.MANUAL.equals(state) || MenuSettings.APPLIED_PENDING.equals(state)) {
            return text("ui.reboot_manual");
        }
        if (MenuSettings.RESTART_REQUESTED.equals(state)) return text("ui.reboot_requested");
        return settings.isDirty() ? text("status.dirty") : "";
    }

    private String settingsError() {
        String error = settings.error();
        return error == null && MenuSettings.ERROR.equals(settings.applyState()) ? "ui.apply_failed" : error;
    }

    private void renderError(ArrayList widgets, int width, int y) {
        String error = settingsError();
        if (error != null) {
            String message = text(error);
            label(widgets, "SettingsError", error.equals(message) ? text("ui.apply_failed") : message,
                    MARGIN, y, width, 27, 16, WARNING, CANVAS);
        }
    }

    private void renderCatalog(ArrayList widgets, int width) {
        int content = listWidth(width);
        ArrayList rows = new ArrayList();
        for (int i = 0; i < MenuCatalog.ITEMS.length; i++) {
            String[] item = MenuCatalog.ITEMS[i];
            if (page.id.equals(item[0]) && MenuCatalog.visible(item, profile())) {
                rows.add(catalogRow(item, content));
            }
        }
        scrollList(widgets, rows, width, root.get_height() - FOOTER_PADDING);
    }

    private PageRow catalogRow(final String[] item, int width) {
        String type = item[2];
        if ("info".equals(type)) {
            return new PageRow(item[3], text(item[3]), width, ROW_HEIGHT, 23, HEADER);
        }
        String description = itemDescription(item);
        if ("indicator".equals(type)) {
            return new PageRow(item[3], text(item[1]), text("ui.on"), description,
                    width, ICON_CHECK, true, false, null);
        }
        boolean setting = settingRow(type);
        boolean toggled = "toggle".equals(type);
        if (presetLocks(item[3])) description = text("ui.insets_preset_lock");
        return new PageRow(item[3], text(item[1]), setting ? displayValue(item) : "",
                description, width, toggled ? ICON_CHECK : ICON_NEXT,
                toggled && "true".equals(settings.get(item[3])), setting ? editable(item[3]) : !saving(),
                new Runnable() { public void run() { selectItem(item); } });
    }

    private String itemDescription(String[] item) {
        String description = item[6].length() == 0 ? "" : text(item[6]);
        return "indicator".equals(item[2])
                ? new StringBuffer(description).append(' ').append(text("ui.editing_not_provided")).toString()
                : description;
    }

    private void selectItem(String[] item) {
        String type = item[2];
        if ("toggle".equals(type)) {
            change(item[3], "true".equals(settings.get(item[3])) ? "false" : "true");
        } else if ("page".equals(type)) {
            open(new Page(item[3], MenuCatalog.title(item[3]), null));
        } else if (settingRow(type)) {
            open(new Page(item[3], item[1], item));
        }
    }

    private void open(Page next) {
        history.add(page);
        page = next;
        if (MenuService.PROJECTION.equals(next.id)) requestProcessObservation();
        renderPage();
    }

    private void change(String key, String value) {
        if (editable(key)) {
            settings.set(key, value);
            renderPage();
        }
    }

    private void renderAidInstructions(ArrayList widgets, int width, int y, boolean saved) {
        label(widgets, "AIDInstructions", text(saved ? "ui.aid_after_restart" : "ui.aid_restart_instructions"),
                MARGIN, y, width, AID_INSTRUCTIONS_HEIGHT, 19, WARNING, CANVAS)
                .set_lineBreakMode(TextAreaModel.LINEBREAKMODE_WORD);
    }

    private void apply() {
        if (settings.requestApply() && !MenuCatalog.ROOT.equals(page.id)) {
            history.clear();
            page = new Page(MenuCatalog.ROOT, MenuCatalog.title(MenuCatalog.ROOT), null);
        }
        observedApplyState = settings.applyState();
        renderPage();
    }

    private void renderConfirm(ArrayList widgets, int width) {
        int content = width - MARGIN - RIGHT_MARGIN;
        label(widgets, "ExitHint", text("ui.exit_hint"), MARGIN, rowY(0), content,
                50, 22, HEADER, CANVAS);
        button(widgets, "SaveAndClose", text("ui.save"), "", "", MARGIN, rowY(1), content, ROW_HEIGHT,
                ICON_NONE, false, !saving(), new Runnable() { public void run() { apply(); } });
        button(widgets, "DiscardAndClose", text("ui.discard_exit"), "", "", MARGIN, rowY(2), content, ROW_HEIGHT,
                ICON_NONE, false, !saving(), new Runnable() {
                    public void run() {
                        settings.discard();
                        closeMenu("discarded");
                    }
                });
        button(widgets, "KeepEditing", text("ui.edit_again"), "", "", MARGIN, rowY(3), content, ROW_HEIGHT,
                ICON_NONE, false, !saving(), new Runnable() { public void run() { back(); } });
        int bottom = rowY(4);
        if (settings.aidChanged()) {
            renderAidInstructions(widgets, content, bottom, false);
            bottom += AID_INSTRUCTIONS_HEIGHT;
        }
        renderError(widgets, content, bottom);
    }

    private void back() {
        if (saving()) return;
        if (history.isEmpty()) {
            requestExit("back");
        } else {
            page = (Page) history.remove(history.size() - 1);
            renderPage();
        }
    }

    private void requestExit(String reason) {
        if (saving() || "confirm".equals(page.id)) return;
        if (settings.isDirty() && !settings.locked()) {
            open(new Page("confirm", "ui.unsaved", null));
        } else {
            closeMenu(reason);
        }
    }

    private void renderEditor(ArrayList widgets, int width) {
        String[] item = page.item;
        if ("number".equals(item[2])) {
            renderNumber(widgets, width, item[3]);
            return;
        }
        final String id = item[3];
        final boolean aid = ACTIVE_VIDEO_PROFILE.equals(id);
        String[] choices = choices(id);
        int content = width - MARGIN - RIGHT_MARGIN;
        final String current = settings.get(id);
        for (int i = 0; i < choices.length; i++) {
            final String choice = choices[i];
            boolean selected = choice.equals(current);
            String label = choiceLabel(choice);
            if (!aid && i != 0) {
                label = new StringBuffer(label).append(' ').append(text("ui.experiment_suffix")).toString();
            }
            button(widgets, key("Choice.", choice), label, selected ? text("ui.selected") : "", "",
                    MARGIN, rowY(i), content, ROW_HEIGHT, ICON_CHECK, selected, editable(id),
                    new Runnable() { public void run() { change(id, choice); } });
        }
        if (aid) renderAidInstructions(widgets, content, rowY(2) + 10, false);
    }

    private static String[] choices(String id) {
        if (ACTIVE_VIDEO_PROFILE.equals(id)) return new String[] {"aid-10", "aid-12"};
        if (id.endsWith(".scene")) return new String[] {"map-only", "app-ui", "map-only-legacy"};
        if (id.endsWith(".maneuver_layout")) return new String[] {"topAligned", "leftAligned", "rightAligned", "auto"};
        return new String[0];
    }

    private String choiceLabel(String value) {
        if ("topAligned".equals(value)) value = "top-aligned";
        if ("leftAligned".equals(value)) value = "left-aligned";
        if ("rightAligned".equals(value)) value = "right-aligned";
        return text(key("choice.", value));
    }

    private static String key(String prefix, String suffix) {
        return new StringBuffer(prefix).append(suffix).toString();
    }

    private String numberLabel(String id, int value) {
        return new StringBuffer().append(value).append(' ')
                .append(id.endsWith(".dpi") ? "dpi" : text("ui.pixels")).toString();
    }

    private static int maximum(String id) {
        if (id.endsWith(".dpi")) return 320;
        boolean horizontal = id.endsWith("_left") || id.endsWith("_right");
        if (id.indexOf(".aid-12.") >= 0) return horizontal ? 799 : 479;
        if (id.startsWith("settings.android-auto.")) return horizontal ? 703 : 297;
        return horizontal ? 1009 : 375;
    }

    private void renderNumber(ArrayList widgets, int width, final String id) {
        int content = width - MARGIN - RIGHT_MARGIN;
        String setting = settings.get(id);
        if (setting == null) {
            label(widgets, "ModMenuValue", text("ui.no_data"), MARGIN, FIRST_ROW + ROW_PANEL_TOP,
                    content, ROW_PANEL_HEIGHT, 25, TEXT, PANEL);
            return;
        }
        int value = Integer.parseInt(setting);
        boolean allowed = editable(id);
        int minimum = id.endsWith(".dpi") ? 80 : 0;
        int maximum = maximum(id);
        label(widgets, "ModMenuValue", numberLabel(id, value), MARGIN, FIRST_ROW + ROW_PANEL_TOP,
                content, ROW_PANEL_HEIGHT, 25, TEXT, PANEL);
        int half = (content - 8) / 2;
        int[] steps = {1, 10, 50};
        for (int i = 0; i < steps.length; i++) {
            final int decrease = Math.max(minimum, value - steps[i]);
            final int increase = Math.min(maximum, value + steps[i]);
            button(widgets, key("Decrease.", Integer.toString(steps[i])),
                    new StringBuffer("−  ").append(steps[i]).toString(), "", "",
                    MARGIN, rowY(i + 1), half, ROW_HEIGHT, ICON_NONE, false, allowed && value != decrease,
                    new Runnable() {
                        public void run() { change(id, Integer.toString(decrease)); }
                    });
            button(widgets, key("Increase.", Integer.toString(steps[i])),
                    new StringBuffer("+  ").append(steps[i]).toString(), "", "",
                    MARGIN + half + 8, rowY(i + 1), half, ROW_HEIGHT, ICON_NONE, false, allowed && value != increase,
                    new Runnable() {
                        public void run() { change(id, Integer.toString(increase)); }
                    });
        }
    }

    private void renderSummary(ArrayList widgets, int width) {
        Hashtable service = null;
        if (MenuService.PROJECTION.equals(page.id)) {
            startProcessObservation();
            service = serviceProjectionValues == null ? MenuService.checkingProjection() : serviceProjectionValues;
        } else if (MenuService.FAILURE.equals(page.id)) {
            service = MenuService.readFailure();
        }
        int content = listWidth(width);
        ArrayList rows = new ArrayList();
        for (int i = 0; i < MenuCatalog.ITEMS.length; i++) {
            String[] item = MenuCatalog.ITEMS[i];
            if (!page.id.equals(item[0])) continue;
            String value = service == null ? value(item[3]) : serviceValue(service, item[3]);
            rows.add(new PageRow(item[3], text(item[1]), value, content));
        }
        if ("installed".equals(page.id)) {
            rows.add(new PageRow("installed.active_aid", text("ui.active_aid"), size(host.bootProfile), content));
        }
        int bottom = root.get_height() - FOOTER_PADDING;
        if (service != null) {
            bottom -= ROW_HEIGHT;
            button(widgets, "RefreshService", text("service.refresh"), "", "", MARGIN, bottom, content,
                    ROW_HEIGHT, ICON_NONE, false, !saving()
                            && (!MenuService.PROJECTION.equals(page.id) || !serviceProcessPending),
                    new Runnable() { public void run() {
                        if (MenuService.PROJECTION.equals(page.id)) requestProcessObservation();
                        renderPage();
                    } });
            bottom -= FOOTER_PADDING;
        }
        scrollList(widgets, rows, width, bottom);
    }

    private String serviceValue(Hashtable service, String id) {
        String actual = (String)service.get(id);
        if (actual == null) return text("ui.no_data");
        if (actual.startsWith("!")) {
            int slash = actual.indexOf('/');
            if (slash > 1) return text("service.file." + actual.substring(1, slash)) + ": "
                    + text("service.reason." + actual.substring(slash + 1));
        }
        if ("service.projection.age".equals(id)) {
            long age = Long.parseLong(actual);
            String formatted = age < 1000 ? actual + " " + text("service.unit.ms")
                    : Long.toString(age / 1000) + " " + text("service.unit.seconds");
            return service.containsKey("_legacy_age")
                    ? formatted + " (" + text("service.projection.age.legacy") + ")" : formatted;
        }
        String translationKey = key(id + ".", actual.toLowerCase(Locale.ENGLISH));
        String translated = text(translationKey);
        return translationKey.equals(translated) ? actual : translated;
    }

    private void requestProcessObservation() {
        serviceProjectionValues = null;
        serviceProcessRequest = new Object();
        serviceProcessRequested = true;
    }

    private void startProcessObservation() {
        if (serviceProcessPending || !serviceProcessRequested) return;
        final Object token = openToken;
        final Object request = serviceProcessRequest;
        serviceProcessRequested = false;
        serviceProcessPending = true;
        try {
            Thread worker = new Thread(new Runnable() {
                public void run() {
                    Hashtable observed = null;
                    try {
                        // Capture once, before the helper samples the clock. Rendering uses these values
                        // until the operator explicitly requests another observation.
                        MenuService.ProjectionSnapshot projection = MenuService.readProjection();
                        Hashtable captured = projection.values(null);
                        Hashtable process = MenuProcessProbe.observe((String)captured.get("_process_pid"),
                                (String)captured.get("_process_start"));
                        observed = projection.values(process);
                    } catch (RuntimeException error) {
                        MenuDiagnostics.failure("SERVICE_PROCESS_FAILED", error);
                    } catch (LinkageError error) {
                        MenuDiagnostics.failure("SERVICE_PROCESS_FAILED", error);
                    } catch (OutOfMemoryError error) {
                        MenuDiagnostics.failure("SERVICE_PROCESS_FAILED", error);
                    } finally {
                        final Hashtable result = observed;
                        host.enqueue(new Runnable() {
                            public void run() {
                                serviceProcessPending = false;
                                if (openToken == token && serviceProcessRequest == request)
                                    serviceProjectionValues = result == null ? failedServiceObservation() : result;
                                if (pageChildren != null && page != null && MenuService.PROJECTION.equals(page.id)
                                        && menuView(desktop) == root && closeReason == null) renderPage();
                            }
                        });
                    }
                }
            }, "mst2-service-process");
            worker.setDaemon(true);
            worker.start();
        } catch (RuntimeException error) {
            serviceProcessFailed(error);
        } catch (OutOfMemoryError error) {
            serviceProcessFailed(error);
        }
    }

    private void serviceProcessFailed(Throwable error) {
        serviceProcessPending = false;
        serviceProjectionValues = failedServiceObservation();
        MenuDiagnostics.failure("SERVICE_PROCESS_START_FAILED", error);
    }

    private static Hashtable failedServiceObservation() {
        Hashtable values = new Hashtable();
        values.put("service.projection.process", "helper_failed");
        values.put("service.projection.process_match", "unknown");
        values.put("service.projection.process_pid", "!process/no_pid");
        return values;
    }

    private void renderHelp(ArrayList widgets, int width) {
        int content = width - MARGIN - RIGHT_MARGIN;
        if (page.item != null && page.item[6].length() != 0) {
            label(widgets, "HelpText", text(page.item[6]), MARGIN + 10, FIRST_ROW, content - 20,
                    96, 22, HEADER, CANVAS).set_lineBreakMode(TextAreaModel.LINEBREAKMODE_WORD);
            if (ACTIVE_VIDEO_PROFILE.equals(page.item[3])) {
                renderAidInstructions(widgets, content, FIRST_ROW + 100, false);
            }
            return;
        }
        Page source = (Page) history.get(history.size() - 1);
        ArrayList rows = new ArrayList();
        for (int i = 0; i < MenuCatalog.ITEMS.length; i++) {
            String[] item = MenuCatalog.ITEMS[i];
            if (source.id.equals(item[0]) && item[6].length() != 0 && MenuCatalog.visible(item, profile())) {
                rows.add(new PageRow(key("Help.", item[3]), itemDescription(item), content, ROW_HEIGHT, 19, HEADER));
            }
        }
        if (rows.isEmpty()) {
            label(widgets, "HelpText", text("ui.no_help"), MARGIN + 10, FIRST_ROW, content - 20,
                    ROW_HEIGHT, 19, HEADER, CANVAS);
        } else {
            scrollList(widgets, rows, width, root.get_height() - FOOTER_PADDING);
        }
    }

    private static int listWidth(int width) {
        return width - MARGIN - RIGHT_MARGIN;
    }

    private void scrollList(ArrayList widgets, ArrayList rows, int width, int bottom) {
        int content = listWidth(width);
        int height = bottom - FIRST_ROW;
        PageList items = new PageList(page, height, content, rows);
        widgets.add(items);
        items.init(root);
        items.activate();
        items.validateListImmediately(ListValidationControl.INVALID_LIST_LUT
                | ListValidationControl.INVALID_LIST_VIEWPORT
                | ListValidationControl.INVALID_LIST_NO_ANIMATIONS);
        items.setValue(Math.max(items.getMinimum(), Math.min(page.scrollPosition, items.getMaximum())));

        Scrollbar bar = StockSettingsStyle.scrollbar(settingsStyle, items,
                width - StockSettingsStyle.SCROLLBAR_WIDTH - 6, FIRST_ROW, height);
        widgets.add(bar);
        bar.init(root);
        bar.activate();
    }

    private final class PageList extends WidgetList {
        final Page owner;

        PageList(Page owner, int height, int width, ArrayList rows) {
            this.owner = owner;
            geometry(this, "ModMenuRows", MARGIN, FIRST_ROW, width, height);
            if (settingsStyle != null && settingsStyle.listEasing != null) {
                set_easing(settingsStyle.listEasing);
            }
            set_interactive(true);
            set_orientation(WidgetListModel.ORIENTATION_VERTICAL_WRAP);
            set_spacingVertical(StockSettingsStyle.ROW_SPACING);
            set_browsingHideScrollBar(true);
            set_scrollTypeTouch(TemplateListModel.SCROLLTYPETOUCH_ITEMWISE);
            set_scrollTypeRotary(TemplateListModel.SCROLLTYPEROTARY_LAST_ELEMENT);
            set_forwardPressDelay(120);
            setUI(new WidgetListUI());
            setController(new DefaultWidgetListController());
            setChildren((WidgetModel[]) rows.toArray(new WidgetModel[rows.size()]));
            setWidgetCloneFactory(new WidgetCloneFactory() {
                public WidgetCloneable createWidgetCloneable(WidgetCloneable master) {
                    return new PageRow((PageRow) master);
                }

                public void destroyWidgetCloneable(WidgetCloneable clone) {
                    ((PageRow) clone).setParent(null);
                }
            });
        }
    }

    private final class PageRow extends ListItem {
        private final Runnable selection;
        private final String title;
        private final String value;
        private final String description;
        private final int icon;
        private final boolean selected;
        private final boolean enabled;
        private final int fontSize;
        private final Color foreground;
        private final Button button;
        private OutEventAdapter listener;

        PageRow(String name, String title, int width, int height, int fontSize, Color foreground) {
            this(name, title, "", "", width, height, ICON_NONE, false, false, fontSize, foreground, null);
        }

        PageRow(String name, String title, String value, int width) {
            this(name, title, value, "", width, ROW_HEIGHT, ICON_NONE, false, false, 20, TEXT, null);
        }

        PageRow(String name, String title, String value, String description, int width, int icon,
                boolean selected, boolean enabled, Runnable selection) {
            this(name, title, value, description, width, ROW_HEIGHT, icon, selected, enabled, 0, null,
                    selection);
        }

        PageRow(PageRow master) {
            this(master.get_name(), master.title, master.value, master.description, master.get_width(),
                    master.get_height(), master.icon, master.selected, master.enabled, master.fontSize,
                    master.foreground, master.selection);
        }

        private PageRow(String name, String title, String value, String description, int width, int height,
                int icon, boolean selected, boolean enabled, int fontSize, Color foreground, Runnable selection) {
            this.selection = selection;
            this.title = title;
            this.value = value;
            this.description = description;
            this.icon = icon;
            this.selected = selected;
            this.enabled = enabled;
            this.fontSize = fontSize;
            this.foreground = foreground;
            geometry(this, name, 0, 0, width, height);
            set_scalingX(1.0f);
            set_scalingY(1.0f);
            set_scalingZ(1.0f);
            set_selectable(selection != null);
            setUI(new ListItemUI());
            setController(new DefaultListItemController());
            if (selection == null && icon != ICON_CHECK) {
                button = null;
                if (value.length() == 0) {
                    TextArea label = rowText(name, title, 12, 0, width - 24, height, fontSize,
                            foreground, CANVAS, false);
                    label.set_lineBreakMode(TextAreaModel.LINEBREAKMODE_WORD);
                    setChildren(new WidgetModel[] {label});
                } else {
                    setChildren(new WidgetModel[] {
                            rowText("Background", " ", 0, ROW_PANEL_TOP, width, ROW_PANEL_HEIGHT,
                                    1, PANEL, PANEL, false),
                            rowText("Caption", title, 14, ROW_PANEL_TOP, width - 28, 26, 16, MUTED, PANEL, false),
                            rowText(name, value, 14, ROW_PANEL_TOP + 26, width - 28, ROW_PANEL_HEIGHT - 26,
                                    fontSize, foreground, PANEL, false)});
                }
            } else {
                button = pageButton(name, title, value, description, 0, 0, width, height,
                        icon, selected, enabled, false);
                button.set_interactive(selection != null);
                if (selection != null) set_selectedButtonRefs(new AbstractButtonModel[] {button});
                setChildren(new WidgetModel[] {button});
            }
        }

        public void init(ViewModel view) {
            super.init(view);
            if (button != null) button.set_enabled(enabled);
            if (selection != null) listener = addSelectionListener(button, selection);
        }

        public void deInit() {
            if (listener != null) {
                ((DefaultPushButtonController) button.getController()).removeOutEventListener(listener);
                listener = null;
            }
            super.deInit();
        }
    }

    private static int rowY(int row) {
        return FIRST_ROW + row * (ROW_HEIGHT + StockSettingsStyle.ROW_SPACING);
    }

    private TextArea label(ArrayList widgets, String name, String content, int x, int y,
            int width, int height, int size, Color foreground, Color background) {
        TextArea label = rowText(name, content, x, y, width, height, size, foreground, background, false);
        widgets.add(label);
        label.init(root);
        label.activate();
        return label;
    }

    private static TextArea rowText(String name, String content, int x, int y, int width, int height,
            int size, Color foreground, Color background, boolean centered) {
        TextArea label = textArea(x, y, width, height, size, background, centered);
        label.set_name(name);
        label.set_colorForeground(foreground);
        label.set_text(content);
        return label;
    }

    private void button(ArrayList widgets, String name, String title, String value, String description,
            int x, int y, int width, int height, int icon, boolean selected, boolean enabled, Runnable selection) {
        Button button = pageButton(name, title, value, description, x, y, width, height,
                icon, selected, enabled, y < FIRST_ROW);
        widgets.add(button);
        button.init(root);
        attachButton(button, enabled, selection);
    }

    private Button pageButton(String name, String title, String value, String description,
            int x, int y, int width, int height, int icon, boolean selected, boolean enabled, boolean header) {
        Button button = pushButton(name, x, y, width, height);
        ArrayList children = new ArrayList();
        Color surface = header ? CANVAS : !enabled ? DISABLED : selected ? SELECTED : PANEL;
        Color foreground = header ? HEADER : enabled ? TEXT : DISABLED_TEXT;
        int panelY = header ? 0 : ROW_PANEL_TOP;
        int panelHeight = header ? height : ROW_PANEL_HEIGHT;
        children.add(rowText("Background", " ", 0, panelY, width, panelHeight, 1, surface, surface, false));
        if (icon == ICON_BACK) {
            addReturnArrow(children, width, height, surface);
        } else if (header) {
            children.add(rowText("Caption", title, 0, 0, width, height, 19, foreground, surface, true));
        } else {
            int left = icon == ICON_CHECK ? 54 : 16;
            int right = icon == ICON_NEXT ? 47 : 14;
            int valueWidth = value.length() == 0 ? 0 : ACTIVE_VIDEO_PROFILE.equals(name) ? 216 : 174;
            int captionWidth = width - left - right - valueWidth;
            children.add(rowText("Caption", title, left, panelY, captionWidth,
                    description.length() == 0 ? panelHeight : 27, 23, foreground, surface, false));
            if (description.length() != 0) {
                TextArea subtitle = rowText("Description", description, left, panelY + 25, captionWidth,
                        panelHeight - 25, 14, enabled ? MUTED : DISABLED_TEXT, surface, false);
                subtitle.set_lineBreakMode(TextAreaModel.LINEBREAKMODE_WORD);
                children.add(subtitle);
            }
            if (valueWidth != 0) {
                int valueX = width - right - valueWidth;
                children.add(rowText("Divider", " ", valueX, panelY + 10, 1, panelHeight - 20,
                        1, RULE, RULE, false));
                children.add(rowText("CurrentValue", value, valueX + 16, panelY, valueWidth - 20,
                        panelHeight, 20, enabled ? INK : DISABLED_TEXT, surface, false));
            }
            if (icon == ICON_CHECK) {
                addCheckbox(children, selected, enabled, height, surface);
            } else if (icon == ICON_NEXT) {
                children.add(rowText("Chevron", "›", width - 43, panelY, 34, panelHeight, 28,
                        enabled ? INK : DISABLED_TEXT, surface, true));
            }
        }
        button.setChildren((WidgetModel[]) children.toArray(new WidgetModel[children.size()]));
        return button;
    }

    private void addReturnArrow(ArrayList children, int width, int height, Color surface) {
        ScaleImage resource = new ScaleImage("mst2-delphi-mod-back.png", new Insets(),
                ScaleImage.SCALEMODE_NOSCALE_CENTER);
        ImageManager manager = ServiceManager.imageManager;
        try {
            BufferImage image = manager == null ? null : manager.getImageFromCurrentSkin(resource);
            if (image != null && image.getWidth() == width && image.getHeight() == height) {
                StaticImage icon = new StaticImage();
                icon.init(true, 255, true, TRANSPARENT, 0, TRANSPARENT, false,
                        new EasingParams[0], true, TRANSPARENT, 0, false, null, null,
                        height, new Image(resource), true, "ReturnArrow", 0, new Insets(),
                        true, width, 0, 0);
                icon.setUI(new StaticImageUI());
                children.add(icon);
                return;
            }
        } catch (IOException absent) {
            MenuDiagnostics.failure("RETURN_ICON_UNAVAILABLE", absent);
        }
        int[][] strokes = {
            {13, 11, 18, 3}, {14, 9, 4, 3}, {17, 6, 4, 3}, {14, 13, 4, 3}, {17, 16, 4, 3},
            {30, 12, 4, 3}, {33, 14, 3, 4}, {35, 17, 3, 7}, {33, 24, 3, 4},
            {30, 26, 4, 3}, {16, 28, 15, 3}
        };
        for (int i = 0; i < strokes.length; i++) {
            int[] stroke = strokes[i];
            children.add(rowText("BackStroke", " ", stroke[0], stroke[1], stroke[2], stroke[3],
                    1, HEADER, HEADER, false));
        }
    }

    private static void addCheckbox(ArrayList children, boolean selected, boolean enabled, int height, Color surface) {
        int y = (height - 24) / 2;
        Color ink = enabled ? INK : DISABLED_TEXT;
        children.add(rowText("CheckboxFrame", " ", 16, y, 24, 24, 1, ink, ink, false));
        children.add(rowText("CheckboxFill", " ", 18, y + 2, 20, 20, 1, ink, selected ? ink : surface, false));
        if (selected) {
            for (int i = 0; i < 4; i++) {
                children.add(rowText("CheckboxMark", " ", 21 + i, y + 10 + i, 3, 3, 1, HEADER, HEADER, false));
            }
            for (int i = 0; i < 8; i++) {
                children.add(rowText("CheckboxMark", " ", 24 + i, y + 13 - i, 3, 3, 1, HEADER, HEADER, false));
            }
        }
    }

    private void attachButton(final Button button, boolean enabled, final Runnable selection) {
        button.set_enabled(enabled);
        button.activate();
        addSelectionListener(button, selection);
    }

    private OutEventAdapter addSelectionListener(final Button button, final Runnable selection) {
        OutEventAdapter listener = new OutEventAdapter() {
            public void outHMIEventFired(String event) {
                if ("released".equals(event) && button.is_enabled() && belongsToPage(button)) {
                    final WidgetModel[] source = pageChildren;
                    host.enqueue(new Runnable() {
                        public void run() {
                            if (host.active == NativeModMenu.this && !detaching && closeReason == null
                                    && pageChildren != null && pageChildren == source
                                    && belongsToPage(button) && menuView(desktop) == root) {
                                selection.run();
                            }
                        }
                    });
                }
            }
        };
        ((DefaultPushButtonController) button.getController()).addOutEventListener(listener);
        return listener;
    }

    private boolean belongsToPage(WidgetModel widget) {
        for (WidgetModel parent = widget.getParent(); parent != null; parent = parent.getParent()) {
            if (parent == root) return true;
        }
        return false;
    }

    private boolean closeMenu(String reason) {
        host.visiblePage = null;
        openToken = null;
        closeReason = reason;
        WidgetModel[] previous = pageChildren;
        WidgetModel[] current = root.getChildren();
        if (previous != null && (current == previous || (pageRestorePending && current == menuChildren))) {
            try {
                // Container publishes the new array before notifying its children.
                // Reapply both trees if a failed notification left the stock array
                // installed without its parent and listener bookkeeping.
                if (current == menuChildren) {
                    root.setChildren(previous);
                }
                root.setChildren(menuChildren);
            } catch (RuntimeException error) {
                pageRestorePending = true;
                MenuDiagnostics.failure("PAGE_RESTORE_FAILED", error);
                return false;
            } catch (LinkageError error) {
                pageRestorePending = true;
                MenuDiagnostics.failure("PAGE_RESTORE_FAILED", error);
                return false;
            }
            repaintRoot();
        }
        if (settings != null && (settings.locked()
                || (("view-left".equals(reason) || "view-covered".equals(reason)) && settings.isDirty()))) {
            host.interruptedSettings = settings;
        }
        settings = null;
        pageRestorePending = false;
        pageChildren = null;
        menuChildren = null;
        snapshot = null;
        closeReason = null;
        page = null;
        serviceProjectionValues = null;
        history.clear();
        disposePage(previous);
        if (previous != null) {
            MenuDiagnostics.log("PAGE_CLOSE", reason);
        }
        return true;
    }

    private void repaintRoot() {
        try {
            root.repaint();
        } catch (RuntimeException error) {
            MenuDiagnostics.failure("REPAINT_FAILED", error);
        } catch (LinkageError error) {
            MenuDiagnostics.failure("REPAINT_FAILED", error);
        }
    }

    private static void disposePage(WidgetModel[] widgets) {
        if (widgets == null) {
            return;
        }
        // Release the scrollbar's adjustment subscription before retiring its list.
        for (int i = widgets.length - 1; i >= 0; i--) {
            try {
                widgets[i].deActivate();
                widgets[i].stopInternalAnimations();
                widgets[i].deInit();
                ((AbstractWidget) widgets[i]).setParent(null);
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("WIDGET_DISPOSE_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("WIDGET_DISPOSE_FAILED", error);
            }
        }
    }

    private void detach() {
        detaching = true;
        boolean pageRestored = closeMenu("view-left");
        removeViewListener();
        if (!restoreList()) {
            return;
        }
        // A stock clone factory cannot service a mod master. Restore the factory
        // only after the widget list and its lookup table contain stock items.
        if (!restoreFactory()) {
            return;
        }
        for (int i = 0; i < clones.size(); i++) {
            disposeItem((ModItem) clones.get(i));
        }
        clones.clear();
        try {
            entry.getItemClones().clear();
            entry.setHelperItemClone(null);
            entry.setDragItemClone(null);
        } catch (RuntimeException error) {
            MenuDiagnostics.failure("ENTRY_CLONE_CLEANUP_FAILED", error);
        } catch (LinkageError error) {
            MenuDiagnostics.failure("ENTRY_CLONE_CLEANUP_FAILED", error);
        }
        if (!entryDisposed) {
            entryDisposed = true;
            disposeItem(entry);
        }
        if (pageRestored && !listenerAttached && host.active == this) {
            host.active = null;
        }
        repaintRoot();
    }

    private void removeViewListener() {
        if (listenerAttached) {
            try {
                root.removeViewChangedListener(this);
                listenerAttached = false;
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("VIEW_LISTENER_REMOVE_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("VIEW_LISTENER_REMOVE_FAILED", error);
            }
        }
    }

    private boolean restoreList() {
        WidgetModel[] current = list.getChildren();
        if (current != nativeItems && (current != stockItems || !listRestorePending)) {
            return true;
        }
        listRestorePending = true;
        try {
            if (current == stockItems) {
                list.setChildren(nativeItems);
            }
            replaceListChildren(stockItems);
            listRestorePending = false;
        } catch (Exception error) {
            MenuDiagnostics.failure("ENTRY_RESTORE_FAILED", error);
        } catch (LinkageError error) {
            MenuDiagnostics.failure("ENTRY_RESTORE_FAILED", error);
        }
        return !listRestorePending;
    }

    private boolean restoreFactory() {
        try {
            if (list.getWidgetCloneFactory() == cloneFactory) {
                list.setWidgetCloneFactory(stockFactory);
            }
            return true;
        } catch (RuntimeException error) {
            MenuDiagnostics.failure("CLONE_FACTORY_RESTORE_FAILED", error);
        } catch (LinkageError error) {
            MenuDiagnostics.failure("CLONE_FACTORY_RESTORE_FAILED", error);
        }
        return false;
    }

    private static void disposeItem(ModItem item) {
        try {
            item.setListItemChangedListener(null);
            item.deActivate();
            item.stopInternalAnimations();
            item.deInit();
            item.setParent(null);
        } catch (RuntimeException error) {
            MenuDiagnostics.failure("ENTRY_DISPOSE_FAILED", error);
        } catch (LinkageError error) {
            MenuDiagnostics.failure("ENTRY_DISPOSE_FAILED", error);
        }
    }

    public void viewLeft(View view) {
        if (host.active == this && view == root) {
            try {
                detach();
            } catch (RuntimeException error) {
                MenuDiagnostics.failure("ENTRY_DETACH_FAILED", error);
            } catch (LinkageError error) {
                MenuDiagnostics.failure("ENTRY_DETACH_FAILED", error);
            }
        }
    }

    public void viewCovered() {
        // The OEM popup keeps ownership of the screen and input.
        host.enqueue(new Runnable() {
            public void run() {
                if (host.active == NativeModMenu.this) {
                    closeMenu("view-covered");
                }
            }
        });
    }

    public void viewUncovered() {}
    public void viewEntered(View view) {}
    public void viewInited(View view) {}

    private static Button pushButton(String name, int x, int y, int width, int height) {
        Button button = new Button();
        geometry(button, name, x, y, width, height);
        button.set_buttonMode(ButtonModel.BUTTONMODE_DEFAULT);
        button.set_interactive(true);
        button.setUI(new ButtonUI());
        button.setController(new DefaultPushButtonController());
        return button;
    }

    private static TextArea textArea(int x, int y, int width, int height,
            int size, Color background, boolean centered) {
        TextArea label = new TextArea();
        geometry(label, "ModMenuText", x, y, width, height);
        label.setUI(new TextAreaUI());
        label.set_colorBackground(background);
        label.set_colorForeground(Color.WHITE);
        label.set_padding(new Insets());
        label.set_font(new FontAttribs("VWTextCarUI-Regular.ttf", size));
        label.set_alignmentHorizontal(centered ? AbstractTextModel.ALIGNMENTHORIZONTAL_CENTER
                : AbstractTextModel.ALIGNMENTHORIZONTAL_LEFT);
        label.set_alignmentVertical(TextAreaModel.ALIGNMENTVERTICAL_CENTER);
        label.set_lineBreakMode(TextAreaModel.LINEBREAKMODE_NONE);
        return label;
    }

    private static void geometry(AbstractWidget widget, String name,
            int x, int y, int width, int height) {
        widget.init(true, 255, true, new EasingParams[0], true, height, false,
                name, 0, new Insets(), true, width, x, y);
    }

}
