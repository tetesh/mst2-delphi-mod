#include "projection_settings.h"

int main(int argc, char **argv)
{
    struct projection_settings settings;
    char text[PROJECTION_SETTINGS_SERIALIZED_SIZE];
    int length;

    projection_settings_defaults(&settings);
    settings.active_video_profile = 2;
    if (argc > 1 && !strcmp(argv[1], "coding")) {
        settings.video_source = PROJECTION_VIDEO_CODING;
        settings.video_coding = PROJECTION_VIDEO_RESOLUTION_1;
    }
    settings.aa10.show_street_name = 0;
    settings.aa12.hide_app_turn_card = 0;
    settings.aa12.dpi = 142;
    settings.carplay10.scene = PROJECTION_CARPLAY_MAP_ONLY_LEGACY;
    settings.carplay10.maneuver_layout = PROJECTION_CARPLAY_AUTO;
    settings.carplay12.scene = PROJECTION_CARPLAY_APP_UI;
    settings.carplay12.maneuver_layout = PROJECTION_CARPLAY_LEFT_ALIGNED;
    settings.carplay12.show_speed_limit = 1;

    length = projection_settings_serialize(&settings, text, sizeof(text));
    if (length < 0)
        return 1;
    return fwrite(text, 1, (size_t)length, stdout) != (size_t)length;
}
