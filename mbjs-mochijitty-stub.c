/*
 * mbjs-mochijitty-stub.c — no-provider fallback for the mochijitty bridge.
 *
 * mbjs-cli.c / mbjsc.c / mbvm.c call mbjs_mochijitty_init() unconditionally,
 * but the real bridge (mbjs-mochijitty.c) needs the sibling mochijitty
 * checkout. When that checkout is absent (fresh clone), this stub keeps the
 * engine linkable and runnable: tier 0 (MochiLLI) and the interpreter work
 * exactly as before, tiers 2-5 are simply inactive. When the provider is
 * present, CMake compiles the real bridge instead of this file.
 */
#include "mbjs-mochijitty.h"

#include <stdio.h>

int mbjs_mochijitty_init(void) { return 0; }
int mbjs_mochijitty_active(void) { return 0; }
const char *mbjs_mochijitty_dict_path(void) { return ""; }

MBJSJitFn mbjs_mochijitty_compile(MBJSContext *ctx, const char *source,
                                 const char *name, char *err, size_t errsz)
{
    (void)ctx; (void)source; (void)name;
    if (err && errsz)
        snprintf(err, errsz, "mochijitty provider not built in");
    return NULL;
}

int mbjs_mochijitty_try_call(MBJSContext *ctx, const char *source,
                            int source_len, MBJSValue this_val,
                            int argc, MBJSValueConst *argv, MBJSValue *out)
{
    (void)ctx; (void)source; (void)source_len; (void)this_val;
    (void)argc; (void)argv; (void)out;
    return 2; /* no dictionary entry: caller falls back */
}
