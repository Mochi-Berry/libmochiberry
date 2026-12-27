/*
 * mb_arr.h — the one array header the generated C carries.
 *
 * MIT license. libmochiberry ships this header with mb_val.h, so the field
 * order below is ABI (MB_ARR_ABI): len, cap, kind, flags, payload.
 *
 * ONE KIND PER ARRAY, NEVER A TAG PER ELEMENT
 * -------------------------------------------
 *   MB_A_DYN  mochi_val[]  — heterogeneous or unknown at compile time. The
 *                            correct default: every value keeps its own tag.
 *   MB_A_I32  int32_t[]    — unboxed integers. Chosen only when the whole-array
 *                            analysis (ccompiler/arr.c) proves every element
 *                            written over the array's live range is an integer
 *                            literal, integer induction value or integer push,
 *                            and that each such value is representable in
 *                            int32_t. A value like -0, NaN or Infinity is a
 *                            *double* in the source language, so it can never
 *                            reach an MB_A_I32 array: the analysis works on
 *                            static types, not on runtime checks.
 *   MB_A_F64  double[]     — unboxed doubles. All JS numbers, exactly: NaN,
 *                            -0 and +/-Infinity are all plain IEEE doubles.
 *                            Widening I32 -> F64 is exact (|v| <= 2^53), which
 *                            is why an unproven integer write widens instead of
 *                            being rejected.
 *   MB_A_U8   uint8_t[]    — a fixed `buffer u8[N]` block from an explicit
 *                            source-level typed declaration. Never inferred.
 *
 * THE ONE DEOPT DOOR
 * ------------------
 * mb_a_deopt(a) rewrites the storage to mochi_val[] in place, sets kind to
 * MB_A_DYN, and leaves the array semantically identical. Every generic helper
 * calls it first, so a specialized array that reaches generic code (a compiler
 * analysis bug, a value from a call, anything outside the proof) keeps its
 * results and only loses the specialization. Deopt may cost speed; it may
 * never change a result.
 *
 * HOT / COLD SPLIT
 * ----------------
 * The hot helpers are `static inline` here: length, typed element read/write,
 * push with a known kind. The cold ones (grow, deopt, OOM) are marked
 * MB_NOINLINE but still live in this header: generated C is compiled as ONE
 * translation unit (`gcc -I runtime out.c`), and a second .c would break that
 * promise plus make app/check/mochi_modules link differently. Out-of-line is
 * about not inlining into the loop, not about the linker.
 */
#ifndef MB_ARR_H
#define MB_ARR_H

#include "mb_val.h"

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

#define MB_ARR_ABI 1

#if defined(__GNUC__) || defined(__clang__)
#  define MB_NOINLINE __attribute__((noinline))
#else
#  define MB_NOINLINE
#endif

/* kinds */
enum { MB_A_DYN = 0, MB_A_I32 = 1, MB_A_F64 = 2, MB_A_U8 = 3 };

/* flags */
#define MB_A_F_STATIC 0x01u   /* storage is a caller-owned fixed block         */
#define MB_A_F_OWNED  0x02u   /* reserved: SBO/slice ownership, always 0 today */

/* 24 bytes: 8 of length/capacity, 2 of kind/flags, 8 of payload, 6 of padding.
 * uint32_t bounds come from the language: a JS array length is at most 2^32-1. */
typedef struct mb_arr {
    uint32_t len;
    uint32_t cap;
    uint8_t  kind;        /* MB_A_* */
    uint8_t  flags;       /* MB_A_F_* */
    union {
        mochi_val *items; /* MB_A_DYN */
        int32_t   *i32;   /* MB_A_I32 */
        double    *f64;   /* MB_A_F64 */
        uint8_t   *u8;    /* MB_A_U8  */
        void      *raw;   /* any of them, when copying */
    };
} mb_arr;

typedef char mb_arr_size_check[(sizeof(mb_arr) == 24) ? 1 : -1];

/* ---------- cold path: never inlined into a loop ---------- */

static MB_NOINLINE void mb_a_oom(void) {
    fputs("cmochicode: out of memory allocating an array\n", stderr);
    exit(1);
}

/* 1.5x growth with a uint32_t overflow guard and a size_t product guard.
 * The new block is allocated and copied into; the old one is freed unless it
 * is caller-owned static storage. a itself never moves, so every pointer the
 * generated code holds to the *header* stays valid. */
static MB_NOINLINE void mb_a_grow(mb_arr *restrict a, uint32_t need, size_t esz) {
    uint32_t nc = a->cap ? a->cap : 4;
    while (nc < need) {
        uint32_t step = nc / 2;
        if (step < 4) step = 4;
        if (nc > UINT32_MAX - step) { nc = need; break; }   /* wrap guard */
        nc += step;
    }
    if (nc < need) { a->cap = 0; mb_a_oom(); }
    size_t bytes = (size_t)nc * esz;
    if (esz && bytes / esz != (size_t)nc) mb_a_oom();       /* size_t guard */
    void *nb = CMC_ALLOC(bytes);
    if (!nb) mb_a_oom();
    if (a->len) memcpy(nb, a->raw, (size_t)a->len * esz);
    if (!(a->flags & MB_A_F_STATIC) && a->raw) CMC_FREE(a->raw);
    a->flags &= (unsigned char)~MB_A_F_STATIC;
    a->raw = nb;
    a->cap = nc;
}

