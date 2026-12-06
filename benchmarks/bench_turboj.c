/*
 * bench_turboj.c — MochiJIT Tier 0 / TurboJet Tier 1 benchmark.
 *
 * Measures, against the interpreter:
 *   - compile latency of the direct x86-64 emitter (no C compiler involved)
 *   - fib(30) recursion
 *   - per-call dispatch overhead (fib(20) in a loop)
 *   - a 1,000,000-iteration integer loop
 *
 * Build & run:
 *   cc -O2 -I. benchmarks/bench_turboj.c mbjs-turboj.c \
 *      -Ldist -lmochiberry -ldl -lm -o build/bench-turboj
 *   build/bench-turboj
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mbjs.h"
#include "mbjs-jit.h"
#include "mbjs-turboj.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static double now_us(void)
{
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e6 / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
#endif
}

static double bench_interp(MBJSContext *ctx, MBJSValue fn, int argc,
                           MBJSValue *args, int iters)
{
    double t0 = now_us();
    int i;
    for (i = 0; i < iters; i++) {
        MBJSValue r = MBJS_Call(ctx, fn, MBJS_UNDEFINED, argc, args);
        if (MBJS_IsException(r)) {
            MBJS_FreeValue(ctx, r);
            return -1.0;
        }
        MBJS_FreeValue(ctx, r);
    }
    return now_us() - t0;
}

static double bench_native(MBJSContext *ctx, MBJSJitFn fn, int argc,
                           MBJSValue *args, int iters)
{
    double t0 = now_us();
    int i;
    for (i = 0; i < iters; i++) {
        MBJSValue r = fn(ctx, MBJS_UNDEFINED, argc, args);
        if (MBJS_IsException(r)) {
            MBJS_FreeValue(ctx, r);
            return -1.0;
        }
        MBJS_FreeValue(ctx, r);
    }
    return now_us() - t0;
}

static int check(const char *what, int64_t got, int64_t want)
{
    if (got == want) {
        printf("  %-22s = %lld\n", what, (long long)got);
        return 0;
    }
    printf("  %-22s = %lld (EXPECTED %lld)\n", what, (long long)got,
           (long long)want);
    return 1;
}

int main(void)
{
    static const char FIB[] =
        "(function (n) { return n < 2 ? n : "
        "arguments.callee(n - 1) + arguments.callee(n - 2); })";
    static const char SUM[] =
        "(function (n) { var s = 0; var i = 0; "
        "for (i = 1; i <= n; i++) { s += i; } return s; })";
    MBJSRuntime *rt;
    MBJSContext *ctx;
    MBJSTurboProgram *fibp, *sump;
    MBJSJitFn fibn, sumn;
    MBJSValue fibfn, sumfn, arg, r;
    unsigned long calls = 0, deopts = 0, interps = 0;
    int64_t v;
    double t, interp_us, turbo_us;
    char err[256];
    int i, failures = 0;

    printf("== MochiJIT / TurboJet benchmark ==\n\n");

    rt = MBJS_NewRuntime();
    ctx = MBJS_NewContext(rt);
    if (rt == NULL || ctx == NULL) {
        fprintf(stderr, "cannot create runtime/context\n");
        return 1;
    }

    /* ---- compile latency (source -> x86-64 code) ---------------------- */
    t = now_us();
    for (i = 0; i < 200; i++) {
        MBJSTurboProgram *p = mbjs_turbo_compile(FIB, "fib", err, sizeof(err));
        mbjs_turbo_free(p);
    }
    t = (now_us() - t) / 200.0;
    printf("Tier 0 compile (fib):  %.1f us/function\n", t);

    fibp = mbjs_turbo_compile(FIB, "fib", err, sizeof(err));
    sump = mbjs_turbo_compile(SUM, "sum", err, sizeof(err));
    if (fibp == NULL || sump == NULL) {
        fprintf(stderr, "turbo compile failed: %s\n", err);
        return 1;
    }
    mbjs_turbo_set_counters(fibp, &calls, &deopts, &interps);
    fibn = (MBJSJitFn)mbjs_turbo_entry(fibp);
    sumn = (MBJSJitFn)mbjs_turbo_entry(sump);

    fibfn = MBJS_Eval(ctx, FIB, strlen(FIB), "<fib>", MBJS_EVAL_TYPE_GLOBAL);
    sumfn = MBJS_Eval(ctx, SUM, strlen(SUM), "<sum>", MBJS_EVAL_TYPE_GLOBAL);
    if (MBJS_IsException(fibfn) || MBJS_IsException(sumfn)) {
        fprintf(stderr, "interpreter setup failed\n");
        return 1;
    }

    /* ---- fib(30): one call, deep recursion ---------------------------- */
    printf("\nfib(30)\n");
    arg = MBJS_NewInt32(ctx, 30);
    t = now_us();
    r = MBJS_Call(ctx, fibfn, MBJS_UNDEFINED, 1, &arg);
    interp_us = now_us() - t;
    MBJS_ToInt64(ctx, &v, r);
    failures += check("interpreter", v, 832040);
    MBJS_FreeValue(ctx, r);

    t = now_us();
    r = fibn(ctx, MBJS_UNDEFINED, 1, &arg);
    turbo_us = now_us() - t;
    MBJS_ToInt64(ctx, &v, r);
    failures += check("turbo", v, 832040);
    MBJS_FreeValue(ctx, r);
    MBJS_FreeValue(ctx, arg);
    printf("  interpreter: %10.3f ms\n  turbo:       %10.3f ms   (%.1fx)\n",
           interp_us / 1000.0, turbo_us / 1000.0, interp_us / turbo_us);

    /* ---- dispatch overhead: 2,000 x fib(20) -------------------------- */
    printf("\n2,000 x fib(20)\n");
    arg = MBJS_NewInt32(ctx, 20);
    interp_us = bench_interp(ctx, fibfn, 1, &arg, 2000);
    turbo_us = bench_native(ctx, fibn, 1, &arg, 2000);
    MBJS_FreeValue(ctx, arg);
    printf("  interpreter: %10.3f ms\n  turbo:       %10.3f ms   (%.1fx)\n",
           interp_us / 1000.0, turbo_us / 1000.0, interp_us / turbo_us);

    /* ---- tight loop: sum(1..1,000,000) --------------------------------- */
    printf("\nsum(1..1,000,000)\n");
    arg = MBJS_NewInt32(ctx, 1000000);
    t = now_us();
    r = MBJS_Call(ctx, sumfn, MBJS_UNDEFINED, 1, &arg);
    interp_us = now_us() - t;
    MBJS_ToInt64(ctx, &v, r);
    failures += check("interpreter", v, 500000500000LL);
    MBJS_FreeValue(ctx, r);

    t = now_us();
    r = sumn(ctx, MBJS_UNDEFINED, 1, &arg);
    turbo_us = now_us() - t;
    MBJS_ToInt64(ctx, &v, r);
    failures += check("turbo", v, 500000500000LL);
    MBJS_FreeValue(ctx, r);
    MBJS_FreeValue(ctx, arg);
    printf("  interpreter: %10.3f ms\n  turbo:       %10.3f ms   (%.1fx)\n",
           interp_us / 1000.0, turbo_us / 1000.0, interp_us / turbo_us);

    printf("\nTier 1 guard: calls=%lu deopts=%lu interpreter_fallbacks=%lu\n",
           calls, deopts, interps);
    printf("%s\n", failures == 0 ? "== BENCH OK ==" : "== BENCH MISMATCH ==");

    mbjs_turbo_free(fibp);
    mbjs_turbo_free(sump);
    MBJS_FreeValue(ctx, fibfn);
    MBJS_FreeValue(ctx, sumfn);
    MBJS_FreeContext(ctx);
    MBJS_FreeRuntime(rt);
    return failures == 0 ? 0 : 1;
}
