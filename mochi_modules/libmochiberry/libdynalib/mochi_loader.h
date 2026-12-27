/*
 * mochi_loader.h — loads MBABI1 native modules and calls their exports.
 *
 * Portable C99 over LoadLibraryA (Windows) and dlopen (Linux, macOS, BSDs).
 * It reads `__mochi_abi_manifest_ex` / `__mochi_abi_manifest`, validates the
 * magic, and dispatches calls:
 *
 *   1. through the module's own typed thunk when present (exact signature,
 *      any argument count up to 16, zero overhead besides one indirect call);
 *   2. otherwise through mochi_ffi_call() (generated register-class table,
 *      up to MOCHI_FFI_MAX_ARGS arguments).
 *
 * Link with mochi_loader.c + mochi_ffi.c (and -ldl on Linux/BSD).
 *
 * License: MIT (MochiBerry).
 */
#ifndef MOCHI_LOADER_H
#define MOCHI_LOADER_H

#include "mochi_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MochiLoadedModule MochiLoadedModule;

/* Error codes (functions return 0 / non-NULL on success). */
#define MOCHI_LOAD_OK          0
#define MOCHI_LOAD_E_OPEN     (-101) /* library could not be loaded          */
#define MOCHI_LOAD_E_SYMBOL   (-102) /* required symbol missing              */
#define MOCHI_LOAD_E_ABI      (-103) /* manifest magic / version unsupported */
#define MOCHI_LOAD_E_NOMEM    (-104)
#define MOCHI_LOAD_E_ARG      (-105) /* null handle, bad name, ...           */
#define MOCHI_LOAD_E_CALL     (-106) /* thunk reported a signature error     */

/* Load a module. Returns NULL on failure and fills err (if err && errcap). */
MochiLoadedModule *mochi_module_load(const char *path, char *err, size_t errcap);

/* Unload a module (closes the OS handle). NULL is a no-op. */
void mochi_module_close(MochiLoadedModule *m);

/* Manifest / dispatch table of a loaded module (NULL if absent). */
const MochiModuleManifest *mochi_module_manifest(const MochiLoadedModule *m);
const MochiDispatchTable  *mochi_module_dispatch(const MochiLoadedModule *m);

const char *mochi_module_path(const MochiLoadedModule *m);
const char *mochi_module_name(const MochiLoadedModule *m);

/* Look up a symbol by name (linear scan; symbol tables are small). */
const MochiSymbolDesc *mochi_module_find(const MochiLoadedModule *m, const char *name);
const MochiSymbolDesc *mochi_module_symbol(const MochiLoadedModule *m, uint32_t index);

/* Look up a symbol's index (-1 if not found). */
int mochi_module_index(const MochiLoadedModule *m, const char *name);

/* Format the signature of a symbol, e.g. "u64(u64)" or "f64(ptr,u64,f64)". */
int mochi_module_signature(const MochiSymbolDesc *sym, char *buf, size_t cap);

/* Call by symbol name / by index. Returns MOCHI_FFI_OK or a negative code:
 *   MOCHI_FFI_E_ARGC  argument count mismatch
 *   MOCHI_FFI_E_SIG   invalid argument or signature
 *   MOCHI_FFI_E_LIMIT generic dispatcher arity limit (no thunk, > 8 args)
 *   MOCHI_LOAD_E_ARG  unknown symbol / null handle                        */
int mochi_module_call(const MochiLoadedModule *m, const char *name,
                      const MochiValue *args, uint32_t argc, MochiValue *out);
int mochi_module_call_index(const MochiLoadedModule *m, uint32_t index,
                            const MochiValue *args, uint32_t argc, MochiValue *out);

/* Render the manifest as JSON (malloc'd, caller frees with mochi_string_free). */
char *mochi_module_to_json(const MochiLoadedModule *m);
void  mochi_string_free(char *s);

/* Human readable error text for a MOCHI_FFI_* / MOCHI_LOAD_* code. */
const char *mochi_strerror(int code);

#ifdef __cplusplus
}
#endif

#endif /* MOCHI_LOADER_H */
