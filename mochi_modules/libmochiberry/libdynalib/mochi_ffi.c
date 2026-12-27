/*
 * mochi_ffi.c — libffi-less FFI dispatcher for MochiBerry (C99, portable).
 *
 * No external dependency, no JIT page, no W^X: the call goes through a
 * generated table of typed C call sites (mochi_ffi_table.inc), one per
 * (arity, integer/float register-class mask). Because the compiler sees an
 * exact prototype per pattern, the platform ABI (x86-64 SysV / MS64, AArch64
 * AAPCS64, RISC-V, 32-bit) arranges registers, FP registers and stack slots
 * itself. The dispatcher only encodes the MochiValue slots into raw 64-bit
 * patterns and decodes the result.
 *
 * Limits (documented, deliberate):
 *   - at most MOCHI_FFI_MAX_ARGS (8 by default, compile-time regenerable)
 *     arguments; modules built by dinac carry typed thunks and are not
 *     limited by this (the manifest supports 16).
 *   - no struct-by-value arguments or returns: MBABI1 has no struct tag.
 *   - the f32 low-half extraction assumes a little-endian FP register view,
 *     which every supported target (x86, x86-64, AArch64, RISC-V, ARM) has.
 *
 * License: MIT (MochiBerry).
 */
#include "mochi_abi.h"
#include <string.h>

#if MOCHI_FFI_MAX_ARGS > 8
# error "mochi_ffi_table.inc is generated for up to 8 arguments; regenerate with a higher max"
#endif

typedef struct MochiFfiRet {
    uint64_t u;
    double   f;
} MochiFfiRet;

static double mochi_ffi_bits2d(uint64_t b)
{
    double d;
    memcpy(&d, &b, sizeof d);
    return d;
}

#include "mochi_ffi_table.inc"

/* ------------------------------------------------------------------ */
/* type names                                                          */
/* ------------------------------------------------------------------ */

static const char *const ffi_type_names[MB_TYPE__COUNT] = {
    "void", "bool", "i8", "u8", "i16", "u16", "i32", "u32",
    "i64", "u64", "f32", "f64", "str", "ptr", "mbval"
};

const char *mochi_ffi_type_name(uint8_t tag)
{
    return (tag < MB_TYPE__COUNT) ? ffi_type_names[tag] : "?";
}

static int ffi_name_to_tag(const char *s, size_t n, uint8_t *out)
{
    static const struct { const char *name; uint8_t tag; } extra[] = {
        { "usize",  MB_TYPE_U64 }, { "isize", MB_TYPE_I64 },
        { "size_t", MB_TYPE_U64 }, { "ssize_t", MB_TYPE_I64 },
        { "int",    MB_TYPE_I32 }, { "uint", MB_TYPE_U32 },
        { "char",   MB_TYPE_I8  }, { "byte", MB_TYPE_U8  },
        { "bool",   MB_TYPE_BOOL}, { "double", MB_TYPE_F64 },
        { "float",  MB_TYPE_F32 }, { "void*", MB_TYPE_PTR },
        { "char*",  MB_TYPE_STR }, { "const char*", MB_TYPE_STR },
        { "uint8_t", MB_TYPE_U8 }, { "uint16_t", MB_TYPE_U16 },
        { "uint32_t", MB_TYPE_U32 }, { "uint64_t", MB_TYPE_U64 },
        { "int8_t", MB_TYPE_I8 }, { "int16_t", MB_TYPE_I16 },
        { "int32_t", MB_TYPE_I32 }, { "int64_t", MB_TYPE_I64 },
        { "ptr", MB_TYPE_PTR }, { "str", MB_TYPE_STR }
    };
    size_t i;
    if (!s || n == 0) return -1;
    for (i = 0; i < MB_TYPE__COUNT; i++) {
        if (strlen(ffi_type_names[i]) == n && !strncmp(ffi_type_names[i], s, n)) {
            *out = (uint8_t)i;
            return 0;
        }
    }
    for (i = 0; i < sizeof extra / sizeof extra[0]; i++) {
        if (strlen(extra[i].name) == n && !strncmp(extra[i].name, s, n)) {
            *out = extra[i].tag;
            return 0;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* signature strings                                                   */
/* ------------------------------------------------------------------ */

int mochi_ffi_parse_sig(const char *sig, uint8_t *ret_type,
                        uint8_t *arg_types, uint32_t *arg_count)
{
    const char *p = sig, *start;
    size_t n;
    uint32_t count = 0;
    uint8_t rt = MB_TYPE_VOID;

    if (!sig || !ret_type || !arg_count) return -1;
    while (*p == ' ' || *p == '\t') p++;
    start = p;
    while (*p && *p != '(' && *p != ' ' && *p != '\t') p++;
    n = (size_t)(p - start);
    if (n == 0 && *p == '(') {
        rt = MB_TYPE_VOID;
    } else if (ffi_name_to_tag(start, n, &rt) != 0) {
        return -1;
    }
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '(') return -1;
    p++;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == ')') { p++; break; }
        start = p;
        while (*p && *p != ',' && *p != ')' && *p != ' ' && *p != '\t') p++;
        n = (size_t)(p - start);
        if (n == 0) return -1;
        if (count >= MOCHI_ABI_ARG_MAX) return -1;
        if (ffi_name_to_tag(start, n, &arg_types[count]) != 0) return -1;
        count++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == ',') { p++; continue; }
        if (*p == ')') { p++; break; }
        return -1;
    }
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '\0') return -1;
    *ret_type = rt;
    *arg_count = count;
    return 0;
}

