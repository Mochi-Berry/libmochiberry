/*
 * mbcc.c - MochiBerry Compiled Code (.mbcc) emitter.
 *
 * See mbcc.h. The emitted file is C99 (compiles with gcc, clang, mcc and
 * mochicc) styled as a mixed assembly listing:
 *
 *   - an MLIR-like module header (comments + real C descriptors),
 *   - per-function basic blocks (labels / goto) with MochiLLI opcodes
 *     (mb-lli.h) as statements: MBCC_OP_get_loc(1) and friends,
 *   - the embedded MBC1 bytecode image (AOT payload for the engine),
 *   - an optional main(): engine AOT (MBCC_MAIN + MBCC_ENGINE) or the
 *     standalone MochiLLI-callable runner (MBCC_MAIN only).
 *
 * Copyright (c) 2026 MochiBerry. MIT license.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "mbcc.h"
#include "mbc-container.h"
#include "mb-lli.h"
#include "mbjs-libc.h"

/* ---- engine bytecode opcode metadata (mbjs-opcode.h X-macro) ---------- */
typedef struct MbccOpInfo {
    const char *name;
    unsigned char size;
    unsigned char n_pop;
    unsigned char n_push;
    const char *fmt;
} MbccOpInfo;

static const MbccOpInfo mbcc_ops[] = {
#define FMT(f)
#define DEF(id, size, n_pop, n_push, f) { #id, (unsigned char)(size), (unsigned char)(n_pop), (unsigned char)(n_push), #f },
#define def(id, size, n_pop, n_push, f)
#include "mbjs-opcode.h"
#undef def
#undef DEF
#undef FMT
};
#define MBCC_OP_COUNT ((int)(sizeof(mbcc_ops) / sizeof(mbcc_ops[0])))

/* ---- MochiLLI IR opcode metadata (mb-lli.h) --------------------------- */
typedef enum { MBCC_FMT_NONE = 0, MBCC_FMT_U8, MBCC_FMT_U16, MBCC_FMT_I32REL } MbccLliFmt;

typedef struct MbccLliOpInfo {
    const char *name;
    unsigned char size;
    unsigned char fmt;
    unsigned char checked; /* may deopt -> MBCC_OP_GUARD() */
} MbccLliOpInfo;

static const MbccLliOpInfo mbcc_lli_ops[MB_LLI_OP_COUNT] = {
    [MB_LLI_OP_invalid]      = { "invalid", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_push_i32]     = { "push_i32", 5, MBCC_FMT_I32REL, 0 },
    [MB_LLI_OP_get_loc]      = { "get_loc", 3, MBCC_FMT_U16, 0 },
    [MB_LLI_OP_put_loc]      = { "put_loc", 3, MBCC_FMT_U16, 0 },
    [MB_LLI_OP_if_false]     = { "if_false", 5, MBCC_FMT_I32REL, 0 },
    [MB_LLI_OP_goto]         = { "goto", 5, MBCC_FMT_I32REL, 0 },
    [MB_LLI_OP_inc_loc]      = { "inc_loc", 2, MBCC_FMT_U8, 0 },
    [MB_LLI_OP_add]          = { "add", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_mul]          = { "mul", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_mod]          = { "mod", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_lt]           = { "lt", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_return]       = { "return", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_drop]         = { "drop", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_dup]          = { "dup", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_undefined]    = { "undefined", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_sub]          = { "sub", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_nop]          = { "nop", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_checked_nop]  = { "checked_nop", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_get_arg]      = { "get_arg", 3, MBCC_FMT_U16, 0 },
    [MB_LLI_OP_put_arg]      = { "put_arg", 3, MBCC_FMT_U16, 0 },
    [MB_LLI_OP_set_arg]      = { "set_arg", 3, MBCC_FMT_U16, 0 },
    [MB_LLI_OP_set_loc]      = { "set_loc", 3, MBCC_FMT_U16, 0 },
    [MB_LLI_OP_dec_loc]      = { "dec_loc", 2, MBCC_FMT_U8, 1 },
    [MB_LLI_OP_add_loc]      = { "add_loc", 2, MBCC_FMT_U8, 1 },
    [MB_LLI_OP_post_inc]     = { "post_inc", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_post_dec]     = { "post_dec", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_get_loc_check] = { "get_loc_check", 3, MBCC_FMT_U16, 1 },
    [MB_LLI_OP_put_loc_check] = { "put_loc_check", 3, MBCC_FMT_U16, 1 },
    [MB_LLI_OP_put_loc_check_init] = { "put_loc_check_init", 3, MBCC_FMT_U16, 1 },
    [MB_LLI_OP_set_loc_uninit] = { "set_loc_uninit", 3, MBCC_FMT_U16, 0 },
    [MB_LLI_OP_lte]          = { "lte", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_gt]           = { "gt", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_gte]          = { "gte", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_eq]           = { "eq", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_neq]          = { "neq", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_strict_eq]    = { "strict_eq", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_strict_neq]   = { "strict_neq", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_shl]          = { "shl", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_sar]          = { "sar", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_shr]          = { "shr", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_and]          = { "and", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_xor]          = { "xor", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_or]           = { "or", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_neg]          = { "neg", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_bitnot]       = { "bitnot", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_lnot]         = { "lnot", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_if_true]      = { "if_true", 5, MBCC_FMT_I32REL, 1 },
    [MB_LLI_OP_true]         = { "true", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_false]        = { "false", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_null]         = { "null", 1, MBCC_FMT_NONE, 0 },
    [MB_LLI_OP_checked_if_false] = { "checked_if_false", 5, MBCC_FMT_I32REL, 1 },
    [MB_LLI_OP_checked_add]  = { "checked_add", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_checked_sub]  = { "checked_sub", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_checked_mul]  = { "checked_mul", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_checked_mod]  = { "checked_mod", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_checked_lt]   = { "checked_lt", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_checked_return] = { "checked_return", 1, MBCC_FMT_NONE, 1 },
    [MB_LLI_OP_checked_inc_loc] = { "checked_inc_loc", 2, MBCC_FMT_U8, 1 },
};

static uint16_t mbcc_rd_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static int32_t mbcc_rd_i32(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return (int32_t)u;
}

/* ---- collected function info ----------------------------------------- */
typedef struct MbccFn {
    const uint8_t *bc;
    size_t bc_len;
    unsigned short arg_count, var_count, stack_size, closure_vars;
    const MBJSValue *pool; /* constant pool (owned by the function value) */
    size_t pool_count;
    uint8_t *lli;         /* translated MochiLLI IR, NULL when not lowerable */
    size_t lli_len;
    size_t lli_raw_len;   /* lli_len before the peephole optimizer */
    int opt_folded;       /* constant-op pairs folded */
    int opt_removed;      /* instructions removed */
    int opt_threaded;     /* goto chains retargeted */
    char jsname[48];      /* sanitized JS name ("acc", "fib"), or "" */
    char name[80];        /* C symbol: mbcc_fn_<jsname|n> */
} MbccFn;

typedef struct MbccList {
    MbccFn *fn;
    int count;
    int cap;
} MbccList;

/* Sanitize a JS function name into a C-identifier-ish fragment. */
static void mbcc_sanitize_name(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    if (!src)
        src = "";
    while (*src && (src[0] == ' ' || src[0] == '\t' || src[0] == '\n'))
        src++;
    while (*src && o + 1 < cap) {
        unsigned char c = (unsigned char)*src++;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_'))
            c = '_';
        if (o == 0 && c >= '0' && c <= '9')
            dst[o++] = '_';
        if (o + 1 < cap)
            dst[o++] = (char)c;
    }
    dst[o] = 0;
}

static void mbcc_wr_i32(uint8_t *p, int32_t v)
{
    uint32_t u = (uint32_t)v;
    p[0] = (uint8_t)u;
    p[1] = (uint8_t)(u >> 8);
    p[2] = (uint8_t)(u >> 16);
    p[3] = (uint8_t)(u >> 24);
}

/* MochiLLI peephole optimizer:
 *   - drops checked_nop and goto-to-next;
 *   - folds two adjacent push_i32 constants followed by a pure checked
 *     arithmetic/bitwise op into one push_i32;
 *   - remaps every branch displacement when instructions disappear.
 * Any unknown shape or unsafe constant (overflow, -0, division by zero) is
 * left untouched so the checked deopt path still owns it. */
