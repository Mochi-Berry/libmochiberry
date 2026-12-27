/* tests/bench/val.c — the mochi_val representation benchmark.
 *
 * Three candidate representations of one JS value, measured on the workload the
 * dynamic-array path actually runs:
 *
 *   val8   8 bytes: NaN-boxed double; every non-number is a quiet NaN whose
 *                   payload holds a 3-bit tag and a 48-bit payload.
 *   val16 16 bytes: { unsigned char t; union { double n; const char *s;
 *                   void *p; }; }  (the representation that ships if it wins)
 *   val32 32 bytes: today's layout, { unsigned char t; double n;
 *                   const char *s; void *p; }
 *
 * Workload, per representation: 2e7 values pushed into a 1.5x-growing array,
 * read back and summed; then 2e6 mixed values (number / string / bool / null)
 * tagged, stored and re-tagged. Both are what a DYN array does per element.
 *
 * Output: one line per representation with the two phase times in ms.
 * Build:  gcc -std=c99 -O2 tests/bench/val.c -o val -lm
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define N_NUM   20000000L   /* bulk numeric: the phase specialization removes */
#define N_MIX    2000000L   /* tagging cost only, no storage */
#define N_DYN   10000000L   /* the workload mochi_val actually serves: mixed
                             * values in a cache-resident (4096-slot) array */
#define RING        4096
#define REPS 5

/* ---------------- val8: NaN-boxed ---------------- */
typedef uint64_t v8;
#define V8_MASK_PAYLOAD 0x0000FFFFFFFFFFFFULL   /* low 48 bits */
#define V8_CANON        0x7FF8000000000000ULL   /* quiet NaN base */
#define V8_TAG(t)       (V8_CANON | ((uint64_t)(t) << 47))
static v8 v8_num(double d) { v8 b; memcpy(&b, &d, 8); return b; }
static double v8_get_num(v8 b) { double d; memcpy(&d, &b, 8); return d; }
static int v8_is_num(v8 b) { return (b & V8_CANON) != V8_CANON; }
static v8 v8_ptr(int tag, void *p) { return V8_TAG(tag) | ((uint64_t)(uintptr_t)p & V8_MASK_PAYLOAD); }
static int v8_tag(v8 b) { return v8_is_num(b) ? 0 : (int)((b >> 47) & 7); }
static void *v8_get_ptr(v8 b) { return (void *)(uintptr_t)(b & V8_MASK_PAYLOAD); }

static long bench8(void) {
    v8 *a = (v8 *)malloc(sizeof(v8) * 16);
    size_t cap = 16, len = 0;
    for (long i = 0; i < N_NUM; i++) {
        if (len == cap) { cap += cap / 2; a = (v8 *)realloc(a, sizeof(v8) * cap); }
        a[len++] = v8_num((double)i);
    }
    double sum = 0;
    for (size_t i = 0; i < len; i++) sum += v8_get_num(a[i]);
    for (long i = 0; i < N_MIX; i++) {
        size_t k = (size_t)(i % 4);
        v8 v = k == 0 ? v8_num((double)i)
             : k == 1 ? v8_ptr(1, (void *)"str")
             : k == 2 ? v8_num(1)      /* bool true */
                      : V8_TAG(3);      /* null */
        if (v8_tag(v) == 0) sum += v8_get_num(v); else if (v8_tag(v) == 1) sum += 1;
    }
    free(a);
    {   /* DYN-realistic: mixed values in a small ring, pushed and re-tagged */
        v8 *r = (v8 *)malloc(sizeof(v8) * RING);
        for (long i = 0; i < N_DYN; i++) {
            size_t k = (size_t)(i & 3);
            r[i & (RING - 1)] = k == 0 ? v8_num((double)i)
                             : k == 1 ? v8_ptr(1, (void *)"s")
                             : k == 2 ? v8_num(1) : V8_TAG(3);
            v8 v = r[(i * 7) & (RING - 1)];
            if (v8_tag(v) == 0) sum += v8_get_num(v); else if (v8_tag(v) == 1) sum += 1;
        }
        free(r);
    }
    return (long)sum & 1;
}

/* ---------------- val16: tag + union ---------------- */
typedef struct { unsigned char t; union { double n; const char *s; void *p; } u; } v16;
static v16 v16_num(double d) { v16 x; x.t = 0; x.u.n = d; return x; }
static v16 v16_str(const char *s) { v16 x; x.t = 1; x.u.s = s; return x; }
static v16 v16_null(void) { v16 x; x.t = 3; x.u.n = 0; return x; }

static long bench16(void) {
    v16 *a = (v16 *)malloc(sizeof(v16) * 16);
    size_t cap = 16, len = 0;
    for (long i = 0; i < N_NUM; i++) {
        if (len == cap) { cap += cap / 2; a = (v16 *)realloc(a, sizeof(v16) * cap); }
        a[len++] = v16_num((double)i);
    }
    double sum = 0;
    for (size_t i = 0; i < len; i++) sum += a[i].u.n;
    for (long i = 0; i < N_MIX; i++) {
        size_t k = (size_t)(i % 4);
        v16 v = k == 0 ? v16_num((double)i)
              : k == 1 ? v16_str("str")
              : k == 2 ? v16_num(1)
                       : v16_null();
        if (v.t == 0) sum += v.u.n; else if (v.t == 1) sum += 1;
    }
    free(a);
    {   /* DYN-realistic: mixed values in a small ring, pushed and re-tagged */
        v16 *r = (v16 *)malloc(sizeof(v16) * RING);
        for (long i = 0; i < N_DYN; i++) {
            size_t k = (size_t)(i & 3);
            r[i & (RING - 1)] = k == 0 ? v16_num((double)i)
                             : k == 1 ? v16_str("s")
                             : k == 2 ? v16_num(1) : v16_null();
            v16 v = r[(i * 7) & (RING - 1)];
            if (v.t == 0) sum += v.u.n; else if (v.t == 1) sum += 1;
        }
        free(r);
    }
    return (long)sum & 1;
}

