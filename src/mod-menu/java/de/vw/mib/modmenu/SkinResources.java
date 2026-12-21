package de.vw.mib.modmenu;

/** System Settings resource bindings from the MU0879 H29.319.115 skin tables. */
final class SkinResources {
    // Skin 4 shares the standard bindings with skin 1, with its own Back icon array.
    private static final SkinResources STANDARD =
            new SkinResources(124, 240, 242, 275, 594, 23, 22, 30, 31, 14);
    private static final SkinResources STANDARD_ARABIC =
            new SkinResources(124, 240, 242, 275, 593, 23, 22, 30, 31, 14);
    private static final SkinResources STANDARD_8 =
            new SkinResources(123, 239, 241, 274, 593, 19, 18, 28, 30, 15);

    final int listFrame;
    final int scrollTrack;
    final int scrollThumb;
    final int infoPanel;
    final int backIcon;
    final int titleFont;
    final int rowFont;
    final int scrollColors;
    final int noGradientColors;
    final int transparent;

    private SkinResources(int listFrame, int scrollTrack, int scrollThumb, int infoPanel,
            int backIcon, int titleFont, int rowFont, int scrollColors, int noGradientColors,
            int transparent) {
        this.listFrame = listFrame;
        this.scrollTrack = scrollTrack;
        this.scrollThumb = scrollThumb;
        this.infoPanel = infoPanel;
        this.backIcon = backIcon;
        this.titleFont = titleFont;
        this.rowFont = rowFont;
        this.scrollColors = scrollColors;
        this.noGradientColors = noGradientColors;
        this.transparent = transparent;
    }

    static SkinResources forId(int skinId) {
        switch (skinId) {
            case 1:
                return STANDARD;
            case 4:
                return STANDARD_ARABIC;
            case 5:
            case 6:
            case 8:
                return STANDARD_8;
            default:
                return null;
        }
    }
}