static uint8_t *mbcc_opt_lli(const uint8_t *in, size_t in_len,
                              size_t *out_len, int *folded_out,
                              int *removed_out, int *threaded_out)
{
    size_t offs[MB_LLI_MAX_BC + 1];
    uint8_t ops[MB_LLI_MAX_BC + 1];
    uint8_t szs[MB_LLI_MAX_BC + 1];
    uint8_t keep[MB_LLI_MAX_BC + 1];
    int target[MB_LLI_MAX_BC + 1];
    int idx_at[MB_LLI_MAX_BC + 1];
    size_t map[MB_LLI_MAX_BC + 1];
    uint8_t *work = NULL, *out = NULL;
    int n = 0, removed = 0, folded = 0, threaded = 0;
    size_t off = 0, cursor = 0;
    int i;

    if (!in || in_len == 0 || in_len >= MB_LLI_MAX_BC)
        return NULL;
    memset(target, 0, sizeof target);
    memset(map, 0, sizeof map);
    for (i = 0; i <= (int)in_len; i++)
        idx_at[i] = -1;
    while (off < in_len) {
        uint8_t op = in[off];
        const MbccLliOpInfo *oi;
        if (op == 0 || op >= MB_LLI_OP_COUNT)
            return NULL;
        oi = &mbcc_lli_ops[op];
        if (oi->size == 0 || off + oi->size > in_len)
            return NULL;
        offs[n] = off;
        ops[n] = op;
        szs[n] = (uint8_t)oi->size;
        keep[n] = 1;
        idx_at[off] = n;
        n++;
        off += oi->size;
    }
    for (i = 0; i < n; i++) {
        const MbccLliOpInfo *oi = &mbcc_lli_ops[ops[i]];
        if (oi->fmt == MBCC_FMT_I32REL && ops[i] != MB_LLI_OP_push_i32) {
            int32_t rel = mbcc_rd_i32(in + offs[i] + 1);
            int64_t t = (int64_t)offs[i] + 5 + rel;
            if (t < 0 || (size_t)t >= in_len)
                return NULL;
            target[t] = 1;
        }
    }

    work = (uint8_t *)malloc(in_len);
    if (!work)
        return NULL;
    memcpy(work, in, in_len);

    /* Jump threading: a goto whose target is another goto is retargeted to
     * the final destination. A goto to the following instruction is dropped
     * later through keep[]. */
    for (i = 0; i < n; i++) {
        int32_t rel;
        int64_t t;
        int hops = 0;
        if (ops[i] != MB_LLI_OP_goto)
            continue;
        rel = mbcc_rd_i32(in + offs[i] + 1);
        t = (int64_t)offs[i] + 5 + rel;
        while (t >= 0 && (size_t)t < in_len && idx_at[t] >= 0 &&
               ops[idx_at[t]] == MB_LLI_OP_goto && hops < 32) {
            int32_t rel2 = mbcc_rd_i32(in + offs[idx_at[t]] + 1);
            int64_t t2 = (int64_t)offs[idx_at[t]] + 5 + rel2;
            if (t2 == t)
                break;
            t = t2;
            hops++;
        }
        if (hops > 0) {
            int32_t nrel = (int32_t)(t - ((int64_t)offs[i] + 5));
            mbcc_wr_i32(work + offs[i] + 1, nrel);
            threaded++;
        }
    }

    for (i = 0; i + 2 < n; ) {
        uint8_t bop = ops[i + 2];
        int ok = 0;
        int32_t a, b, r = 0;
        if (ops[i] == MB_LLI_OP_push_i32 &&
            ops[i + 1] == MB_LLI_OP_push_i32 &&
            !target[offs[i + 1]] && !target[offs[i + 2]]) {
            a = mbcc_rd_i32(in + offs[i] + 1);
            b = mbcc_rd_i32(in + offs[i + 1] + 1);
            switch (bop) {
            case MB_LLI_OP_checked_add:
                r = (int32_t)((int64_t)a + (int64_t)b);
                ok = ((int64_t)a + (int64_t)b) >= INT32_MIN &&
                     ((int64_t)a + (int64_t)b) <= INT32_MAX;
                break;
            case MB_LLI_OP_checked_sub:
                r = (int32_t)((int64_t)a - (int64_t)b);
                ok = ((int64_t)a - (int64_t)b) >= INT32_MIN &&
                     ((int64_t)a - (int64_t)b) <= INT32_MAX;
                break;
            case MB_LLI_OP_checked_mul:
                {
                    int64_t p = (int64_t)a * (int64_t)b;
                    ok = p >= INT32_MIN && p <= INT32_MAX &&
                         !(p == 0 && (a | b) < 0);
                    r = (int32_t)p;
                }
                break;
            case MB_LLI_OP_checked_mod:
                ok = a >= 0 && b > 0;
                if (ok) r = a % b;
                break;
            case MB_LLI_OP_shl:
                r = (int32_t)((uint32_t)a << (b & 31));
                ok = 1;
                break;
            case MB_LLI_OP_sar:
                r = a >> (b & 31);
                ok = 1;
                break;
            case MB_LLI_OP_shr:
                {
                    uint32_t ur = (uint32_t)a >> (b & 31);
                    ok = ur <= (uint32_t)INT32_MAX;
                    r = (int32_t)ur;
                }
                break;
            case MB_LLI_OP_and: r = a & b; ok = 1; break;
            case MB_LLI_OP_xor: r = a ^ b; ok = 1; break;
            case MB_LLI_OP_or:  r = a | b; ok = 1; break;
            default: break;
            }
            if (ok) {
                mbcc_wr_i32(work + offs[i] + 1, r);
                keep[i + 1] = 0;
                keep[i + 2] = 0;
                folded++;
                i += 3;
                continue;
            }
        }
        i++;
    }

    for (i = 0; i < n; i++) {
        if (ops[i] == MB_LLI_OP_checked_nop)
            keep[i] = 0;
        else if (ops[i] == MB_LLI_OP_goto &&
                 mbcc_rd_i32(work + offs[i] + 1) == 0)
            keep[i] = 0;
    }

    /* dup; put_loc* X; drop  ==  put_loc* X (same stack and local effect). */
    for (i = 0; i + 2 < n; i++) {
        if (!keep[i] || !keep[i + 1] || !keep[i + 2])
            continue;
        if (ops[i] == MB_LLI_OP_dup &&
            (ops[i + 1] == MB_LLI_OP_put_loc ||
             ops[i + 1] == MB_LLI_OP_put_loc_check ||
             ops[i + 1] == MB_LLI_OP_put_arg) &&
            ops[i + 2] == MB_LLI_OP_drop &&
            !target[offs[i + 1]] && !target[offs[i + 2]]) {
            keep[i] = 0;
            keep[i + 2] = 0;
            i += 2;
        }
    }

    /* get_loc X; put_loc X is a no-op. */
    for (i = 0; i + 1 < n; i++) {
        if (!keep[i] || !keep[i + 1])
            continue;
        if (ops[i] == MB_LLI_OP_get_loc &&
            ops[i + 1] == MB_LLI_OP_put_loc &&
            mbcc_rd_u16(in + offs[i] + 1) ==
                mbcc_rd_u16(in + offs[i + 1] + 1) &&
            !target[offs[i + 1]]) {
            keep[i] = 0;
            keep[i + 1] = 0;
            i++;
        }
    }

    for (i = 0; i < n; i++) {
        map[offs[i]] = cursor;
        if (!keep[i]) {
            removed++;
            continue;
        }
        cursor += szs[i];
    }
    map[in_len] = cursor;
    out = (uint8_t *)malloc(cursor ? cursor : 1);
    if (!out) {
        free(work);
        return NULL;
    }
    cursor = 0;
    for (i = 0; i < n; i++) {
        if (!keep[i])
            continue;
        memcpy(out + cursor, work + offs[i], szs[i]);
        if (mbcc_lli_ops[ops[i]].fmt == MBCC_FMT_I32REL &&
            ops[i] != MB_LLI_OP_push_i32) {
            int32_t rel = mbcc_rd_i32(in + offs[i] + 1);
            size_t tgt = (size_t)((int64_t)offs[i] + 5 + rel);
            int32_t nrel = (int32_t)((int64_t)map[tgt] -
                                      (int64_t)(cursor + 5));
            mbcc_wr_i32(out + cursor + 1, nrel);
        }
        cursor += szs[i];
    }
    free(work);
    *out_len = cursor;
    *folded_out = folded;
    *removed_out = removed;
    if (threaded_out)
        *threaded_out = threaded;
    return out;
}

static int mbcc_list_add(MBJSContext *ctx, MbccList *ls, MBJSValue v)
{
    const uint8_t *bc;
    size_t len;
    MbccFn *f;
    const char *nm;

    if (MBJS_GetFunctionBytecodeBuffer(v, &bc, &len) < 0 || len == 0)
        return -1;
    if (ls->count >= ls->cap) {
        int ncap = ls->cap ? ls->cap * 2 : 8;
        MbccFn *nf = (MbccFn *)realloc(ls->fn, (size_t)ncap * sizeof(*nf));
        if (!nf)
            return -1;
        ls->fn = nf;
        ls->cap = ncap;
    }
    f = &ls->fn[ls->count];
    memset(f, 0, sizeof(*f));
    f->bc = bc;
    f->bc_len = len;
    if (MBJS_GetFunctionFrameInfo(v, &f->arg_count, &f->var_count,
                                  &f->stack_size, &f->closure_vars,
                                  NULL, 0) < 0) {
        f->arg_count = 0;
        f->var_count = 0;
        f->stack_size = 0;
        f->closure_vars = 0;
    }
    if (MBJS_GetFunctionConstantPool(v, &f->pool, &f->pool_count) != 0) {
        f->pool = NULL;
        f->pool_count = 0;
    }
    /* JS debug name -> readable symbol (falls back to mbcc_fn_<index>). */
    nm = MBJS_GetFunctionBytecodeName(ctx, v);
    if (nm) {
        /* "<eval>"-style internal names are not useful as symbols. */
        if (nm[0] != '<')
            mbcc_sanitize_name(f->jsname, sizeof(f->jsname), nm);
        MBJS_FreeCString(ctx, nm);
    }
    if (f->jsname[0]) {
        int j, dup = 0;
        snprintf(f->name, sizeof(f->name), "mbcc_fn_%s", f->jsname);
        for (j = 0; j < ls->count; j++) {
            if (strcmp(ls->fn[j].name, f->name) == 0) { dup = 1; break; }
        }
        if (dup)
            snprintf(f->name, sizeof(f->name), "mbcc_fn_%s_%d", f->jsname, ls->count);
    } else {
        snprintf(f->name, sizeof(f->name), "mbcc_fn_%d", ls->count);
    }
    {
        size_t cap = len * 8 + 64;
        uint8_t *code = (uint8_t *)malloc(cap);
        if (code) {
            size_t n = mb_lli_compile_mbjs(bc, len, f->arg_count, code, cap);
            if (n > 0) {
                size_t olen = 0;
                int folded = 0, removed = 0, threaded = 0;
                uint8_t *opt = mbcc_opt_lli(code, n, &olen, &folded, &removed,
                                            &threaded);
                if (opt) {
                    free(code);
                    f->lli = opt;
                    f->lli_len = olen;
                    f->lli_raw_len = n;
                    f->opt_folded = folded;
                    f->opt_removed = removed;
                    f->opt_threaded = threaded;
                } else {
                    f->lli = code;
                    f->lli_len = n;
                    f->lli_raw_len = n;
                }
            } else {
                free(code);
            }
        }
    }
    ls->count++;
    return 0;
}

