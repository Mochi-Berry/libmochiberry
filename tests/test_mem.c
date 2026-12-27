/*
 * test_mem.c — tests for the non-GC memory management foundation (mbjs-mem).
 *
 * Exercises the bump arena, the ownership-marked handle state machine
 * (init / borrow / take / release / abandon), the live-handle audit, and a
 * full MBJS runtime whose allocator is backed by the arena.
 *
 * Build & run:
 *   cmake --build build --target test-mem && build/test-mem
 *   (or: make memtest)
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mbjs-mem.h"
#include "mbjs.h"

static int g_failures = 0;
static int g_leak_cb_calls = 0;
static size_t g_leak_cb_handles = 0;
static size_t g_leak_cb_bytes = 0;
static int g_oom_cb_calls = 0;
static size_t g_oom_cb_bytes = 0;

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (cond) {                                                          \
            printf("PASS: %s\n", msg);                                       \
        } else {                                                             \
            printf("FAIL: %s\n", msg);                                       \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

static void test_leak_cb(MBJSMemArena *a, MBJSMemAudit audit, void *opaque)
{
    int *calls = (int *)opaque;
    (void)a;
    (*calls)++;
    g_leak_cb_handles = audit.handles_total;
    g_leak_cb_bytes = audit.bytes;
}

static void test_oom_cb(MBJSRuntime *rt, size_t requested, void *opaque)
{
    int *calls = (int *)opaque;
    (void)rt;
    (*calls)++;
    g_oom_cb_bytes = requested;
}

static void test_rt_leak_cb(MBJSRuntime *rt, size_t bytes, size_t blocks,
                             void *opaque)
{
    int *calls = (int *)opaque;
    (void)rt;
    (void)bytes;
    (void)blocks;
    (*calls)++;
}

/* --- arena basics ---------------------------------------------------------- */

static void test_arena_basic(void)
{
    MBJSMemArena a;
    void *p, *z, *r;
    size_t used_before;

    mbjs_mem_arena_init(&a, 0);
    CHECK(a.magic == MBJS_MEM_ARENA_MAGIC, "arena initialized");

    p = mbjs_mem_arena_alloc(&a, 100);
    CHECK(p != NULL, "arena alloc returns memory");
    CHECK(((uintptr_t)p % MBJS_MEM_ALIGN) == 0, "arena alloc is aligned");

    z = mbjs_mem_arena_allocz(&a, 64);
    CHECK(z != NULL, "arena allocz returns memory");
    {
        unsigned char *q = (unsigned char *)z;
        int i, zeroed = 1;
        for (i = 0; i < 64; i++)
            if (q[i] != 0)
                zeroed = 0;
        CHECK(zeroed, "arena allocz zero-fills");
    }

    used_before = mbjs_mem_arena_used(&a);
    r = mbjs_mem_arena_realloc(&a, p, 300);
    CHECK(r != NULL, "arena realloc grows");
    CHECK(mbjs_mem_arena_used(&a) >= used_before, "arena realloc tracks usage");
    CHECK(mbjs_mem_arena_peak(&a) >= mbjs_mem_arena_used(&a),
          "arena peak is a high-water mark");

    mbjs_mem_arena_free(&a, z);
    CHECK(mbjs_mem_arena_used(&a) > 0, "arena free is a no-op until reset");

    mbjs_mem_arena_reset(&a);
    CHECK(mbjs_mem_arena_used(&a) == 0, "arena reset releases everything");

    p = mbjs_mem_arena_alloc(&a, 8);
    CHECK(p != NULL, "arena reusable after reset");
    mbjs_mem_arena_destroy(&a);
    CHECK(a.magic != MBJS_MEM_ARENA_MAGIC, "arena destroyed");
}

/* --- memory limit ---------------------------------------------------------- */

