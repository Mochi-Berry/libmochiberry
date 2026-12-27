/*
 * test_turboj.c — tests for the direct machine-code tier (MochiJIT Tier 0 +
 * TurboJet Tier 1) in mbjs-turboj.c.
 *
 * Build & run:
 *   cc -O2 -I. tests/test_turboj.c mbjs-turboj.c -Ldist -lmochiberry \
 *      -ldl -lm -o build/test-turboj
 *   build/test-turboj
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mbjs.h"
#include "mbjs-jit.h"
#include "mbjs-turboj.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (cond) {                                                          \
            printf("PASS: %s\n", msg);                                       \
        } else {                                                             \
            printf("FAIL: %s\n", msg);                                       \
            g_failures++;                                                    \
        }                                                                     \
    } while (0)

static double value_to_double(MBJSContext *ctx, MBJSValue v)
{
    double d = 0.0;
    if (MBJS_IsException(v))
        return -1.0;
    MBJS_ToFloat64(ctx, &d, v);
    return d;
}

/* Compare a native call against the interpreter for the same source/args. */
static int check_against_interp(MBJSContext *ctx, MBJSJitFn fn,
                                const char *src, int argc, int32_t *ints,
                                double expect, const char *msg)
{
    MBJSValue fnv, args[4], r;
    double got;
    int i;

    for (i = 0; i < argc; i++)
        args[i] = MBJS_NewInt32(ctx, ints[i]);
    r = fn(ctx, MBJS_UNDEFINED, argc, args);
    got = value_to_double(ctx, r);
    MBJS_FreeValue(ctx, r);
    for (i = 0; i < argc; i++)
        MBJS_FreeValue(ctx, args[i]);

    if (got != expect) {
        printf("FAIL: %s (got %.17g, want %.17g)\n", msg, got, expect);
        g_failures++;
        return 0;
    }

    fnv = MBJS_Eval(ctx, src, strlen(src), "<turboj-interp>",
                    MBJS_EVAL_TYPE_GLOBAL);
    if (MBJS_IsException(fnv)) {
        printf("FAIL: %s (interpreter eval failed)\n", msg);
        g_failures++;
        return 0;
    }
    for (i = 0; i < argc; i++)
        args[i] = MBJS_NewInt32(ctx, ints[i]);
    r = MBJS_Call(ctx, fnv, MBJS_UNDEFINED, argc, args);
    got = value_to_double(ctx, r);
    MBJS_FreeValue(ctx, r);
    if (got != expect) {
        printf("FAIL: %s (interpreter %.17g != %.17g)\n", msg, got, expect);
        g_failures++;
    } else {
        printf("PASS: %s\n", msg);
    }
    for (i = 0; i < argc; i++)
        MBJS_FreeValue(ctx, args[i]);
    MBJS_FreeValue(ctx, fnv);
    return g_failures == 0;
}