/* Recurse through the constant pool; nested bytecode functions are the
 * closure bodies defined inside this program. */
static void mbcc_walk(MBJSContext *ctx, MBJSValue v, MbccList *ls, int depth)
{
    const MBJSValue *pool = NULL;
    size_t n = 0, i;

    if (depth > 16)
        return;
    if (mbcc_list_add(ctx, ls, v) < 0)
        return;
    if (MBJS_GetFunctionConstantPool(v, &pool, &n) != 0)
        return;
    for (i = 0; i < n; i++) {
        int tag = MBJS_VALUE_GET_TAG(pool[i]);
        if (tag == MBJS_TAG_FUNCTION_BYTECODE) {
            mbcc_walk(ctx, pool[i], ls, depth + 1);
        } else if (tag == MBJS_TAG_OBJECT && MBJS_IsFunction(ctx, pool[i])) {
            const uint8_t *bc;
            size_t blen;
            if (MBJS_GetFunctionBytecodeBuffer(pool[i], &bc, &blen) == 0)
                mbcc_walk(ctx, pool[i], ls, depth + 1);
        }
    }
}

/* ---- preamble: MLIR-ish header + inline MochiLLI C runtime ----------- */

static uint32_t mbcc_fnv1a(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static const char *mbcc_host_os(void)
{
#if defined(_WIN32)
    return "win32";
#elif defined(__APPLE__)
    return "darwin";
#elif defined(__linux__)
    return "linux";
#else
    return "host";
#endif
}

/* Aggregate MochiLLI opcode histogram of every lowerable function. */
static void mbcc_emit_op_hist(FILE *fo, const MbccList *ls)
{
    unsigned counts[MB_LLI_OP_COUNT];
    unsigned total = 0;
    int i, first = 1;

    memset(counts, 0, sizeof(counts));
    for (i = 0; i < ls->count; i++) {
        const MbccFn *f = &ls->fn[i];
        size_t off = 0;
        if (!f->lli || f->lli_len == 0 || f->lli_len >= MB_LLI_MAX_BC)
            continue;
        while (off < f->lli_len) {
            uint8_t op = f->lli[off];
            const MbccLliOpInfo *oi;
            if (op == 0 || op >= MB_LLI_OP_COUNT)
                break;
            oi = &mbcc_lli_ops[op];
            if (oi->size == 0 || off + oi->size > f->lli_len)
                break;
            counts[op]++;
            total++;
            off += oi->size;
        }
    }
    fprintf(fo, "     mbcc.ops    : %u MochiLLI insns", total);
    for (i = 0; i < MB_LLI_OP_COUNT; i++) {
        if (!counts[i])
            continue;
        fprintf(fo, "%s %s x%u", first ? " --" : ",",
                mbcc_lli_ops[i].name, counts[i]);
        first = 0;
    }
    fprintf(fo, "\n");
}

static void mbcc_emit_preamble(FILE *fo, const char *filename,
                               const char *cname, const MbccList *ls,
                               const uint8_t *img, size_t image_len,
                               int lowered, int pure)
{
    int i;
    unsigned native_total = 0;
    unsigned raw_total = 0;
    int folded_total = 0, removed_total = 0, threaded_total = 0;

    fprintf(fo,
"/*===--------------------------------------------------------------------===*/\n"
"/*  .mbcc - MochiBerry Compiled Code (MBCC1)                               */\n"
"/*  module : %s\n", cname);
    fprintf(fo,
"    source : %s\n"
"    layout : mbcc.image -> MBC1 bytecode + per-function MochiLLI lowering\n"
"    style  : MLIR-ish module/type records + C--/LLVM basic blocks +\n"
"             .S-like assembly listing (gcc/clang -S ready)               */\n"
"/*-------------------------------------------------------------------------*/\n"
"/*   mbcc.module @%s {\n", filename ? filename : "<script>", cname);
    fprintf(fo,
"       mbcc.image  : %lu bytes (MBC1 bytecode, embedded below), fnv1a32 0x%08lx\n"
"       mbcc.arch   : %d-bit %s\n"
"       mbcc.funcs  : %d total, %d lowered to native C (MochiLLI tier 0a)\n"
"     }\n",
            (unsigned long)image_len,
            (unsigned long)mbcc_fnv1a(img, image_len),
            (int)(sizeof(void *) * 8), mbcc_host_os(), ls->count, lowered);
    for (i = 0; i < ls->count; i++) {
        const MbccFn *f = &ls->fn[i];
        const char *disp = f->jsname[0] ? f->jsname : f->name;
        fprintf(fo,
"     mbcc.func @%s { symbol = %s, args = %u, vars = %u, stack = %u, closures = %u, "
"mlli = %s (%lu bytes) }\n",
                disp, f->name, (unsigned)f->arg_count,
                (unsigned)f->var_count,
                (unsigned)f->stack_size,
                (unsigned)f->closure_vars,
                f->lli ? "native" : "bytecode-image",
                (unsigned long)(f->lli ? f->lli_len : f->bc_len));
        if (f->lli) {
            native_total += (unsigned)f->lli_len;
            raw_total += (unsigned)f->lli_raw_len;
            folded_total += f->opt_folded;
            removed_total += f->opt_removed;
            threaded_total += f->opt_threaded;
        }
    }
    fprintf(fo,
"     mbcc.stats  : %d lowerable, %d image-only, %lu bytes of MochiLLI IR\n"
"     mbcc.opt    : peephole folded %d op pair(s), removed %d insn(s), "
"threaded %d goto(s), %u -> %u LLI bytes\n"
"     mbcc.tiers  : T2 VectorJet(2), T3 VectorJet(3), T4 MochiTurboJ(4), "
"T5 TurboJet(5) -> mochijitty-<arch>.mbcd\n",
            lowered, ls->count - lowered, (unsigned long)native_total,
            folded_total, removed_total, threaded_total, raw_total,
            native_total);
    mbcc_emit_op_hist(fo, ls);
    fprintf(fo,
"     mbcc.tier0  : MochiLLI opcodes (mb-lli.h) -- MBCC_OP_* below\n"
"     mbcc.abi    : MBCC1 / MBABI1\n"
"   }\n"
"*===--------------------------------------------------------------------===*/\n"
"\n");
    fputs("#include <stdint.h>\n"
"#include <stddef.h>\n"
"\n"
"/* ---- MLIR-ish type records (C99, no external headers) ---- */\n"
"#define MBCC_ABI \"MBCC1\"\n"
"#define MBCC_MAX_LOCALS 64\n"
"#define MBCC_MAX_STACK  256\n"
"\n"
"typedef struct mbcc_val { uint64_t u; int64_t tag; } mbcc_val; /* = MbLliValue */\n"
"enum {\n"
"    MBCC_TAG_INT = 0, MBCC_TAG_BOOL = 1, MBCC_TAG_NULL = 2,\n"
"    MBCC_TAG_UNDEFINED = 3, MBCC_TAG_UNINITIALIZED = 4\n"
"};\n"
"\n"
"typedef struct mbcc_vm {\n"
"    mbcc_val loc[MBCC_MAX_LOCALS];\n"
"    int      nloc;\n"
"    mbcc_val ret;\n"
"    mbcc_val st[MBCC_MAX_STACK];\n"
"    int      sp;\n"
"    int      halted;\n"
"    int      deopt;\n"
"    const char *error;\n"
"} mbcc_vm;\n"
"\n"
"/* ---- mbcc_rt: inline MochiLLI op runtime (aligned with mb-lli.c) ---- */\n"
"#if defined(__GNUC__) || defined(__clang__)\n"
"#define MBCC_HOT      __attribute__((hot))\n"
"#define MBCC_UNLIKELY(x) __builtin_expect(!!(x), 0)\n"
"#else\n"
"#define MBCC_HOT\n"
"#define MBCC_UNLIKELY(x) (x)\n"
"#endif\n"
"static void mbcc_push(mbcc_vm *vm, mbcc_val v)\n"
"{\n"
"    if (MBCC_UNLIKELY(vm->sp >= MBCC_MAX_STACK)) { vm->error = \"stack overflow\"; vm->deopt = 1; return; }\n"
"    vm->st[vm->sp++] = v;\n"
"}\n"
"static mbcc_val mbcc_pop(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val z; z.u = 0; z.tag = MBCC_TAG_UNDEFINED;\n"
"    if (vm->sp <= 0) { vm->error = \"stack underflow\"; vm->deopt = 1; return z; }\n"
"    return vm->st[--vm->sp];\n"
"}\n"
"static mbcc_val mbcc_i32(int32_t v)\n"
"{\n"
"    mbcc_val z; z.u = (uint64_t)(uint32_t)v; z.tag = MBCC_TAG_INT; return z;\n"
"}\n"
"static mbcc_val mbcc_tagged(int64_t tag, uint64_t u)\n"
"{\n"
"    mbcc_val z; z.u = u; z.tag = tag; return z;\n"
"}\n"
"static int mbcc_truthy_checked(mbcc_val v, int *truth)\n"
"{\n"
"    if (v.tag == MBCC_TAG_INT) { *truth = (int32_t)(uint32_t)v.u != 0; return 1; }\n"
"    if (v.tag == MBCC_TAG_BOOL) { *truth = (uint32_t)v.u != 0; return 1; }\n"
"    if (v.tag == MBCC_TAG_NULL || v.tag == MBCC_TAG_UNDEFINED) { *truth = 0; return 1; }\n"
"    return 0;\n"
"}\n"
"static int32_t mbcc_l_i32(mbcc_val v) { return (int32_t)(uint32_t)v.u; }\n"
"\n"
"/* ---- checked int32 helpers (tag / overflow / -0 / TDZ guards) ---- */\n"
"static void mbcc_op_checked_nop(mbcc_vm *vm) { (void)vm; }\n"
"static void mbcc_op_push_i32(mbcc_vm *vm, int32_t v) { mbcc_push(vm, mbcc_i32(v)); }\n"
"static void mbcc_op_undefined(mbcc_vm *vm) { mbcc_push(vm, mbcc_tagged(MBCC_TAG_UNDEFINED, 0)); }\n"
"static void mbcc_op_null(mbcc_vm *vm) { mbcc_push(vm, mbcc_tagged(MBCC_TAG_NULL, 0)); }\n"
"static void mbcc_op_true(mbcc_vm *vm) { mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, 1)); }\n"
"static void mbcc_op_false(mbcc_vm *vm) { mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, 0)); }\n"
"static void mbcc_op_drop(mbcc_vm *vm) { (void)mbcc_pop(vm); }\n"
"static void mbcc_op_dup(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val v = mbcc_pop(vm);\n"
"    mbcc_push(vm, v); mbcc_push(vm, v);\n"
"}\n"
"static void mbcc_op_get_loc(mbcc_vm *vm, int idx) { mbcc_push(vm, vm->loc[idx]); }\n"
"static void mbcc_op_put_loc(mbcc_vm *vm, int idx) { vm->loc[idx] = mbcc_pop(vm); }\n"
"static void mbcc_op_set_loc(mbcc_vm *vm, int idx) { vm->loc[idx] = vm->st[vm->sp - 1]; }\n"
"static void mbcc_op_get_arg(mbcc_vm *vm, int idx) { mbcc_push(vm, vm->loc[idx]); }\n"
"static void mbcc_op_put_arg(mbcc_vm *vm, int idx) { vm->loc[idx] = mbcc_pop(vm); }\n"
"static void mbcc_op_set_arg(mbcc_vm *vm, int idx) { vm->loc[idx] = vm->st[vm->sp - 1]; }\n"
"static void mbcc_op_get_loc_check(mbcc_vm *vm, int idx)\n"
"{\n"
"    if (vm->loc[idx].tag == MBCC_TAG_UNINITIALIZED) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, vm->loc[idx]);\n"
"}\n"
"static void mbcc_op_put_loc_check(mbcc_vm *vm, int idx)\n"
"{\n"
"    if (vm->loc[idx].tag == MBCC_TAG_UNINITIALIZED) { vm->deopt = 1; return; }\n"
"    vm->loc[idx] = mbcc_pop(vm);\n"
"}\n"
"static void mbcc_op_put_loc_check_init(mbcc_vm *vm, int idx)\n"
"{\n"
"    if (vm->loc[idx].tag != MBCC_TAG_UNINITIALIZED) { vm->deopt = 1; return; }\n"
"    vm->loc[idx] = mbcc_pop(vm);\n"
"}\n"
"static void mbcc_op_set_loc_uninit(mbcc_vm *vm, int idx)\n"
"{\n"
"    vm->loc[idx].u = 0; vm->loc[idx].tag = MBCC_TAG_UNINITIALIZED;\n"
"}\n"
"static void mbcc_op_checked_inc_loc(mbcc_vm *vm, int idx)\n"
"{\n"
"    int32_t v;\n"
"    if (vm->loc[idx].tag != MBCC_TAG_INT) { vm->deopt = 1; return; }\n"
"    v = mbcc_l_i32(vm->loc[idx]);\n"
"    if (v == 2147483647) { vm->deopt = 1; return; }\n"
"    vm->loc[idx] = mbcc_i32(v + 1);\n"
"}\n"
"static void mbcc_op_dec_loc(mbcc_vm *vm, int idx)\n"
"{\n"
"    int32_t v;\n"
"    if (vm->loc[idx].tag != MBCC_TAG_INT) { vm->deopt = 1; return; }\n"
"    v = mbcc_l_i32(vm->loc[idx]);\n"
"    if (v == (-2147483647 - 1)) { vm->deopt = 1; return; }\n"
"    vm->loc[idx] = mbcc_i32(v - 1);\n"
"}\n"
"static void mbcc_op_add_loc(mbcc_vm *vm, int idx)\n"
"{\n"
"    mbcc_val b; int32_t x; int64_t r;\n"
"    if (vm->sp <= 0) { vm->deopt = 1; return; }\n"
"    b = vm->st[vm->sp - 1];\n"
"    if (b.tag != MBCC_TAG_INT || vm->loc[idx].tag != MBCC_TAG_INT) { vm->deopt = 1; return; }\n"
"    x = mbcc_l_i32(vm->loc[idx]);\n"
"    r = (int64_t)x + (int64_t)mbcc_l_i32(b);\n"
"    if (r < (-2147483647 - 1) || r > 2147483647) { vm->deopt = 1; return; }\n"
"    vm->loc[idx] = mbcc_i32((int32_t)r);\n"
"    vm->sp--;\n"
"}\n"
"static void mbcc_op_post_inc(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val v; int32_t x;\n"
"    if (vm->sp <= 0) { vm->deopt = 1; return; }\n"
"    v = vm->st[vm->sp - 1];\n"
"    if (v.tag != MBCC_TAG_INT) { vm->deopt = 1; return; }\n"
"    x = mbcc_l_i32(v);\n"
"    if (x == 2147483647) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, v); /* old value below */\n"
"    vm->st[vm->sp - 1] = mbcc_i32(x + 1); /* new value on top */\n"
"}\n"
"static void mbcc_op_post_dec(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val v; int32_t x;\n"
"    if (vm->sp <= 0) { vm->deopt = 1; return; }\n"
"    v = vm->st[vm->sp - 1];\n"
"    if (v.tag != MBCC_TAG_INT) { vm->deopt = 1; return; }\n"
"    x = mbcc_l_i32(v);\n"
"    if (x == (-2147483647 - 1)) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, v); /* old value below */\n"
"    vm->st[vm->sp - 1] = mbcc_i32(x - 1); /* new value on top */\n"
"}\n"
"\n"
"/* guarded binary int ops (a OP b with exact JS int32 fast-path guards) */\n"
"static int mbcc_bin(mbcc_vm *vm, int32_t *a, int32_t *b)\n"
"{\n"
"    mbcc_val vb, va;\n"
"    if (vm->sp < 2) { vm->deopt = 1; return 0; }\n"
"    vb = vm->st[vm->sp - 1]; va = vm->st[vm->sp - 2];\n"
"    if (va.tag != MBCC_TAG_INT || vb.tag != MBCC_TAG_INT) { vm->deopt = 1; return 0; }\n"
"    *a = mbcc_l_i32(va); *b = mbcc_l_i32(vb);\n"
"    vm->sp -= 2;\n"
"    return 1;\n"
"}\n"
"static void mbcc_op_checked_add(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b; int64_t r;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    r = (int64_t)a + (int64_t)b;\n"
"    if (r < (-2147483647 - 1) || r > 2147483647) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, mbcc_i32((int32_t)r));\n"
"}\n"
"static void mbcc_op_checked_sub(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b; int64_t r;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    r = (int64_t)a - (int64_t)b;\n"
"    if (r < (-2147483647 - 1) || r > 2147483647) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, mbcc_i32((int32_t)r));\n"
"}\n"
"static void mbcc_op_checked_mul(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b; int64_t r;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    r = (int64_t)a * (int64_t)b;\n"
"    if (r < (-2147483647 - 1) || r > 2147483647) { vm->deopt = 1; return; }\n"
"    if (r == 0 && (a | b) < 0) { vm->deopt = 1; return; } /* -0 */\n"
"    mbcc_push(vm, mbcc_i32((int32_t)r));\n"
"}\n"
"static void mbcc_op_checked_mod(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    if (a < 0 || b <= 0) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, mbcc_i32(a % b));\n"
"}\n"
"static void mbcc_op_checked_lt(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, a < b ? 1u : 0u));\n"
"}\n"
"static void mbcc_op_lte(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, a <= b ? 1u : 0u));\n"
"}\n"
"static void mbcc_op_gt(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, a > b ? 1u : 0u));\n"
"}\n"
"static void mbcc_op_gte(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, a >= b ? 1u : 0u));\n"
"}\n"
"static void mbcc_op_eq(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, a == b ? 1u : 0u));\n"
"}\n"
"static void mbcc_op_neq(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, a != b ? 1u : 0u));\n"
"}\n"
"static void mbcc_op_strict_eq(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, a == b ? 1u : 0u));\n"
"}\n"
"static void mbcc_op_strict_neq(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, a != b ? 1u : 0u));\n"
"}\n"
"static void mbcc_op_shl(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_i32((int32_t)((uint32_t)a << (b & 31))));\n"
"}\n"
"static void mbcc_op_sar(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_i32(a >> (b & 31)));\n"
"}\n"
"static void mbcc_op_shr(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b; uint32_t r;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    r = (uint32_t)a >> (b & 31);\n"
"    if (r > 2147483647u) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, mbcc_i32((int32_t)r));\n"
"}\n"
"static void mbcc_op_and(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_i32(a & b));\n"
"}\n"
"static void mbcc_op_xor(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_i32(a ^ b));\n"
"}\n"
"static void mbcc_op_or(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    if (!mbcc_bin(vm, &a, &b)) return;\n"
"    mbcc_push(vm, mbcc_i32(a | b));\n"
"}\n"
"static void mbcc_op_neg(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val v; int32_t a;\n"
"    if (vm->sp <= 0) { vm->deopt = 1; return; }\n"
"    v = mbcc_pop(vm);\n"
"    if (v.tag != MBCC_TAG_INT) { vm->deopt = 1; return; }\n"
"    a = mbcc_l_i32(v);\n"
"    if (a == 0 || a == (-2147483647 - 1)) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, mbcc_i32(-a));\n"
"}\n"
"static void mbcc_op_bitnot(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val v;\n"
"    if (vm->sp <= 0) { vm->deopt = 1; return; }\n"
"    v = mbcc_pop(vm);\n"
"    if (v.tag != MBCC_TAG_INT) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, mbcc_i32(~mbcc_l_i32(v)));\n"
"}\n"
"static void mbcc_op_lnot(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val v; int truth;\n"
"    if (vm->sp <= 0) { vm->deopt = 1; return; }\n"
"    v = mbcc_pop(vm);\n"
"    if (!mbcc_truthy_checked(v, &truth)) { vm->deopt = 1; return; }\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, truth ? 0u : 1u));\n"
"}\n"
"static int mbcc_cond_pop(mbcc_vm *vm, int *truth)\n"
"{\n"
"    mbcc_val v;\n"
"    if (vm->sp <= 0) { vm->deopt = 1; return 0; }\n"
"    v = mbcc_pop(vm);\n"
"    if (!mbcc_truthy_checked(v, truth)) { vm->deopt = 1; return 0; }\n"
"    return 1;\n"
"}\n"
"static int mbcc_op_checked_if_false(mbcc_vm *vm) /* taken when falsy */\n"
"{\n"
"    int truth = 0;\n"
"    if (!mbcc_cond_pop(vm, &truth)) return 0;\n"
"    return !truth;\n"
"}\n"
"static int mbcc_op_if_true(mbcc_vm *vm)\n"
"{\n"
"    int truth = 0;\n"
"    if (!mbcc_cond_pop(vm, &truth)) return 0;\n"
"    return truth;\n"
"}\n"
"static void mbcc_op_checked_return(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val v;\n"
"    if (vm->sp <= 0) { vm->deopt = 1; return; }\n"
"    v = mbcc_pop(vm);\n"
"    if (!(v.tag == MBCC_TAG_INT || v.tag == MBCC_TAG_BOOL ||\n"
"          v.tag == MBCC_TAG_NULL || v.tag == MBCC_TAG_UNDEFINED)) {\n"
"        vm->deopt = 1; return;\n"
"    }\n"
"    vm->ret = v;\n"
"    vm->halted = 1;\n"
"}\n"
"\n"
"/* ---- untyped certified-subset ops (1..16, mb-lli.h) ---- */\n"
"static int mbcc_untyped_truthy(mbcc_val v)\n"
"{\n"
"    if (v.tag == MBCC_TAG_INT) return mbcc_l_i32(v) != 0;\n"
"    if (v.tag == MBCC_TAG_BOOL) return (int)v.u != 0;\n"
"    if (v.tag == MBCC_TAG_NULL || v.tag == MBCC_TAG_UNDEFINED) return 0;\n"
"    return v.u != 0;\n"
"}\n"
"static void mbcc_op_inc_loc(mbcc_vm *vm, int idx)\n"
"{\n"
"    int32_t v = mbcc_l_i32(vm->loc[idx]);\n"
"    vm->loc[idx] = mbcc_i32((int32_t)((uint32_t)v + 1u));\n"
"}\n"
"static void mbcc_op_add(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val b = mbcc_pop(vm), a = mbcc_pop(vm);\n"
"    mbcc_push(vm, mbcc_i32((int32_t)((uint32_t)a.u + (uint32_t)b.u)));\n"
"}\n"
"static void mbcc_op_sub(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val b = mbcc_pop(vm), a = mbcc_pop(vm);\n"
"    mbcc_push(vm, mbcc_i32((int32_t)((uint32_t)a.u - (uint32_t)b.u)));\n"
"}\n"
"static void mbcc_op_mul(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val b = mbcc_pop(vm), a = mbcc_pop(vm);\n"
"    mbcc_push(vm, mbcc_i32((int32_t)((uint32_t)a.u * (uint32_t)b.u)));\n"
"}\n"
"static void mbcc_op_mod(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    b = mbcc_l_i32(mbcc_pop(vm));\n"
"    a = mbcc_l_i32(mbcc_pop(vm));\n"
"    if (b == 0) mbcc_push(vm, mbcc_tagged(MBCC_TAG_UNDEFINED, 0));\n"
"    else mbcc_push(vm, mbcc_i32(a % b));\n"
"}\n"
"static void mbcc_op_lt(mbcc_vm *vm)\n"
"{\n"
"    int32_t a, b;\n"
"    b = mbcc_l_i32(mbcc_pop(vm));\n"
"    a = mbcc_l_i32(mbcc_pop(vm));\n"
"    mbcc_push(vm, mbcc_tagged(MBCC_TAG_BOOL, a < b ? 1u : 0u));\n"
"}\n"
"static void mbcc_op_return(mbcc_vm *vm)\n"
"{\n"
"    vm->ret = mbcc_pop(vm);\n"
"    vm->halted = 1;\n"
"}\n"
"static void mbcc_op_nop(mbcc_vm *vm) { (void)vm; }\n"
"static int mbcc_op_if_false(mbcc_vm *vm)\n"
"{\n"
"    mbcc_val v = mbcc_pop(vm);\n"
"    return !mbcc_untyped_truthy(v);\n"
"}\n"
"\n"
"/* ---- MochiLLI opcode mnemonics (mb-lli.h / MBCC_OP_*) ---- */\n"
"#define MBCC_OP_checked_nop()        mbcc_op_checked_nop(vm)\n"
"#define MBCC_OP_push_i32(v)          mbcc_op_push_i32(vm, (v))\n"
"#define MBCC_OP_undefined()          mbcc_op_undefined(vm)\n"
"#define MBCC_OP_null()               mbcc_op_null(vm)\n"
"#define MBCC_OP_true()               mbcc_op_true(vm)\n"
"#define MBCC_OP_false()              mbcc_op_false(vm)\n"
"#define MBCC_OP_drop()               mbcc_op_drop(vm)\n"
"#define MBCC_OP_dup()                mbcc_op_dup(vm)\n"
"#define MBCC_OP_get_loc(n)           mbcc_op_get_loc(vm, (n))\n"
"#define MBCC_OP_put_loc(n)           mbcc_op_put_loc(vm, (n))\n"
"#define MBCC_OP_set_loc(n)           mbcc_op_set_loc(vm, (n))\n"
"#define MBCC_OP_get_arg(n)           mbcc_op_get_arg(vm, (n))\n"
"#define MBCC_OP_put_arg(n)           mbcc_op_put_arg(vm, (n))\n"
"#define MBCC_OP_set_arg(n)           mbcc_op_set_arg(vm, (n))\n"
"#define MBCC_OP_get_loc_check(n)     mbcc_op_get_loc_check(vm, (n))\n"
"#define MBCC_OP_put_loc_check(n)     mbcc_op_put_loc_check(vm, (n))\n"
"#define MBCC_OP_put_loc_check_init(n) mbcc_op_put_loc_check_init(vm, (n))\n"
"#define MBCC_OP_set_loc_uninit(n)    mbcc_op_set_loc_uninit(vm, (n))\n"
"#define MBCC_OP_checked_inc_loc(n)   mbcc_op_checked_inc_loc(vm, (n))\n"
"#define MBCC_OP_dec_loc(n)           mbcc_op_dec_loc(vm, (n))\n"
"#define MBCC_OP_add_loc(n)           mbcc_op_add_loc(vm, (n))\n"
"#define MBCC_OP_post_inc()           mbcc_op_post_inc(vm)\n"
"#define MBCC_OP_post_dec()           mbcc_op_post_dec(vm)\n"
"#define MBCC_OP_checked_add()        mbcc_op_checked_add(vm)\n"
"#define MBCC_OP_checked_sub()        mbcc_op_checked_sub(vm)\n"
"#define MBCC_OP_checked_mul()        mbcc_op_checked_mul(vm)\n"
"#define MBCC_OP_checked_mod()        mbcc_op_checked_mod(vm)\n"
"#define MBCC_OP_checked_lt()         mbcc_op_checked_lt(vm)\n"
"#define MBCC_OP_lte()                mbcc_op_lte(vm)\n"
"#define MBCC_OP_gt()                 mbcc_op_gt(vm)\n"
"#define MBCC_OP_gte()                mbcc_op_gte(vm)\n"
"#define MBCC_OP_eq()                 mbcc_op_eq(vm)\n"
"#define MBCC_OP_neq()                mbcc_op_neq(vm)\n"
"#define MBCC_OP_strict_eq()          mbcc_op_strict_eq(vm)\n"
"#define MBCC_OP_strict_neq()         mbcc_op_strict_neq(vm)\n"
"#define MBCC_OP_shl()                mbcc_op_shl(vm)\n"
"#define MBCC_OP_sar()                mbcc_op_sar(vm)\n"
"#define MBCC_OP_shr()                mbcc_op_shr(vm)\n"
"#define MBCC_OP_and()                mbcc_op_and(vm)\n"
"#define MBCC_OP_xor()                mbcc_op_xor(vm)\n"
"#define MBCC_OP_or()                 mbcc_op_or(vm)\n"
"#define MBCC_OP_neg()                mbcc_op_neg(vm)\n"
"#define MBCC_OP_bitnot()             mbcc_op_bitnot(vm)\n"
"#define MBCC_OP_lnot()               mbcc_op_lnot(vm)\n"
"#define MBCC_OP_nop()                mbcc_op_nop(vm)\n"
"#define MBCC_OP_inc_loc(n)           mbcc_op_inc_loc(vm, (n))\n"
"#define MBCC_OP_add()                mbcc_op_add(vm)\n"
"#define MBCC_OP_sub()                mbcc_op_sub(vm)\n"
"#define MBCC_OP_mul()                mbcc_op_mul(vm)\n"
"#define MBCC_OP_mod()                mbcc_op_mod(vm)\n"
"#define MBCC_OP_lt()                 mbcc_op_lt(vm)\n"
"#define MBCC_OP_if_false(L)          do { if (mbcc_op_if_false(vm)) goto L; } while (0)\n"
"#define MBCC_OP_return()             do { mbcc_op_return(vm); goto L_mbcc_exit; } while (0)\n"
"#define MBCC_OP_goto(L)              do { goto L; } while (0)\n"
"#define MBCC_OP_if_true(L)           do { if (mbcc_op_if_true(vm)) goto L; } while (0)\n"
"#define MBCC_OP_checked_if_false(L)  do { if (mbcc_op_checked_if_false(vm)) goto L; } while (0)\n"
"#define MBCC_OP_checked_return()     do { mbcc_op_checked_return(vm); goto L_mbcc_exit; } while (0)\n"
"#define MBCC_OP_GUARD()              do { if (MBCC_UNLIKELY(vm->deopt)) goto L_mbcc_deopt; } while (0)\n"
"\n", fo);
    (void)pure;
}

/* ---- per-function emission ------------------------------------------- */

static int mbcc_lli_lowerable(const MbccFn *f, unsigned char *is_target)
{
    size_t off = 0;

    if (!f->lli || f->lli_len == 0)
        return 0;
    memset(is_target, 0, f->lli_len + 1);
    while (off < f->lli_len) {
        uint8_t op = f->lli[off];
        const MbccLliOpInfo *oi;
        if (op == 0 || op >= MB_LLI_OP_COUNT)
            return 0;
        oi = &mbcc_lli_ops[op];
        if (oi->size == 0 || off + oi->size > f->lli_len)
            return 0;
        if (oi->fmt == MBCC_FMT_I32REL && op != MB_LLI_OP_push_i32) {
            int32_t rel = mbcc_rd_i32(f->lli + off + 1);
            int64_t target = (int64_t)off + 5 + rel;
            if (target < 0 || (size_t)target >= f->lli_len)
                return 0;
            is_target[target] = 1;
        }
        off += oi->size;
    }
    return 1;
}

static void mbcc_emit_native_fn(FILE *fo, const MbccFn *f,
                                const unsigned char *is_target)
{
    size_t off = 0;

    fprintf(fo,
"\n/*  .func %s  ; args=%u vars=%u stack=%u  [MochiLLI tier 0a -> native C]\n"
" *  opt: folded=%d removed=%d threaded=%d  %lu -> %lu LLI bytes\n"
" */\n"
"static MBCC_HOT int %s(mbcc_vm *vm)\n"
"{\n"
"    goto L_0000;\n",
            f->name, (unsigned)f->arg_count, (unsigned)f->var_count,
            (unsigned)f->stack_size, f->opt_folded, f->opt_removed,
            f->opt_threaded, (unsigned long)f->lli_raw_len,
            (unsigned long)f->lli_len, f->name);

    while (off < f->lli_len) {
        uint8_t op = f->lli[off];
        const MbccLliOpInfo *oi = &mbcc_lli_ops[op];
        const char *mn = oi->name;

        if (off == 0 || is_target[off])
            fprintf(fo, "L_%04lu:\n", (unsigned long)off);
        fprintf(fo, "    /* %04lu */  ", (unsigned long)off);
        switch (oi->fmt) {
        case MBCC_FMT_I32REL:
            if (op == MB_LLI_OP_push_i32) {
                fprintf(fo, "MBCC_OP_push_i32(%d);", mbcc_rd_i32(f->lli + off + 1));
            } else {
                int32_t rel = mbcc_rd_i32(f->lli + off + 1);
                size_t target = (size_t)((int64_t)off + 5 + rel);
                fprintf(fo, "MBCC_OP_%s(L_%04lu);", mn, (unsigned long)target);
            }
            break;
        case MBCC_FMT_U16:
            fprintf(fo, "MBCC_OP_%s(%u);", mn,
                    (unsigned)mbcc_rd_u16(f->lli + off + 1));
            break;
        case MBCC_FMT_U8:
            fprintf(fo, "MBCC_OP_%s(%u);", mn, (unsigned)f->lli[off + 1]);
            break;
        default:
            if (op == MB_LLI_OP_checked_return)
                fprintf(fo, "MBCC_OP_checked_return();");
            else
                fprintf(fo, "MBCC_OP_%s();", mn);
            break;
        }
        fprintf(fo, "   /* %s */\n", mn);
        if (oi->checked && op != MB_LLI_OP_checked_return)
            fprintf(fo, "    MBCC_OP_GUARD();\n");
        off += oi->size;
    }
    fprintf(fo,
"L_mbcc_exit:\n"
"    return 1;\n"
"L_mbcc_deopt:\n"
"    return 0;\n"
"}\n");
}

static uint32_t mbcc_rd_u32(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return u;
}

/* Print a constant-pool entry referenced by an operand: value for ints,
 * doubles and strings, a tag name for everything else. */
static void mbcc_print_const(FILE *fo, MBJSContext *ctx, const MbccFn *f,
                             uint32_t idx)
{
    MBJSValueConst v;
    int tag;

    if (!f->pool || idx >= f->pool_count) {
        fprintf(fo, "#%u", idx);
        return;
    }
    v = f->pool[idx];
    tag = MBJS_VALUE_GET_TAG(v);
    if (tag == MBJS_TAG_INT) {
        fprintf(fo, "#%u <%d>", idx, (int)MBJS_VALUE_GET_INT(v));
    } else if (tag == MBJS_TAG_FLOAT64) {
        double d = 0;
        MBJS_ToFloat64(ctx, &d, v);
        fprintf(fo, "#%u <%g>", idx, d);
    } else if (MBJS_IsString(v)) {
        size_t l = 0, i, n;
        const char *s = MBJS_ToCStringLen(ctx, &l, v);
        if (!s) {
            fprintf(fo, "#%u <str>", idx);
            return;
        }
        n = l < 28 ? l : 28;
        fprintf(fo, "#%u <\"", idx);
        for (i = 0; i < n; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c == '\n') fputs("\\n", fo);
            else if (c == '\t') fputs("\\t", fo);
            else if (c == '"') fputs("\\\"", fo);
            else if (c == '\\') fputs("\\\\", fo);
            else if (c < 0x20 || c >= 0x7f) fprintf(fo, "\\x%02x", c);
            else fputc(c, fo);
        }
        if (l > n) fputs("...", fo);
        fputs("\">", fo);
        MBJS_FreeCString(ctx, s);
    } else if (tag == MBJS_TAG_FUNCTION_BYTECODE) {
        fprintf(fo, "#%u <func>", idx);
    } else if (tag == MBJS_TAG_OBJECT) {
        fprintf(fo, "#%u <object>", idx);
    } else if (tag == MBJS_TAG_BOOL) {
        fprintf(fo, "#%u <%s>", idx, MBJS_VALUE_GET_BOOL(v) ? "true" : "false");
    } else if (tag == MBJS_TAG_NULL) {
        fprintf(fo, "#%u <null>", idx);
    } else if (tag == MBJS_TAG_UNDEFINED) {
        fprintf(fo, "#%u <undefined>", idx);
    } else {
        fprintf(fo, "#%u <tag %d>", idx, tag);
    }
}

