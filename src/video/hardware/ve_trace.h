#ifndef VE_TRACE_H
#define VE_TRACE_H

#include <stdint.h>
#include <stdio.h>

int ve_now_ms(void *context, uint64_t *now);
int64_t ve_elapsed_ms(uint64_t started);
#if HWVE_WORKER_DIAGNOSTICS
uint64_t ve_now_ns(void);
#endif
void ve_trace(FILE *log, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

#endif