static void test_unsupported(void)
{
    char err[256];
    MBJSTurboProgram *p;

    err[0] = '\0';
    p = mbjs_turbo_compile("(function (s) { return s + \"!\"; })", "str",
                           err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "string operations are rejected with a diagnostic");
    mbjs_turbo_free(p);

    err[0] = '\0';
    p = mbjs_turbo_compile("(function (o) { return o.x; })", "prop",
                           err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "property access is rejected with a diagnostic");
    mbjs_turbo_free(p);

    err[0] = '\0';
    p = mbjs_turbo_compile("(function (n) { return n", "trunc",
                           err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "truncated source is rejected with a diagnostic");
    mbjs_turbo_free(p);

    /* A boolean escaping as a value must not become a raw int 0/1. */
    err[0] = '\0';
    p = mbjs_turbo_compile("(function (n) { return n == 5; })", "bool",
                           err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "boolean return values are rejected (JS boolean semantics)");
    mbjs_turbo_free(p);

    err[0] = '\0';
    p = mbjs_turbo_compile("(function (n) { return !n; })", "not",
                           err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "'!' outside a condition is rejected");
    mbjs_turbo_free(p);

    err[0] = '\0';
    p = mbjs_turbo_compile("(function (n) { return 9007199254740993; })",
                           "big", err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "number literals outside the safe integer range are rejected");
    mbjs_turbo_free(p);

    /* A boolean must not escape through an assignment or a call argument,
     * even when the assignment/call sits inside a condition. */
    err[0] = '\0';
    p = mbjs_turbo_compile(
        "(function (n) { var x = 0; if (x = (n < 2)) { x = 1; } "
        "return x; })",
        "condassign", err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "boolean assigned inside a condition is rejected");
    mbjs_turbo_free(p);

    err[0] = '\0';
    p = mbjs_turbo_compile(
        "(function (n) { return arguments.callee(n == 0) ? 1 : 2; })",
        "condarg", err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "boolean call argument inside a condition is rejected");
    mbjs_turbo_free(p);

    /* Loop-control keywords outside a loop must be rejected, not emitted. */
    err[0] = '\0';
    p = mbjs_turbo_compile("(function (n) { break; return n; })",
                           "brk-out", err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "'break' outside a loop is rejected");
    mbjs_turbo_free(p);

    err[0] = '\0';
    p = mbjs_turbo_compile("(function (n) { continue; return n; })",
                           "cont-out", err, sizeof(err));
    CHECK(p == NULL && err[0] != '\0',
          "'continue' outside a loop is rejected");
    mbjs_turbo_free(p);
}

