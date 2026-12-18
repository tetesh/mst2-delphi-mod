#ifndef AID_WIDGET_DATA_H
#define AID_WIDGET_DATA_H

#include <stdint.h>

enum { AID_WIDGET_TEXT_MAX = 512, AID_WIDGET_COVER = 96 };
enum { AID_WIDGET_PANEL_WIDTH = 192, AID_WIDGET_PANEL_HEIGHT = 298 };

struct aid_widget_route {
    int active;
    int event;
    int side;
    int distance_m;
    int number;
    char road[AID_WIDGET_TEXT_MAX + 1];
};

struct aid_widget_media {
    int track_present;
    int playing;
    int has_cover;
    char title[AID_WIDGET_TEXT_MAX + 1];
    char artist[AID_WIDGET_TEXT_MAX + 1];
    uint8_t cover[AID_WIDGET_COVER * AID_WIDGET_COVER * 3];
};

struct aid_widget_panels {
    uint8_t y[2][AID_WIDGET_PANEL_HEIGHT][AID_WIDGET_PANEL_WIDTH];
    uint8_t uv[2][AID_WIDGET_PANEL_HEIGHT / 2][AID_WIDGET_PANEL_WIDTH];
};

#endif