/* ---------------- val32: today's layout ---------------- */
typedef struct { unsigned char t; double n; const char *s; void *p; } v32;
static v32 v32_num(double d) { v32 x; x.t = 0; x.n = d; x.s = 0; x.p = 0; return x; }
static v32 v32_str(const char *s) { v32 x; x.t = 1; x.n = 0; x.s = s; x.p = 0; return x; }
static v32 v32_null(void) { v32 x; x.t = 3; x.n = 0; x.s = 0; x.p = 0; return x; }

static long bench32(void) {
    v32 *a = (v32 *)malloc(sizeof(v32) * 16);
    size_t cap = 16, len = 0;
    for (long i = 0; i < N_NUM; i++) {
        if (len == cap) { cap += cap / 2; a = (v32 *)realloc(a, sizeof(v32) * cap); }
        a[len++] = v32_num((double)i);
    }
    double sum = 0;
    for (size_t i = 0; i < len; i++) sum += a[i].n;
    for (long i = 0; i < N_MIX; i++) {
        size_t k = (size_t)(i % 4);
        v32 v = k == 0 ? v32_num((double)i)
              : k == 1 ? v32_str("str")
              : k == 2 ? v32_num(1)
                       : v32_null();
        if (v.t == 0) sum += v.n; else if (v.t == 1) sum += 1;
    }
    free(a);
    {   /* DYN-realistic: mixed values in a small ring, pushed and re-tagged */
        v32 *r = (v32 *)malloc(sizeof(v32) * RING);
        for (long i = 0; i < N_DYN; i++) {
            size_t k = (size_t)(i & 3);
            r[i & (RING - 1)] = k == 0 ? v32_num((double)i)
                             : k == 1 ? v32_str("s")
                             : k == 2 ? v32_num(1) : v32_null();
            v32 v = r[(i * 7) & (RING - 1)];
            if (v.t == 0) sum += v.n; else if (v.t == 1) sum += 1;
        }
        free(r);
    }
    return (long)sum & 1;
}

/* The three DYN-array-only phases, so the representation can be compared on the
 * workload it actually serves without the bulk-numeric phase hiding it. */
static long dyn8(void) {
    v8 *r = (v8 *)malloc(sizeof(v8) * RING);
    double sum = 0;
    for (long i = 0; i < N_DYN; i++) {
        size_t k = (size_t)(i & 3);
        r[i & (RING - 1)] = k == 0 ? v8_num((double)i)
                         : k == 1 ? v8_ptr(1, (void *)"s")
                         : k == 2 ? v8_num(1) : V8_TAG(3);
        v8 v = r[(i * 7) & (RING - 1)];
        if (v8_tag(v) == 0) sum += v8_get_num(v); else if (v8_tag(v) == 1) sum += 1;
    }
    free(r);
    return (long)sum & 1;
}
static long dyn16(void) {
    v16 *r = (v16 *)malloc(sizeof(v16) * RING);
    double sum = 0;
    for (long i = 0; i < N_DYN; i++) {
        size_t k = (size_t)(i & 3);
        r[i & (RING - 1)] = k == 0 ? v16_num((double)i)
                         : k == 1 ? v16_str("s")
                         : k == 2 ? v16_num(1) : v16_null();
        v16 v = r[(i * 7) & (RING - 1)];
        if (v.t == 0) sum += v.u.n; else if (v.t == 1) sum += 1;
    }
    free(r);
    return (long)sum & 1;
}
static long dyn32(void) {
    v32 *r = (v32 *)malloc(sizeof(v32) * RING);
    double sum = 0;
    for (long i = 0; i < N_DYN; i++) {
        size_t k = (size_t)(i & 3);
        r[i & (RING - 1)] = k == 0 ? v32_num((double)i)
                         : k == 1 ? v32_str("s")
                         : k == 2 ? v32_num(1) : v32_null();
        v32 v = r[(i * 7) & (RING - 1)];
        if (v.t == 0) sum += v.n; else if (v.t == 1) sum += 1;
    }
    free(r);
    return (long)sum & 1;
}

int main(const int argc, const char **argv) {
    static const char *names[6] = { "val8", "val16", "val32", "dyn8", "dyn16", "dyn32" };
    int which = (argc > 1) ? atoi(argv[1]) : 0;
    if (which < 0 || which > 5) which = 0;
    for (int r = 0; r < REPS; r++) {
        unsigned t0 = (unsigned)clock();
        long sink = which == 0 ? bench8()
                  : which == 1 ? bench16()
                  : which == 2 ? bench32()
                  : which == 3 ? dyn8()
                  : which == 4 ? dyn16() : dyn32();
        unsigned t1 = (unsigned)clock();
        printf("%s\t%u\t%ld\n", names[which], (unsigned)((t1 - t0) * 1000 / CLOCKS_PER_SEC), sink);
    }
    return 0;
}
