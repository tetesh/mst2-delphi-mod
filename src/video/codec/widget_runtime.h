#ifndef AID_WIDGET_RUNTIME_H
#define AID_WIDGET_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

struct aid_widget_runtime;

struct aid_widget_runtime *aid_widget_runtime_create(uint64_t boot);
void aid_widget_runtime_destroy(struct aid_widget_runtime *widgets);
void aid_widget_runtime_generation(struct aid_widget_runtime *widgets, uint32_t generation);
void aid_widget_runtime_blit(struct aid_widget_runtime *widgets, uint8_t *nv12, size_t stride,
                             uint32_t generation);

#endif
