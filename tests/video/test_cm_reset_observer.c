/* Host-only negative ABI checks against the production observer. The ARM
 * integration stand separately executes the pinned native call chain. */
#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#define READ8(address) (*(volatile const unsigned char *)(uintptr_t)(address))
#include "cm_owner_protocol.h"
#include "cm_allocator_observer.inc"

static void *const registry = (void *)(uintptr_t)0x60014c;
static const struct { unsigned word, value; } prefix[] = {
    {7,0x148518}, {11,0x15423c}, {15,0x150404}, {93,0x1ac410},
    {109,0x1ad2e8}, {125,0x1ab16c}, {141,0x1ab2bc}, {153,0x1784f0},
    {155,0x620000}, {135,0x620210}, {161,0x176810}, {171,0x1772c4}
};

static void *foreign_callback(void *inaccessible)
{
    allocation_dispatch(registry,inaccessible,0x1ea130);
    return NULL;
}

int main(void)
{
    /* The native reset service consumes this counter outside this fixture. */
    (void)pending_unlocks;
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    assert(page>=4096);
    char *area = mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
    assert(area!=MAP_FAILED);
    uint32_t *guard = (uint32_t *)(area+page);
    assert(!mprotect(guard,page,PROT_NONE));
    allocation=(struct allocation_watch){.manager=0x620000,.app=0x600000,.pair=0x620210,
        .acquired=1,.lock_origin=0x1772bc,.frame=(uintptr_t)guard+624};
    publish_word(&allocating_thread,(uint32_t)(uintptr_t)pthread_self());
    /* No stack access is permitted on a foreign thread or mismatched entry. */
    pthread_t t;
    assert(!pthread_create(&t,NULL,foreign_callback,guard));
    assert(!pthread_join(t,NULL));
    allocation_dispatch(NULL,guard,0x1ea130);
    allocation_dispatch(registry,guard,0x1ea134);
    --allocation.frame;
    allocation_dispatch(registry,guard,0x1ea130);
    for(unsigned i=0;i<sizeof(prefix)/sizeof(prefix[0]);i++) {
        unsigned last=prefix[i].word;
        if(last<155 && i>8)last=155;
        uint32_t *sp=guard-(last+1);
        memset(sp,0,(last+1)*sizeof(*sp));
        for(unsigned j=0;j<i;j++)sp[prefix[j].word]=prefix[j].value;
        allocation.frame=(uintptr_t)sp+624;
        /* The first bad caller is the end of the available frame. */
        allocation_dispatch(registry,sp,0x1ea130);
        assert(!allocation.attempted && !allocation.success && !allocation.invalid);
    }
    publish_word(&allocating_thread,0);
    allocation_lock(NULL,guard,0x1ea130,0);
    assert(!allocation_unlock(NULL,guard,0x1ea2b8));
    assert(!munmap(area,2*page));
    puts("PASS CM allocator caller boundaries and foreign thread");
}
