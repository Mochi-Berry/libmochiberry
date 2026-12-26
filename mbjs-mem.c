/*
 * mbjs-mem.c — deterministic, non-GC memory management foundation for MBJS.
 *
 * See mbjs-mem.h for the design: a bump arena, ownership-marked handles and a
 * live-handle registry that turns leaks into audit failures.
 */

#include <stddef.h> /* size_t: freestanding-safe */

#include "mbjs-mem.h"

#ifdef MBJS_MEM_NO_LIBC
/* Bare-metal / custom-OS build: no libc at all. The arena is region-backed
 * (mbjs_mem_arena_init_region) and byte copies are done with tiny local
 * loops so the object file has no malloc/free/memcpy/memset references
 * (verified by `make baremetal-check`). */
static void mbjs_mem_set(void *d, int c, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    while (n--)
        *p++ = (unsigned char)c;
}
static void mbjs_mem_copy(void *d, const void *s, size_t n)
{
    unsigned char *dd = (unsigned char *)d;
    const unsigned char *ss = (const unsigned char *)s;
    while (n--)
        *dd++ = *ss++;
}
#else
#include <stdlib.h>
#include <string.h>
#define mbjs_mem_set memset
#define mbjs_mem_copy memcpy
#endif

/* Alignment and header layout --------------------------------------------- */

#define MBJS_MEM_ROUND_UP(n) (((n) + (MBJS_MEM_ALIGN - 1)) & ~(size_t)(MBJS_MEM_ALIGN - 1))

typedef struct MBJSMemAllocHeader {
    size_t size; /* requested payload size */
} MBJSMemAllocHeader;

#define MBJS_MEM_HDR_SIZE MBJS_MEM_ROUND_UP(sizeof(MBJSMemAllocHeader))
#define MBJS_MEM_BLOCK_HDR_SIZE MBJS_MEM_ROUND_UP(sizeof(MBJSMemBlock))

struct MBJSMemHandleNode {
    MBJSMemHandleNode *next;
    MBJSMemHandle h;
};

static void *block_payload(MBJSMemBlock *b)
{
    return (void *)((char *)b + MBJS_MEM_BLOCK_HDR_SIZE);
}

static void *alloc_payload(MBJSMemAllocHeader *hdr)
{
    return (void *)((char *)hdr + MBJS_MEM_HDR_SIZE);
}

static MBJSMemAllocHeader *alloc_header(void *payload)
{
    return (MBJSMemAllocHeader *)((char *)payload - MBJS_MEM_HDR_SIZE);
}

/* Arena lifecycle ---------------------------------------------------------- */

void mbjs_mem_arena_init(MBJSMemArena *a, size_t block_size)
{
    mbjs_mem_set(a, 0, sizeof(*a));
    a->magic = MBJS_MEM_ARENA_MAGIC;
    a->block_size = block_size ? block_size : MBJS_MEM_DEFAULT_BLOCK_SIZE;
}

int mbjs_mem_arena_init_region(MBJSMemArena *a, void *region, size_t size)
{
    MBJSMemBlock *b;

    if (a == NULL || region == NULL ||
        size < MBJS_MEM_BLOCK_HDR_SIZE + MBJS_MEM_ALIGN)
        return -1;
    mbjs_mem_set(a, 0, sizeof(*a));
    a->magic = MBJS_MEM_ARENA_MAGIC;
    a->region = region;
    a->region_size = size;
    a->block_size = size - MBJS_MEM_BLOCK_HDR_SIZE;
    a->limit = a->block_size; /* hard budget == the whole region */
    b = (MBJSMemBlock *)region;
    b->next = NULL;
    b->size = a->block_size;
    b->used = 0;
    a->head = b;
    a->block_count = 1;
    return 0;
}

static void arena_free_blocks(MBJSMemArena *a)
{
    if (a->region != NULL) {
        /* Region-backed arena: nothing is malloc'd; rewind the single block. */
        MBJSMemBlock *b = (MBJSMemBlock *)a->region;
        b->used = 0;
        a->head = b;
        a->block_count = 1;
        a->total = 0;
        return;
    }
#ifndef MBJS_MEM_NO_LIBC
    {
        MBJSMemBlock *b = a->head;
        while (b) {
            MBJSMemBlock *next = b->next;
            free(b);
            b = next;
        }
        a->head = NULL;
        a->block_count = 0;
        a->total = 0;
    }
#else
    /* no-libc builds are region-backed only: nothing to release */
    a->head = NULL;
    a->block_count = 0;
    a->total = 0;
#endif
}

/* Handle records are arena allocations (they must work in region mode and in
 * MBJS_MEM_NO_LIBC builds), so they are reclaimed with the blocks: a reset or
 * destroy simply drops the registry. */
static void arena_free_handles(MBJSMemArena *a)
{
    a->handles = NULL;
}

static void arena_report_leaks(MBJSMemArena *a)
{
    MBJSMemAudit audit;
    if (a == NULL) return;
    audit = mbjs_mem_arena_audit(a);
    if (audit.handles_total == 0) return;
    a->leak_events++;
    a->leaked_handles += audit.handles_total;
    a->leaked_bytes += audit.bytes;
    if (a->leak_handler)
        a->leak_handler(a, audit, a->leak_opaque);
}