static void test_arena_limit(void)
{
    MBJSMemArena a;
    void *p;

    mbjs_mem_arena_init(&a, 64);
    mbjs_mem_arena_set_limit(&a, 1000);

    p = mbjs_mem_arena_alloc(&a, 800);
    CHECK(p != NULL, "allocation within the limit succeeds");

    p = mbjs_mem_arena_alloc(&a, 800);
    CHECK(p == NULL, "allocation beyond the limit fails");

    mbjs_mem_arena_set_limit(&a, 0);
    p = mbjs_mem_arena_alloc(&a, 800);
    CHECK(p != NULL, "removing the limit unblocks allocation");

    mbjs_mem_arena_destroy(&a);
}

static void test_arena_hardening(void)
{
    MBJSMemArena a;
    MBJSMemHandle h;
    void *p;

    /* A huge request must be refused by the hard budget (overflow-safe). */
    mbjs_mem_arena_init(&a, 64);
    mbjs_mem_arena_set_limit(&a, 1000);
    p = mbjs_mem_arena_alloc(&a, (size_t)-1 - 31);
    CHECK(p == NULL, "oversized allocation is refused by the limit");
    CHECK(a.fail_limit >= 1, "limit refusal is counted");
    mbjs_mem_arena_destroy(&a);

    /* Leak handler fires on reset/destroy with live handles. */
    mbjs_mem_arena_init(&a, 0);
    g_leak_cb_calls = 0;
    g_leak_cb_handles = 0;
    g_leak_cb_bytes = 0;
    mbjs_mem_arena_set_leak_handler(&a, test_leak_cb, &g_leak_cb_calls);
    p = mbjs_mem_arena_alloc(&a, 48);
    h = mbjs_mem_handle_init(&a, p, 48, "leaked");
    (void)h;
    mbjs_mem_arena_reset(&a);
    CHECK(g_leak_cb_calls == 1, "leak handler runs on reset with live handles");
    CHECK(g_leak_cb_handles == 1 && g_leak_cb_bytes == 48,
          "leak handler receives the live handle audit");
    CHECK(a.leak_events == 1 && a.leaked_handles == 1 && a.leaked_bytes == 48,
          "arena records leak event counters");

    g_leak_cb_calls = 0;
    p = mbjs_mem_arena_alloc(&a, 16);
    (void)mbjs_mem_handle_init(&a, p, 16, "leaked-again");
    mbjs_mem_arena_destroy(&a);
    CHECK(g_leak_cb_calls == 1, "leak handler runs on destroy with live handles");
}

static void test_engine_oom_handler(void)
{
    MBJSRuntime *rt;
    MBJSContext *ctx;
    MBJSValue fn, r, exc;
    MBJSMemoryUsage before;
    const char *str;
    const char *oom_src =
        "(function(){ var a = []; for (var i = 0; i < 100000; i++) a.push('x'.repeat(100)); })";

    rt = MBJS_NewRuntime();
    CHECK(rt != NULL, "runtime for OOM handler test created");
    if (!rt) return;
    ctx = MBJS_NewContext(rt);
    CHECK(ctx != NULL, "context for OOM handler test created");
    if (!ctx) { MBJS_FreeRuntime(rt); return; }

    fn = MBJS_Eval(ctx, oom_src, strlen(oom_src), "oom.js",
                    MBJS_EVAL_TYPE_GLOBAL);
    CHECK(!MBJS_IsException(fn), "OOM test function compiles");

    g_oom_cb_calls = 0;
    g_oom_cb_bytes = 0;
    MBJS_SetOOMHandler(rt, test_oom_cb, &g_oom_cb_calls);
    MBJS_ComputeMemoryUsage(rt, &before);
    MBJS_SetMemoryLimit(rt, (size_t)before.malloc_size + 32 * 1024);
    r = MBJS_Call(ctx, fn, MBJS_UNDEFINED, 0, NULL);
    MBJS_SetMemoryLimit(rt, 0);
    CHECK(MBJS_IsException(r), "allocation loop hits the memory limit");
    CHECK(g_oom_cb_calls > 0, "OOM handler is invoked");
    CHECK(g_oom_cb_bytes > 0, "OOM handler receives the requested size");
    exc = MBJS_GetException(ctx);
    str = MBJS_ToCString(ctx, exc);
    if (!str || strstr(str, "out of memory") == NULL)
        printf("  OOM exception: %s (tag=%d null=%d undef=%d err=%d)\n",
               str ? str : "(null)", MBJS_VALUE_GET_TAG(exc),
               (int)MBJS_IsNull(exc), (int)MBJS_IsUndefined(exc),
               (int)MBJS_IsError(exc));
    CHECK(str != NULL && strstr(str, "out of memory") != NULL,
          "OOM still raises InternalError 'out of memory'");
    if (str) MBJS_FreeCString(ctx, str);
    MBJS_FreeValue(ctx, exc);
    MBJS_FreeValue(ctx, fn);

    MBJS_FreeValue(ctx, MBJS_GetException(ctx));
    MBJS_FreeValue(ctx, r);
    MBJS_FreeContext(ctx);
    {
        int rt_leaks = 0;
        MBJS_SetLeakHandler(rt, test_rt_leak_cb, &rt_leaks);
        MBJS_FreeRuntime(rt);
        CHECK(rt_leaks == 0, "OOM runtime tears down without leaks");
    }
}

