/*
 * mbjs-turboj.h — direct machine-code tier for MBJS (internal).
 *
 * MochiJIT Tier 0 (MochiJIT) compiles a small, pure-integer subset of JS
 * straight to x86-64 machine code in executable memory. No C compiler, no
 * temporary files, no dlopen: the pipeline is source -> parser -> template
 * emitter -> mmap/VirtualAlloc, so the whole compile is measured in
 * microseconds instead of tens of milliseconds.
 *
 * TurboJet Tier 1 (guarded fast path) wraps the same native function with
 * inline type guards and deoptimization:
 *
 *   - entry arguments must be int32-tagged MBJS values; anything else
 *     (string, object, double, missing argument) deopts to the interpreter;
 *   - arithmetic overflow, division by zero and INT64_MIN / -1 deopt too;
 *   - the interpreter fallback evaluates the original source once and
 *     caches the function value for later bailouts.
 *
 * A program compiled here is only offered for sources the parser fully
 * understands. Everything else returns NULL from mbjs_turbo_compile() and
 * the caller keeps the existing CC-backend behaviour, so unsupported JS is
 * never slower or less correct than before.
 */

#ifndef MBJS_TURBOJ_H
#define MBJS_TURBOJ_H

#include <stddef.h>

#include "mbjs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MBJSTurboProgram MBJSTurboProgram;

/* 1 when this build/host can emit executable x86-64 code. */
MBJS_EXTERN int mbjs_turbo_available(void);

/* Compile `source` to native code. Returns NULL and fills `err` when the
 * source uses a construct outside the fast-path subset. `name` is only used
 * for diagnostics and for recursive self-calls in named function expressions.
 * The returned program owns executable memory and must be released with
 * mbjs_turbo_free() (after mbjs_turbo_cleanup() for every context used). */
MBJS_EXTERN MBJSTurboProgram *mbjs_turbo_compile(const char *source,
                                                 const char *name,
                                                 char *err, size_t err_size);

/* Number of formal parameters the compiled function expects. */
MBJS_EXTERN int mbjs_turbo_nparams(const MBJSTurboProgram *prog);

/* MBJSJitFn-compatible entry point (a native trampoline that invokes the
 * Tier 1 guard). Null when the program is NULL. */
MBJS_EXTERN void *mbjs_turbo_entry(const MBJSTurboProgram *prog);

/* Route statistics updates into caller-owned counters (may be NULL). The
 * pointers must stay valid for the lifetime of the program. */
MBJS_EXTERN void mbjs_turbo_set_counters(MBJSTurboProgram *prog,
                                         unsigned long *calls,
                                         unsigned long *deopts,
                                         unsigned long *interp_calls);

/* The MBJSJitFn implementation the trampoline jumps into. Exposed so the
 * JIT layer can call a program directly without going through machine code
 * when debugging. */
MBJS_EXTERN MBJSValue mbjs_turbo_invoke(MBJSContext *ctx, MBJSValue this_val,
                                        int argc, MBJSValue *argv,
                                        MBJSTurboProgram *prog);

/* Release the interpreter fallback function cached for `ctx` (or every
 * cached context when `ctx` is NULL). Call before MBJS_FreeContext(). */
MBJS_EXTERN void mbjs_turbo_cleanup(MBJSTurboProgram *prog, MBJSContext *ctx);

MBJS_EXTERN void mbjs_turbo_free(MBJSTurboProgram *prog);

/* Opt-in whole-program dispatch (enable with the MBJS_TURBO_WHOLE=1
 * environment variable; off by default). When active, the interpreter may
 * hand a bytecode function's own source text here; if it falls in the
 * template subset and every argument is an int32, the function runs as
 * native code and `*out` receives the result and the return value is 1.
 * Otherwise (not active, outside the subset, deopt, or non-int argument)
 * it returns 0 and the caller must run the ordinary bytecode path. The
 * native subset is side-effect free, so returning 0 never needs undoing. */
MBJS_EXTERN int mbjs_turbo_whole_active(void);
MBJS_EXTERN int mbjs_turbo_try_whole_call(MBJSContext *ctx, const char *source,
                                          int source_len, int nparams,
                                          MBJSValue this_val, int argc,
                                          MBJSValueConst *argv, MBJSValue *out,
                                          void **out_prog);
/* Same, with the function's strict-mode flag: in strict mode a self tail
 * call (return f(...);) compiles to a loop jump (proper tail call). */
MBJS_EXTERN int mbjs_turbo_try_whole_call2(MBJSContext *ctx, const char *source,
                                           int source_len, int nparams,
                                           int strict, MBJSValue this_val,
                                           int argc, MBJSValueConst *argv,
                                           MBJSValue *out, void **out_prog);
/* Run an already-compiled whole-call program (from out_prog). Same return
 * contract as try_whole_call minus the source lookup; used by the engine's
 * one-entry fast cache for hot call sites. */
MBJS_EXTERN int mbjs_turbo_run_prog(MBJSContext *ctx, void *prog, int argc,
                                    MBJSValueConst *argv, MBJSValue *out);

/* Engine hook used by the TurboJet source compiler to inline a global helper
 * function by name: returns the function's source text (valid while the
 * global holds it) or NULL when the global is not a plain bytecode function.
 * Also re-checked before every native call of a program with inlined deps. */
MBJS_EXTERN const char *mbjs_turbo_resolve_global_source(MBJSContext *ctx,
                                                         const char *name,
                                                         int *out_len);

#ifdef __cplusplus
}
#endif

#endif /* MBJS_TURBOJ_H */