/* Decode one engine-bytecode operand into readable assembly form. */
static void mbcc_print_operand(FILE *fo, MBJSContext *ctx, const MbccFn *f,
                               size_t pc, const MbccOpInfo *oi)
{
    const uint8_t *p = f->bc + pc;
    const char *fmt = oi->fmt;

    if (!strcmp(fmt, "none") || !strncmp(fmt, "none_", 5))
        return;
    if (!strcmp(fmt, "i32")) {
        fprintf(fo, " %d", mbcc_rd_i32(p + 1));
    } else if (!strcmp(fmt, "u32")) {
        fprintf(fo, " %u", mbcc_rd_u32(p + 1));
    } else if (!strcmp(fmt, "i16")) {
        fprintf(fo, " %d", (int)(int16_t)mbcc_rd_u16(p + 1));
    } else if (!strcmp(fmt, "u16") || !strcmp(fmt, "npop") ||
               !strcmp(fmt, "arg") || !strcmp(fmt, "loc") ||
               !strcmp(fmt, "var_ref")) {
        fprintf(fo, " %u", (unsigned)mbcc_rd_u16(p + 1));
    } else if (!strcmp(fmt, "u8") || !strcmp(fmt, "loc8")) {
        fprintf(fo, " %u", (unsigned)p[1]);
    } else if (!strcmp(fmt, "const8")) {
        fputc(' ', fo);
        mbcc_print_const(fo, ctx, f, (uint32_t)p[1]);
    } else if (!strcmp(fmt, "i8")) {
        fprintf(fo, " %d", (int)(int8_t)p[1]);
    } else if (!strcmp(fmt, "const")) {
        fputc(' ', fo);
        mbcc_print_const(fo, ctx, f, mbcc_rd_u32(p + 1));
    } else if (!strcmp(fmt, "atom") || !strcmp(fmt, "private")) {
        fprintf(fo, " #atom %u", mbcc_rd_u32(p + 1));
    } else if (!strcmp(fmt, "atom_u8")) {
        fprintf(fo, " #atom %u, %u", mbcc_rd_u32(p + 1), (unsigned)p[5]);
    } else if (!strcmp(fmt, "label")) {
        fprintf(fo, " -> %04ld", (long)pc + 1 + mbcc_rd_i32(p + 1));
    } else if (!strcmp(fmt, "label8")) {
        fprintf(fo, " -> %04ld", (long)pc + 1 + (int)(int8_t)p[1]);
    } else if (!strcmp(fmt, "label16")) {
        fprintf(fo, " -> %04ld", (long)pc + 1 + (int)(int16_t)mbcc_rd_u16(p + 1));
    } else if (!strcmp(fmt, "label_u16")) {
        fprintf(fo, " -> %04ld", (long)pc + 1 + (int)mbcc_rd_u16(p + 1));
    } else {
        unsigned i;
        for (i = 1; i < oi->size; i++)
            fprintf(fo, " %02x", p[i]);
    }
}