/* The deopt door. Converts specialized storage to mochi_val[] in place.
 * i32 -> double is exact, f64 -> double is the identity, u8 -> double is exact,
 * so the array holds exactly the values it held before. */
static MB_NOINLINE mb_arr *mb_a_deopt(mb_arr *a) {
    if (!a || a->kind == MB_A_DYN) return a;
    uint32_t n = a->len;
    mochi_val *out = (mochi_val *)CMC_ALLOC((size_t)(n ? n : 1) * sizeof(mochi_val));
    if (!out) mb_a_oom();
    for (uint32_t i = 0; i < n; i++) {
        switch (a->kind) {
        case MB_A_I32: out[i] = mb_val_num((double)a->i32[i]); break;
        case MB_A_F64: out[i] = mb_val_num(a->f64[i]);         break;
        default:       out[i] = mb_val_num((double)a->u8[i]);  break;
        }
    }
    if (!(a->flags & MB_A_F_STATIC) && a->raw) CMC_FREE(a->raw);
    a->flags &= (unsigned char)~MB_A_F_STATIC;
    a->items = out;
    a->kind = MB_A_DYN;
    a->cap = n ? n : 1;
    return a;
}

static MB_NOINLINE mb_arr *mb_a_new_kind(uint8_t kind, uint32_t cap) {
    size_t esz = kind == MB_A_I32 ? sizeof(int32_t)
               : kind == MB_A_F64 ? sizeof(double)
               : kind == MB_A_U8  ? sizeof(uint8_t)
               : sizeof(mochi_val);
    if (!cap) cap = 4;
    mb_arr *a = (mb_arr *)CMC_ALLOC(sizeof(mb_arr));
    if (!a) mb_a_oom();
    a->len = 0; a->cap = 0; a->kind = kind; a->flags = 0;
    a->raw = 0;
    mb_a_grow(a, cap, esz);
    return a;
}

/* ---------- hot path: inline ---------- */

static inline mb_arr *mb_a_new(void) { return mb_a_new_kind(MB_A_DYN, 4); }

/* `buffer u8[N] = [...]`: a caller-owned fixed block seen through a header.
 * len starts at the initializer count, cap at the declared size. A push past
 * cap deopts instead of writing out of bounds. */
static inline mb_arr mb_a_static(void *raw, uint32_t n, uint8_t kind) {
    mb_arr a;
    a.len = n; a.cap = n; a.kind = kind; a.flags = MB_A_F_STATIC; a.raw = raw;
    return a;
}

static inline uint32_t mb_a_len(const mb_arr *a) { return a ? a->len : 0; }

/* Any kind -> double. This is the slow path for a read whose array no longer
 * has the kind the emitter saw; it can only happen if the whole-array analysis
 * was wrong, and it must still produce the right number. */
static inline double mb_a_num_at(const mb_arr *a, uint32_t i) {
    if (!a || i >= a->len) return NAN;
    switch (a->kind) {
    case MB_A_I32: return (double)a->i32[i];
    case MB_A_F64: return a->f64[i];
    case MB_A_U8:  return (double)a->u8[i];
    default:       return mb_is_num(a->items[i]) ? a->items[i].n : NAN;
    }
}
/* Any kind -> tagged value (undefined when out of bounds). */
static inline mochi_val mb_a_val_at(const mb_arr *a, uint32_t i) {
    if (!a || i >= a->len) return mb_val_undef();
    switch (a->kind) {
    case MB_A_I32: return mb_val_num((double)a->i32[i]);
    case MB_A_F64: return mb_val_num(a->f64[i]);
    case MB_A_U8:  return mb_val_num((double)a->u8[i]);
    default:       return a->items[i];
    }
}
/* Typed read in a numeric context: one predictable kind test and one bound
 * test. Out of bounds is NaN, which is what undefined becomes in arithmetic. */
static inline double mb_a_i32_num(const mb_arr *a, uint32_t i) {
    if (a->kind != MB_A_I32) return mb_a_num_at(a, i);
    return i < a->len ? (double)a->i32[i] : NAN;
}
static inline double mb_a_f64_num(const mb_arr *a, uint32_t i) {
    if (a->kind != MB_A_F64) return mb_a_num_at(a, i);
    return i < a->len ? a->f64[i] : NAN;
}
static inline double mb_a_u8_num(const mb_arr *a, uint32_t i) {
    if (a->kind != MB_A_U8) return mb_a_num_at(a, i);
    return i < a->len ? (double)a->u8[i] : NAN;
}
/* Typed read in a boxed context: the element as a value, undefined when out of
 * bounds (so `a[9]` prints undefined, exactly like the dynamic path). */
