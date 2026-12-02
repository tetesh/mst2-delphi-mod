#ifndef AA_REGISTRY_SNAPSHOT_H
#define AA_REGISTRY_SNAPSHOT_H
#include <stdint.h>
struct registry_snapshot {
    uint32_t begin, end, count, matches, first_match, indexed255_context;
};
/* Worker-only, read-only diagnostic. Nonzero means unavailable or unstable.
 * No owner code is invoked. read() must return zero only for a complete read.
 * Raw context matches are not proof that the native filtered iterator admits
 * an entry. This diagnostic never authorizes transmission. */
int registry_snapshot_read(int (*read)(uint32_t,void*,unsigned,void*),void *ctx,
    uint32_t table,uint32_t wanted,struct registry_snapshot *out);
/* Extended per-record diagnostic (WS-039): field-level view of each
 * registry entry — enough to tell remote-provider records (regtype 0,
 * node at +12) from client/local ones and to see availability byte17.
 * Read-only; never authorizes transmission. */
struct registry_entry_view {
    uint32_t kind;        /* +0  u32 */
    uint8_t  fb, inst;    /* +4, +5 */
    uint32_t regtype;     /* +8  u32: 0=remote(node@+12), 1=client, 2=local */
    uint32_t target;      /* +12 u32 (node u16 or ctx) */
    uint8_t  active;      /* +16 */
    uint8_t  avail;       /* +17 availability byte */
    uint32_t selctx;      /* +20 */
    uint32_t conn;        /* +28 */
};
int registry_snapshot_dump(int (*read)(uint32_t,void*,unsigned,void*),void *ctx,
    uint32_t table,struct registry_entry_view *out,unsigned max_entries);
#endif