static void mbcc_emit_bc_listing(FILE *fo, MBJSContext *ctx, const MbccFn *f)
{
    size_t pc = 0;
    unsigned insns = 0;

    fprintf(fo,
"\n/*  .func %s  ; args=%u vars=%u stack=%u closures=%u bc=%lu  [bytecode image only]\n"
" *  MochiLLI tier 0a cannot lower this body (calls/globals/objects/strings/\n"
" *  floats/... or bytecode > %d bytes); it stays in mbcc_image for the\n"
" *  engine's interpreter and JIT tiers. Engine bytecode listing:\n"
" *\n"
" *  .text.%s\n",
            f->name, (unsigned)f->arg_count, (unsigned)f->var_count,
            (unsigned)f->stack_size, (unsigned)f->closure_vars,
            (unsigned long)f->bc_len, MB_LLI_MAX_BC, f->name);
    while (pc < f->bc_len) {
        int op = f->bc[pc];
        const MbccOpInfo *oi;
        if (op < 0 || op >= MBCC_OP_COUNT)
            break;
        oi = &mbcc_ops[op];
        if (oi->size <= 0 || pc + oi->size > f->bc_len)
            break;
        fprintf(fo, " *  %04lu: %-18s", (unsigned long)pc, oi->name);
        mbcc_print_operand(fo, ctx, f, pc, oi);
        fprintf(fo, "\n");
        pc += oi->size;
        insns++;
    }
    fprintf(fo,
" *  ; %u instruction(s)\n"
" */\n"
"static int %s(mbcc_vm *vm)\n"
"{\n"
"    (void)vm;\n"
"    return 0; /* deopt: run this function from mbcc_image */\n"
"}\n",
            insns, f->name);
}