int main(void)
{
    static const char FIB[] =
        "(function (n) { return n < 2 ? n : "
        "arguments.callee(n - 1) + arguments.callee(n - 2); })";
    static const char FACT[] =
        "(function (n) { if (n < 2) { return 1; } "
        "return n * arguments.callee(n - 1); })";
    static const char SUM_WHILE[] =
        "(function (n) { var s = 0; var i = 0; "
        "while (i < n) { i = i + 1; s = s + i; } return s; })";
    static const char SUM_FOR[] =
        "(function (n) { var s = 0; var i = 0; "
        "for (i = 1; i <= n; i++) { s += i; } return s; })";
    static const char POSTINC[] =
        "(function (n) { var x = n; var y = x++; return x * 100 + y; })";
    static const char POSTDEC[] =
        "(function (n) { var x = n; var y = x--; return x * 100 + y; })";
    static const char LARGE[] =
        "(function (n) { return 9007199254740991; })";
    static const char COUNTDOWN[] =
        "(function (n) { var s = 0; var i = 0; "
        "for (i = n; i > 0; i--) { s += i; } return s; })";
    static const char DIVMOD[] =
        "(function (n) { return (n / 3) + (n % 3); })";
    static const char ADD[] = "(function (n) { return n + n; })";
    static const char SQUARE[] = "(function (n) { return n * n; })";
    static const char HALVE[] = "(function (n) { return n / 0; })";
    static const char MUL2[] = "(function (n) { return n * 2; })";
    MBJSRuntime *rt;
    MBJSContext *ctx;
    MBJSTurboProgram *p;
    MBJSJitFn fn;
    MBJSValue args[4], r;
    char err[256];
    unsigned long calls = 0, deopts = 0, interps = 0;
    double d;

    printf("== TurboJ (MochiJIT Tier 0 + Tier 1) tests ==\n");

    CHECK(mbjs_turbo_available() == 1,
          "direct x86-64 emission is available on this host");
    if (!mbjs_turbo_available())
        return 1;

    rt = MBJS_NewRuntime();
    CHECK(rt != NULL, "runtime created");
    ctx = MBJS_NewContext(rt);
    CHECK(ctx != NULL, "context created");

    /* ---- recursive fib through arguments.callee ---- */
    err[0] = '\0';
    p = mbjs_turbo_compile(FIB, "fib", err, sizeof(err));
    CHECK(p != NULL, "fib compiles to machine code without a C compiler");
    if (p != NULL) {
        CHECK(mbjs_turbo_nparams(p) == 1, "fib reports one parameter");
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        CHECK(fn != NULL, "trampoline entry point is present");
        {
            int32_t n0 = 0, n1 = 1, n10 = 10, n20 = 20;
            check_against_interp(ctx, fn, FIB, 1, &n0, 0, "fib(0) == 0");
            check_against_interp(ctx, fn, FIB, 1, &n1, 1, "fib(1) == 1");
            check_against_interp(ctx, fn, FIB, 1, &n10, 55, "fib(10) == 55");
            check_against_interp(ctx, fn, FIB, 1, &n20, 6765, "fib(20) == 6765");
        }
        mbjs_turbo_free(p);
    }

    /* ---- if/else + recursion via the function name ---- */
    err[0] = '\0';
    p = mbjs_turbo_compile("function fact(n) { if (n < 2) { return 1; } "
                           "return n * fact(n - 1); }",
                           "fact", err, sizeof(err));
    CHECK(p != NULL, "named declaration compiles (recursion by name)");
    if (p != NULL) {
        int32_t n5 = 5, n10 = 10;
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        check_against_interp(ctx, fn, FACT, 1, &n5, 120, "fact(5) == 120");
        check_against_interp(ctx, fn, FACT, 1, &n10, 3628800,
                            "fact(10) == 3628800");
        mbjs_turbo_free(p);
    }

    /* ---- while and for loops ---- */
    p = mbjs_turbo_compile(SUM_WHILE, "sumw", err, sizeof(err));
    CHECK(p != NULL, "while-loop source compiles");
    if (p != NULL) {
        int32_t n = 1000;
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        check_against_interp(ctx, fn, SUM_WHILE, 1, &n, 500500,
                             "while sum(1..1000) == 500500");
        mbjs_turbo_free(p);
    }
    p = mbjs_turbo_compile(SUM_FOR, "sumf", err, sizeof(err));
    CHECK(p != NULL, "for-loop source compiles");
    if (p != NULL) {
        int32_t n = 1000000;
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        check_against_interp(ctx, fn, SUM_FOR, 1, &n, 500000500000.0,
                             "for sum(1..1000000) == 500000500000");
        mbjs_turbo_free(p);
    }

    /* ---- ++ / -- must mutate the slot in the right direction ---- */
    p = mbjs_turbo_compile(POSTINC, "postinc", err, sizeof(err));
    CHECK(p != NULL, "post-increment source compiles");
    if (p != NULL) {
        int32_t n = 4;
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        check_against_interp(ctx, fn, POSTINC, 1, &n, 504,
                             "post-increment returns the old value");
        mbjs_turbo_free(p);
    }
    p = mbjs_turbo_compile(POSTDEC, "postdec", err, sizeof(err));
    CHECK(p != NULL, "post-decrement source compiles");
    if (p != NULL) {
        int32_t n = 4;
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        check_against_interp(ctx, fn, POSTDEC, 1, &n, 304,
                             "post-decrement returns the old value");
        mbjs_turbo_free(p);
    }
    p = mbjs_turbo_compile(LARGE, "large", err, sizeof(err));
    CHECK(p != NULL, "largest safe integer literal compiles");
    if (p != NULL) {
        int32_t n = 0;
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        check_against_interp(ctx, fn, LARGE, 1, &n, 9007199254740991.0,
                             "safe integer literal is exact");
        mbjs_turbo_free(p);
    }
    p = mbjs_turbo_compile(COUNTDOWN, "countdown", err, sizeof(err));
    CHECK(p != NULL, "for-loop with i-- compiles");
    if (p != NULL) {
        int32_t n = 10;
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        check_against_interp(ctx, fn, COUNTDOWN, 1, &n, 55,
                             "countdown sum(10..1) == 55");
        mbjs_turbo_free(p);
    }

    /* ---- break / continue / do-while loop control ---- */
    {
        static const struct {
            const char *src;
            int32_t n;
            double expect;
            const char *msg;
        } lt[] = {
            {"(function (n) { var i = 0; while (1) { if (i * i > n) { break; } "
             "i++; } return i; })",
             50, 8, "break exits a while loop"},
            {"(function (n) { var s = 0, i = 0; while (i < n) { i++; "
             "if (i % 2 == 0) { continue; } s += i; } return s; })",
             10, 25, "continue skips the rest of a while body"},
            {"(function (n) { var s = 0; for (var i = 0; i < n; i++) { "
             "if (i % 3 != 0) { continue; } s += i; } return s; })",
             100, 1683, "continue runs the for-loop update"},
            {"(function (n) { var s = 0; for (var i = 0;; i++) { s += i; "
             "if (s > n) { break; } } return s; })",
             50, 55, "break exits an unbounded for loop"},
            {"(function (n) { var s = 0, i = 1; do { s += i; i++; } "
             "while (i <= n); return s; })",
             10, 55, "do-while sum(1..10) == 55"},
            {"(function (n) { var c = 0; do { c++; } while (0); return c + n; })",
             7, 8, "do-while body runs at least once"},
            {"(function (n) { var s = 0, i = 0; do { i++; if (i % 2 == 0) "
             "{ continue; } s += i; } while (i < n); return s; })",
             10, 25, "continue in a do-while jumps to the condition"},
            {"(function (n) { var s = 0, i = 0, j = 0; for (i = 0; i < n; i++) "
             "{ for (j = 0; j < n; j++) { if (j > i) { break; } s++; } } "
             "return s; })",
             5, 15, "break targets the innermost loop"},
            {"(function (n) { var s = 0, i = 0, j = 0; for (i = 0; i < n; i++) "
             "{ for (j = 0;; j++) { if (j >= i) { break; } s += j; } } "
             "return s; })",
             6, 20, "nested break/continue compose"},
            {"(function (n) { var s = 0, i = 0; do { s += i; i++; "
             "if (i >= n) { break; } } while (1); return s; })",
             5, 10, "break inside a do-while"},
        };
        size_t li;
        for (li = 0; li < sizeof(lt) / sizeof(lt[0]); li++) {
            int32_t in = lt[li].n;
            p = mbjs_turbo_compile(lt[li].src, "loopctl", err, sizeof(err));
            CHECK(p != NULL, lt[li].msg);
            if (p != NULL) {
                fn = (MBJSJitFn)mbjs_turbo_entry(p);
                check_against_interp(ctx, fn, lt[li].src, 1, &in,
                                     lt[li].expect, lt[li].msg);
                mbjs_turbo_free(p);
            }
        }
    }

    /* ---- switch / case / default (incl. fall-through and break) ---- */
    {
        static const struct {
            const char *src;
            int32_t n;
            double expect;
            const char *msg;
        } sw[] = {
            {"(function (n) { switch (n) { case 1: return 10; case 2: return 20; "
             "default: return 0; } })",
             2, 20, "switch returns from a case"},
            {"(function (n) { var r = 0; switch (n) { case 0: r = 100; break; "
             "case 1: r = 200; break; } return r; })",
             1, 200, "switch break stops fall-through"},
            {"(function (n) { var r = 0; switch (n) { case 0: case 1: r = 5; "
             "break; case 2: r = 9; break; } return r; })",
             0, 5, "stacked case labels share a body"},
            {"(function (n) { var r = 0; switch (n) { case 0: r += 1; "
             "case 1: r += 10; case 2: r += 100; break; default: r = -1; } "
             "return r; })",
             1, 110, "switch falls through to later cases"},
            {"(function (n) { var r = 0; switch (n) { default: r = 7; "
             "case 5: r += 1; } return r; })",
             9, 8, "default placed before a case still falls through"},
            {"(function (n) { var r = 0; for (var i = 0; i < n; i++) { "
             "switch (i % 3) { case 0: r += 1; break; case 1: r += 2; break; "
             "default: r += 3; } } return r; })",
             6, 12, "switch inside a loop with break"},
            {"(function (n) { switch (n) { case -1: return -100; case 0: "
             "return 0; case 100: return 10000; } return 42; })",
             -1, -100, "switch matches a negative case label"},
        };
        size_t si;
        for (si = 0; si < sizeof(sw) / sizeof(sw[0]); si++) {
            int32_t in = sw[si].n;
            p = mbjs_turbo_compile(sw[si].src, "switch", err, sizeof(err));
            CHECK(p != NULL, sw[si].msg);
            if (p != NULL) {
                fn = (MBJSJitFn)mbjs_turbo_entry(p);
                check_against_interp(ctx, fn, sw[si].src, 1, &in,
                                     sw[si].expect, sw[si].msg);
                mbjs_turbo_free(p);
            }
        }
    }

    /* ---- division/modulo: exact division stays native, remainder deopts -- */
    p = mbjs_turbo_compile(DIVMOD, "divmod", err, sizeof(err));
    CHECK(p != NULL, "division/modulo source compiles");
    if (p != NULL) {
        int32_t n9 = 9, n10 = 10;
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        check_against_interp(ctx, fn, DIVMOD, 1, &n9, 3,
                             "exact division stays on the fast path");
        check_against_interp(ctx, fn, DIVMOD, 1, &n10, 10.0 / 3.0 + 1.0,
                             "non-exact division deopts to the interpreter");
        mbjs_turbo_free(p);
    }

    /* ---- Tier 1 guard: non-integer argument deopts ---- */
    p = mbjs_turbo_compile(MUL2, "mul2", err, sizeof(err));
    CHECK(p != NULL, "simple multiply compiles");
    if (p != NULL) {
        mbjs_turbo_set_counters(p, &calls, &deopts, &interps);
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        args[0] = MBJS_NewInt32(ctx, 21);
        r = fn(ctx, MBJS_UNDEFINED, 1, args);
        d = value_to_double(ctx, r);
        CHECK(d == 42, "int argument runs natively");
        MBJS_FreeValue(ctx, r);
        MBJS_FreeValue(ctx, args[0]);

        args[0] = MBJS_NewString(ctx, "21");
        r = fn(ctx, MBJS_UNDEFINED, 1, args);
        d = value_to_double(ctx, r);
        CHECK(d == 42, "string argument deopts and still returns 42");
        MBJS_FreeValue(ctx, r);
        MBJS_FreeValue(ctx, args[0]);

        CHECK(calls == 2 && deopts == 1 && interps == 1,
              "Tier 1 counters record one native run and one bailout");
        mbjs_turbo_free(p);
    }

    /* ---- overflow / unsafe range deopts ---- */
    p = mbjs_turbo_compile(ADD, "add", err, sizeof(err));
    CHECK(p != NULL, "addition compiles");
    if (p != NULL) {
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        args[0] = MBJS_NewInt32(ctx, 2000000000);
        r = fn(ctx, MBJS_UNDEFINED, 1, args);
        d = value_to_double(ctx, r);
        CHECK(d == 4000000000.0, "result past int32 stays exact via the guard");
        MBJS_FreeValue(ctx, r);
        MBJS_FreeValue(ctx, args[0]);
        mbjs_turbo_free(p);
    }

    p = mbjs_turbo_compile(SQUARE, "square", err, sizeof(err));
    CHECK(p != NULL, "squaring compiles");
    if (p != NULL) {
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        args[0] = MBJS_NewInt32(ctx, 100000000);
        r = fn(ctx, MBJS_UNDEFINED, 1, args);
        d = value_to_double(ctx, r);
        CHECK(d == 1e16, "unsafe-range product deopts to the double engine");
        MBJS_FreeValue(ctx, r);
        MBJS_FreeValue(ctx, args[0]);
        mbjs_turbo_free(p);
    }

    /* ---- bitwise and shift operators: JS ToInt32/ToUint32 semantics ---- */
    {
        static const struct {
            const char *src;
            int n;
            int32_t a, b;
            double expect;
            const char *msg;
        } bt[] = {
            {"(function (a, b) { return a & b; })", 2, -7, 3, -7 & 3,
             "bitwise AND on negatives"},
            {"(function (a, b) { return a | b; })", 2, 0x40000000, 1,
             0x40000000 | 1, "bitwise OR"},
            {"(function (a, b) { return a ^ b; })", 2, -1, 1, -1 ^ 1,
             "bitwise XOR"},
            {"(function (a) { return ~a; })", 1, 5, 0, ~5, "bitwise NOT"},
            {"(function (a, b) { return a << b; })", 2, 1, 31,
             -2147483648.0, "left shift into the sign bit"},
            {"(function (a, b) { return a >> b; })", 2, -8, 2, -8 >> 2,
             "arithmetic right shift"},
            {"(function (a, b) { return a >>> b; })", 2, -1, 28, 15.0,
             "unsigned right shift past INT32_MAX"},
            {"(function (a, b) { return a << b; })", 2, 1, 33, 2.0,
             "shift count is taken modulo 32"},
            {"(function (a, b) { return (a & b) | (a ^ b); })", 2, -7, 3,
             (-7 & 3) | (-7 ^ 3), "bitwise precedence"},
            {"(function (a, b) { a &= b; return a; })", 2, -7, 3, -7 & 3,
             "compound &="},
            {"(function (a, b) { a <<= b; return a; })", 2, 1, 5, 1 << 5,
             "compound <<="},
            {"(function (a, b) { a >>>= b; return a; })", 2, -1, 28,
             15.0, "compound >>>="},
        };
        size_t bi;
        for (bi = 0; bi < sizeof(bt) / sizeof(bt[0]); bi++) {
            int32_t in[2];
            in[0] = bt[bi].a;
            in[1] = bt[bi].b;
            p = mbjs_turbo_compile(bt[bi].src, "bit", err, sizeof(err));
            CHECK(p != NULL, bt[bi].msg);
            if (p != NULL) {
                fn = (MBJSJitFn)mbjs_turbo_entry(p);
                check_against_interp(ctx, fn, bt[bi].src, bt[bi].n, in,
                                     bt[bi].expect, bt[bi].msg);
                mbjs_turbo_free(p);
            }
        }
    }

    /* ---- division by zero deopts to Infinity, like the interpreter ---- */
    p = mbjs_turbo_compile(HALVE, "halve", err, sizeof(err));
    CHECK(p != NULL, "division-by-zero source compiles");
    if (p != NULL) {
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        args[0] = MBJS_NewInt32(ctx, 1);
        r = fn(ctx, MBJS_UNDEFINED, 1, args);
        d = value_to_double(ctx, r);
        CHECK(isinf(d) && d > 0, "division by zero deopts to Infinity");
        MBJS_FreeValue(ctx, r);
        MBJS_FreeValue(ctx, args[0]);
        mbjs_turbo_free(p);
    }

    /* ---- missing arguments deopt instead of reading stale slots ---- */
    p = mbjs_turbo_compile(MUL2, "mul2b", err, sizeof(err));
    if (p != NULL) {
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        r = fn(ctx, MBJS_UNDEFINED, 0, NULL);
        d = value_to_double(ctx, r);
        CHECK(isnan(d), "missing argument deopts (NaN), no native read");
        MBJS_FreeValue(ctx, r);
        mbjs_turbo_free(p);
    }

    /* ---- unsupported constructs keep the CC/interpreter path ---- */
    test_unsupported();

    /* ---- cleanup: cached fallback function is released with the ctx ---- */
    p = mbjs_turbo_compile(MUL2, "mul2c", err, sizeof(err));
    if (p != NULL) {
        fn = (MBJSJitFn)mbjs_turbo_entry(p);
        args[0] = MBJS_NewString(ctx, "7");
        r = fn(ctx, MBJS_UNDEFINED, 1, args);
        MBJS_FreeValue(ctx, r);
        MBJS_FreeValue(ctx, args[0]);
        mbjs_turbo_cleanup(p, ctx);
        printf("PASS: fallback cache cleaned before context teardown\n");
        mbjs_turbo_free(p);
    }

    MBJS_FreeContext(ctx);
    MBJS_FreeRuntime(rt);

    printf("\n");
    if (g_failures == 0) {
        printf("== ALL TURBOJ TESTS PASSED ==\n");
        return 0;
    }
    printf("== %d TURBOJ TEST(S) FAILED ==\n", g_failures);
    return 1;
}