static void test_tostring_oom_leak(void)
{
    MBJSRuntime *rt = MBJS_NewRuntime();
    MBJSContext *ctx = rt ? MBJS_NewContext(rt) : NULL;
    MBJSMemoryUsage st;
    size_t base, after;
    int i, clean = 1;

    CHECK(rt != NULL && ctx != NULL, "runtime for ToCString OOM test created");
    if (!rt || !ctx) { if (rt) MBJS_FreeRuntime(rt); return; }

    MBJS_RunGC(rt);
    MBJS_ComputeMemoryUsage(rt, &st);
    base = (size_t)st.malloc_size;

    for (i = 0; i < 4; i++) {
        const char *src = "'x'.repeat(50000)+'\\xC3\\xA9'";
        MBJSValue s = MBJS_Eval(ctx, src, strlen(src), "oomstr.js",
                                 MBJS_EVAL_TYPE_GLOBAL);
        const char *cs;
        if (MBJS_IsException(s)) {
            clean = 0;
            break;
        }
        MBJS_ComputeMemoryUsage(rt, &st);
        MBJS_SetMemoryLimit(rt, (size_t)st.malloc_size + 256);
        cs = MBJS_ToCString(ctx, s);
        if (cs) {
            MBJS_FreeCString(ctx, cs);
            clean = 0;
        }
        MBJS_SetMemoryLimit(rt, 0);
        {
            MBJSValue exc = MBJS_GetException(ctx);
            MBJS_FreeValue(ctx, exc);
        }
        MBJS_FreeValue(ctx, s);
    }

    MBJS_RunGC(rt);
    MBJS_ComputeMemoryUsage(rt, &st);
    after = (size_t)st.malloc_size;
    CHECK(clean, "ToCString OOM path fails cleanly");
    CHECK(after < base + 100000,
          "ToCString OOM path does not leak the converted string");
    MBJS_FreeContext(ctx);
    MBJS_FreeRuntime(rt);
}

/* --- ownership-marked handles ---------------------------------------------- */

