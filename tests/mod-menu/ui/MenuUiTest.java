package de.vw.mib.modmenu;

import de.vw.mib.animation.control.AnimationManager;
import de.vw.mib.asl.api.system.ASLSystemAPI;
import de.vw.mib.asl.api.system.ASLSystemFactory;
import de.vw.mib.asl.framework.api.diagnosis.ASLDiagnosisAPI;
import de.vw.mib.asl.framework.api.diagnosis.ASLDiagnosisFactory;
import de.vw.mib.asl.api.system.KeyListener;
import de.vw.mib.animation.easing.EasingParams;
import de.vw.mib.app.framework.assembly.AppDefinitionDataProvider;
import de.vw.mib.cio.CioDictionary;
import de.vw.mib.configuration.ConfigurationManager;
import de.vw.mib.desktop.internal.DesktopManagerImpl;
import de.vw.mib.event.TouchEvent;
import de.vw.mib.event.dispatcher.FrameworkEventDispatcher;
import de.vw.mib.genericevents.EventDispatcherHSM;
import de.vw.mib.genericevents.EventGeneric;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.genericevents.ThreadSwitchingTarget;
import de.vw.mib.graphics.Color;
import de.vw.mib.graphics.Color4b;
import de.vw.mib.graphics.Gradient;
import de.vw.mib.graphics.Insets;
import de.vw.mib.graphics.font.FontAttribs;
import de.vw.mib.graphics.image.BufferImage;
import de.vw.mib.graphics.image.Image;
import de.vw.mib.graphics.image.ImageManager;
import de.vw.mib.graphics.image.ScaleImage;
import de.vw.mib.log4mib.LogMessage;
import de.vw.mib.log4mib.Logger;
import de.vw.mib.log4mib.LoggerFactory;
import de.vw.mib.repaint.RepaintManager;
import de.vw.mib.skin.SkinImagePool;
import de.vw.mib.skin.internal.SkinImagePoolImpl;
import de.vw.mib.timer.Timer;
import de.vw.mib.timer.TimerManager;
import de.vw.mib.view.internal.AbstractViewHandler;
import de.vw.mib.view.internal.CloneData;
import de.vw.mib.view.internal.ViewHandlerServices;
import de.vw.mib.viewmanager.internal.ViewHandler;
import de.vw.mib.widgets.AbstractTemplateList;
import de.vw.mib.widgets.AbstractWidget;
import de.vw.mib.widgets.Button;
import de.vw.mib.widgets.FlowList;
import de.vw.mib.widgets.ListItem;
import de.vw.mib.widgets.Scrollbar;
import de.vw.mib.widgets.Screen;
import de.vw.mib.widgets.StaticImage;
import de.vw.mib.widgets.TextArea;
import de.vw.mib.widgets.View;
import de.vw.mib.widgets.WidgetList;
import de.vw.mib.widgets.controller.DefaultFlowListController;
import de.vw.mib.widgets.controller.DefaultListItemController;
import de.vw.mib.widgets.controller.DefaultPushButtonController;
import de.vw.mib.widgets.controller.DefaultWidgetListController;
import de.vw.mib.widgets.internal.ServiceManager;
import de.vw.mib.widgets.interfaces.WidgetCloneFactory;
import de.vw.mib.widgets.interfaces.WidgetCloneable;
import de.vw.mib.widgets.models.AbstractButtonModel;
import de.vw.mib.widgets.models.ListItemModel;
import de.vw.mib.widgets.models.StaticImageModel;
import de.vw.mib.widgets.models.TextAreaModel;
import de.vw.mib.widgets.models.TransformContainerModel;
import de.vw.mib.widgets.models.WidgetListModel;
import de.vw.mib.widgets.models.WidgetModel;
import de.vw.mib.widgets.ui.ButtonUI;
import de.vw.mib.widgets.ui.FlowListUI;
import de.vw.mib.widgets.ui.ListItemUI;
import de.vw.mib.widgets.ui.StaticImageUI;
import de.vw.mib.widgets.ui.TextAreaUI;
import de.vw.mib.widgets.ui.ViewUI;
import de.vw.mib.widgets.ui.WidgetListUI;
import java.io.DataInputStream;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.File;
import java.io.IOException;
import java.lang.reflect.Array;
import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.HashSet;
import java.util.Set;
import java.util.Arrays;
import java.util.zip.CRC32;
import org.osgi.framework.BundleContext;
import org.osgi.framework.ServiceReference;

public final class MenuUiTest {
    private static final String INTENT_CLASS = "Mst2DelphiModMenuAction";
    private static final String SKIN_BUILD = "BH29.319.115-201909261449";
    private static final int TEST_SKIN = Integer.parseInt(System.getProperty("menu.test.skin", "1"));
    private static final String TEST_AID = System.getProperty("menu.test.aid", "aid-10");
    private static volatile int rebootRequests;
    private static volatile boolean allowFixtureApply;
    private static int repaintRequests;
    private static boolean pngAvailable = true;
    private static String locale;
    private static String actualHmi;
    private static int skinId = TEST_SKIN;
    private static String skinBuild = SKIN_BUILD;
    private static File iconDirectory;
    private static SkinImagePool skinImages;
    private static final List aslPending = new ArrayList();
    private static KeyListener keyListener;
    private static Runnable timerCallback;
    private static boolean timerStarted;
    private static int addCount;
    private static int removeCount;
    private static boolean aslTargetReady;
    private static ThreadSwitchingTarget aslTarget;

    private static final Color THEME_COLOR = new Color(new Color4b(121, 71, 160),
            new Color4b(175, 119, 192), new Color4b(121, 71, 160), new Color4b(175, 119, 192), true);
    private static final List pending = new ArrayList();
    private static final Map serviceValues =
            new HashMap();
    private static final Map serviceNames =
            new HashMap();

    private static final class TestViewHandler extends AbstractViewHandler {
        TestViewHandler(View root, final SkinImagePool pool) {
            cd0 = new CloneData(1, CloneData.ROOT_MASTER_ID);
            cd0.widgets[0] = root;
            services = (ViewHandlerServices) substitute(ViewHandlerServices.class, new InvocationHandler() {
                public Object invoke(Object proxy, Method method, Object[] args) {
                    if ("getSkinImagePool".equals(method.getName())) return pool;
                    verify("getSkinAnimationPool".equals(method.getName()), "only style resources are consulted");
                    return null;
                }
            });
        }

        public String getName() { return "TestView"; }
        protected int getInternalViewId() { return 0; }
        protected short[][] getUITypes() { return new short[0][]; }
        protected void initWidgets() {}
        public void datapoolValueChanged(int id) {}
        public boolean getAnimBooleanValue(int widget, int property) { return false; }
        public void setAnimBooleanValue(int widget, int property, boolean value) {}
        public int getAnimIntValue(int widget, int property) { return 0; }
        public void setAnimIntValue(int widget, int property, int value) {}
        public float getAnimFloatValue(int widget, int property) { return 0.0f; }
        public void setAnimFloatValue(int widget, int property, float value) {}
    }

    private static SkinImagePool loadSkinImages(File resource) throws Exception {
        DataInputStream bytes = new DataInputStream(new FileInputStream(resource));
        int[][] data = new int[5][];
        try {
            verify(littleInt(bytes) == 5, "five ObjectSwapper arrays in the stock images.res");
            for (int i = 0; i < data.length; i++) {
                verify(littleInt(bytes) == 5, "integer ObjectSwapper array");
                data[i] = new int[littleInt(bytes)];
                for (int j = 0; j < data[i].length; j++) {
                    data[i][j] = littleInt(bytes);
                }
            }
            verify(bytes.read() == -1, "stock resource consumed completely");
        } finally {
            bytes.close();
        }

        SkinImagePoolImpl pool = new SkinImagePoolImpl();
        Method format = SkinImagePoolImpl.class.getDeclaredMethod("detectFormat", new Class[] {int[].class, int[].class});
        Method insets = SkinImagePoolImpl.class.getDeclaredMethod("setInsetsData", new Class[] {int[].class});
        Method textures = SkinImagePoolImpl.class.getDeclaredMethod("setScaleImageData", new Class[] {int[].class});
        Method array = SkinImagePoolImpl.class.getDeclaredMethod("setImageArrayData", new Class[] {int[].class, int[].class});
        format.setAccessible(true);
        insets.setAccessible(true);
        textures.setAccessible(true);
        array.setAccessible(true);
        format.invoke(pool, new Object[] {data[2], data[4]});
        insets.invoke(pool, new Object[] {data[1]});
        textures.invoke(pool, new Object[] {data[2]});
        array.invoke(pool, new Object[] {data[3], data[4]});
        return pool;
    }

    private static int littleInt(DataInputStream bytes) throws IOException {
        return bytes.readUnsignedByte() | bytes.readUnsignedByte() << 8
                | bytes.readUnsignedByte() << 16 | bytes.readUnsignedByte() << 24;
    }

    private static Object substitute(Class type, InvocationHandler handler) {
        System.out.println("FIXTURE_PROXY " + type.getName());
        return Proxy.newProxyInstance(type.getClassLoader(), new Class[] {type}, handler);
    }

