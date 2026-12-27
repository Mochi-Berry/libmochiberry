/*
 * mb_val.h — the one JS value the generated C carries.
 *
 * MIT license. Part of cmochicode's runtime; libmochiberry ships this header
 * alongside mb_arr.h, so the layout below is ABI (MB_VAL_ABI).
 *
 * WHY IT IS 16 BYTES
 * ------------------
 * tests/bench/val.c measured three candidate layouts on the two workloads a
 * dynamic array actually runs (-O2/-O3, median of 5, gcc 15 / x86-64):
 *
 *   layout                               bulk 22e6 values   DYN ring 10e7 ops
 *   8 B  NaN-boxed (3-bit tag in a NaN payload)        299 ms           23 ms
 *   16 B tag + 8 B union (this header)                 548 ms           23 ms
 *   32 B tag + double + string + object (previous)    1081 ms           27 ms
 *
 * The 8-byte layout wins only the bulk phase, and that phase is exactly the
 * workload array specialization removes (an int32_t[]/double[] never stores a
 * mochi_val at all). On the workload this type really serves — mixed values in
 * a live, cache-resident array — the two are equal (23 ms at -O2, 22 vs 25 at
 * -O3), so the tie is broken on the two properties a 48-bit pointer payload
 * cannot offer: it works on aarch64 with top-byte-ignore off (Android) without
 * a build option, and it reads as plain C. The 8-byte result is kept in the
 * benchmark, not in the runtime.
 *
 * Every access goes through the mb_* helpers below (or the historical
 * mochi_* constructors in cmochicode_rt.h), so generated C never spells out
 * a union member and a future layout change is one header.
 */
#ifndef MB_VAL_H
#define MB_VAL_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define MB_VAL_ABI 1

/* The tag byte. Values match the historical runtime exactly (0..7). */
enum {
    MB_T_NUM    = 0,   /* payload: double        */
    MB_T_STR    = 1,   /* payload: const char *  */
    MB_T_BOOL   = 2,   /* payload: double 0/1    */
    MB_T_NULL   = 3,
    MB_T_ARR    = 4,   /* payload: mb_arr *      */
    MB_T_OBJ    = 5,   /* payload: void *        */
    MB_T_UNDEF  = 6,
    MB_T_SPREAD = 7    /* payload: mb_arr *  (array-literal spread marker) */
};

/* A tag byte plus one 8-byte payload. The anonymous union is a GNU/MSVC
 * extension to C99 (C11 standardised it); the project already relies on
 * __attribute__ and __builtin_setjmp, and MSVC's C compiler accepts it. It is
 * what lets the runtime and the generated C keep writing v.t / v.n / v.s / v.p
 * while the layout stays 16 bytes: `v.n` and `v.s` share storage, which is
 * sound because a value has exactly one tag and one payload.
 *
 * Rule: assign the tag and ONE payload member. Never two. */
typedef struct {
    unsigned char t;
    union { double n; const char *s; void *p; };
} mochi_val;

/* C99 has no _Static_assert (that is C11): a negative array size fails the
 * same way and compiles to nothing. */
typedef char mb_val_size_check[(sizeof(mochi_val) == 16) ? 1 : -1];
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(mochi_val) == 16, "mochi_val must stay 16 bytes (ABI)");
#endif

/* ---- read side: the four things a value can be ---- */
static inline int         mb_tag(mochi_val v)    { return (int)v.t; }
static inline double      mb_num_of(mochi_val v) { return v.n; }
static inline const char *mb_str_of(mochi_val v) { return v.s; }
static inline void       *mb_ptr_of(mochi_val v) { return v.p; }
static inline int         mb_is_num(mochi_val v) { return v.t == MB_T_NUM; }
static inline int         mb_is_str(mochi_val v) { return v.t == MB_T_STR; }
static inline int         mb_is_nullish(mochi_val v) { return v.t == MB_T_NULL || v.t == MB_T_UNDEF; }

/* ---- write side: one tag, one payload ---- */
static inline mochi_val mb_val_num(double d)   { mochi_val x; x.t = MB_T_NUM;  x.n = d; return x; }
static inline mochi_val mb_val_str(const char *s) { mochi_val x; x.t = MB_T_STR; x.s = s; return x; }
static inline mochi_val mb_val_bool(int b)     { mochi_val x; x.t = MB_T_BOOL; x.n = (b ? 1 : 0); return x; }
static inline mochi_val mb_val_null(void)      { mochi_val x; x.t = MB_T_NULL; x.p = 0; return x; }
static inline mochi_val mb_val_undef(void)     { mochi_val x; x.t = MB_T_UNDEF; x.p = 0; return x; }
static inline mochi_val mb_val_ptr(int tag, void *p) { mochi_val x; x.t = (unsigned char)tag; x.p = p; return x; }

#endif /* MB_VAL_H */
