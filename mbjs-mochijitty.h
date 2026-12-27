/*
 * mbjs-mochijitty.h — engine bridge to the mochijitty .mbcd dictionary.
 *
 * mochijitty owns the external JIT tiers (2 VectorJet(2), 3 VectorJet(3),
 * 4 MochiTurboJ(4), 5 TurboJet(5)) and persists them in
 * mochijitty-<arch>.mbcd. The bridge auto-detects the dictionary next to the
 * current directory or the running executable and exposes it:
 *
 *   - as the external provider of mbjs_jit (compile/call/observe API);
 *   - as a lookup-only hook for the interpreter call path: a function whose
 *     source is already baked into the dictionary runs through the .mbcd
 *     entry, otherwise the normal MochiLLI / TurboJet / interpreter order
 *     runs unchanged. MochiLLI stays the internal tier 0 and is still
 *     switchable with --mochilli=full|off|auto (or MBJS_MOCHILLI).
 */
#ifndef MBJS_MOCHIJITTY_H
#define MBJS_MOCHIJITTY_H

#include <stddef.h>
#include "mbjs.h"
#include "mbjs-jit.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Install the mochijitty external provider (idempotent). */
MBJS_EXTERN int mbjs_mochijitty_init(void);

/* Non-zero when a dictionary was found and loaded. */
MBJS_EXTERN int mbjs_mochijitty_active(void);

/* Resolved dictionary path ("" when none was found). */
MBJS_EXTERN const char *mbjs_mochijitty_dict_path(void);

/* MBJSExternalJitFn implementation: look up (and optionally bake) a Tier 2-5
 * slice in mochijitty-<arch>.mbcd. */
MBJS_EXTERN MBJSJitFn mbjs_mochijitty_compile(MBJSContext *ctx,
                                              const char *source,
                                              const char *name, char *err,
                                              size_t errsz);

/* Lookup-only hook for MBJS_CallInternal. Returns 1 and sets *out when the
 * source is already in the dictionary and the arguments fit; 0 = fall back
 * (e.g. non-numeric argument); 2 = no dictionary entry. */
MBJS_EXTERN int mbjs_mochijitty_try_call(MBJSContext *ctx, const char *source,
                                         int source_len, MBJSValue this_val,
                                         int argc, MBJSValueConst *argv,
                                         MBJSValue *out);

#ifdef __cplusplus
}
#endif

#endif /* MBJS_MOCHIJITTY_H */