static inline mochi_val mb_a_i32_val(const mb_arr *a, uint32_t i) {
    if (a->kind != MB_A_I32) return mb_a_val_at(a, i);
    return i < a->len ? mb_val_num((double)a->i32[i]) : mb_val_undef();
}
static inline mochi_val mb_a_f64_val(const mb_arr *a, uint32_t i) {
    if (a->kind != MB_A_F64) return mb_a_val_at(a, i);
    return i < a->len ? mb_val_num(a->f64[i]) : mb_val_undef();
}
static inline mochi_val mb_a_u8_val(const mb_arr *a, uint32_t i) {
    if (a->kind != MB_A_U8) return mb_a_val_at(a, i);
    return i < a->len ? mb_val_num((double)a->u8[i]) : mb_val_undef();
}

/* The JS store for any index: an out-of-range index is not a store at all, it
 * extends the array, and the holes before it are undefined. Reached when the
 * array deopted or the index left the proof, so this is the cold path. */
static MB_NOINLINE void mb_a_set_at(mb_arr *a, uint32_t i, mochi_val v) {
    if (a->kind != MB_A_DYN) mb_a_deopt(a);
    if (i < a->cap && i < a->len) { a->items[i] = v; return; }
    if (i >= a->cap) mb_a_grow(a, i + 1, sizeof(mochi_val));
    while (a->len <= i) a->items[a->len++] = mb_val_undef();   /* holes */
    a->items[i] = v;
}

/* Typed stores: in bounds and on-kind is the hot case; everything else takes
 * the JS store above, so the result is the same either way. */
static inline void mb_a_i32_set(mb_arr *a, uint32_t i, int32_t v) {
    if (a->kind == MB_A_I32 && i < a->len) { a->i32[i] = v; return; }
    mb_a_set_at(a, i, mb_val_num((double)v));
}
static inline void mb_a_f64_set(mb_arr *a, uint32_t i, double v) {
    if (a->kind == MB_A_F64 && i < a->len) { a->f64[i] = v; return; }
    mb_a_set_at(a, i, mb_val_num(v));
}
static inline void mb_a_u8_set(mb_arr *a, uint32_t i, double v) {
    if (a->kind == MB_A_U8 && i < a->len) { a->u8[i] = (uint8_t)v; return; }
    mb_a_set_at(a, i, mb_val_num(v));
}

/* push with a statically known kind: the hot path a proven loop takes. The
 * kind test costs one compare and keeps the array correct if it ever deopted
 * (an analysis bug, or a value that reached generic code). */
static inline uint32_t mb_a_push_i32(mb_arr *restrict a, int32_t v) {
    if (a->kind == MB_A_I32) {
        if (a->len == a->cap) mb_a_grow(a, a->len + 1, sizeof(int32_t));
        a->i32[a->len] = v;
        return ++a->len;
    }
    mb_a_set_at(a, a->len, mb_val_num((double)v));
    return a->len;
}
static inline uint32_t mb_a_push_f64(mb_arr *restrict a, double v) {
    if (a->kind == MB_A_F64) {
        if (a->len == a->cap) mb_a_grow(a, a->len + 1, sizeof(double));
        a->f64[a->len] = v;
        return ++a->len;
    }
    mb_a_set_at(a, a->len, mb_val_num(v));
    return a->len;
}
static inline uint32_t mb_a_push_u8(mb_arr *restrict a, double v) {
    if (a->kind == MB_A_U8 && a->len < a->cap) { a->u8[a->len] = (uint8_t)v; return ++a->len; }
    mb_a_set_at(a, a->len, mb_val_num(v));
    return a->len;
}

/* Typed array literals: the same elements the dynamic literal would have boxed,
 * stored unboxed. The compound literal is a C99 constant expression, so a
 * literal array costs one memcpy at run time instead of n boxed stores. */
static inline mb_arr *mb_a_from_i32(const int32_t *v, uint32_t n) {
    mb_arr *a = mb_a_new_kind(MB_A_I32, n ? n : 4);
    if (n) memcpy(a->i32, v, (size_t)n * sizeof(int32_t));
    a->len = n;
    return a;
}
static inline mb_arr *mb_a_from_f64(const double *v, uint32_t n) {
    mb_arr *a = mb_a_new_kind(MB_A_F64, n ? n : 4);
    if (n) memcpy(a->f64, v, (size_t)n * sizeof(double));
    a->len = n;
    return a;
}
static inline mb_arr *mb_a_from_u8(const uint8_t *v, uint32_t n) {
    mb_arr *a = mb_a_new_kind(MB_A_U8, n ? n : 4);
    if (n) memcpy(a->u8, v, (size_t)n);
    a->len = n;
    return a;
}

/* The generic view: deopt first, then DYN storage. Every generic helper reads
 * elements through this, so an array that reaches generic code outside its
 * specialization proof keeps every value and only loses the specialization.
 * (A no-op when the array is already DYN, which is the common case.) */
static inline mochi_val *mb_a_items(mb_arr *a) { return mb_a_deopt(a)->items; }

#endif /* MB_ARR_H */