static void mbcc_emit_image(FILE *fo, const uint8_t *img, size_t len)
{
    size_t i;
    int col = 0;

    fprintf(fo,
"\n/* ---- .rodata: MBC1 bytecode image (AOT payload) ---- */\n"
"const unsigned char mbcc_image[%lu] = {\n", (unsigned long)(len ? len : 1));
    if (len == 0)
        fprintf(fo, "    0x00 /* empty */\n");
    for (i = 0; i < len; i++) {
        if (i != 0)
            fprintf(fo, ", ");
        if (col == 0)
            fprintf(fo, "\n    ");
        fprintf(fo, "0x%02x", img[i]);
        if (++col == 12)
            col = 0;
    }
    if (len != 0)
        fprintf(fo, "\n");
    fprintf(fo,
"};\n"
"const unsigned long mbcc_image_len = %lu;\n"
"#define MBCC_IMAGE_LEN %luul\n",
            (unsigned long)len, (unsigned long)len);
}

static void mbcc_emit_descriptor(FILE *fo, const char *cname,
                                 const MbccList *ls, int lowered)
{
    int i;

    fprintf(fo,
"\n/* ---- mbcc_module descriptor (MBABI1-style AOT payload record) ---- */\n"
"typedef struct mbcc_entry {\n"
"    const char *name;      /* .mbcc function symbol */\n"
"    int         kind;      /* 1 = native MochiLLI lowering, 0 = image only */\n"
"    int         arg_count;\n"
"    int         var_count;\n"
"    int         stack_size;\n"
"    unsigned int bc_len;\n"
"    int (*fn)(mbcc_vm *vm);\n"
"} mbcc_entry;\n"
"\n"
"const mbcc_entry mbcc_entries[%d] = {\n", ls->count ? ls->count : 1);
    if (ls->count == 0)
        fprintf(fo, "    { 0, 0, 0, 0, 0, 0, 0 }\n");
    for (i = 0; i < ls->count; i++) {
        const MbccFn *f = &ls->fn[i];
        int native = (f->lli && f->lli_len > 0 && f->lli_len < MB_LLI_MAX_BC) ? 1 : 0;
        fprintf(fo,
"    { \"%s\", %d, %d, %d, %d, %lu, %s }%s\n",
                f->name, native, (int)f->arg_count, (int)f->var_count,
                (int)f->stack_size, (unsigned long)f->bc_len, f->name,
                i + 1 < ls->count ? "," : "");
    }
    fprintf(fo,
"};\n"
"const char *const mbcc_module_name = \"%s\";\n"
"const char *const mbcc_abi = MBCC_ABI;\n"
"const int mbcc_func_count = %d;\n"
"const int mbcc_lowered_count = %d;\n"
"const unsigned long mbcc_entry_count = %lu;\n",
            cname, ls->count, lowered,
            (unsigned long)(ls->count ? ls->count : 1));
}