static void test_handles(void)
{
    MBJSMemArena a;
    void *p;
    MBJSMemHandle h, b, t;

    mbjs_mem_arena_init(&a, 0);

    p = mbjs_mem_arena_alloc(&a, 64);
    h = mbjs_mem_handle_init(&a, p, 64, "test");
    CHECK(mbjs_mem_handle_valid(h), "handle created");
    CHECK(h.state == MBJS_MEM_TAKEN, "creator owns its handle (TAKEN)");

    b = mbjs_mem_borrow(h, "consumer");
    CHECK(b.state == MBJS_MEM_BORROWED, "borrow marks the handle BORROWED");

    t = mbjs_mem_take(b);
    CHECK(t.state == MBJS_MEM_TAKEN, "take transfers ownership (TAKEN)");

    mbjs_mem_release(&a, &t);
    CHECK(!mbjs_mem_handle_valid(t), "release frees the handle");

    p = mbjs_mem_arena_alloc(&a, 16);
    h = mbjs_mem_handle_init(&a, p, 16, "ephemeral");
    mbjs_mem_abandon(&a, &h);
    CHECK(!mbjs_mem_handle_valid(h), "abandon drops a handle without freeing");

    /* Releasing a borrowed handle is refused: ownership contract holds. */
    p = mbjs_mem_arena_alloc(&a, 32);
    h = mbjs_mem_handle_init(&a, p, 32, "borrowed-only");
    b = mbjs_mem_borrow(h, "reader");
    mbjs_mem_release(&a, &b);
    CHECK(mbjs_mem_handle_valid(b), "release refuses borrowed handles");
    mbjs_mem_abandon(&a, &b);

    mbjs_mem_arena_destroy(&a);
}

/* --- audit / leak detection ------------------------------------------------- */

static void test_audit(void)
{
    MBJSMemArena a;
    MBJSMemAudit r;
    void *p;
    MBJSMemHandle h;

    mbjs_mem_arena_init(&a, 0);

    p = mbjs_mem_arena_alloc(&a, 32);
    h = mbjs_mem_handle_init(&a, p, 32, "leak");
    r = mbjs_mem_arena_audit(&a);
    CHECK(r.handles_total == 1 && r.taken == 1 && r.bytes == 32,
          "audit reports an open TAKEN handle");

    mbjs_mem_release(&a, &h);
    r = mbjs_mem_arena_audit(&a);
    CHECK(r.handles_total == 0 && r.taken == 0,
          "audit is clean after release");

    /* A handle left TAKEN across reset is reported as leaked before the
     * registry is dropped by the reset itself. */
    p = mbjs_mem_arena_alloc(&a, 8);
    (void)mbjs_mem_handle_init(&a, p, 8, "forgotten");
    r = mbjs_mem_arena_audit(&a);
    CHECK(r.taken == 1, "audit flags a forgotten handle as a leak");

    mbjs_mem_arena_reset(&a);
    r = mbjs_mem_arena_audit(&a);
    CHECK(r.handles_total == 0, "reset clears the live-handle registry");

    mbjs_mem_arena_destroy(&a);
}

/* --- fixed-region arena (bare-metal / custom-OS mode) ----------------------- */