int mochi_ffi_format_sig(uint8_t ret_type, const uint8_t *arg_types,
                         uint32_t arg_count, char *buf, size_t cap)
{
    size_t used = 0;
    uint32_t i;
    if (!buf || cap == 0) return -1;
    {
        const char *rn = mochi_ffi_type_name(ret_type);
        size_t rl = strlen(rn);
        if (rl + 2 >= cap) return -1;
        memcpy(buf, rn, rl);
        used = rl;
    }
    buf[used++] = '(';
    for (i = 0; i < arg_count; i++) {
        const char *an = mochi_ffi_type_name(arg_types[i]);
        size_t al = strlen(an);
        if (used + al + 4 >= cap) return -1;
        if (i) buf[used++] = ',';
        memcpy(buf + used, an, al);
        used += al;
    }
    buf[used++] = ')';
    buf[used] = '\0';
    return 0;
}

/* ------------------------------------------------------------------ */
/* slot encoding / result decoding                                     */
/* ------------------------------------------------------------------ */

static uint64_t ffi_encode_arg(uint8_t tag, const MochiValue *v, int *is_float)
{
    *is_float = 0;
    switch (tag) {
    case MB_TYPE_F64: {
        uint64_t b;
        memcpy(&b, &v->f64, sizeof b);
        *is_float = 1;
        return b;
    }
    case MB_TYPE_F32: {
        float f = (float)v->f64;
        uint32_t b = 0;
        memcpy(&b, &f, sizeof b);
        *is_float = 1;
        return (uint64_t)b;           /* float bits in the low half */
    }
    case MB_TYPE_BOOL: return v->u64 ? 1u : 0u;
    case MB_TYPE_I8:   return (uint64_t)(int64_t)(int8_t)v->i64;
    case MB_TYPE_U8:   return (uint64_t)(uint8_t)v->u64;
    case MB_TYPE_I16:  return (uint64_t)(int64_t)(int16_t)v->i64;
    case MB_TYPE_U16:  return (uint64_t)(uint16_t)v->u64;
    case MB_TYPE_I32:  return (uint64_t)(int64_t)(int32_t)v->i64;
    case MB_TYPE_U32:  return (uint64_t)(uint32_t)v->u64;
    case MB_TYPE_I64:  return (uint64_t)v->i64;
    case MB_TYPE_U64:  return v->u64;
    case MB_TYPE_MBVAL: return v->u64;
    case MB_TYPE_PTR:  return (uint64_t)(uintptr_t)v->ptr;
    case MB_TYPE_STR:  return (uint64_t)(uintptr_t)v->str;
    default:           return 0;
    }
}

static void ffi_decode_ret(uint8_t tag, const MochiFfiRet *r, MochiValue *out)
{
    memset(out, 0, sizeof *out);
    switch (tag) {
    case MB_TYPE_VOID: break;
    case MB_TYPE_BOOL: out->u64 = (r->u & 0xFFu) ? 1u : 0u; break;
    case MB_TYPE_I8:   out->i64 = (int64_t)(int8_t)(uint8_t)r->u; break;
    case MB_TYPE_U8:   out->u64 = (uint64_t)(uint8_t)r->u; break;
    case MB_TYPE_I16:  out->i64 = (int64_t)(int16_t)(uint16_t)r->u; break;
    case MB_TYPE_U16:  out->u64 = (uint64_t)(uint16_t)r->u; break;
    case MB_TYPE_I32:  out->i64 = (int64_t)(int32_t)(uint32_t)r->u; break;
    case MB_TYPE_U32:  out->u64 = (uint64_t)(uint32_t)r->u; break;
    case MB_TYPE_I64:  out->i64 = (int64_t)r->u; break;
    case MB_TYPE_U64:  out->u64 = r->u; break;
    case MB_TYPE_MBVAL: out->u64 = r->u; break;
    case MB_TYPE_F64:  out->f64 = r->f; break;
    case MB_TYPE_F32: {
        uint32_t bits = 0;
        float f = 0.0f;
        memcpy(&bits, &r->f, sizeof bits);   /* low half of xmm0 / d0 */
        memcpy(&f, &bits, sizeof f);
        out->f64 = (double)f;
        break;
    }
    case MB_TYPE_PTR:  out->ptr = (void *)(uintptr_t)r->u; break;
    case MB_TYPE_STR:  out->str = (const char *)(uintptr_t)r->u; break;
    default: break;
    }
}

int mochi_ffi_call(void *fn_ptr, uint8_t ret_type,
                   const uint8_t *arg_types, uint32_t arg_count,
                   const MochiValue *args, MochiValue *out)
{
    uint64_t slots[MOCHI_FFI_MAX_ARGS];
    uint32_t mask = 0, i;
    int ret_float;
    MochiFfiRet r;
    MochiValue dummy;

    if (!fn_ptr) return MOCHI_FFI_E_SIG;
    if (!out) out = &dummy;
    if (arg_count > MOCHI_FFI_MAX_ARGS) return MOCHI_FFI_E_LIMIT;
    if (arg_count > 0 && (!arg_types || !args)) return MOCHI_FFI_E_SIG;
    if (ret_type > MB_TYPE_MBVAL) return MOCHI_FFI_E_SIG;

    for (i = 0; i < arg_count; i++) {
        uint8_t tag = arg_types[i];
        int is_float = 0;
        if (tag > MB_TYPE_MBVAL) return MOCHI_FFI_E_SIG;
        slots[i] = ffi_encode_arg(tag, &args[i], &is_float);
        if (is_float) mask |= (1u << i);
    }
    for (i = arg_count; i < MOCHI_FFI_MAX_ARGS; i++) slots[i] = 0;

    ret_float = (ret_type == MB_TYPE_F32 || ret_type == MB_TYPE_F64);
    r = mochi_ffi_invoke_raw(arg_count, mask, slots, fn_ptr, ret_float);
    ffi_decode_ret(ret_type, &r, out);
    return MOCHI_FFI_OK;
}