static void mbcc_emit_main(FILE *fo, const char *cname)
{
    fputs("\n/* ---- optional entry point ----\n"
" *   -DMBCC_MAIN -DMBCC_ENGINE : engine AOT binary (needs mbjs-libc.h +\n"
" *                               libmochiberry at link time)\n"
" *   -DMBCC_MAIN               : standalone MochiLLI runner, calls a\n"
" *                               lowered function natively (no engine) */\n"
"#ifdef MBCC_MAIN\n"
"#include <string.h>\n"
"#ifdef MBCC_ENGINE\n"
"#include \"mbjs-libc.h\"\n"
"int main(int argc, char **argv)\n"
"{\n"
"    MBJSRuntime *rt = MBJS_NewRuntime();\n"
"    MBJSContext *ctx;\n"
"    int r;\n"
"    if (!rt)\n"
"        return 1;\n"
"    mbjs_std_init_handlers(rt);\n"
"    ctx = MBJS_NewContext(rt);\n"
"    if (!ctx) {\n"
"        MBJS_FreeRuntime(rt);\n"
"        return 1;\n"
"    }\n"
"    MBJS_SetModuleLoaderFunc2(rt, NULL, mbjs_module_loader,\n"
"                              mbjs_module_check_attributes, NULL);\n"
"    mbjs_std_add_helpers(ctx, argc, argv);\n"
"    mbjs_init_module_std(ctx, \"mbjs:std\");\n"
"    mbjs_init_module_os(ctx, \"mbjs:os\");\n"
"    mbjs_init_module_bjson(ctx, \"mbjs:bjson\");\n"
"    mbjs_load_patches(ctx, NULL);\n"
"    mbjs_std_eval_binary(ctx, mbcc_image, mbcc_image_len, 0);\n"
"    r = mbjs_std_loop(ctx);\n"
"    if (r)\n"
"        mbjs_std_dump_error(ctx);\n"
"    mbjs_std_free_handlers(rt);\n"
"    MBJS_FreeContext(ctx);\n"
"    MBJS_FreeRuntime(rt);\n"
"    return r ? 1 : 0;\n"
"}\n"
"#else /* standalone MochiLLI runner */\n"
"#include <stdio.h>\n"
"#include <stdlib.h>\n"
"int main(int argc, char **argv)\n"
"{\n"
"    mbcc_vm vm;\n"
"    const mbcc_entry *e;\n"
"    int idx, i;\n"
"    memset(&vm, 0, sizeof(vm));\n"
"    if (argc < 2) {\n"
"        printf(\"mbcc @%s : %d function(s), %d lowered to native C\\n\",\n"
"               mbcc_module_name, (int)mbcc_func_count, (int)mbcc_lowered_count);\n"
"        for (i = 0; i < (int)mbcc_entry_count; i++)\n"
"            printf(\"  [%d] %-12s %s args=%d vars=%d bc=%u\\n\", i,\n"
"                   mbcc_entries[i].name,\n"
"                   mbcc_entries[i].kind ? \"native-mlli\" : \"image-only \",\n"
"                   mbcc_entries[i].arg_count, mbcc_entries[i].var_count,\n"
"                   mbcc_entries[i].bc_len);\n"
"        printf(\"usage: %s <func-index> [int args...]\\n\", argv[0]);\n"
"        return 2;\n"
"    }\n"
"    idx = atoi(argv[1]);\n"
"    if (idx < 0 || idx >= (int)mbcc_entry_count) {\n"
"        fprintf(stderr, \"mbcc: function index %d out of range\\n\", idx);\n"
"        return 2;\n"
"    }\n"
"    e = &mbcc_entries[idx];\n"
"    if (!e->fn || !e->kind) {\n"
"        fprintf(stderr, \"mbcc: %s has no native MochiLLI lowering (image-only)\\n\",\n"
"                e->name);\n"
"        return 1;\n"
"    }\n"
"    vm.nloc = e->arg_count + e->var_count;\n"
"    if (vm.nloc > MBCC_MAX_LOCALS) {\n"
"        fprintf(stderr, \"mbcc: too many locals\\n\");\n"
"        return 1;\n"
"    }\n"
"    for (i = 0; i < MBCC_MAX_LOCALS; i++) {\n"
"        vm.loc[i].u = 0;\n"
"        vm.loc[i].tag = MBCC_TAG_UNDEFINED;\n"
"    }\n"
"    for (i = 0; i < e->arg_count && 2 + i < argc; i++)\n"
"        vm.loc[i] = mbcc_i32((int32_t)strtol(argv[2 + i], NULL, 0));\n"
"    if (!e->fn(&vm) || vm.deopt) {\n"
"        fprintf(stderr, \"mbcc: %s deoptimized (%s)\\n\", e->name,\n"
"                vm.error ? vm.error : \"slow path needed\");\n"
"        return 1;\n"
"    }\n"
"    if (vm.ret.tag == MBCC_TAG_INT)\n"
"        printf(\"%d\\n\", mbcc_l_i32(vm.ret));\n"
"    else if (vm.ret.tag == MBCC_TAG_BOOL)\n"
"        printf(\"%s\\n\", vm.ret.u ? \"true\" : \"false\");\n"
"    else if (vm.ret.tag == MBCC_TAG_NULL)\n"
"        printf(\"null\\n\");\n"
"    else\n"
"        printf(\"undefined\\n\");\n"
"    return 0;\n"
"}\n"
"#endif /* MBCC_ENGINE */\n"
"#endif /* MBCC_MAIN */\n"
"/*===------------------------------ end of .mbcc -------------------------===*/\n", fo);
    (void)cname;
}

