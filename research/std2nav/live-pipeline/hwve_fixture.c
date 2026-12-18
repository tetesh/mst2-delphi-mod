/* QNX only. Replace the unavailable vehicle encoder with software encoding
 * of the actual decoded frame. There is no canned output or packet replay. */
#include "hwve.h"
#include <stdlib.h>
#include <string.h>
#include <x264.h>

struct hwve {
    x264_t *encoder;
    uint32_t frame;
    unsigned char output[262144];
};

int hwve_create(struct hwve **out, const struct hwve_config *config)
{
    if (!out || !config || config->image_width != 1010 || config->image_height != 376 ||
        config->fps_milli != 25000)
        return -1;

    x264_param_t params;
    if (x264_param_default_preset(&params, "ultrafast", "zerolatency") < 0)
        return -1;
    params.cpu = 0;
    params.i_threads = 1;
    params.i_csp = X264_CSP_I420;
    params.i_width = config->image_width;
    params.i_height = config->image_height;
    params.i_fps_num = config->fps_milli / 1000;
    params.i_fps_den = 1;
    params.i_keyint_max = 1;
    params.i_level_idc = 31;
    params.b_repeat_headers = 1;
    params.b_annexb = 1;
    params.i_log_level = X264_LOG_ERROR;
    params.rc.i_rc_method = X264_RC_CQP;
    params.rc.i_qp_constant = 21;
    if (x264_param_apply_profile(&params, "baseline") < 0)
        return -1;

    struct hwve *fixture = calloc(1, sizeof *fixture);
    if (!fixture)
        return -1;
    fixture->encoder = x264_encoder_open(&params);
    if (!fixture->encoder) {
        free(fixture);
        return -1;
    }
    *out = fixture;
    return 0;
}

int hwve_encode(struct hwve *fixture,
                const unsigned char *y, size_t stride_y,
                const unsigned char *u, size_t stride_u,
                const unsigned char *v, size_t stride_v, struct hwve_packet *output)
{
    *output = (struct hwve_packet){0};
    x264_picture_t picture, result;
    x264_picture_init(&picture);
    picture.img.i_csp = X264_CSP_I420;
    picture.img.i_plane = 3;
    picture.img.plane[0] = (unsigned char *)y;
    picture.img.plane[1] = (unsigned char *)u;
    picture.img.plane[2] = (unsigned char *)v;
    picture.img.i_stride[0] = stride_y;
    picture.img.i_stride[1] = stride_u;
    picture.img.i_stride[2] = stride_v;
    picture.i_pts = fixture->frame;
    x264_nal_t *packets;
    int count;
    int bytes = x264_encoder_encode(fixture->encoder, &packets, &count, &picture, &result);
    if (bytes <= 0 || (size_t)bytes > sizeof fixture->output || !count || !result.b_keyframe)
        return -1;

    size_t written = 0;
    for (int i = 0; i < count; ++i) {
        size_t length = packets[i].i_payload;
        if (length > (size_t)bytes - written)
            return -1;
        memcpy(fixture->output + written, packets[i].p_payload, length);
        written += length;
    }
    if (written != (size_t)bytes)
        return -1;

    *output = (struct hwve_packet){fixture->output, written, fixture->frame++};
    return 0;
}

int hwve_close(struct hwve *fixture)
{
    x264_encoder_close(fixture->encoder);
    free(fixture);
    return 0;
}
