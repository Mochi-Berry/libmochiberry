/*
 * mbjs-turboj.c - compatibility shim (phase 3 of the JIT migration).
 *
 * The canonical source lives in mochijitty:
 *   E:/mochijitty/src/mbjs-turboj.c
 *
 * This file only forwards to it so the engine build keeps one copy and the
 * duplicate emitter is gone. Do not add code here.
 *
 * Two checkout layouts are supported: mochijitty two directories above this
 * repo (the original E:/ layout) or as a plain sibling of this repo (what a
 * fresh clone following the README produces).
 */
#if defined(__has_include) && __has_include("../../mochijitty/src/mbjs-turboj.c")
#include "../../mochijitty/src/mbjs-turboj.c"
#elif defined(__has_include) && __has_include("../mochijitty/src/mbjs-turboj.c")
#include "../mochijitty/src/mbjs-turboj.c"
#else
#include <stdio.h>
#include "mbjs-turboj.h"

int mbjs_turbo_available(void)
{
    return 0;
}

MBJSTurboProgram *mbjs_turbo_compile(const char *source,
                                     const char *name,
                                     char *err, size_t err_size)
{
    (void)source;
    (void)name;
    if (err && err_size > 0)
        snprintf(err, err_size, "TurboJet backend (mochijitty) not present in this build");
    return NULL;
}

int mbjs_turbo_nparams(const MBJSTurboProgram *prog)
{
    (void)prog;
    return 0;
}

void *mbjs_turbo_entry(const MBJSTurboProgram *prog)
{
    (void)prog;
    return NULL;
}

void mbjs_turbo_set_counters(MBJSTurboProgram *prog,
                             unsigned long *calls,
                             unsigned long *deopts,
                             unsigned long *interp_calls)
{
    (void)prog;
    (void)calls;
    (void)deopts;
    (void)interp_calls;
}

MBJSValue mbjs_turbo_invoke(MBJSContext *ctx, MBJSValue this_val,
                            int argc, MBJSValue *argv,
                            MBJSTurboProgram *prog)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    (void)prog;
    return MBJS_ThrowInternalError(ctx, "TurboJet backend not available");
}

void mbjs_turbo_cleanup(MBJSTurboProgram *prog, MBJSContext *ctx)
{
    (void)prog;
    (void)ctx;
}

void mbjs_turbo_free(MBJSTurboProgram *prog)
{
    (void)prog;
}

int mbjs_turbo_whole_active(void)
{
    return 0;
}

int mbjs_turbo_try_whole_call(MBJSContext *ctx, const char *source,
                              int source_len, int nparams,
                              MBJSValue this_val, int argc,
                              MBJSValueConst *argv, MBJSValue *out,
                              void **out_prog)
{
    (void)ctx;
    (void)source;
    (void)source_len;
    (void)nparams;
    (void)this_val;
    (void)argc;
    (void)argv;
    (void)out;
    if (out_prog)
        *out_prog = NULL;
    return 0;
}

int mbjs_turbo_try_whole_call2(MBJSContext *ctx, const char *source,
                               int source_len, int nparams, int strict,
                               MBJSValue this_val, int argc,
                               MBJSValueConst *argv, MBJSValue *out,
                               void **out_prog)
{
    (void)strict;
    return mbjs_turbo_try_whole_call(ctx, source, source_len, nparams,
                                     this_val, argc, argv, out, out_prog);
}

int mbjs_turbo_run_prog(MBJSContext *ctx, void *prog, int argc,
                        MBJSValueConst *argv, MBJSValue *out)
{
    (void)ctx;
    (void)prog;
    (void)argc;
    (void)argv;
    (void)out;
    return 0;
}
#endif