int mbcc_emit_function(MBJSContext *ctx, FILE *fo, MBJSValue obj,
                       const char *filename, const char *cname)
{
    MbccList ls;
    uint8_t *img = NULL;
    size_t img_len = 0;
    unsigned char *targets = NULL;
    int i, lowered = 0;
    const char *mod = cname && *cname ? cname : "module";

    memset(&ls, 0, sizeof(ls));
    mbcc_walk(ctx, obj, &ls, 0);

    img = MBJS_WriteObject(ctx, &img_len, obj, MBJS_WRITE_OBJ_BYTECODE);
    if (img) { /* embedded image is an MBC1 container */
        size_t wrapped_len = 0;
        uint8_t *wrapped = mbc1_wrap(img, img_len, &wrapped_len);
        if (wrapped) { mbjs_free(ctx, img); img = wrapped; img_len = wrapped_len; }
    }
    if (!img) {
        mbjs_std_dump_error(ctx);
        free(ls.fn);
        return -1;
    }
    targets = (unsigned char *)malloc((size_t)MB_LLI_MAX_BC + 2);
    if (!targets) {
        free(img);
        free(ls.fn);
        return -1;
    }
    for (i = 0; i < ls.count; i++) {
        if (ls.fn[i].lli && ls.fn[i].lli_len < MB_LLI_MAX_BC &&
            mbcc_lli_lowerable(&ls.fn[i], targets))
            lowered++;
    }

    mbcc_emit_preamble(fo, filename ? filename : "<script>", mod, &ls,
                       img, img_len, lowered, lowered == ls.count);
    for (i = 0; i < ls.count; i++) {
        if (ls.fn[i].lli && ls.fn[i].lli_len < MB_LLI_MAX_BC &&
            mbcc_lli_lowerable(&ls.fn[i], targets))
            mbcc_emit_native_fn(fo, &ls.fn[i], targets);
        else
            mbcc_emit_bc_listing(fo, ctx, &ls.fn[i]);
    }
    mbcc_emit_image(fo, img, img_len);
    mbcc_emit_descriptor(fo, mod, &ls, lowered);
    mbcc_emit_main(fo, mod);

    for (i = 0; i < ls.count; i++)
        free(ls.fn[i].lli);
    free(ls.fn);
    free(targets);
    free(img);
    return 0;
}

/* Report module/function metadata for a compiled value (mbvm --info). */
int mbcc_info_function(FILE *fo, MBJSContext *ctx, MBJSValue obj,
                       const char *label)
{
    MbccList ls;
    uint8_t *img = NULL;
    size_t img_len = 0;
    unsigned char *targets = NULL;
    int i, lowered = 0;

    memset(&ls, 0, sizeof(ls));
    mbcc_walk(ctx, obj, &ls, 0);
    img = MBJS_WriteObject(ctx, &img_len, obj, MBJS_WRITE_OBJ_BYTECODE);
    if (img) { /* embedded image is an MBC1 container */
        size_t wrapped_len = 0;
        uint8_t *wrapped = mbc1_wrap(img, img_len, &wrapped_len);
        if (wrapped) { mbjs_free(ctx, img); img = wrapped; img_len = wrapped_len; }
    }
    if (!img) {
        mbjs_std_dump_error(ctx);
        free(ls.fn);
        return -1;
    }
    targets = (unsigned char *)malloc((size_t)MB_LLI_MAX_BC + 2);
    if (!targets) {
        free(img);
        free(ls.fn);
        return -1;
    }
    for (i = 0; i < ls.count; i++) {
        if (ls.fn[i].lli && ls.fn[i].lli_len < MB_LLI_MAX_BC &&
            mbcc_lli_lowerable(&ls.fn[i], targets))
            lowered++;
    }
    fprintf(fo, "mbcc module @%s\n", label && *label ? label : "module");
    fprintf(fo, "  image : %lu bytes (MBC1), fnv1a32 0x%08lx\n",
            (unsigned long)img_len, (unsigned long)mbcc_fnv1a(img, img_len));
    fprintf(fo, "  arch  : %d-bit %s\n", (int)(sizeof(void *) * 8),
            mbcc_host_os());
    fprintf(fo, "  funcs : %d total, %d MochiLLI-native, %d bytecode-image\n",
            ls.count, lowered, ls.count - lowered);
    for (i = 0; i < ls.count; i++) {
        MbccFn *f = &ls.fn[i];
        int native = (f->lli && f->lli_len < MB_LLI_MAX_BC &&
                      mbcc_lli_lowerable(f, targets));
        fprintf(fo,
                "  [%d] %-16s @%-10s args=%u vars=%u stack=%u closures=%u bc=%lu bytes  %s",
                i, f->name, f->jsname[0] ? f->jsname : "-",
                (unsigned)f->arg_count, (unsigned)f->var_count,
                (unsigned)f->stack_size, (unsigned)f->closure_vars,
                (unsigned long)f->bc_len,
                native ? "native-mlli" : "bytecode-image");
        if (native)
            fprintf(fo, " (IR %lu bytes)", (unsigned long)f->lli_len);
        fprintf(fo, "\n");
    }
    for (i = 0; i < ls.count; i++)
        free(ls.fn[i].lli);
    free(ls.fn);
    free(targets);
    free(img);
    return 0;
}

/* Extract the bytes of `const unsigned char mbcc_image[N] = { ... };` from a
 * .mbcc text. This is the inverse of mbcc_emit_image(): the embedded image is
 * the exact .mbc payload, so a .mbcc can be turned back into a runnable .mbc. */
int mbcc_extract_image(const char *text, size_t len, uint8_t **out,
                        size_t *out_len)
{
    const char *p, *end;
    uint8_t *buf = NULL;
    size_t cap = 0, n = 0;

    if (out) *out = NULL;
    if (out_len) *out_len = 0;
    if (!text || len == 0 || !out || !out_len)
        return -1;
    end = text + len;
    p = strstr(text, "mbcc_image[");
    if (!p)
        return -1;
    p = strchr(p, '=');
    if (!p)
        return -1;
    p = strchr(p, '{');
    if (!p)
        return -1;
    p++;
    while (p < end) {
        const char *q;
        unsigned long v;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
                            *p == '\n' || *p == ','))
            p++;
        if (p >= end)
            break;
        if (*p == '}')
            break;
        if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            q = strstr(p + 2, "*/");
            if (!q)
                break;
            p = q + 2;
            continue;
        }
        if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n')
                p++;
            continue;
        }
        v = strtoul(p, (char **)&q, 0);
        if (q == p || v > 255) {
            free(buf);
            return -1;
        }
        if (n == cap) {
            size_t ncap = cap ? cap * 2 : 256;
            uint8_t *nb = (uint8_t *)realloc(buf, ncap);
            if (!nb) {
                free(buf);
                return -1;
            }
            buf = nb;
            cap = ncap;
        }
        buf[n++] = (uint8_t)v;
        p = q;
    }
    if (n == 0) {
        free(buf);
        return -1;
    }
    *out = buf;
    *out_len = n;
    return 0;
}
