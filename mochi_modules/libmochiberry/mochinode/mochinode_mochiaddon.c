/*
 * mochinode_mochiaddon.c — MBABI1 (self-describing native addon) bridge
 * fused into the MochiBerry engine.
 *
 * Loads libraries built by `dinac` (MBABI1 manifest + typed thunks) with the
 * portable loader in ../libdynalib/mochi_loader.c, exposes them both as the
 * native module `mbjs:mochinode_mochiaddon` and as the global `dynalib`
 * backend expected by dinac-generated ESM wrappers:
 *
 *   dynalib(file)                      -> module id (number)
 *   dynalib.openModule(file)           -> module id (number), or throws
 *   dynalib.closeModule(id)            -> undefined
 *   dynalib.moduleInfo(id)             -> manifest JSON string
 *   dynalib.callSymbol(id, name, ...)  -> typed result (marshalled by manifest)
 *   dynalib.ptrOf(typedArray)          -> typedArray (identity; native side
 *                                         extracts the backing store pointer)
 *   dynalib.lastError()                -> last error text
 *   dynalib.host                       -> "win32-x64" / "linux-x64" / ...
 *
 * Argument marshalling follows the MBABI1 calling convention:
 *   BOOL                 -> u64 0/1
 *   I8..I64              -> i64 (BigInt or Number accepted from JS)
 *   U8..U64, MBVAL       -> u64 (BigInt or Number accepted from JS)
 *   F32, F64             -> f64 (widened)
 *   STR                  -> const char * (JS string, freed after the call)
 *   PTR                  -> typed array data pointer, ArrayBuffer, BigInt or Number
 *
 * Results are converted back the same way: i64/u64/mbval return BigInt,
 * f32/f64 return Number, bool returns boolean, str returns string, ptr
 * returns BigInt, void returns undefined.
 */

#include "mbjs_runtime.h"
#include "../libdynalib/mochi_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  define MA_OS "win32"
#elif defined(__APPLE__)
#  define MA_OS "darwin"
#else
#  define MA_OS "linux"
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
#  define MA_ARCH "arm64"
#else
#  define MA_ARCH "x64"
#endif
#define MA_HOST MA_OS "-" MA_ARCH

#define MA_MAX_MODULES 16

typedef struct MaSlot {
    int              used;
    MochiLoadedModule *mod;
} MaSlot;

static MaSlot g_mods[MA_MAX_MODULES];
static char   g_error[768];
static MBJSRuntime rt;

static void set_error(const char *msg)
{
    if (!msg) msg = "unknown error";
    snprintf(g_error, sizeof g_error, "%s", msg);
}

static MaSlot *ma_slot(long id)
{
    if (id < 0 || id >= MA_MAX_MODULES || !g_mods[id].used)
        return NULL;
    return &g_mods[id];
}

static MBJSValue ma_fail(MBJSContext *ctx, const char *msg)
{
    set_error(msg);
    return rt.ThrowTypeError(ctx, "%s", g_error);
}

static int ma_arg_long(MBJSContext *ctx, MBJSValueConst v, long *out)
{
    double d = 0;
    if (rt.ToFloat64(ctx, &d, v) < 0)
        return -1;
    *out = (long)d;
    return 0;
}

/* ------------------------------------------------------------------ */
/* open / close / info                                                 */
/* ------------------------------------------------------------------ */

static MBJSValue ma_open_impl(MBJSContext *ctx, MBJSValueConst path_val)
{
    char err[256];
    char msg[sizeof g_error];
    MochiLoadedModule *m;
    const char *path;
    int slot;

    g_error[0] = '\0';
    path = rt.ToCStringLen(ctx, NULL, path_val, false);
    if (!path)
        return ma_fail(ctx, "dynalib: library path must be a string");

    err[0] = '\0';
    m = mochi_module_load(path, err, sizeof err);
    if (!m) {
        snprintf(msg, sizeof msg, "dynalib: cannot load %s: %s", path,
                 err[0] ? err : "unknown error");
        rt.FreeCString(ctx, path);
        return ma_fail(ctx, msg);
    }
    rt.FreeCString(ctx, path);

    for (slot = 0; slot < MA_MAX_MODULES; slot++) {
        if (!g_mods[slot].used) {
            g_mods[slot].used = 1;
            g_mods[slot].mod = m;
            return MBJS_NewInt32(ctx, slot);
        }
    }
    mochi_module_close(m);
    return ma_fail(ctx, "dynalib: module table full");
}