    private static Object substitute(final Class type, final Object result) {
        return substitute(type, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                Class returnType = method.getReturnType();
                if (returnType == Boolean.TYPE) {
                    return Boolean.FALSE;
                }
                if (returnType == Integer.TYPE) {
                    return new Integer(0);
                }
                if (returnType == Long.TYPE) {
                    return new Long(System.currentTimeMillis());
                }
                if (returnType.isArray()) {
                    return Array.newInstance(returnType.getComponentType(), 0);
                }
                if (returnType.isInstance(result)) {
                    return result;
                }
                if (returnType.isInstance(proxy)) {
                    return proxy;
                }
                return null;
            }
        });
    }

    private static void addService(String name, Object service) {
        ServiceReference reference = (ServiceReference) substitute(ServiceReference.class, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                if ("hashCode".equals(method.getName())) {
                    return new Integer(System.identityHashCode(proxy));
                }
                if ("equals".equals(method.getName())) {
                    return Boolean.valueOf(proxy == args[0]);
                }
                return null;
            }
        });
        serviceNames.put(name, reference);
        serviceValues.put(reference, service);
    }

    private static Object newStock(String name, Class[] types, Object[] arguments) throws Exception {
        Constructor constructor = Class.forName("de.vw.mib.cio.internal." + name)
                .getDeclaredConstructor(types);
        constructor.setAccessible(true);
        return constructor.newInstance(arguments);
    }

    private static Object newStock(String name, Object[] arguments) throws Exception {
        Class[] types = new Class[arguments.length];
        for (int i = 0; i < arguments.length; i++) {
            types[i] = arguments[i].getClass();
        }
        return newStock(name, types, arguments);
    }

    private static CioDictionary installServices() throws Exception {
        Logger logger = (Logger) substitute(Logger.class, substitute(LogMessage.class, (Object) null));
        ServiceManager.loggerFactory = (LoggerFactory) substitute(LoggerFactory.class, logger);
        de.vw.mib.animation.internal.ServiceManager.loggerFactory = ServiceManager.loggerFactory;
        ServiceManager.imageManager = (ImageManager) substitute(ImageManager.class, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) throws IOException {
                if (!"getImageFromCurrentSkin".equals(method.getName())) {
                    return null;
                }
                if (!pngAvailable) {
                    throw new IOException("injected optional icon decode failure");
                }
                ScaleImage resource = (ScaleImage) args[0];
                verify(resource.getImageType() == ScaleImage.IMAGETYPE_SKIN
                        && resource.getScaleMode() == ScaleImage.SCALEMODE_NOSCALE_CENTER,
                        "custom icon uses native unscaled skin resource");
                File icon = new File(iconDirectory,
                        resource.getFileIdentifier());
                DataInputStream png = new DataInputStream(new FileInputStream(icon));
                try {
                    verify(png.readLong() == 0x89504E470D0A1A0AL && png.readInt() == 13
                            && png.readInt() == 0x49484452, "custom icon has a valid PNG header");
                    int width = png.readInt();
                    int height = png.readInt();
                    verify(png.readUnsignedByte() == 8 && png.readUnsignedByte() == 6,
                            "custom icon header specifies 8-bit RGBA");
                    // The fixture supplies image metadata. The guest ImageManager
                    // performs the actual skin PNG decode in normal GUI startup.
                    return new BufferImage(0, null, 0, width, height);
                } finally {
                    png.close();
                }
            }
        });
        ServiceManager.configurationManager = (ConfigurationManager) substitute(ConfigurationManager.class, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                if ("getCurrentGuiLanguage".equals(method.getName())) {
                    return locale;
                }
                if ("getHmiSoftwareBaseVersion".equals(method.getName())) {
                    return actualHmi;
                }
                if ("getCurrentSkinId".equals(method.getName())) {
                    return new Integer(skinId);
                }
                if ("getSkinBuildHmiSoftwareVersion".equals(method.getName())) {
                    return skinBuild;
                }
                if (method.getReturnType() == Boolean.TYPE) {
                    return Boolean.FALSE;
                }
                if (method.getReturnType() == Integer.TYPE) {
                    return new Integer(0);
                }
                return null;
            }
        });
        de.vw.mib.desktop.internal.common.ServiceManager.loggerFactory = ServiceManager.loggerFactory;
        ServiceManager.timerManager = (TimerManager) substitute(TimerManager.class, substitute(Timer.class, (Object) null));
        ServiceManager.animationManager = (AnimationManager) substitute(AnimationManager.class, (Object) null);
        ServiceManager.repaintManager = (RepaintManager) substitute(RepaintManager.class, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                if ("repaint".equals(method.getName())) {
                    repaintRequests++;
                }
                if (method.getReturnType() == Boolean.TYPE) {
                    return Boolean.FALSE;
                }
                return null;
            }
        });
        AppDefinitionDataProvider definitions = (AppDefinitionDataProvider) substitute(AppDefinitionDataProvider.class, (Object) null);
        CioDictionary dictionary = (CioDictionary) newStock("Dictionary",
                new Class[] {Logger.class, AppDefinitionDataProvider.class},
                new Object[] {logger, definitions});
        Object idService = newStock("IdService", new Object[0]);
        Object factory = newStock("Factory", new Class[] {Logger.class, ConfigurationManager.class,
                dictionary.getClass(), idService.getClass()},
                new Object[] {logger, ServiceManager.configurationManager, dictionary, idService});
        Object dispatcher = newStock("Dispatcher", new Class[] {Logger.class}, new Object[] {logger});
        addService("de.vw.mib.cio.CioFactory", factory);
        addService("de.vw.mib.cio.CioDispatcher", dispatcher);
        addService("de.vw.mib.event.dispatcher.FrameworkEventDispatcher",
                substitute(FrameworkEventDispatcher.class, new InvocationHandler() {
                    public Object invoke(Object proxy, Method method, Object[] args) {
                        if ("invoke".equals(method.getName())) {
                            synchronized (pending) { pending.add((Runnable) args[0]); }
                        }
                        return null;
                    }
                }));
        ServiceManager.bundleContext = (BundleContext) substitute(BundleContext.class, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                if ("getServiceReference".equals(method.getName())) {
                    return serviceNames.get(args[0]);
                }
                if ("getService".equals(method.getName())) {
                    return serviceValues.get(args[0]);
                }
                if ("ungetService".equals(method.getName())) {
                    return Boolean.TRUE;
                }
                throw new AssertionError(method.getName());
            }
        });
        return dictionary;
    }

    private static void geometry(AbstractWidget widget, String name,
            int x, int y, int width, int height) {
        widget.init(true, 255, true, new EasingParams[0], true, height, false,
                name, 0, new Insets(), true, width, x, y);
    }

    private static ListItem stockItem(String name, boolean flow, boolean disabled) {
        ListItem item = new ListItem();
        geometry(item, name, 0, 0, flow ? 420 : 150, flow ? 240 : 150);
        item.setUI(new ListItemUI());
        item.setController(new DefaultListItemController());
        item.set_selectable(true);
        if (flow) {
            item.set_projectionFOV(40.0f);
            item.set_projectionNear(1.0f);
            item.set_projectionFar(2000.0f);
            item.set_projectionType(TransformContainerModel.PROJECTIONTYPE_PERSPECTIVE);
        }
        if (disabled) {
            item.set_enabled(false);
        }
        Button button = new Button();
        geometry(button, "StockButton", flow ? 112 : 0, 0, flow ? 196 : 150, flow ? 200 : 150);
        button.setUI(new ButtonUI());
        button.setController(new DefaultPushButtonController());
        StaticImage background = themedImage("Background", 0, 0, button.get_width(), button.get_height());
        StaticImage icon = themedImage("Icon", 42, 31, button.get_width() - 84, button.get_height() - 60);
        StaticImage foreground = themedImage("Foreground", 0, 0, button.get_width(), button.get_height());
        Image[] icons = new Image[AbstractButtonModel.VISUAL_STATE_COUNT];
        Arrays.fill(icons, new Image());
        icons[0] = null;
        icon.set_image(icons[1]);
        TextArea caption = new TextArea();
        geometry(caption, "StockCaption", 0, flow ? 158 : 114, button.get_width(), flow ? 39 : 27);
        caption.setUI(new TextAreaUI());
        caption.set_font(new FontAttribs("VWThesis_MIB_Regular.ttf", flow ? 33 : 21, 65536));
        caption.set_colorForeground(Color.WHITE);
        button.setChildren(new WidgetModel[] {background, icon, foreground, caption});
        button.set_textAreaRefs(new TextAreaModel[] {caption});
        button.set_imageBackgroundRef(background);
        button.set_imageForegroundRef(foreground);
        button.set_imageStateRef(icon);
        button.set_imagesState(icons);
        button.set_imagesBackground(new Image[] {new Image()});
        button.set_imagesForeground(new Image[] {new Image()});
        Color[] colors = new Color[AbstractButtonModel.VISUAL_STATE_COUNT];
        Arrays.fill(colors, THEME_COLOR);
        button.set_glowColors(colors);
        button.set_textGlowColors(colors);
        button.set_colorsBackground(colors);
        button.set_colorsForeground(colors);
        button.set_imageStateColors(colors);
        item.setChildren(new WidgetModel[] {button});
        return item;
    }

    private static StaticImage themedImage(String name, int x, int y, int width, int height) {
        StaticImage image = new StaticImage();
        geometry(image, name, x, y, width, height);
        image.setUI(new StaticImageUI());
        image.set_color(THEME_COLOR);
        image.set_colorEnabled(true);
        image.set_blendColor(THEME_COLOR);
        image.set_blendMode(3);
        image.set_gradient(new Gradient(Gradient.GRADIENT_TYPE_LINEAR,
                Gradient.CENTER_POSITION_TYPE_RELATIVE_PC, Gradient.BLENDMODE_MODULATE,
                0.0f, new float[] {0.0f, 1.0f}, new float[] {0.0f, 1.0f}));
        image.set_gradientColors(new Color[] {THEME_COLOR, Color.WHITE});
        image.set_glowType(1);
        image.set_glowColor(THEME_COLOR);
        return image;
    }

    private static final class StockCloneFixture implements WidgetCloneFactory {
        private final boolean flow;
        int created;
        int destroyed;

        StockCloneFixture(boolean flow) {
            this.flow = flow;
        }

        public WidgetCloneable createWidgetCloneable(WidgetCloneable master) {
            String name = ((ListItem) master).get_name();
            verify(!NativeModMenu.TITLE.equals(name), "synthetic mod master reaches generated factory");
            created++;
            return stockItem(name, flow, false);
        }

        public void destroyWidgetCloneable(WidgetCloneable clone) {
            verify(!NativeModMenu.TITLE.equals(((ListItem) clone).get_name()),
                    "synthetic mod clone reaches generated factory");
            destroyed++;
        }
    }

    private static void verify(boolean condition, String detail) {
        if (!condition) {
            throw new AssertionError(detail);
        }
    }

    private static void flush() {
        while (true) {
            Runnable next;
            synchronized (pending) {
                if (pending.isEmpty()) return;
                next = (Runnable) pending.remove(0);
            }
            next.run();
        }
    }

    private static WidgetModel named(View root, String name) {
        WidgetModel widget = findWidget(root, name);
        if (widget == null) throw new AssertionError("widget missing: " + name);
        return widget;
    }

    private static WidgetModel findWidget(View root, String name) {
        WidgetModel[] children = root.getChildren();
        for (int i = 0; i < children.length; i++) {
            WidgetModel child = children[i];
            if (name.equals(child.get_name())) return child;
            if (child instanceof WidgetList && "ModMenuRows".equals(child.get_name())) {
                WidgetList rows = (WidgetList) child;
                for (int row = 0; row < rows.get_itemCount(); row++) {
                    ListItem item = (ListItem) rows.getItem(row);
                    if (name.equals(item.get_name())) {
                        for (int x = 0; x < item.getChildCount(); x++) {
                            WidgetModel content = item.getChild(x);
                            if (name.equals(content.get_name())) return content;
                        }
                    }
                }
            }
        }
        return null;
    }

    private static boolean hasWidget(View root, String name) {
        return findWidget(root, name) != null;
    }

    private static void clickRow(View root, String name, boolean reveal) {
        WidgetList rows = (WidgetList) named(root, "ModMenuRows");
        for (int i = 0; i < rows.get_itemCount(); i++) {
            ListItemModel item = rows.getItem(i);
            if (!name.equals(item.get_name())) continue;
            if (reveal && (i < rows.getFirstFullyVisibleIndex() || i > rows.getLastFullyVisibleIndex())) {
                rows.setValue(Math.min(rows.getItemY(i), rows.getMaximum()));
            }
            int top = rows.getItemY(i) - rows.getValue();
            verify(top >= 0 && top + item.get_height() <= rows.get_height(),
                    "hit-tested row is fully in the viewport: " + name);
            int x = rows.getAbsX() + item.get_width() / 2;
            int y = rows.getAbsY() + top + item.get_height() / 2;
            rows.consumeTouchEvent(touch(TouchEvent.PRESS, x, y));
            rows.consumeTouchEvent(touch(TouchEvent.CLICK, x, y));
            return;
        }
        throw new AssertionError("menu row missing: " + name);
    }

    private static void press(WidgetModel model) {
        DefaultPushButtonController controller = (DefaultPushButtonController) model.getController();
        controller.fire_press();
        controller.fire_release();
    }

    private static void click(View root, String name) {
        WidgetModel[] before = root.getChildren();
        WidgetModel widget = named(root, name);
        if (widget.getParent() instanceof ListItem) clickRow(root, name, true);
        else press(widget);
        verify(before == root.getChildren(), "button release defers page mutation");
        flush();
    }

    private static void label(View root, String name, String expected) {
        verify(expected.equals(((TextArea) named(root, name)).get_text()), "label " + name + ": " + expected);
    }

    private static void chooseAid(View root, String choice, String language, MenuSettings draft) {
        click(root, "Choice." + choice);
        label(root, "AIDInstructions", MenuCatalog.text("ui.aid_restart_instructions", language));
        verify(choice.equals(draft.get("settings.active_video_profile")),
                "choosing a profile directly edits the draft");
    }

    private static void verifyRowSpacing(WidgetList rows, String first, String next) {
        for (int i = 0; i + 1 < rows.get_itemCount(); i++) {
            ListItem a = (ListItem) rows.getItem(i);
            ListItem b = (ListItem) rows.getItem(i + 1);
            if (!first.equals(a.get_name()) || !next.equals(b.get_name())) continue;
            WidgetModel firstSurface = a.getChild(0);
            WidgetModel nextSurface = b.getChild(0);
            if (firstSurface instanceof Button) firstSurface = ((Button) firstSurface).getChild(0);
            if (nextSurface instanceof Button) nextSurface = ((Button) nextSurface).getChild(0);
            int pitch = rows.getItemY(i + 1) - rows.getItemY(i);
            int gap = pitch + nextSurface.get_y() - firstSurface.get_y() - firstSurface.get_height();
            verify(a.get_height() == 71 && b.get_height() == 71 && pitch == 68
                    && firstSurface.get_height() == 60 && nextSurface.get_height() == 60
                    && gap == 8,
                    "71 px System Settings hitboxes have 60 px panels with an 8 px gap: "
                    + first + " / " + next + ", pitch=" + pitch + ", gap=" + gap);
            return;
        }
        throw new AssertionError("missing adjacent rows " + first + " / " + next);
    }

    private static TextArea indicatorLabel(Button button, String name) {
        for (int i = 0; i < button.getChildCount(); i++) {
            WidgetModel child = button.getChild(i);
            if (name.equals(child.get_name())) return (TextArea) child;
        }
        throw new AssertionError("indicator content missing: " + name);
    }

    private static Button checkIndicator(View root, String id, String labelKey, String descriptionKey,
            String language, MenuSettings draft) {
        Button button = (Button) named(root, id);
        ListItem item = (ListItem) button.getParent();
        verify(!button.is_enabled() && !button.is_interactive() && !item.is_selectable(),
                "fixed feature is never editable or focusable: " + id);
        verify(button.get_height() == 71 && indicatorLabel(button, "CheckboxMark").is_visible()
                && MenuCatalog.text("ui.on", language).equals(indicatorLabel(button, "CurrentValue").get_text()),
                "fixed feature is checked and On: " + id);
        verify(MenuCatalog.text(labelKey, language).equals(indicatorLabel(button, "Caption").get_text()),
                "indicator label is localized: " + id);
        String description = MenuCatalog.text(descriptionKey, language) + " "
                + ("ru".equals(language) ? "Редактирование не предусмотрено" : "Editing not provided");
        verify(description.equals(indicatorLabel(button, "Description").get_text()),
                "indicator explains the fixed feature: " + id);

        WidgetModel[] tree = root.getChildren();
        clickRow(root, id, false);
        press(button);
        ((DefaultListItemController) item.getController()).fire_buttonReleased();
        verify(root.getChildren() == tree && pending.isEmpty(),
                "touch and controller release have no menu action: " + id);
        if (draft != null) {
            verify(!draft.canEdit(id) && draft.get(id) == null && !draft.isDirty(),
                    "indicator has no draft value: " + id);
        }
        return button;
    }

    private static void indicatorExercise(View root, String language, String profile,
            MenuSettings draft, List applyAttempts) {
        click(root, "projection");
        WidgetList rootRows = (WidgetList) named(root, "ModMenuRows");
        boolean known = "aid-10".equals(profile) || "aid-12".equals(profile);
        verify(rootRows.get_itemCount() == (known ? 3 : 2), "projection shows shared media and matching apps");

        click(root, "media");
        label(root, "ModMenuTitle", "ru".equals(language) ? "Медиа" : "Media");
        String media = "indicator.media.metadata";
        Button retired = checkIndicator(root, media, "indicator.media_metadata", "short.media_metadata",
                language, draft);
        WidgetModel[] mediaTree = root.getChildren();
        WidgetList mediaRows = (WidgetList) named(root, "ModMenuRows");
        DefaultWidgetListController controller = (DefaultWidgetListController) mediaRows.getController();
        controller.fire_selectNext();
        controller.fire_press();
        controller.fire_release();
        verify(root.getChildren() == mediaTree && pending.isEmpty(),
                "rotary selection and activation cannot operate the read-only Media row");
        click(root, "Help");
        TextArea help = (TextArea) named(root, "Help." + media);
        verify(help.get_text().endsWith(MenuCatalog.text("ui.editing_not_provided", language)),
                "shared media help describes the read-only status");
        click(root, "Back");
        click(root, "Back");
        press(retired);
        verify(pending.isEmpty(), "retired read-only selector cannot enqueue a page action");

        if (known) {
            String[] apps = "aid-12".equals(profile) ? new String[] {"aa12", "cp12"} : new String[] {"aa10", "cp10"};
            for (int i = 0; i < apps.length; i++) {
                String app = apps[i];
                click(root, app);
                click(root, app + "-maneuvers");
                checkIndicator(root, "indicator." + app + ".arrow", "indicator.maneuver_arrow",
                        "short.maneuver_arrow", language, draft);
                checkIndicator(root, "indicator." + app + ".distance", "indicator.maneuver_distance",
                        "short.maneuver_distance", language, draft);
                click(root, "Back");
                click(root, "Back");
            }
        }
        click(root, "Back");
        verify(!((Button) named(root, "Save")).is_enabled() && applyAttempts.isEmpty(),
                "viewing fixed features leaves Save idle and invokes no transaction");
    }

    private static void firstPageStyle(View root, boolean russian) {
        label(root, "ModMenuTitle", russian ? "Настройки мода" : "Mod settings");
        label(root, "SettingsGroup", russian ? "Настройки" : "Settings");
        label(root, "InformationGroup", russian ? "Информация" : "Information");
        Button back = (Button) named(root, "Back");
        StaticImage arrow = (StaticImage) back.getChild(back.getChildCount() - 1);
        verify(back.get_width() == 50 && back.get_height() == 39
                && "mst2-delphi-mod-back.png".equals(arrow.get_image().getCurrentImage().getFileIdentifier()),
                "original framed Back asset preserves its hitbox");
        WidgetModel save = named(root, "Save");
        WidgetList rows = (WidgetList) named(root, "ModMenuRows");
        WidgetModel discard = named(root, "Discard");
        verify(rows.get_height() + rows.getAbsY() < save.getAbsY()
                && save.getAbsY() == discard.getAbsY() && save.get_height() == 71
                && discard.get_height() == 71 && save.getAbsY() + save.get_height() <= root.get_height(),
                "stock-height footer is fixed below the list viewport");
        verify(named(root, "projection").get_height() == 71
                && named(root, "service").get_height() == 71
                && rows.getMaximum() > rows.getMinimum(), "root uses 71 px System Settings rows");
        verifyRowSpacing(rows, "identity", "installed");
        verifyRowSpacing(rows, "installed", "service");
        verify(!((Button) save).is_enabled() && !((Button) named(root, "Discard")).is_enabled(),
                "clean apply and discard buttons are inert");
    }

    private static void swipe(WidgetList rows, boolean forward) {
        int x = rows.getAbsX() + rows.get_width() / 2;
        int start = rows.getAbsY() + (forward ? rows.get_height() - 12 : 12);
        int end = rows.getAbsY() + (forward ? 12 : rows.get_height() - 12);
        rows.disableAnimations();
        try {
            rows.consumeTouchEvent(touch(TouchEvent.PRESS, x, start));
            rows.consumeTouchEvent(touch(TouchEvent.DRAG, x, (start + end) / 2));
            rows.consumeTouchEvent(touch(TouchEvent.DRAG, x, end));
            rows.consumeTouchEvent(touch(TouchEvent.RELEASE, x, end));
        } finally {
            rows.enableAnimations();
        }
    }

    private static void scrollToEnd(View root, int finalIndex) {
        WidgetList rows = (WidgetList) named(root, "ModMenuRows");
        Scrollbar bar = (Scrollbar) named(root, "ModMenuScrollbar");
        WidgetModel[] before = root.getChildren();
        int start = rows.getValue();
        verify(bar.get_adjustableWidgetRef() == rows && bar.getMinimum() == rows.getMinimum()
                && bar.getMaximum() == rows.getMaximum() && bar.isScrollbarIndicatorVisibile(),
                "native scrollbar follows the item viewport");
        verify(rows.getLastFullyVisibleIndex() < finalIndex, "last row starts outside the viewport");
        for (int i = 0; i < 5 && rows.getLastFullyVisibleIndex() != finalIndex; i++) swipe(rows, true);
        verify(root.getChildren() == before && pending.isEmpty(),
                "drag does not activate a row or recreate the menu tree");
        verify(rows.getValue() > start && rows.getLastFullyVisibleIndex() == finalIndex,
                "OEM swipe reaches the last full-height row");
        verify(bar.getValue() == rows.getValue(), "native thumb tracks the swipe position");
    }

    private static void dragThumb(View root, boolean forward) {
        Scrollbar bar = (Scrollbar) named(root, "ModMenuScrollbar");
        WidgetModel thumb = bar.get_imageScrollbarRef();
        int x = thumb.getAbsX() + thumb.get_width() / 2;
        int start = thumb.getAbsY() + thumb.get_height() / 2;
        int end = bar.getAbsY() + (forward ? bar.get_height() - 2 : 2);
        TouchEvent press = touch(TouchEvent.PRESS, x, start);
        List hits = new ArrayList();
        root.findTouchEventConsumingWidgets(hits, press);
        verify(hits.contains(bar), "stock scrollbar is in the page touch tree");
        bar.consumeTouchEvent(press);
        bar.consumeTouchEvent(touch(TouchEvent.DRAG, x, end));
        bar.consumeTouchEvent(touch(TouchEvent.RELEASE, x, end));
        WidgetList rows = (WidgetList) named(root, "ModMenuRows");
        verify(rows.getValue() == (forward ? rows.getMaximum() : rows.getMinimum()),
                "stock thumb drag moves the list to its limit: " + rows.getValue()
                + " for " + rows.getMinimum() + ".." + rows.getMaximum());
    }

    private static void clickFooter(View root, String name) {
        WidgetModel button = named(root, name);
        int x = button.getAbsX() + button.get_width() / 2;
        int y = button.getAbsY() + button.get_height() / 2;
        TouchEvent press = touch(TouchEvent.PRESS, x, y);
        List hits = new ArrayList();
        root.findTouchEventConsumingWidgets(hits, press);
        verify(!hits.isEmpty() && hits.get(0) == button,
                "fixed footer button is first in the actual hit-test tree: " + name);
        button.consumeTouchEvent(press);
        button.consumeTouchEvent(touch(TouchEvent.RELEASE, x, y));
        flush();
    }

    private static void scrollRoot(View root) {
        WidgetList rows = (WidgetList) named(root, "ModMenuRows");
        int footer = named(root, "Save").getAbsY();
        scrollToEnd(root, rows.get_itemCount() - 1);
        verify(named(root, "Save").getAbsY() == footer && named(root, "Discard").getAbsY() == footer,
                "both footer buttons stay fixed during a swipe");
        clickRow(root, "service", false);
        flush();
        verify(hasWidget(root, MenuService.PROJECTION), "last setting is tappable above footer");
        click(root, "Back");
        rows = (WidgetList) named(root, "ModMenuRows");
        verify(rows.getLastFullyVisibleIndex() == rows.get_itemCount() - 1, "Back restores the root scroll position");
        swipe(rows, false);
        verify(rows.getFirstFullyVisibleIndex() == 0 && pending.isEmpty(),
                "reverse swipe reaches the top without activating a row");
        dragThumb(root, true);
        dragThumb(root, false);
    }

    private static void write(File file, String text) throws IOException {
        FileOutputStream out = new FileOutputStream(file);
        try {
            out.write(text.getBytes("US-ASCII"));
        } finally {
            out.close();
        }
    }

    private static void awaitService(View root) throws IOException {
        for (int attempt = 0; attempt < 250; ++attempt) {
            flush();
            if (named(root, "RefreshService").is_enabled()) return;
            try {
                Thread.sleep(20);
            } catch (InterruptedException interrupted) {
                throw new IOException("service observation interrupted");
            }
        }
        throw new IOException("service observation did not finish");
    }

    private static void refreshService(View root) throws IOException {
        awaitService(root);
        click(root, "RefreshService");
        awaitService(root);
    }

    private static void serviceExercise(View root, boolean russian) throws IOException {
        click(root, "service");
        label(root, "ModMenuTitle", russian ? "Сервис" : "Service");
        click(root, MenuService.PROJECTION);
        awaitService(root);
        String fixture = System.getProperty("menu.test.service");
        if (fixture == null) {
            refreshService(root);
            click(root, "Back");
            click(root, MenuService.FAILURE);
            click(root, "Back");
            click(root, "Back");
            return;
        }

        String missing = russian ? "Нет данных" : "No data";
        File shm = new File("/dev/shmem");
        File persistent = new File("/persistence/mst2-delphi-mod");
        File boot = new File(shm, "aa-permanent-boot.identity");
        File controller = new File(shm, "aa-permanent-native-controller.status");
        File media = new File(shm, "aa-permanent-native-media.status");
        File earlyFault = new File(persistent, "recovery-0.txt");
        File laterFault = new File(persistent, "recovery-1.txt");
        File[] targets = {boot, controller, media, earlyFault, laterFault};
        for (int i = 0; i < targets.length; ++i)
            verify(!targets[i].exists(), "service test requires an isolated guest: " + targets[i]);
        label(root, "service.projection.phase", russian ? "Загрузка ГУ: файл отсутствует" : "HU boot identity: file missing");
        verify(persistent.isDirectory() || persistent.mkdirs(), "isolated guest can stage persistent records");
        try {
            String[] sources = {"boot", "controller", "media", "recovery-0.txt", "recovery-1.txt"};
            String[] records = new String[sources.length];
            for (int i = 0; i < sources.length; ++i) {
                records[i] = MenuInformation.readFile(new File(fixture, sources[i]), 2049).text;
                verify(records[i] != null, "stored fixture input " + sources[i]);
                write(targets[i], records[i]);
            }
            refreshService(root);
            label(root, "service.projection.phase", russian ? "Передача видео" : "Sending video");
            label(root, "service.projection.source", "CarPlay");
            label(root, "service.projection.generation", "2");
            label(root, "service.projection.blocks", "442");
            label(root, "service.projection.health", russian ? "Недавнее время изменения файла статуса"
                    : "Recent status file timestamp");

            String current = (String)MenuProcessProbe.observe(null, null).get(MenuProcessProbe.CLOCK_MS);
            verify(MenuProcessProbe.decimalUint32(current), "fixture requires the V2 helper clock");
            int end = records[1].lastIndexOf(" end=1\n");
            verify(end >= 0, "controller fixture has a complete record");
            long oldSample = (Long.parseLong(current) - 10000) & 0xFFFFFFFFL;
            write(controller, records[1].substring(0, end) + " sample_ms=" + oldSample
                    + " loop_seq=1 end=1\n");
            refreshService(root);
            label(root, "service.projection.phase", russian ? "Передача видео" : "Sending video");
            label(root, "service.projection.health", russian ? "Статус MOST: нет свежего обновления более 5 с"
                    : "MOST status: no fresh update for over 5 s");
            System.out.println("SERVICE_HMI_MONOTONIC_STALE_PASS locale=" + locale);
            write(controller, records[1]);

            long now = System.currentTimeMillis();
            if (now > 20000 && controller.setLastModified(now - 15000)) {
                long recorded = controller.lastModified();
                // QNX can report a successful utime without changing SHM metadata.
                if (recorded > 0 && now - recorded >= 10000) {
                    refreshService(root);
                    label(root, "service.projection.phase", russian ? "Передача видео" : "Sending video");
                    label(root, "service.projection.health", russian ? "Статус MOST: нет свежего обновления более 5 с" : "MOST status: no fresh update for over 5 s");
                    System.out.println("SERVICE_HMI_STALE_PASS");
                }
                verify(controller.setLastModified(System.currentTimeMillis()), "restore fixture timestamp");
                write(controller, records[1]);
            }

            int leg = records[2].indexOf(" leg=2 ");
            verify(leg >= 0, "media fixture exposes the correlated leg");
            write(media, records[2].substring(0, leg + 5) + "3" + records[2].substring(leg + 6));
            refreshService(root);
            label(root, "service.projection.phase", russian ? "Передача видео" : "Sending video");
            label(root, "service.projection.source", russian ? "Источник видео: данные другого видеосеанса" : "Video source: record belongs to another video session");
            write(boot, "1234567890123456\n");
            refreshService(root);
            label(root, "service.projection.phase", russian ? "Статус MOST: данные другой загрузки" : "MOST status: record belongs to another boot");
            write(boot, records[0]);
            write(controller, records[1].substring(0, records[1].length() - 3));
            refreshService(root);
            label(root, "service.projection.phase", russian ? "Статус MOST: запись не завершена" : "MOST status: record incomplete");
            click(root, "Back");

            click(root, MenuService.FAILURE);
            label(root, "service.failure.reason", russian ? "Потеря управления видеосеансом" : "Video session control lost");
            label(root, "service.failure.stage", russian ? "Заставка отправлена" : "Standby screen sent");
            label(root, "service.failure.boot", russian ? "Текущая загрузка" : "Current boot");
            String invalid = records[4].substring(0, records[4].length() - 2) + "1\n";
            write(laterFault, invalid);
            refreshService(root);
            label(root, "service.failure.stage", russian ? "Открытие нового видеосеанса" : "Opening a new video session");
            label(root, "service.failure.boot", russian ? "Более ранняя загрузка" : "Earlier boot");
            write(earlyFault, "broken\n");
            refreshService(root);
            label(root, "service.failure.reason", missing);
            String startup = "MST2_RECOVERY_1\nseq=00000000000000ff\ncomponent=most-recovery boot="
                    + records[0].trim() + " origin_leg=0 leg=0 origin_ms=1000 sampled_ms=1010\n"
                    + "reason=startup_spawn origin_media=0 origin_control=20 last_media=0 last_control=20\n"
                    + "stage=startup_retry tx_done=0 cleanup=0 disconnect_state=4294967295 disconnect_result=0\n";
            CRC32 startupCrc = new CRC32();
            for (int i = 0; i < startup.length(); ++i) startupCrc.update(startup.charAt(i));
            String checksum = Long.toHexString(startupCrc.getValue());
            while (checksum.length() < 8) checksum = "0" + checksum;
            write(laterFault, startup + "crc32=" + checksum + "\n");
            refreshService(root);
            label(root, "service.failure.reason", russian ? "Не запущен видеоклиент" : "Could not launch video client");
            label(root, "service.failure.stage", russian ? "Повторная попытка запуска" : "Retrying controller startup");
            label(root, "service.failure.generation", "0");
            label(root, "service.failure.boot", russian ? "Текущая загрузка" : "Current boot");
            System.out.println("SERVICE_HMI_STARTUP_FAULT_PASS locale=" + locale);
            System.out.println("SERVICE_HMI_READ_PASS locale=" + locale);
        } finally {
            for (int i = 0; i < targets.length; ++i) targets[i].delete();
        }
        click(root, "Back");
        click(root, "Back");
    }

    private static MenuSettings injectEditableDraft(final List attempts) throws Exception {
        File settings = File.createTempFile("mst2-menu-ui-settings", ".conf").getCanonicalFile();
        File marker = File.createTempFile("mst2-menu-ui-marker", ".conf").getCanonicalFile();
        File version = File.createTempFile("mst2-menu-ui-version", ".txt").getCanonicalFile();
        MenuSettings editable;
        try {
            StringBuffer data = new StringBuffer("active_video_profile=").append(TEST_AID)
                    .append("\nactive_video_profile_source=coding\nactive_video_profile_coding=")
                    .append("aid-12".equals(TEST_AID) ? "resolution_1\n" : "resolution_3\n");
            for (int section = 0; section < MenuInformation.SECTIONS.length; section++) {
                data.append('[').append(MenuInformation.SECTIONS[section]).append("]\n");
                data.append("show_street_name=true\nsafe_area_left=15\nsafe_area_right=23\n");
                data.append("safe_area_top=31\nsafe_area_bottom=44\n");
                if (section < 2) {
                    data.append("hide_app_turn_card=true\ndpi=130\n");
                } else {
                    data.append("scene=map-only\nmaneuver_layout=topAligned\nshow_speed_limit=false\n");
                }
            }
            write(settings, data.toString());
            write(marker, "schema=2\nprofile=delphi-mst2-eu-vw-p0879d-std2plus-variant-17263\n"
                    + "version=1.0.3\nfactory_variant_id=17263\n");
            MenuInformation.Snapshot snapshot = MenuInformation.read(settings, marker, version,
                    new String[] { "MST2_EU_VW_P0879D", "0879", null, null, null, null });
            verify(snapshot.settingsDocument() != null && snapshot.value("installed.profile") != null,
                    "test profile snapshot is valid: " + snapshot.diagnostic());
            allowFixtureApply = false;
            editable = new MenuSettings(snapshot, true, new MenuSettings.Runner() {
                public int run(String[] args) {
                    if (args.length == 1 && "--menu-status".equals(args[0])) return 0;
                    if (args.length == 3 && "--menu-reboot-apply".equals(args[0])) {
                        verify("1".equals(args[1]) && "fixture".equals(args[2]) && attempts.size() == 1,
                                "apply follows a durable stage and modeled CLEAN");
                        return 12;
                    }
                    verify(args.length == 3 && "--menu-configure".equals(args[0])
                            && args[1].indexOf("active_video_profile_source=coding") >= 0,
                            "the transaction receives the original bytes with any old metadata");
                    attempts.add(args[2]);
                    return 0;
                }
            }, new MenuSettings.ApplyRequest() {
                public String execute(MenuSettings.ApplyPlan plan, MenuSettings.Progress progress, long requestedAt) {
                    try {
                        verify(requestedAt > 0 && plan.stage() == 0, "save stages the draft");
                        progress.phase(MenuSettings.STOPPING);
                        long deadline = System.currentTimeMillis() + 4000;
                        while (!allowFixtureApply && System.currentTimeMillis() < deadline) Thread.sleep(10);
                        verify(allowFixtureApply, "UI fixture releases modeled CLEAN");
                        progress.phase(MenuSettings.APPLYING);
                        verify(plan.apply("fixture") == 12, "apply completes and verifies before restart");
                        progress.phase(MenuSettings.RESTARTING);
                        rebootRequests++;
                        return MenuSettings.RESTART_REQUESTED;
                    } catch (Exception failure) {
                        throw new AssertionError(failure.toString());
                    }
                }
            });
        } finally {
            settings.delete();
            marker.delete();
            version.delete();
        }
        long deadline = System.currentTimeMillis() + 2000;
        while (editable.busy() && System.currentTimeMillis() < deadline) Thread.sleep(10);
        verify(editable.canEdit("settings.active_video_profile"), "editable test snapshot passed helper probe");
        replaceRetainedDraft(editable);
        return editable;
    }

    private static void replaceRetainedDraft(MenuSettings settings) throws Exception {
        Field sessionField = MenuBootstrap.class.getDeclaredField("session");
        sessionField.setAccessible(true);
        Object session = sessionField.get(null);
        Field menuField = session.getClass().getDeclaredField("menu");
        menuField.setAccessible(true);
        Object desktop = menuField.get(session);
        Field interrupted = desktop.getClass().getDeclaredField("interruptedSettings");
        interrupted.setAccessible(true);
        interrupted.set(desktop, settings);
    }

    private static void pressEntry(ListItem entry) {
        DefaultListItemController controller = (DefaultListItemController) entry.getController();
        WidgetModel button = entry.getChild(0);
        int x = button.getAbsX() + button.get_width() / 2;
        int y = button.getAbsY() + button.get_height() / 2;
        controller.consumeTouchEvent(touch(TouchEvent.PRESS, x, y));
        controller.consumeTouchEvent(touch(TouchEvent.RELEASE, x, y));
    }

    private static TouchEvent touch(final int type, final int x, final int y) {
        return (TouchEvent) substitute(TouchEvent.class, new InvocationHandler() {
            private int currentX = x;
            private int currentY = y;

            public Object invoke(Object proxy, Method method, Object[] args) {
                if ("getX".equals(method.getName())) {
                    return new Integer(currentX);
                }
                if ("getY".equals(method.getName())) {
                    return new Integer(currentY);
                }
                if ("setCoordinates".equals(method.getName())) {
                    currentX = ((Integer) args[0]).intValue();
                    currentY = ((Integer) args[1]).intValue();
                    return null;
                }
                if ("getTimestamp".equals(method.getName())) {
                    return new Integer(1000 + type * 100);
                }
                if ("getType".equals(method.getName())) {
                    return new Integer(type);
                }
                if (method.getReturnType() == Integer.TYPE) {
                    return new Integer(0);
                }
                return null;
            }
        });
    }

    private static void setupBootstrap() throws Exception {
        Field diagnosis = ASLDiagnosisFactory.class.getDeclaredField("diagnosisApiInstance");
        diagnosis.setAccessible(true);
        diagnosis.set(null, substitute(ASLDiagnosisAPI.class, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                throw new AssertionError("manual AID menu must not request diagnosis: " + method.getName());
            }
        }));
        Field apiField = ASLSystemFactory.class.getDeclaredField("systemApiInstance");
        apiField.setAccessible(true);
        apiField.set(null, substitute(ASLSystemAPI.class, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                verify(new Integer(KeyListener.KEY_MENU).equals(args[0]), "only Menu is subscribed");
                if ("addKeyListener".equals(method.getName())) {
                    verify(keyListener == null, "one listener across timer refreshes");
                    keyListener = (KeyListener) args[1];
                    addCount++;
                } else if ("removeKeyListener".equals(method.getName())) {
                    verify(keyListener == args[1], "the registered listener is removed");
                    keyListener = null;
                    removeCount++;
                } else {
                    throw new AssertionError(method.getName());
                }
                return null;
            }
        }));
        final EventDispatcherHSM dispatcher = (EventDispatcherHSM) substitute(
                EventDispatcherHSM.class, new InvocationHandler() {
                    public Object invoke(Object proxy, Method method, Object[] args) {
                        if ("getTarget".equals(method.getName())) {
                            return aslTargetReady ? aslTarget : null;
                        }
                        verify("isQueueOverloaded".equals(method.getName()), "query original ASL readiness");
                        return Boolean.FALSE;
                    }
                });
        final GenericEvents events = (GenericEvents) substitute(GenericEvents.class, dispatcher);
        // Foundation's Proxy emitter duplicates the inherited invoke method
        // on this diamond interface. The typed fixture has one implementation.
        aslTarget = new ThreadSwitchingTarget() {
            public GenericEvents getMainObject() { return events; }
            public int getTargetId() { return 10; }
            public void setTargetId(int id) { throw new AssertionError("target identity changed"); }
            public void gotEvent(EventGeneric event) { throw new AssertionError("unhandled ASL event"); }
            public boolean isThreadChangeNecessary() { return true; }
            public void enqueue(Runnable task) { aslPending.add(task); }
            public void invoke(Runnable task) { enqueue(task); }
        };
        de.vw.mib.asl.framework.internal.framework.ServiceManager.aslThreadSwitch = aslTarget;
        final Timer timer = (Timer) substitute(Timer.class, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                verify("start".equals(method.getName()) || "stop".equals(method.getName()),
                        "the module owns only its timer");
                timerStarted = "start".equals(method.getName());
                return null;
            }
        });
        de.vw.mib.asl.framework.internal.framework.ServiceManager.timerManager =
                (TimerManager) substitute(TimerManager.class, new InvocationHandler() {
                    public Object invoke(Object proxy, Method method, Object[] args) {
                        verify("createTimer".equals(method.getName()) && args.length == 5,
                                "native timer callback contract");
                        verify(Boolean.TRUE.equals(args[2]) && args[4] == Timer.TIMER_THREAD_INVOKER,
                                "periodic callback is scheduled on the original timer thread");
                        timerCallback = (Runnable) args[3];
                        return timer;
                    }
                });
    }

    private static void tick() {
        verify(timerStarted, "timer started");
        timerCallback.run();
    }

    private static void flushAsl() {
        while (!aslPending.isEmpty()) {
            ((Runnable) aslPending.remove(0)).run();
        }
    }

    private static void openEntry(AbstractTemplateList list, ListItem entry, int index) {
        if (list instanceof FlowList) {
            clickFlow((FlowList) list, entry, index);
        } else {
            pressEntry((ListItem) entry.getHelperItemClone());
        }
    }

    private static final class FailingView extends View {
        boolean failNextChildren;

        protected void childrenChanged(WidgetModel[] previous) {
            if (failNextChildren) {
                failNextChildren = false;
                throw new IllegalStateException("injected failure after publishing child tree");
            }
            super.childrenChanged(previous);
        }
    }

    private static final class FailingGrid extends WidgetList {
        boolean failNextValidation;

        public void validateList() {
            if (failNextValidation) {
                failNextValidation = false;
                throw new IllegalStateException("injected stock lookup validation failure");
            }
            super.validateList();
        }
    }

    private static void exercise(String name, boolean flow, boolean validIcon) throws Exception {
        boolean arabic = "Fd".equals(name) && (TEST_SKIN == 4 || TEST_SKIN == 8);
        boolean russian = !arabic && (flow ? !Boolean.getBoolean("menu.test.english.flow")
                : Boolean.getBoolean("menu.test.russian.grid"));
        String language = russian ? "ru" : "en";
        locale = arabic ? "ar_SA" : russian ? "ru_RU" : "en_GB";
        pngAvailable = validIcon;
        final FailingView root = new FailingView();
        geometry(root, name, 0, 0, 800, 480);
        root.setUI(new ViewUI());
        Screen screen = new Screen();
        geometry(screen, "Screen", 0, 0, 800, 480);
        screen.init(screen);
        screen.setChildren(new WidgetModel[] {root});
        AbstractTemplateList list;
        if (flow) {
            FlowList carousel = new FlowList();
            geometry(carousel, "Fds".equals(name) ? "FlowList 2" : "FlowList", 0, 70, 800, 400);
            carousel.setUI(new FlowListUI());
            carousel.setController(new DefaultFlowListController());
            carousel.set_visibleItemCount(5);
            carousel.set_radius(420);
            list = carousel;
        } else {
            WidgetList grid = new FailingGrid();
            geometry(grid, "WidgetList", 51, 76, 708, 316);
            grid.setUI(new WidgetListUI());
            grid.setController(new DefaultWidgetListController());
            grid.set_orientation(WidgetListModel.ORIENTATION_VERTICAL_WRAP_PAGE);
            grid.set_spacingHorizontal(33);
            grid.set_spacingVertical(14);
            list = grid;
        }

        WidgetModel[] originals = new WidgetModel[flow ? 7 : 6];
        for (int i = 0; i < originals.length; i++) {
            originals[i] = stockItem(i == originals.length - 1
                    ? flow ? "ListItemSetup" : "Settings" : "Stock" + i, flow, flow && i == 2);
        }
        list.setChildren(originals);
        StockCloneFixture stockCloneFactory = new StockCloneFixture(flow);
        list.setWidgetCloneFactory(stockCloneFactory);
        WidgetModel[] menuChildren = new WidgetModel[] {list};
        root.setChildren(menuChildren);
        root.init(root);
        root.activate();
        verify(list.get_itemCount() == 6, "fixture should expose six stock entries");

        currentView = name;
        currentHandler = new TestViewHandler(root, skinImages);

        skinId = 2;
        tick();
        flush();
        verify(list.getChildren() == originals && list.getWidgetCloneFactory() == stockCloneFactory,
                "unsupported skin leaves the stock list untouched");
        skinId = TEST_SKIN;
        skinBuild = "BH29.319.114-201909261449";
        tick();
        flush();
        verify(list.getChildren() == originals && list.getWidgetCloneFactory() == stockCloneFactory,
                "unsupported skin build leaves the stock list untouched");
        skinBuild = SKIN_BUILD;
        tick();
        tick();
        verify(pending.size() == 1 && list.getChildren() == originals, "only one deferred MAIN refresh");
        flush();
        if (!validIcon) {
            verify(root.getChildren() == menuChildren && list.getChildren() == originals
                    && list.get_itemCount() == 6 && list.getWidgetCloneFactory() == stockCloneFactory,
                    "missing MOD PNG leaves the stock list intact");
            return;
        }
        WidgetModel[] attached = list.getChildren();
        ListItem entry = (ListItem) attached[originals.length];
        int index = flow ? ((FlowList) list).getAbsIndexByEnabledIndex(6) : 6;
        verify(list.get_itemCount() == 7 && list.getItemMaster(index) == entry,
                "real stock LUT resolves appended entry");
        for (int i = 0; i < originals.length; i++) {
            verify(attached[i] == originals[i], "stock widget position and identity");
        }
        ListItem clone = (ListItem) entry.getHelperItemClone();
        verify(clone != null && clone != entry && clone.getParent() == list,
                "the stock list installs a live mod clone");
        Button cloneButton = (Button) clone.getChild(0);
        Button stockButton = (Button) ((ListItem) originals[originals.length - 1]).getChild(0);
        verify(cloneButton.get_imagesBackground() == stockButton.get_imagesBackground()
                && cloneButton.get_imagesForeground() == stockButton.get_imagesForeground()
                && cloneButton.get_colorsBackground() == stockButton.get_colorsBackground()
                && cloneButton.get_colorsForeground() == stockButton.get_colorsForeground()
                && cloneButton.get_imageStateColors() == stockButton.get_imageStateColors(),
                "the live mod clone reuses the active stock button theme");
        verify(NativeModMenu.TITLE.equals(((TextArea) cloneButton.getChild(cloneButton.getChildCount() - 1))
                .get_text()), "the clone caption is initialized");
        verify((flow ? "mst2-delphi-mod-flow.png" : "mst2-delphi-mod-grid.png")
                .equals(cloneButton.get_imagesState()[1].getCurrentImage().getFileIdentifier()),
                "the active icon comes from the current skin");

        TextArea caption = (TextArea) cloneButton.getChild(cloneButton.getChildCount() - 1);
        verify("VWThesis_MIB_Regular.ttf".equals(caption.get_font().getName())
                && caption.get_font().getStyle() == 65536 && caption.get_font().getSize() == (flow ? 25 : 19)
                && caption.get_y() == (flow ? 158 : 114), "native caption font, alignment and bounded size");
        List applyAttempts = new ArrayList();
        MenuSettings editable = "Fds".equals(name) ? null : injectEditableDraft(applyAttempts);
        int rebootsBeforeOpen = rebootRequests;
        openEntry(list, entry, index);
        verify(root.getChildren() == menuChildren, "release does not mutate live dispatch tree");
        flush();
        verify(root.getChildren() != menuChildren && list.getParent() == null,
                "stock hit-test tree is replaced for the mod page");
        verify(aslPending.isEmpty(), "opening does not enqueue a diagnosis request");
        if (editable != null) {
            click(root, "settings.active_video_profile");
            label(root, "AIDInstructions", MenuCatalog.text("ui.aid_restart_instructions", language));
            click(root, "Help");
            label(root, "AIDInstructions", MenuCatalog.text("ui.aid_restart_instructions", language));
            click(root, "Back");
            click(root, "Back");
        }
        firstPageStyle(root, russian);
        scrollRoot(root);
        click(root, "Help");
        verify(hasWidget(root, "Help.settings.active_video_profile"), "inline root help is also in the help list");
        click(root, "Back");

        click(root, "hu-settings");
        label(root, "ModMenuTitle", russian ? "Головное устройство" : "Head unit");
        label(root, "ui.hu_empty", russian ? "Пока здесь ничего не готово" : "Nothing is ready here yet");
        click(root, "Back");
        click(root, "identity");
        label(root, "ModMenuTitle", russian ? "О головном устройстве" : "About the head unit");
        WidgetList identity = (WidgetList) named(root, "ModMenuRows");
        verify(identity.get_itemCount() == 10 && identity.getItemHeight(9) == 71,
                "long identification catalog has ten stock-height rows");
        scrollToEnd(root, 9);
        verifyRowSpacing(identity, "identity.hmi_version", "identity.skin_id");
        label(root, "identity.hmi_version", actualHmi != null ? actualHmi : russian ? "Нет данных" : "No data");
        label(root, "identity.skin_id", Integer.toString(TEST_SKIN));
        verifyRowSpacing(identity, "identity.skin_id", "identity.alps_part_number");
        String alpsPartNo = System.getProperty("menu.test.alps");
        label(root, "identity.alps_part_number", alpsPartNo == null
                ? (russian ? "Нет данных" : "No data") : alpsPartNo);
        for (int i = 0; i < 3 && identity.getFirstFullyVisibleIndex() > 0; i++) swipe(identity, false);
        verify(identity.getFirstFullyVisibleIndex() == 0, "long identification catalog scrolls back to the first row");
        click(root, "Back");
        click(root, "installed");
        verify(hasWidget(root, "installed.active_aid"), "the active size is visible in About");
        click(root, "Back");
        serviceExercise(root, russian);
        indicatorExercise(root, language, editable == null ? MenuInformation.read().value("settings.active_video_profile")
                : editable.get("settings.active_video_profile"), editable, applyAttempts);

        if (editable != null) {
            click(root, "projection");
            if ("aid-12".equals(TEST_AID)) {
                verify(hasWidget(root, "aa12") && hasWidget(root, "cp12") && !hasWidget(root, "aa10"),
                        "installed AID 12 opens its two editor pages");
                click(root, "aa12");
                click(root, "aa12-map");
                click(root, "aa12-insets");
                click(root, "settings.android-auto.aid-12.safe_area_left");
                click(root, "Increase.50");
                verify("65".equals(editable.get("settings.android-auto.aid-12.safe_area_left")),
                        "installed AID 12 uses the dedicated AA geometry");
                click(root, "Decrease.50");
                for (int level = 0; level < 5; level++) click(root, "Back");
                click(root, "settings.active_video_profile");
                chooseAid(root, "aid-10", language, editable);
                click(root, "Back");
                click(root, "projection");
                verify("15".equals(editable.get("settings.android-auto.aid-12.safe_area_left")),
                        "switching geometry retains restored AID 12 offsets");
                System.out.println("FIXTURE_INITIAL_AID12_GEOMETRY_PASS");
            }
            verify(hasWidget(root, "aa10") && hasWidget(root, "cp10") && !hasWidget(root, "aa12"),
                    "only pages for the selected draft AID are shown");
            click(root, "aa10");
            click(root, "aa10-maneuvers");
            click(root, "settings.android-auto.aid-10.show_street_name");
            verify("false".equals(editable.get("settings.android-auto.aid-10.show_street_name")),
                    "checkbox edits the draft");
            click(root, "Back");
            click(root, "aa10-map");
            click(root, "settings.android-auto.aid-10.dpi");
            click(root, "Increase.10");
            verify("140".equals(editable.get("settings.android-auto.aid-10.dpi")),
                    "DPI uses the requested edit step");
            label(root, "ModMenuStatus", MenuCatalog.text("status.dirty", language));
            verify(!hasWidget(root, "AIDInstructions"), "projection editor does not repeat the AID guidance");
            click(root, "Back");
            click(root, "Back");
            click(root, "Back");
            click(root, "Back");
            click(root, "projection");
            click(root, "cp10");
            click(root, "cp10-map");
            click(root, "settings.carplay.aid-10.yandex_preset");
            verify("490".equals(editable.get("settings.carplay.aid-10.safe_area_left")),
                    "CarPlay AID 10.25 toggle stages the Yandex insets");
            click(root, "cp10-insets");
            verify(!((Button) named(root, "settings.carplay.aid-10.safe_area_left")).is_enabled(),
                    "individual offsets are disabled while the preset is active");
            click(root, "Back");
            click(root, "settings.carplay.aid-10.yandex_preset");
            verify("15".equals(editable.get("settings.carplay.aid-10.safe_area_left")),
                    "disabling the draft preset restores the previous inset");
            click(root, "Back");
            click(root, "Back");
            click(root, "Back");
            click(root, "settings.active_video_profile");
            chooseAid(root, "aid-12", language, editable);
            click(root, "Back");
            click(root, "projection");
            verify(hasWidget(root, "aa12") && hasWidget(root, "cp12") && !hasWidget(root, "cp10"),
                    "choosing a different AID changes the projection pages only");
            click(root, "cp12");
            click(root, "cp12-map");
            click(root, "settings.carplay.aid-12.scene");
            click(root, "Choice.app-ui");
            verify("app-ui".equals(editable.get("settings.carplay.aid-12.scene"))
                    && "140".equals(editable.get("settings.android-auto.aid-10.dpi")),
                    "choice stages the value while preserving edits for the other AID");
            keyListener.onPressed(KeyListener.KEY_MENU);
            flush();
            label(root, "ModMenuTitle", MenuCatalog.text("ui.unsaved", language));
            label(root, "ModMenuStatus", MenuCatalog.text("status.dirty", language));
            verify(hasWidget(root, "AIDInstructions") == !"aid-12".equals(TEST_AID),
                    "exit confirmation shows shutdown guidance only for an AID change");
            click(root, "KeepEditing");
            verify(hasWidget(root, "Choice.app-ui"), "continue editing returns to the previous screen");
            keyListener.onPressed(KeyListener.KEY_MENU);
            flush();
            click(root, "DiscardAndClose");
            verify(root.getChildren() == menuChildren && !editable.isDirty(),
                    "discard restores the native launcher and clears the draft");
            verify(applyAttempts.size() == 0, "discard never invokes a transaction");
            replaceRetainedDraft(editable);
            openEntry(list, entry, index);
            flush();
            String nextBoot = "aid-12".equals(TEST_AID) ? "aid-10" : "aid-12";
            click(root, "settings.active_video_profile");
            chooseAid(root, nextBoot, language, editable);
            click(root, "Back");
            dragThumb(root, true);
            clickFooter(root, "Discard");
            verify(!editable.isDirty() && applyAttempts.isEmpty(), "fixed Discard works at the end of the list");
            verify(!hasWidget(root, "ModMenuStatus") && !hasWidget(root, "AIDInstructions"),
                    "discard removes the unsaved AID state and its guidance");
            dragThumb(root, false);
            click(root, "settings.active_video_profile");
            chooseAid(root, nextBoot, language, editable);
            click(root, "Back");
            dragThumb(root, true);
            label(root, "AIDInstructions", MenuCatalog.text("ui.aid_restart_instructions", language));
            clickFooter(root, "Save");
            long deadline = System.currentTimeMillis() + 2000;
            while (!MenuSettings.STOPPING.equals(editable.applyState()) && System.currentTimeMillis() < deadline) {
                Thread.sleep(10);
            }
            tick();
            flush();
            label(root, "ModMenuStatus", MenuCatalog.text("ui.stopping_projection", language));
            verify(!((Button) named(root, "Save")).is_enabled()
                    && !((Button) named(root, "Discard")).is_enabled()
                    && !editable.canEdit("settings.active_video_profile") && rebootRequests == rebootsBeforeOpen,
                    "staged draft locks edits and never requests restart before apply");
            allowFixtureApply = true;
            deadline = System.currentTimeMillis() + 2000;
            while (editable.busy() && System.currentTimeMillis() < deadline) Thread.sleep(10);
            verify(rebootRequests == rebootsBeforeOpen + 1, "one restart after verified AID apply");
            tick();
            flush();
            verify(applyAttempts.size() == 1 && ((String) applyAttempts.get(0)).startsWith(
                    "active_video_profile=" + nextBoot + "\n\n"),
                    "one validated manually selected AID goes to the transaction adapter");
            label(root, "ModMenuStatus", MenuCatalog.text("ui.reboot_requested", language));
            label(root, "AIDInstructions", MenuCatalog.text("ui.aid_after_restart", language));
            verify(!((Button) named(root, "Save")).is_enabled(), "saved state blocks repeated apply");
            click(root, "Back");
            openEntry(list, entry, index);
            flush();
            label(root, "ModMenuStatus", MenuCatalog.text("ui.reboot_requested", language));
            label(root, "AIDInstructions", MenuCatalog.text("ui.aid_after_restart", language));
            click(root, "Back");
            verify(rebootRequests == rebootsBeforeOpen + 1 && aslPending.isEmpty(),
                    "reopening after save queues no diagnosis or additional restart");
            replaceRetainedDraft(null);
            openEntry(list, entry, index);
            flush();
        } else {
            click(root, "projection");
            String installed = MenuInformation.read().value("settings.active_video_profile");
            if ("aid-10".equals(installed) || "aid-12".equals(installed)) {
                verify(hasWidget(root, "aid-10".equals(installed) ? "aa10" : "aa12"), "active AA page");
            } else {
                verify(!hasWidget(root, "aa10") && !hasWidget(root, "aa12")
                        && !hasWidget(root, "cp10") && !hasWidget(root, "cp12")
                        && hasWidget(root, "ui.no_data"), "unknown AID hides both sizes");
            }
        }

        keyListener.onReleased(KeyListener.KEY_MENU);
        keyListener.onPressed(KeyListener.KEY_NAVIGATION);
        flush();
        verify(root.getChildren() != menuChildren, "release and other hardkeys have no mod callback");
        root.failNextChildren = !flow;
        keyListener.onPressed(KeyListener.KEY_MENU);
        verify(root.getChildren() != menuChildren, "Menu callback queues restoration");
        flush();
        if (!flow) {
            verify(root.getChildren() == menuChildren && list.getParent() == null,
                    "failed notification published stock children without restoring their parent");
            tick();
            flush();
        }
        verify(root.getChildren() == menuChildren && list.getChildren() == attached && list.getParent() == root,
                "physical Menu listener restores original menu mode and parents");

        openEntry(list, entry, index);
        flush();
        WidgetList oldRows = (WidgetList) named(root, "ModMenuRows");
        Scrollbar oldBar = (Scrollbar) named(root, "ModMenuScrollbar");
        Button oldButton = (Button) named(root, "projection");
        click(root, "Back");
        verify(root.getChildren() == menuChildren, "visible Back restores the menu");
        verify(oldRows.getParent() == null && oldBar.getParent() == null
                && oldBar.get_adjustableWidgetRef() == null, "retired page unlinks scrollbar and list");
        press(oldButton);
        verify(pending.isEmpty(), "retired row listener cannot enqueue a selection");
        openEntry(list, entry, index);
        flush();
        if ("Fds".equals(name)) {
            root.failNextChildren = true;
            click(root, "identity");
        } else {
            if (!flow) {
                ((FailingGrid) list).failNextValidation = true;
            }
            root.onLeave();
            currentView = "NavigationMock";
            currentHandler = null;
            tick();
            flush();
        }
        verify(root.getChildren() == menuChildren && list.getChildren() == originals
                && list.get_itemCount() == 6 && list.getWidgetCloneFactory() == stockCloneFactory
                && clone.getParent() == null && entry.getItemClones().isEmpty(),
                "view leave restores original list and retires its mod clones");
        ((DefaultListItemController) clone.getController()).fire_buttonReleased();
        verify(pending.isEmpty(), "retired listener cannot enqueue an action");
        currentView = "NavigationMock";
        currentHandler = null;
        tick();
        flush();
    }

    private static void clickFlow(FlowList flow, ListItem entry, int absoluteIndex) {
        flow.disableAnimations();
        flow.set_absSelectedIndex(absoluteIndex);
        flow.enableAnimations();
        verify(flow.get_selectedIndex() == 6 && flow.get_absSelectedIndex() == absoluteIndex,
                "selected index counts enabled cards separately from absolute index");
        int selectedPosition = flow.getVisIndex(absoluteIndex);
        verify(selectedPosition >= 0, "selected card belongs to the native viewport");

        // Supply the coordinates that stock FlowListUI.paintFlowListItem assigns
        // at render time. The host test has no graphics context.
        for (int position = 0; position < flow.getVisibleItemCount(); position++) {
            ListItemModel item = flow.getItem(flow.getRealIndex(position));
            item.set_x(flow.getItemX(position) - item.get_width() / 2);
            item.set_y(flow.getItemY(position) - item.get_height() / 2);
            item.set_z(flow.getItemZ(position) >> 6);
            item.set_rotationY(flow.getItemRotation(position));
        }
        verify(flow.getItem(absoluteIndex) == entry, "selected card is the native entry");
        int x = flow.getAbsX() + flow.getItemX(selectedPosition);
        int y = flow.getAbsY() + flow.getItemY(selectedPosition) - 45;
        DefaultFlowListController controller = (DefaultFlowListController) flow.getController();
        Button model = (Button) entry.getChild(0);
        controller.consumeTouchEvent(touch(TouchEvent.PRESS, x, y));
        verify(model.isPressed(), "stock carousel press reaches the selected button");
        TouchEvent click = touch(TouchEvent.CLICK, x, y);
        controller.consumeTouchEvent(click);
        float distance = entry.getProjectionDistance();
        System.out.println("FLOW_TAP absolute=" + absoluteIndex + " enabled="
                + flow.get_selectedIndex() + " projectionDistance=" + distance
                + " press=" + x + "," + y + " click=" + click.getX() + "," + click.getY());
        verify(pending.size() == 1 && model.isAbsPointInside(click.getX(), click.getY()),
                "stock carousel click releases the selected button");
        verify(distance != 0.0f && !Float.isInfinite(distance) && !Float.isNaN(distance),
                "selected card has a finite perspective distance");
    }

    private static String currentView;
    private static ViewHandler currentHandler;

    private static void verifyProjectionRows(String profile, String aaPage, String cpPage) {
        ArrayList matched = new ArrayList();
        ArrayList labels = new ArrayList();
        for (int i = 0; i < MenuCatalog.ITEMS.length; i++) {
            String[] item = MenuCatalog.ITEMS[i];
            if ("projection".equals(item[0]) && MenuCatalog.visible(item, profile)) {
                matched.add(item[3]);
                labels.add(MenuCatalog.text(item[1], "ru"));
            }
        }
        if (aaPage == null) {
            verify(matched.equals(Arrays.asList(new String[] { "ui.no_data", "media" })),
                    "unknown AID has an explanatory row and the shared Media page");
        } else {
            verify(matched.equals(Arrays.asList(new String[] { aaPage, cpPage, "media" })),
                    "installed AID shows its two app pages and shared Media");
            verify(labels.equals(Arrays.asList(new String[] { "Android Auto", "CarPlay", "Медиа" })),
                    "app rows have no redundant size");
        }
    }

    public static void main(String[] args) throws Exception {
        verify(TEST_SKIN == 1 || TEST_SKIN == 4 || TEST_SKIN == 5 || TEST_SKIN == 6 || TEST_SKIN == 8,
                "provide original images.res and CommonClasses for skin 1, 4, 5, 6 or 8");
        System.setProperty("de.vw.mib.widgets.dirtyregions", "true");
        iconDirectory = new File(args[1]);
        CioDictionary dictionary = installServices();
        de.vw.mib.hmi.internal.ServiceManagerCommon.loggerFactory = ServiceManager.loggerFactory;
        skinImages = loadSkinImages(new File(args[0]));
        DesktopManagerImpl desktopService = new DesktopManagerImpl(ServiceManager.loggerFactory) {
            public String getCurrentViewName() { return currentView; }
            public ViewHandler getCurrentViewHandler() { return currentHandler; }
        };
        addService("de.vw.mib.desktop.DesktopManager", desktopService);

        Set keys = new HashSet();
        for (int i = 0; i < MenuCatalog.ITEMS.length; i++) {
            String[] row = MenuCatalog.ITEMS[i];
            if (!MenuService.detailPage(row[0]) && ("value".equals(row[2]) || "toggle".equals(row[2])
                    || "choice".equals(row[2]) || "number".equals(row[2]))) {
                keys.add(row[3]);
            }
        }
        Set expectedKeys = new HashSet(Arrays.asList(MenuInformation.keys()));
        expectedKeys.add("settings.carplay.aid-10.yandex_preset");
        verify(keys.equals(expectedKeys), "catalog exposes the real provider fields and the derived CarPlay preset");
        verify("en".equals(MenuCatalog.language("fr_FR")), "other UI languages fall back to English");
        verifyProjectionRows("aid-10", "aa10", "cp10");
        verifyProjectionRows("aid-12", "aa12", "cp12");
        verifyProjectionRows(null, null, null);
        verifyProjectionRows("auto", null, null);

        setupBootstrap();
        MenuBootstrap.start();
        MenuBootstrap.start();
        verify(timerStarted && pending.isEmpty() && aslPending.isEmpty(),
                "entry point schedules only the OEM timer");
        tick();
        verify(pending.isEmpty() && aslPending.isEmpty(), "unavailable configuration leaves menu dormant");
        if (args.length == 3 && "installed".equals(args[2])) {
            actualHmi = "H29.319.115-201909261449";
            verify(MenuInformation.enabled(), "fixture contains valid installed marker");
        } else {
            // Host has no production /extbin mount. After checking the real disabled
            // path substitute eligibility. Information still uses the real provider.
            Field field = MenuBootstrap.class.getDeclaredField("session");
            field.setAccessible(true);
            Object session = field.get(null);
            Field gate = session.getClass().getDeclaredField("gateChecked");
            gate.setAccessible(true);
            gate.setBoolean(session, true);
        }

        tick();
        verify(aslPending.isEmpty(), "ASL registration waits for the real published target");
        aslTargetReady = true;
        tick();
        tick();
        verify(aslPending.size() == 1 && pending.isEmpty(),
                "only one pending ASL listener registration");
        flushAsl();
        verify(addCount == 1 && keyListener != null, "native key listener registered");
        exercise("Sgm", false, true);
        exercise("Fd", true, true);
        exercise("Fds", true, true);
        exercise("Sgm", false, false);
        verify(dictionary.getCioIntents(INTENT_CLASS).length == 1, "shared native action");

        tick();
        MenuBootstrap.shutdown();
        verify(!timerStarted, "shutdown stops only the mod timer");
        flushAsl();
        flush();
        verify(removeCount == 1 && keyListener == null, "shutdown removes Menu listener");
        Object[] remaining = dictionary.getCioIntents(INTENT_CLASS);
        verify(remaining == null || remaining.length == 0, "shutdown retires native action");
        verify(repaintRequests > 0, "real widget repaint entry points ran");
        System.out.println("PASS MU0879 skin " + TEST_SKIN
                + " native Grid/Fd/Fds, native launcher theme, draft editors, Menu lifecycle");
    }
}