static void test_region(void)
{
    static uint8_t region[4u << 20]; /* 4 MiB .bss region, no malloc */
    MBJSMemArena a;
    MBJSMemAudit r;
    MBJSMemHandle h;
    void *p;
    int rc;

    /* Tiny region: allocations succeed until the region is exhausted, then
     * return NULL instead of growing via the system allocator. */
    {
        MBJSMemArena tiny;
        static uint8_t tiny_region[4096];
        int i, all_ok = 1;

        rc = mbjs_mem_arena_init_region(&tiny, tiny_region, sizeof(tiny_region));
        CHECK(rc == 0, "region arena initializes over a fixed buffer");
        for (i = 0; i < 80; i++) {
            if (mbjs_mem_arena_alloc(&tiny, 32) == NULL) {
                all_ok = 0;
                break;
            }
        }
        CHECK(all_ok, "region arena serves allocations from the region");
        /* Keep allocating until the 4 KiB region is full. */
        {
            int exhausted = 0;
            for (i = 0; i < 1000; i++) {
                if (mbjs_mem_arena_alloc(&tiny, 32) == NULL) {
                    exhausted = 1;
                    break;
                }
            }
            CHECK(exhausted,
                  "region exhaustion returns NULL (no system allocator)");
        }
        mbjs_mem_arena_reset(&tiny);
        CHECK(mbjs_mem_arena_alloc(&tiny, 64) != NULL,
              "region arena is reusable after reset");
        mbjs_mem_arena_destroy(&tiny);
    }

    /* Handles work on a region arena (no malloc behind the registry). */
    rc = mbjs_mem_arena_init_region(&a, region, sizeof(region));
    CHECK(rc == 0, "4 MiB region arena initializes");
    p = mbjs_mem_arena_alloc(&a, 64);
    h = mbjs_mem_handle_init(&a, p, 64, "region-handle");
    CHECK(mbjs_mem_handle_valid(h) && h.state == MBJS_MEM_TAKEN,
          "handles work on a region arena");
    mbjs_mem_release(&a, &h);
    r = mbjs_mem_arena_audit(&a);
    CHECK(r.handles_total == 0, "region arena audit is clean after release");

    /* The full engine runs on a region arena (bare-metal bootstrap path). */
    {
        MBJSRuntime *rt = MBJS_NewRuntime2(mbjs_mem_mf(), &a);
        MBJSContext *ctx;
        MBJSValue v;
        int32_t n = 0;

        CHECK(rt != NULL, "runtime boots on a fixed-region arena");
        if (rt != NULL) {
            ctx = MBJS_NewContext(rt);
            CHECK(ctx != NULL, "context created on region arena");
            if (ctx != NULL) {
                v = MBJS_Eval(ctx, "6 * 7", 5, "region.js", MBJS_EVAL_TYPE_GLOBAL);
                CHECK(!MBJS_IsException(v), "eval succeeds on region arena");
                if (!MBJS_IsException(v)) {
                    MBJS_ToInt32(ctx, &n, v);
                    CHECK(n == 42, "region-arena eval result is correct (42)");
                }
                MBJS_FreeValue(ctx, v);
                MBJS_FreeContext(ctx);
            }
            MBJS_FreeRuntime(rt);
        }
    }

    mbjs_mem_arena_destroy(&a);
    CHECK(a.magic != MBJS_MEM_ARENA_MAGIC, "region arena destroyed");
}

/* --- arena-backed MBJS runtime ---------------------------------------------- */

static void test_engine_arena(void)
{
    MBJSMemArena a;
    MBJSRuntime *rt;
    MBJSContext *ctx;
    MBJSValue v;
    int32_t n = 0;
    MBJSMemAudit r;

    mbjs_mem_arena_init(&a, 0);

    rt = MBJS_NewRuntime2(mbjs_mem_mf(), &a);
    CHECK(rt != NULL, "runtime created with arena-backed allocator");

    ctx = MBJS_NewContext(rt);
    CHECK(ctx != NULL, "context created on arena runtime");

    v = MBJS_Eval(ctx, "1 + 2 * 3", 9, "test_mem.js", MBJS_EVAL_TYPE_GLOBAL);
    CHECK(!MBJS_IsException(v), "eval succeeds on arena runtime");
    if (!MBJS_IsException(v)) {
        MBJS_ToInt32(ctx, &n, v);
        CHECK(n == 7, "eval result is correct (7)");
    }
    MBJS_FreeValue(ctx, v);
    MBJS_FreeContext(ctx);
    MBJS_FreeRuntime(rt);

    CHECK(mbjs_mem_arena_used(&a) > 0,
          "engine allocations flowed through the arena");
    r = mbjs_mem_arena_audit(&a);
    CHECK(r.handles_total == 0, "no explicit handles left open");

    mbjs_mem_arena_reset(&a);
    CHECK(mbjs_mem_arena_used(&a) == 0, "arena reset reclaimed the runtime");
    mbjs_mem_arena_destroy(&a);
}

int main(void)
{
    printf("== mbjs-mem tests ==\n");
    test_arena_basic();
    test_arena_limit();
    test_arena_hardening();
    test_tostring_oom_leak();
    test_handles();
    test_audit();
    test_engine_arena();
    test_engine_oom_handler();
    test_region();

    if (g_failures == 0) {
        printf("== ALL MEMORY TESTS PASSED ==\n");
        return 0;
    }
    printf("== %d MEMORY TEST(S) FAILED ==\n", g_failures);
    return 1;
}
