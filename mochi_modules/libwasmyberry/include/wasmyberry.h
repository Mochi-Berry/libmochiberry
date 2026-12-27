/*
 * wasmyberry.h — WasmyBerry / libwasmyberry C embedding API.
 *
 * Stable C ABI for the WasmyBerry WebAssembly interpreter (pure Zig).
 * Exposes module parse, runtime, host import registration, call,
 * linear memory / table / global access, WASI args/env and exit status.
 * Used by MochiBerry/mochiwasmy plugins.
 *
 * Version: 0.1.0 (WASMY_VERSION)
 */
#ifndef WASMYBERRY_H
#define WASMYBERRY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WasmyValue {
    uint8_t  tag;      /* 0=i32, 1=i64, 2=f32 bits, 3=f64 bits, 4=v128 low 64 bits */
    uint8_t  _pad[7];
    uint64_t payload;  /* raw bits; i32/f32 in low 32 */
} WasmyValue;

/* Host function callback. Return 0 on success, non-zero on trap/error.
 * args/result use WasmyValue.tag/payload (same layout as Zig extern).
 * The runtime coerces the returned value to the wasm function's declared
 * result type, so a host may always return f64 (tag=3) for JS numbers. */
typedef int (*WasmyHostFunc)(void *ctx, const WasmyValue *args, size_t nargs, WasmyValue *result);

/* ---- version / error ---- */
const char *wasmy_version(void);              /* "0.1.0" */
const char *wasmy_last_error(void *rt);       /* last trap/error name, "" if none */

/* ---- module ---- */
void *wasmy_module_parse(const uint8_t *bytes, size_t len); /* NULL on parse error */
void  wasmy_module_free(void *mod);
int   wasmy_module_export_count(void *mod);
/* Copies export name into name_buf (truncated to name_cap), writes kind
 * (0=func,1=table,2=memory,3=global) and module index. Returns number of
 * name bytes copied, or -1 on bad index/module. */
int   wasmy_module_export_info(void *mod, uint32_t idx,
                               uint8_t *kind_out, uint32_t *index_out,
                               char *name_buf, size_t name_cap);

/* ---- runtime ---- */
void *wasmy_runtime_new(void *mod);
void  wasmy_runtime_free(void *rt);
/* Runs instantiate + start function. Returns 0 on success, -1 on trap/error.
 * A graceful WASI proc_exit during start returns 0; check wasmy_exited(). */
int   wasmy_instantiate(void *rt);

/* ---- host imports ---- */
int   wasmy_register_host(void *rt, const char *mod_name, const char *fn_name,
                          WasmyHostFunc func, void *ctx);

/* ---- calls ---- */
int   wasmy_call(void *rt, uint32_t func_idx,
                 const WasmyValue *args, size_t nargs,
                 WasmyValue *out, size_t out_cap, size_t *out_len);
/* Returns function index in func space, or -1 when not exported. */
int   wasmy_export_func_index(void *rt, const char *name);
int   wasmy_export_global_index(void *rt, const char *name);

/* ---- linear memory ---- */
uint8_t *wasmy_memory_ptr(void *rt);
size_t   wasmy_memory_len(void *rt);
/* Returns previous page count, or -1 if it exceeds the module max/4GiB. */
int   wasmy_memory_grow(void *rt, uint32_t delta_pages);
/* Bounds-checked copy. Return 0 on success, -2 on out-of-bounds. */
int   wasmy_memory_read(void *rt, size_t offset, void *dst, size_t len);
int   wasmy_memory_write(void *rt, size_t offset, const void *src, size_t len);

/* ---- globals ---- */
int   wasmy_global_count(void *rt);
int   wasmy_global_get(void *rt, uint32_t idx, WasmyValue *out);
/* Returns 0 on success, -1 bad index, -2 immutable global. Coerces to the
 * declared global type. */
int   wasmy_global_set(void *rt, uint32_t idx, WasmyValue val);

/* ---- tables ---- */
int   wasmy_table_count(void *rt);
int   wasmy_table_size(void *rt, uint32_t table_idx); /* -1 bad index */
/* Returns 1 + func index when slot holds a function, 0 for null ref,
 * -1 for bad table/element index. */
int   wasmy_table_get_func(void *rt, uint32_t table_idx, uint32_t elem_idx,
                           uint32_t *out_func);

/* ---- WASI args / env / exit ---- */
int   wasmy_set_args(void *rt, size_t argc, const char *const *argv);
int   wasmy_set_env(void *rt, size_t envc, const char *const *envp);
/* Register a WASI preopened directory (guest path e.g. "/" -> host dir).
 * Returns the new fd (>= 3) or -1 on failure. */
int   wasmy_add_preopen(void *rt, const char *guest_path, const char *host_path);
int   wasmy_exit_code(void *rt); /* code passed to proc_exit (default 0) */
int   wasmy_exited(void *rt);    /* 1 if proc_exit was called */

/* ---- convenience value constructors ---- */
static inline WasmyValue wasmy_value(uint8_t tag, uint64_t payload) {
    WasmyValue x;
    x.tag = tag;
    x._pad[0] = x._pad[1] = x._pad[2] = x._pad[3] = 0;
    x._pad[4] = x._pad[5] = x._pad[6] = 0;
    x.payload = payload;
    return x;
}

static inline WasmyValue wasmy_i32(int32_t v) {
    return wasmy_value(0, (uint64_t)(uint32_t)v);
}

static inline WasmyValue wasmy_i64(int64_t v) {
    return wasmy_value(1, (uint64_t)v);
}

static inline WasmyValue wasmy_f32(float v) {
    union { float f; uint32_t u; } bits;
    bits.f = v;
    return wasmy_value(2, (uint64_t)bits.u);
}

static inline WasmyValue wasmy_f64(double v) {
    union { double f; uint64_t u; } bits;
    bits.f = v;
    return wasmy_value(3, bits.u);
}

static inline int32_t wasmy_as_i32(WasmyValue v) {
    return (int32_t)(uint32_t)v.payload;
}

static inline int64_t wasmy_as_i64(WasmyValue v) {
    return (int64_t)v.payload;
}

static inline float wasmy_as_f32(WasmyValue v) {
    union { float f; uint32_t u; } bits;
    bits.u = (uint32_t)v.payload;
    return bits.f;
}

static inline double wasmy_as_f64(WasmyValue v) {
    union { double f; uint64_t u; } bits;
    bits.u = v.payload;
    return bits.f;
}

#ifdef __cplusplus
}
#endif

#endif /* WASMYBERRY_H */
