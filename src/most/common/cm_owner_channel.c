#include "cm_owner_channel.h"

#include <stddef.h>

_Static_assert(sizeof(uint32_t) == 4 && _Alignof(uint32_t) == 4,
               "owner channel requires naturally aligned four-byte words");
__extension__ _Static_assert(__atomic_always_lock_free(4, 0),
                             "owner channel requires lock-free words");
_Static_assert(sizeof(struct cmoc_owner) == 20, "owner channel identity ABI");
_Static_assert(sizeof(struct cmoc_header) == 32, "owner channel header ABI");
_Static_assert(sizeof(struct cmoc_record) == 192, "owner channel record ABI");
_Static_assert(sizeof(struct cmoc_lane) == 196, "owner channel lane ABI");
_Static_assert(sizeof(struct cmoc_page) == CMOC_PAGE_BYTES, "owner channel page ABI");
_Static_assert(_Alignof(struct cmoc_page) == 4, "owner channel page alignment");
_Static_assert(offsetof(struct cmoc_page, request) == 32, "owner channel request offset");
_Static_assert(offsetof(struct cmoc_page, response) == 228, "owner channel response offset");

static int owner_nonempty(const struct cmoc_owner *owner)
{
    return owner && (owner->boot_lo || owner->boot_hi) && owner->parent_pid &&
           (owner->parent_start_lo || owner->parent_start_hi);
}

int cmoc_page_init(struct cmoc_page *page, const struct cmoc_owner *owner)
{
    if (!page || !owner_nonempty(owner) ||
        __atomic_load_n(&page->header.magic, __ATOMIC_RELAXED) != 0u)
        return 0;

    page->header.version = CMOC_VERSION;
    page->header.bytes = CMOC_PAGE_BYTES;
    page->header.owner = *owner;
    __atomic_store_n(&page->header.magic, CMOC_MAGIC, __ATOMIC_RELEASE);
    return 1;
}

int cmoc_page_valid(const struct cmoc_page *page, const struct cmoc_owner *owner)
{
    if (!page || !owner_nonempty(owner) ||
        __atomic_load_n(&page->header.magic, __ATOMIC_ACQUIRE) != CMOC_MAGIC)
        return 0;

    const struct cmoc_owner *actual = &page->header.owner;
    return page->header.version == CMOC_VERSION && page->header.bytes == CMOC_PAGE_BYTES &&
           actual->boot_lo == owner->boot_lo && actual->boot_hi == owner->boot_hi &&
           actual->parent_pid == owner->parent_pid &&
           actual->parent_start_lo == owner->parent_start_lo &&
           actual->parent_start_hi == owner->parent_start_hi;
}

int cmoc_lane_write(struct cmoc_lane *lane, const struct cmoc_record *record)
{
    if (!lane || !record)
        return 0;

    const uint32_t sequence = __atomic_load_n(&lane->sequence, __ATOMIC_RELAXED);
    if (sequence & 1u)
        return 0;
    if (sequence == UINT32_MAX - 1u) {
        /* Leave a terminal odd sequence instead of recycling zero. */
        __atomic_store_n(&lane->sequence, UINT32_MAX, __ATOMIC_RELEASE);
        return 0;
    }

    __atomic_store_n(&lane->sequence, sequence + 1u, __ATOMIC_SEQ_CST);
    /* If a reader sees any of the new payload, the paired fence prevents it
     * from seeing the old even sequence again on its second sequence load. */
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    for (unsigned field = 0; field < CMOC_RECORD_WORDS; ++field) {
        __atomic_store_n(&lane->record.field[field], record->field[field], __ATOMIC_RELAXED);
    }
    __atomic_store_n(&lane->sequence, sequence + 2u, __ATOMIC_RELEASE);
    return 1;
}

int cmoc_lane_read(const struct cmoc_lane *lane, struct cmoc_record *record)
{
    if (!lane || !record)
        return 0;

    const uint32_t sequence = __atomic_load_n(&lane->sequence, __ATOMIC_ACQUIRE);
    if (!sequence || (sequence & 1u))
        return 0;

    struct cmoc_record snapshot;
    for (unsigned field = 0; field < CMOC_RECORD_WORDS; ++field) {
        snapshot.field[field] = __atomic_load_n(&lane->record.field[field], __ATOMIC_RELAXED);
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&lane->sequence, __ATOMIC_RELAXED) != sequence)
        return 0;

    *record = snapshot;
    return 1;
}

int cmoc_identity_same(const struct cmoc_record *a, const struct cmoc_record *b)
{
    if (!a || !b)
        return 0;

    for (unsigned field = CMOC_F_BOOT_LO; field <= CMOC_F_CM_REMOVE_TAG; ++field) {
        if (a->field[field] != b->field[field])
            return 0;
    }
    return 1;
}
