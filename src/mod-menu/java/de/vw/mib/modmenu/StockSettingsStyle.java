package de.vw.mib.modmenu;

import de.vw.mib.animation.animations.KeyframeAnimation;
import de.vw.mib.animation.easing.EasingParams;
import de.vw.mib.graphics.Color;
import de.vw.mib.graphics.Gradient;
import de.vw.mib.graphics.Insets;
import de.vw.mib.graphics.font.FontAttribs;
import de.vw.mib.graphics.image.Image;
import de.vw.mib.graphics.image.ScaleImage;
import de.vw.mib.skin.SkinAnimationPool;
import de.vw.mib.skin.SkinImagePool;
import de.vw.mib.view.internal.AbstractViewHandler;
import de.vw.mib.view.internal.ViewHandlerServices;
import de.vw.mib.viewmanager.internal.ViewHandler;
import de.vw.mib.widgets.Button;
import de.vw.mib.widgets.Scrollbar;
import de.vw.mib.widgets.WidgetList;
import de.vw.mib.widgets.StaticImage;
import de.vw.mib.widgets.controller.DefaultScrollbarController;
import de.vw.mib.widgets.models.AbstractButtonModel;
import de.vw.mib.widgets.models.AbstractSliderModel;
import de.vw.mib.widgets.models.ScrollbarModel;
import de.vw.mib.widgets.models.TextAreaModel;
import de.vw.mib.widgets.models.WidgetModel;
import de.vw.mib.widgets.ui.ScrollbarUI;
import de.vw.mib.widgets.ui.StaticImageUI;
import java.lang.reflect.Field;

/** Widget resources used by the H29.319.115 System Settings views. */
final class StockSettingsStyle {
    // Ssm_6301 and Ssd_35BF define 71 px hitboxes with a -3 px vertical list spacing.
    static final int ROW_HEIGHT = 71;
    static final int ROW_SPACING = -3;
    // The System Settings row texture leaves an eight-pixel gap at the 68 px pitch.
    static final int ROW_PANEL_TOP = 5;
    static final int ROW_PANEL_HEIGHT = 60;
    static final int SCROLLBAR_WIDTH = 32;
    private static final int TRACK_WIDTH = 9;
    private static final int MIN_THUMB = 50;
    private static final int SETTINGS_LIST_EASING = 79;
    private static final int TRACK_IMAGES = 47;
    private static final int THUMB_IMAGES = 48;
    static final int SETTINGS_BACKGROUND = 28;
    static final int ROW_BACKGROUND = 109;
    static final int BACK_BACKGROUND = 126;

    final SkinResources resources;
    private final SkinImagePool images;
    final EasingParams[] listEasing;
    private final FontAttribs titleFont;
    private final FontAttribs rowFont;
    private final Color[] rowColors;
    private final Color[] backColors;
    private final Color[] scrollColors;
    private final Color[] noGradientColors;
    private final Gradient noGradient;
    private final Color transparent;
    private final Color frameTint;
    private final Color headlineText;

    static StockSettingsStyle from(ViewHandler handler, SkinResources resources) throws Exception {
        Field services = AbstractViewHandler.class.getDeclaredField("services");
        services.setAccessible(true);
        ViewHandlerServices current = (ViewHandlerServices) services.get(handler);
        ClassLoader loader = handler.getClass().getClassLoader();
        Class pool = loader.loadClass("generated.de.vw.mib.view.internal.SkinLiteralPool");
        return new StockSettingsStyle(current.getSkinImagePool(), current.getSkinAnimationPool(), pool, resources);
    }