static MBJSValue ma_open_module(MBJSContext *ctx, MBJSValueConst this_val,
                                int argc, MBJSValueConst *argv)
{
    (void)this_val;
    if (argc < 1)
        return ma_fail(ctx, "openModule(path) expects a library path");
    return ma_open_impl(ctx, argv[0]);
}

/* Global dynalib(file) — the entry point dinac-generated wrappers call as
 * open(file, null, null). Direct symbol mode is not part of MBABI1. */
static MBJSValue ma_dynalib(MBJSContext *ctx, MBJSValueConst this_val,
                            int argc, MBJSValueConst *argv)
{
    (void)this_val;
    if (argc < 1)
        return ma_fail(ctx, "dynalib(file) expects a library path");
    if (argc >= 2 && !MBJS_IsNull(argv[1]) && !MBJS_IsUndefined(argv[1]))
        return ma_fail(ctx, "dynalib: direct register/offset mode is not supported by the MBABI1 bridge; use dynalib(file) and dynalib.callSymbol(id, name, ...args)");
    if (argc >= 3 && !MBJS_IsNull(argv[2]) && !MBJS_IsUndefined(argv[2]))
        return ma_fail(ctx, "dynalib: direct symbol mode is not supported by the MBABI1 bridge; use dynalib(file) and dynalib.callSymbol(id, name, ...args)");
    return ma_open_impl(ctx, argv[0]);
}

static MBJSValue ma_close_module(MBJSContext *ctx, MBJSValueConst this_val,
                                 int argc, MBJSValueConst *argv)
{
    long id = -1;
    MaSlot *s;
    (void)this_val;
    if (argc < 1 || ma_arg_long(ctx, argv[0], &id) < 0)
        return MBJS_UNDEFINED;
    s = ma_slot(id);
    if (s) {
        mochi_module_close(s->mod);
        s->mod = NULL;
        s->used = 0;
    }
    return MBJS_UNDEFINED;
}

static MBJSValue ma_module_info(MBJSContext *ctx, MBJSValueConst this_val,
                                int argc, MBJSValueConst *argv)
{
    long id = -1;
    MaSlot *s;
    char *json;
    MBJSValue out;
    (void)this_val;
    if (argc < 1 || ma_arg_long(ctx, argv[0], &id) < 0)
        return ma_fail(ctx, "moduleInfo(id) expects a module id");
    s = ma_slot(id);
    if (!s)
        return ma_fail(ctx, "moduleInfo: invalid module handle");
    json = mochi_module_to_json(s->mod);
    if (!json)
        return ma_fail(ctx, "moduleInfo: cannot render manifest");
    out = rt.NewStringLen(ctx, json, strlen(json));
    mochi_string_free(json);
    return out;
}

static MBJSValue ma_last_error(MBJSContext *ctx, MBJSValueConst this_val,
                               int argc, MBJSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return rt.NewStringLen(ctx, g_error, strlen(g_error));
}

static MBJSValue ma_ptr_of(MBJSContext *ctx, MBJSValueConst this_val,
                           int argc, MBJSValueConst *argv)
{
    (void)this_val;
    if (argc < 1)
        return MBJS_UNDEFINED;
    return MBJS_DupValue(ctx, argv[0]);
}

/* ------------------------------------------------------------------ */
/* argument marshalling                                                */
/* ------------------------------------------------------------------ */

