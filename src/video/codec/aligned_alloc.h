#ifndef SPIKE_ALIGNED_ALLOC_H
#define SPIKE_ALIGNED_ALLOC_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SPIKE_ALIGN 64u

struct aligned_head {
    void *base;
    size_t size;
};

static void *spike_malloc(size_t size)
{
    const size_t extra = sizeof(struct aligned_head) + SPIKE_ALIGN - 1;
    if (size > SIZE_MAX - extra)
        return NULL;

    unsigned char *base = malloc(size + extra);
    if (!base)
        return NULL;

    const uintptr_t raw = (uintptr_t)(base + sizeof(struct aligned_head));
    const size_t skip = ((uintptr_t)0 - raw) & (SPIKE_ALIGN - 1);
    unsigned char *ptr = base + sizeof(struct aligned_head) + skip;
    struct aligned_head *head = (void *)(ptr - sizeof(*head));
    head->base = base;
    head->size = size;
    return ptr;
}

static void spike_free(void *ptr)
{
    if (ptr) {
        struct aligned_head *head = (void *)((unsigned char *)ptr - sizeof(*head));
        free(head->base);
    }
}

static void *spike_realloc(void *ptr, size_t size)
{
    void *next = spike_malloc(size);
    if (!next || !ptr)
        return next;

    const struct aligned_head *head = (const void *)((unsigned char *)ptr - sizeof(*head));
    memcpy(next, ptr, head->size < size ? head->size : size);
    spike_free(ptr);
    return next;
}

#endif