void mbjs_mem_arena_set_leak_handler(MBJSMemArena *a, MBJSMemLeakHandler cb,
                                      void *opaque)
{
    if (a == NULL) return;
    a->leak_handler = cb;
    a->leak_opaque = opaque;
}

void mbjs_mem_arena_reset(MBJSMemArena *a)
{
    arena_report_leaks(a);
    arena_free_blocks(a);
    arena_free_handles(a);
}

void mbjs_mem_arena_destroy(MBJSMemArena *a)
{
    arena_report_leaks(a);
    arena_free_blocks(a);
    arena_free_handles(a);
    mbjs_mem_set(a, 0, sizeof(*a));
}

/* Allocation ---------------------------------------------------------------- */

void *mbjs_mem_arena_alloc(MBJSMemArena *a, size_t size)
{
    MBJSMemBlock *b;
    size_t hdr_size;

    if (size == 0)
        size = 1;
    hdr_size = MBJS_MEM_HDR_SIZE + MBJS_MEM_ROUND_UP(size);
    if (a == NULL || a->magic != MBJS_MEM_ARENA_MAGIC) {
        if (a) a->fail_oom++;
        return NULL;
    }
    /* Overflow-safe hard budget: header bytes are part of the budget. */
    if (a->limit != 0 &&
        (hdr_size > a->limit || a->total > a->limit - hdr_size)) {
        a->fail_limit++;
        return NULL;
    }

    b = a->head;
    if (b == NULL || b->size - b->used < hdr_size) {
        if (a->region != NULL) {
            a->fail_oom++; /* region exhausted: no more memory, period */
            return NULL;
        }
#ifndef MBJS_MEM_NO_LIBC
        {
            size_t block_size = a->block_size;
            if (block_size < hdr_size)
                block_size = hdr_size;
            b = (MBJSMemBlock *)malloc(block_size + MBJS_MEM_BLOCK_HDR_SIZE);
            if (b == NULL) {
                a->fail_oom++;
                return NULL;
            }
            b->next = a->head;
            b->size = block_size;
            b->used = 0;
            a->head = b;
            a->block_count++;
        }
#else
        /* no-libc builds are region-backed only */
        a->fail_oom++;
        return NULL;
#endif
    }
    {
        MBJSMemAllocHeader *hdr = (MBJSMemAllocHeader *)((char *)block_payload(b) + b->used);
        hdr->size = size;
        b->used += hdr_size;
        a->total += hdr_size;
        if (a->total > a->peak)
            a->peak = a->total;
        return alloc_payload(hdr);
    }
}

void *mbjs_mem_arena_allocz(MBJSMemArena *a, size_t size)
{
    void *p = mbjs_mem_arena_alloc(a, size);
    if (p)
        mbjs_mem_set(p, 0, size);
    return p;
}

void *mbjs_mem_arena_realloc(MBJSMemArena *a, void *ptr, size_t size)
{
    MBJSMemAllocHeader *hdr;
    MBJSMemBlock *b;
    size_t old_size;

    if (ptr == NULL)
        return mbjs_mem_arena_alloc(a, size);
    if (size == 0)
        size = 1;

    hdr = alloc_header(ptr);
    old_size = hdr->size;
    if (size <= old_size)
        return ptr; /* bump arenas never shrink in place */

    /* Fast path: growing the most recent allocation in the active block. */
    b = a->head;
    if (b != NULL) {
        char *end = (char *)block_payload(b) + b->used;
        if ((char *)ptr + old_size == end) {
            size_t delta = MBJS_MEM_ROUND_UP(size) - MBJS_MEM_ROUND_UP(old_size);
            size_t need = MBJS_MEM_HDR_SIZE + MBJS_MEM_ROUND_UP(size);
            size_t have = MBJS_MEM_HDR_SIZE + MBJS_MEM_ROUND_UP(old_size);
            if (!(a->limit != 0 &&
                  (delta > a->limit || a->total > a->limit - delta)) &&
                b->size - b->used >= need - have) {
                b->used += delta;
                hdr->size = size;
                a->total += delta;
                if (a->total > a->peak)
                    a->peak = a->total;
                return ptr;
            }
        }
    }

    /* Slow path: fresh allocation + copy. The old block is left in place;
     * it is reclaimed by the next reset/destroy. */
    {
        void *np = mbjs_mem_arena_alloc(a, size);
        if (np) {
            mbjs_mem_copy(np, ptr, old_size < size ? old_size : size);
            return np;
        }
    }
    return NULL;
}

void mbjs_mem_arena_free(MBJSMemArena *a, void *ptr)
{
    /* Bump arena: individual frees are no-ops. Bulk reclaim happens at
     * mbjs_mem_arena_reset()/destroy(). `a` and `ptr` are intentionally
     * unused. */
    (void)a;
    (void)ptr;
}

size_t mbjs_mem_arena_used(MBJSMemArena *a)
{
    return a->total;
}

size_t mbjs_mem_arena_peak(MBJSMemArena *a)
{
    return a->peak;
}