static int ma_to_i64(MBJSContext *ctx, MBJSValueConst v, int64_t *out)
{
    if (MBJS_IsBigInt(v)) {
        if (rt.ToBigInt64(ctx, out, v) < 0)
            return -1;
        return 0;
    }
    {
        double d = 0;
        if (rt.ToFloat64(ctx, &d, v) < 0)
            return -1;
        *out = (int64_t)d;
    }
    return 0;
}

static int ma_to_u64(MBJSContext *ctx, MBJSValueConst v, uint64_t *out)
{
    if (MBJS_IsBigInt(v)) {
        if (rt.ToBigUint64(ctx, out, v) < 0)
            return -1;
        return 0;
    }
    {
        double d = 0;
        if (rt.ToFloat64(ctx, &d, v) < 0)
            return -1;
        if (d >= 0)
            *out = (uint64_t)d;
        else
            *out = (uint64_t)(int64_t)d;
    }
    return 0;
}

/* TypedArray -> backing store data pointer; ArrayBuffer -> base pointer. */
static int ma_to_ptr(MBJSContext *ctx, MBJSValueConst v, void **out)
{
    if (MBJS_IsBigInt(v)) {
        uint64_t u = 0;
        if (rt.ToBigUint64(ctx, &u, v) < 0)
            return -1;
        *out = (void *)(uintptr_t)u;
        return 0;
    }
    if (MBJS_IsObject(v)) {
        if (MBJS_GetTypedArrayType(v) >= 0) {
            size_t off = 0, len = 0, bpe = 0, sz = 0;
            MBJSValue ab = MBJS_GetTypedArrayBuffer(ctx, v, &off, &len, &bpe);
            uint8_t *base;
            if (MBJS_IsException(ab))
                return -1;
            base = MBJS_GetArrayBuffer(ctx, &sz, ab);
            MBJS_FreeValue(ctx, ab);
            if (!base && sz > 0)
                return -1;
            *out = base ? (void *)(base + off) : NULL;
            return 0;
        }
        if (MBJS_IsArrayBuffer(v)) {
            size_t sz = 0;
            uint8_t *base = MBJS_GetArrayBuffer(ctx, &sz, v);
            if (!base && sz > 0)
                return -1;
            *out = base;
            return 0;
        }
        return -1;
    }
    {
        double d = 0;
        if (rt.ToFloat64(ctx, &d, v) < 0)
            return -1;
        *out = (void *)(uintptr_t)(uint64_t)(int64_t)d;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* callSymbol(id, name, ...args)                                       */
/* ------------------------------------------------------------------ */

static MBJSValue ma_ret_value(MBJSContext *ctx, uint8_t tag, const MochiValue *out)
{
    switch (tag) {
    case MB_TYPE_VOID:
        return MBJS_UNDEFINED;
    case MB_TYPE_BOOL:
        return MBJS_NewBool(ctx, out->u64 != 0);
    case MB_TYPE_I8:  case MB_TYPE_I16: case MB_TYPE_I32: case MB_TYPE_I64:
        return rt.NewBigInt64(ctx, out->i64);
    case MB_TYPE_U8:  case MB_TYPE_U16: case MB_TYPE_U32:
    case MB_TYPE_U64: case MB_TYPE_MBVAL:
        return rt.NewBigUint64(ctx, out->u64);
    case MB_TYPE_F32: case MB_TYPE_F64:
        return MBJS_NewFloat64(ctx, out->f64);
    case MB_TYPE_STR:
        if (!out->str)
            return MBJS_NULL;
        return rt.NewStringLen(ctx, out->str, strlen(out->str));
    case MB_TYPE_PTR:
        return rt.NewBigUint64(ctx, (uint64_t)(uintptr_t)out->ptr);
    default:
        return MBJS_NULL;
    }
}

static MBJSValue ma_call_symbol(MBJSContext *ctx, MBJSValueConst this_val,
                                int argc, MBJSValueConst *argv)
{
    char msg[512];
    char name[128];
    MaSlot *slot;
    const MochiSymbolDesc *sym;
    MochiValue args[MOCHI_ABI_ARG_MAX];
    MochiValue out;
    const char *freed[MOCHI_ABI_ARG_MAX];
    const char *tmp;
    int nfreed = 0;
    long id = -1;
    uint32_t i;
    int idx, rc, given;
    MBJSValue result;

    (void)this_val;
    g_error[0] = '\0';
    memset(args, 0, sizeof args);
    memset(&out, 0, sizeof out);
    if (argc < 2)
        return ma_fail(ctx, "callSymbol(id, name, ...args) expects a module id and a symbol name");
    if (ma_arg_long(ctx, argv[0], &id) < 0)
        return ma_fail(ctx, "callSymbol: module id must be a number");
    slot = ma_slot(id);
    if (!slot)
        return ma_fail(ctx, "callSymbol: invalid module handle");

    tmp = rt.ToCStringLen(ctx, NULL, argv[1], false);
    if (!tmp)
        return ma_fail(ctx, "callSymbol: symbol name must be a string");
    snprintf(name, sizeof name, "%s", tmp);
    rt.FreeCString(ctx, tmp);
    if (!name[0])
        return ma_fail(ctx, "callSymbol: symbol name must not be empty");

    idx = mochi_module_index(slot->mod, name);
    if (idx < 0) {
        snprintf(msg, sizeof msg, "callSymbol: symbol '%s' is not exported by %s",
                 name, mochi_module_name(slot->mod));
        return ma_fail(ctx, msg);
    }
    sym = mochi_module_symbol(slot->mod, (uint32_t)idx);
    given = argc - 2;
    if (given != (int)sym->arg_count) {
        snprintf(msg, sizeof msg, "callSymbol: '%s' expects %u argument(s), got %d",
                 name, (unsigned)sym->arg_count, given);
        return ma_fail(ctx, msg);
    }

    for (i = 0; i < sym->arg_count; i++) {
        MBJSValueConst v = argv[2 + (int)i];
        uint8_t tag = sym->arg_types[i];
        int bad = 0;

        switch (tag) {
        case MB_TYPE_BOOL: {
            int b = MBJS_ToBool(ctx, v);
            if (b < 0) bad = 1;
            else args[i].u64 = b ? 1u : 0u;
            break;
        }
        case MB_TYPE_I8: case MB_TYPE_I16: case MB_TYPE_I32: case MB_TYPE_I64:
            if (ma_to_i64(ctx, v, &args[i].i64) < 0) bad = 1;
            break;
        case MB_TYPE_U8: case MB_TYPE_U16: case MB_TYPE_U32:
        case MB_TYPE_U64: case MB_TYPE_MBVAL:
            if (ma_to_u64(ctx, v, &args[i].u64) < 0) bad = 1;
            break;
        case MB_TYPE_F32: case MB_TYPE_F64:
            if (rt.ToFloat64(ctx, &args[i].f64, v) < 0) bad = 1;
            break;
        case MB_TYPE_STR:
            tmp = rt.ToCStringLen(ctx, NULL, v, false);
            if (!tmp) bad = 1;
            else {
                args[i].str = tmp;
                freed[nfreed++] = tmp;
            }
            break;
        case MB_TYPE_PTR:
            if (ma_to_ptr(ctx, v, &args[i].ptr) < 0) bad = 1;
            break;
        default:
            bad = 2;
            break;
        }
        if (bad) {
            int k;
            for (k = 0; k < nfreed; k++)
                rt.FreeCString(ctx, freed[k]);
            if (bad == 2) {
                snprintf(msg, sizeof msg, "callSymbol: '%s' parameter %u has unsupported type tag %u",
                         name, (unsigned)(i + 1), (unsigned)tag);
            } else {
                snprintf(msg, sizeof msg, "callSymbol: cannot convert parameter %u of '%s'",
                         (unsigned)(i + 1), name);
            }
            return ma_fail(ctx, msg);
        }
    }

    rc = mochi_module_call_index(slot->mod, (uint32_t)idx, args, sym->arg_count, &out);

    for (i = 0; i < (uint32_t)nfreed; i++)
        rt.FreeCString(ctx, freed[i]);

    if (rc != MOCHI_FFI_OK) {
        snprintf(msg, sizeof msg, "callSymbol: '%s' failed: %s (%d)",
                 name, mochi_strerror(rc), rc);
        return ma_fail(ctx, msg);
    }

    result = ma_ret_value(ctx, sym->ret_type, &out);
    g_error[0] = '\0';
    return result;
}

/* ------------------------------------------------------------------ */
/* module plumbing                                                     */
/* ------------------------------------------------------------------ */

static const MBJSCFunctionListEntry ma_tab[] = {
    MBJS_CFUNC_DEF("openModule", 1, ma_open_module),
    MBJS_CFUNC_DEF("closeModule", 1, ma_close_module),
    MBJS_CFUNC_DEF("moduleInfo", 1, ma_module_info),
    MBJS_CFUNC_DEF("callSymbol", 2, ma_call_symbol),
    MBJS_CFUNC_DEF("lastError", 0, ma_last_error),
};

static int ma_mod_init(MBJSContext *ctx, MBJSModuleDef *m)
{
    return rt.SetModuleExportList(ctx, m, ma_tab,
                                  (int)(sizeof ma_tab / sizeof ma_tab[0]));
}

/* Install the global `dynalib` backend used by dinac-generated wrappers. */
static void ma_install_global(MBJSContext *ctx)
{
    MBJSValue g = MBJS_GetGlobalObject(ctx);
    MBJSValue fn = MBJS_NewCFunction(ctx, ma_dynalib, "dynalib", 1);
    if (MBJS_IsException(fn)) {
        MBJS_FreeValue(ctx, g);
        return;
    }
    MBJS_SetPropertyStr(ctx, fn, "dynalib", MBJS_DupValue(ctx, fn));
    MBJS_SetPropertyStr(ctx, fn, "open", MBJS_NewCFunction(ctx, ma_open_module, "open", 1));
    MBJS_SetPropertyStr(ctx, fn, "openModule", MBJS_NewCFunction(ctx, ma_open_module, "openModule", 1));
    MBJS_SetPropertyStr(ctx, fn, "close", MBJS_NewCFunction(ctx, ma_close_module, "close", 1));
    MBJS_SetPropertyStr(ctx, fn, "closeModule", MBJS_NewCFunction(ctx, ma_close_module, "closeModule", 1));
    MBJS_SetPropertyStr(ctx, fn, "info", MBJS_NewCFunction(ctx, ma_module_info, "info", 1));
    MBJS_SetPropertyStr(ctx, fn, "moduleInfo", MBJS_NewCFunction(ctx, ma_module_info, "moduleInfo", 1));
    MBJS_SetPropertyStr(ctx, fn, "callSymbol", MBJS_NewCFunction(ctx, ma_call_symbol, "callSymbol", 2));
    MBJS_SetPropertyStr(ctx, fn, "ptrOf", MBJS_NewCFunction(ctx, ma_ptr_of, "ptrOf", 1));
    MBJS_SetPropertyStr(ctx, fn, "lastError", MBJS_NewCFunction(ctx, ma_last_error, "lastError", 0));
    MBJS_SetPropertyStr(ctx, fn, "host", MBJS_NewString(ctx, MA_HOST));
    MBJS_SetPropertyStr(ctx, g, "dynalib", fn);
    MBJS_FreeValue(ctx, g);
}

MBJSModuleDef *mbjs_init_module_mochiaddon(MBJSContext *ctx, const char *name)
{
    const char *missing = mbjs_runtime_resolve(&rt);
    MBJSModuleDef *m;

    if (missing)
        return NULL;
    m = rt.NewCModule(ctx, name ? name : "mbjs:mochinode_mochiaddon", ma_mod_init);
    if (!m)
        return NULL;
    if (rt.AddModuleExportList(ctx, m, ma_tab,
                               (int)(sizeof ma_tab / sizeof ma_tab[0])) != 0)
        return NULL;
    ma_install_global(ctx);
    return m;
}