    private StockSettingsStyle(SkinImagePool images, SkinAnimationPool animations, Class literals,
            SkinResources resources)
            throws Exception {
        if (images == null) {
            throw new IllegalStateException("missing current skin image pool");
        }
        this.resources = resources;
        this.images = images;
        listEasing = animations == null ? null : animations.getEasingParamsArray(SETTINGS_LIST_EASING);
        int[] requiredImages = {SETTINGS_BACKGROUND, resources.listFrame,
                resources.scrollTrack, resources.scrollThumb, resources.infoPanel};
        for (int i = 0; i < requiredImages.length; i++) {
            int id = requiredImages[i];
            requireImage(images.getImage(id), id);
        }
        int[] requiredArrays = {ROW_BACKGROUND, BACK_BACKGROUND, resources.backIcon};
        for (int i = 0; i < requiredArrays.length; i++) {
            int id = requiredArrays[i];
            Image[] states = images.getImageArray(id);
            if (states == null || states.length != AbstractButtonModel.VISUAL_STATE_COUNT) {
                throw new IllegalStateException(new StringBuffer("invalid skin image array=").append(id).toString());
            }
            for (int j = 0; j < states.length; j++) {
                requireImage(states[j], id);
            }
        }
        titleFont = (FontAttribs) literal(literals, "FONT_ATTRIBS_", resources.titleFont);
        rowFont = (FontAttribs) literal(literals, "FONT_ATTRIBS_", resources.rowFont);
        rowColors = (Color[]) literals.getField("COLOR__ARRAY1_12").get(null);
        backColors = (Color[]) literals.getField("COLOR__ARRAY1_17").get(null);
        scrollColors = (Color[]) literal(literals, "COLOR__ARRAY1_", resources.scrollColors);
        noGradientColors = (Color[]) literal(literals, "COLOR__ARRAY1_", resources.noGradientColors);
        noGradient = (Gradient) literals.getField("GRADIENT_0").get(null);
        transparent = (Color) literal(literals, "COLOR_", resources.transparent);
        frameTint = (Color) literals.getField("COLOR_19").get(null);
        headlineText = (Color) literals.getField("COLOR_0").get(null);
        if (titleFont == null || rowFont == null || noGradient == null || noGradientColors == null
                || transparent == null || frameTint == null || headlineText == null) {
            throw new IllegalStateException("missing settings font, gradient or color");
        }
        requireColors(rowColors);
        requireColors(backColors);
        requireColors(scrollColors);
    }

    private static Object literal(Class pool, String prefix, int index) throws Exception {
        return pool.getField(new StringBuffer(prefix).append(index).toString()).get(null);
    }

    private static void requireImage(Image image, int id) {
        ScaleImage day = image == null ? null : image.getDayImage();
        ScaleImage night = image == null ? null : image.getNightImage();
        if (day == null || night == null || day.getImageId() == ScaleImage.INVALID_IMAGE_ID
                || night.getImageId() == ScaleImage.INVALID_IMAGE_ID) {
            throw new IllegalStateException(new StringBuffer("missing skin image=").append(id).toString());
        }
    }

    private static void requireColors(Color[] colors) {
        if (colors == null || colors.length != AbstractButtonModel.VISUAL_STATE_COUNT) {
            throw new IllegalStateException("invalid settings state colors");
        }
        for (int i = 0; i < colors.length; i++) {
            if (colors[i] == null) {
                throw new IllegalStateException("missing settings state color");
            }
        }
    }

    FontAttribs font(boolean headline) {
        return headline ? titleFont : rowFont;
    }

    Color headlineText() {
        return headlineText;
    }

    Color rowText() {
        return rowColors[AbstractButtonModel.VISUAL_STATE_ENABLED_INTERACTIVE_ACTIVATED_DESELECTED_RELEASED];
    }

    StaticImage image(String name, int id, int x, int y, int width, int height) {
        StaticImage image = new StaticImage();
        Image texture = id >= 0 ? images.getImage(id) : null;
        boolean frame = id == resources.listFrame;
        Color tint = frame ? frameTint : transparent;
        image.init(true, 255, true, transparent, 0, tint, frame,
                new EasingParams[0], true, transparent, 0, false, noGradient, noGradientColors,
                height, texture, true, name, 0, new Insets(), true, width, x, y);
        image.setUI(new StaticImageUI());
        return image;
    }