void mbjs_mem_arena_set_limit(MBJSMemArena *a, size_t limit)
{
    a->limit = limit;
}

/* Handles ------------------------------------------------------------------- */

MBJSMemHandle mbjs_mem_handle_init(MBJSMemArena *a, void *ptr, size_t size,
                                   const char *owner)
{
    /* Handle records are arena allocations so the registry works without a
     * system allocator (region mode / MBJS_MEM_NO_LIBC). They are reclaimed
     * in bulk by reset/destroy. */
    MBJSMemHandleNode *n =
        (MBJSMemHandleNode *)mbjs_mem_arena_allocz(a, sizeof(*n));
    MBJSMemHandle h = MBJS_MEM_HANDLE_NULL;

    if (n == NULL)
        return h;
    n->h.ptr = ptr;
    n->h.size = size;
    n->h.owner = owner;
    n->h.state = MBJS_MEM_TAKEN; /* the creator owns what it created */
    n->h.magic = MBJS_MEM_HANDLE_MAGIC;
    n->next = a->handles;
    a->handles = n;
    return n->h;
}

MBJSMemHandle mbjs_mem_borrow(MBJSMemHandle h, const char *borrower)
{
    if (mbjs_mem_handle_valid(h) && h.state != MBJS_MEM_FREE) {
        h.state = MBJS_MEM_BORROWED;
        h.owner = borrower;
    }
    return h;
}

MBJSMemHandle mbjs_mem_take(MBJSMemHandle h)
{
    if (mbjs_mem_handle_valid(h))
        h.state = MBJS_MEM_TAKEN;
    return h;
}

void mbjs_mem_release(MBJSMemArena *a, MBJSMemHandle *h)
{
    MBJSMemHandleNode *n;
    MBJSMemHandleNode **pp;

    if (h == NULL || !mbjs_mem_handle_valid(*h))
        return;
    /* Only a TAKEN handle may be released; borrowed ones must be abandoned. */
    if (h->state != MBJS_MEM_TAKEN)
        return;

    mbjs_mem_arena_free(a, h->ptr);
    for (pp = &a->handles; (n = *pp) != NULL; pp = &n->next) {
        if (n->h.ptr == h->ptr) {
            *pp = n->next; /* node memory is reclaimed by arena reset */
            break;
        }
    }
    h->ptr = NULL;
    h->size = 0;
    h->state = MBJS_MEM_FREE;
    h->magic = 0;
}

void mbjs_mem_abandon(MBJSMemArena *a, MBJSMemHandle *h)
{
    MBJSMemHandleNode *n;
    MBJSMemHandleNode **pp;

    if (h == NULL || !mbjs_mem_handle_valid(*h))
        return;
    for (pp = &a->handles; (n = *pp) != NULL; pp = &n->next) {
        if (n->h.ptr == h->ptr) {
            *pp = n->next; /* node memory is reclaimed by arena reset */
            break;
        }
    }
    h->ptr = NULL;
    h->size = 0;
    h->state = MBJS_MEM_FREE;
    h->magic = 0;
}

bool mbjs_mem_handle_valid(MBJSMemHandle h)
{
    return h.magic == MBJS_MEM_HANDLE_MAGIC && h.state != MBJS_MEM_FREE &&
           h.ptr != NULL;
}

/* Audit --------------------------------------------------------------------- */

MBJSMemAudit mbjs_mem_arena_audit(MBJSMemArena *a)
{
    MBJSMemAudit r;
    MBJSMemHandleNode *n;

    mbjs_mem_set(&r, 0, sizeof(r));
    for (n = a->handles; n; n = n->next) {
        r.handles_total++;
        r.bytes += n->h.size;
        if (n->h.state == MBJS_MEM_TAKEN)
            r.taken++;
        else if (n->h.state == MBJS_MEM_BORROWED)
            r.borrowed++;
    }
    return r;
}

/* Arena-backed allocator for MBJS_NewRuntime2() ----------------------------- */

static void *mem_calloc(void *opaque, size_t count, size_t size)
{
    MBJSMemArena *a = (MBJSMemArena *)opaque;
    if (count != 0 && size > (size_t)-1 / count)
        return NULL;
    return mbjs_mem_arena_allocz(a, count * size);
}

static void *mem_malloc(void *opaque, size_t size)
{
    return mbjs_mem_arena_alloc((MBJSMemArena *)opaque, size);
}

static void mem_free(void *opaque, void *ptr)
{
    mbjs_mem_arena_free((MBJSMemArena *)opaque, ptr);
}

static void *mem_realloc(void *opaque, void *ptr, size_t size)
{
    return mbjs_mem_arena_realloc((MBJSMemArena *)opaque, ptr, size);
}

static size_t mem_usable_size(const void *ptr)
{
    return alloc_header((void *)ptr)->size;
}

static const MBJSMallocFunctions mem_mf = {
    mem_calloc,
    mem_malloc,
    mem_free,
    mem_realloc,
    mem_usable_size,
};

const MBJSMallocFunctions *mbjs_mem_mf(void)
{
    return &mem_mf;
}