    void button(Button button, StaticImage background, StaticImage icon, TextAreaModel[] labels) {
        button.set_imageBackgroundRef(background);
        button.set_imagesBackground(images.getImageArray(icon != null
                ? BACK_BACKGROUND : ROW_BACKGROUND));
        if (icon != null) {
            icon.set_colorEnabled(true);
            button.set_imageStateRef(icon);
            button.set_imagesState(images.getImageArray(resources.backIcon));
            button.set_imageStateColors(backColors);
        }
        if (labels.length != 0) {
            button.set_textAreaRefs(labels);
            button.set_textColors(rowColors);
        }
    }

    static Scrollbar scrollbar(StockSettingsStyle style, WidgetList list, int x, int y, int height) {
        StaticImage track;
        StaticImage thumb;
        Image[] trackImages;
        Image[] thumbImages;
        Color[] neutral;
        Color[] thumbColors;
        if (style != null) {
            track = style.image("ScrollbarTrack", style.resources.scrollTrack, 0, 0, TRACK_WIDTH, height);
            thumb = style.image("ScrollbarThumb", style.resources.scrollThumb, 0, 0, TRACK_WIDTH, MIN_THUMB);
            trackImages = style.images.getImageArray(TRACK_IMAGES);
            thumbImages = style.images.getImageArray(THUMB_IMAGES);
            neutral = style.noGradientColors;
            thumbColors = style.scrollColors;
        } else {
            // HMI120 keeps its own launcher resources. Draw the same OEM control with plain fills.
            track = scrollbarFill("ScrollbarTrack", TRACK_WIDTH, height, new Color(0xff6a7179));
            thumb = scrollbarFill("ScrollbarThumb", TRACK_WIDTH, MIN_THUMB, new Color(0xff91add3));
            trackImages = new Image[AbstractButtonModel.VISUAL_STATE_COUNT];
            thumbImages = new Image[AbstractButtonModel.VISUAL_STATE_COUNT];
            neutral = new Color[AbstractButtonModel.VISUAL_STATE_COUNT];
            for (int i = 0; i < neutral.length; i++) neutral[i] = new Color(0);
            thumbColors = neutral;
        }
        Scrollbar bar = new Scrollbar() {
            public void deInit() {
                if (isPressed()) ((DefaultScrollbarController) getController()).fire_release();
                set_adjustableWidgetRef(null);
                super.deInit();
            }
        };
        EasingParams[] easing = new EasingParams[0];
        bar.init(false, list, 255, null, false, true, neutral, neutral, thumbColors, easing, easing,
                true, neutral, height, track, null, trackImages, thumb, new Image[0], thumbImages,
                true, true, new KeyframeAnimation[0], false, null, MIN_THUMB, "ModMenuScrollbar",
                AbstractSliderModel.ORIENTATION_VERTICAL_TOP, 0, 0, 0, 255, null, 0, false,
                200, false, 200, 6, 0, 0, ScrollbarModel.VISIBILITYMODE_AUTO_ALL,
                new Insets(), 0, 0, 0, 3, true, SCROLLBAR_WIDTH, true, x, y);
        bar.setChildren(new WidgetModel[] {track, thumb});
        bar.setUI(new ScrollbarUI());
        bar.setController(new DefaultScrollbarController());
        return bar;
    }

    private static StaticImage scrollbarFill(String name, int width, int height, Color color) {
        Color transparent = new Color(0);
        StaticImage image = new StaticImage();
        image.init(true, 255, true, color, 0, transparent, false, new EasingParams[0], true,
                transparent, 0, false, null, new Color[0], height, null, true, name, 0, new Insets(),
                true, width, 0, 0);
        image.setUI(new StaticImageUI());
        return image;
    }
}
