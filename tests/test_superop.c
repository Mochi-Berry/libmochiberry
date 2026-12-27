/*
 * test_superop.c - MochiBerry bytecode superinstructions
 * (OP_cmp_if_false, OP_add_loc_loc) correctness check.
 *
 * Build & run:
 *   cc -O2 -I. tests/test_superop.c -Lbuild -lmbjs -lmbjs-libc -lm -o build/test_superop
 *   build/test_superop
 */
#include <stdio.h>
#include <string.h>

#include "mbjs.h"

static int fails = 0;

#define CHECK(cond, msg)                                                     \
    do {                                                                      \
        if (cond) {                                                          \
            printf("PASS %s\n", msg);                                       \
        } else {                                                             \
            printf("FAIL %s\n", msg);                                       \
            fails++;                                                         \
        }                                                                     \
    } while (0)

static int run_int(MBJSContext *ctx, const char *src, int64_t *out)
{
    MBJSValue v = MBJS_Eval(ctx, src, strlen(src), "<superop>",
                              MBJS_EVAL_TYPE_GLOBAL);
    int rc;
    if (MBJS_IsException(v)) {
        MBJS_FreeValue(ctx, v);
        return -1;
    }
    rc = MBJS_ToInt64(ctx, out, v);
    MBJS_FreeValue(ctx, v);
    return rc;
}

int main(void)
{
    MBJSRuntime *rt = MBJS_NewRuntime();
    MBJSContext *ctx = rt ? MBJS_NewContext(rt) : NULL;
    int64_t got = 0;
    int ok;

    CHECK(rt != NULL && ctx != NULL, "runtime and context created");
    if (rt == NULL || ctx == NULL)
        return 1;

    /* All comparison kinds in conditions (fused to OP_cmp_if_false). */
    ok = run_int(ctx,
        "(function () {"
        "  var s = 0;"
        "  if (5 > 3) s += 1; if (5 >= 5) s += 1; if (3 < 5) s += 1;"
        "  if (3 <= 3) s += 1; if (3 === 3) s += 1; if (3 == 3) s += 1;"
        "  if (3 !== 4) s += 1; if (3 != 4) s += 1;"
        "  return s;"
        "})()", &got);
    CHECK(ok == 0 && got == 8, "all eight comparison kinds in conditions");
    printf("  got=%lld expected=8\n", (long long)got);

    /* Non-int comparisons take the slow path (strings, objects, undefined). */
    ok = run_int(ctx,
        "(function () {"
        "  var s = 0;"
        "  if (\"a\" < \"b\") s += 1;"              /* slow string compare: true  */
        "  if (null == 0) s += 100;"               /* null == 0 is false          */
        "  if (null < 1) s += 1;"                  /* null < 1 is true            */
        "  if (undefined < 0) s += 1; else s += 2;" /* false                        */
        "  var o = { valueOf: function () { return 4; } };"
        "  if (o <= 4) s += 1;"                     /* object valueOf              */
        "  if (NaN < 1) s += 100;"                 /* false                        */
        "  return s;"
        "})()", &got);
    CHECK(ok == 0 && got == 5, "slow-path comparisons (string/null/undefined/object/NaN)");
    printf("  got=%lld expected=5\n", (long long)got);

    /* Throwing comparison propagates through the fused op. */
    ok = run_int(ctx,
        "(function () {"
        "  try { if (Symbol(\"x\") < 1) return 1; return 2; }"
        "  catch (e) { return e instanceof TypeError ? 7 : 3; }"
        "})()", &got);
    CHECK(ok == 0 && got == 7, "exception from comparison propagates");

    /* get_loc + add_loc fusion (add_loc_loc): int, overflow to float64 and
     * string concatenation. */
    ok = run_int(ctx,
        "(function () {"
        "  function f(n) { var s = 0; for (var i = 1; i <= n; i++) { s += i; } return s; }"
        "  return f(10) === 55 && f(100000) === 5000050000 ? 1 : 0;"
        "})()", &got);
    CHECK(ok == 0 && got == 1, "add_loc_loc: sum(10) and sum(100000)");

    ok = run_int(ctx,
        "(function () {"
        "  function cat(n) { var a = \"x\"; var b = \"y\"; for (var i = 0; i < n; i++) { a = a + b; } return a; }"
        "  return cat(3) === \"xyyy\" ? 1 : 0;"
        "})()", &got);
    CHECK(ok == 0 && got == 1, "add_loc_loc: string concatenation slow path");

    /* Loop control with fused conditions. */
    ok = run_int(ctx,
        "(function () {"
        "  var s = 0;"
        "  for (var i = 0; i < 20; i++) { if (i === 3) continue; if (i > 8) break; s += i; }"
        "  var k = 0; while (k < 5) { k++; }"
        "  var d = 0; do { d += k; k--; } while (k > 0);"
        "  return s * 1000 + d;"
        "})()", &got);
    CHECK(ok == 0 && got == 33015, "loops with continue/break/while/do-while");

    MBJS_FreeContext(ctx);
    MBJS_FreeRuntime(rt);

    if (fails == 0) {
        printf("\n== ALL SUPEROP TESTS PASSED ==\n");
        return 0;
    }
    printf("\n== %d SUPEROP TEST(S) FAILED ==\n", fails);
    return 1;
}
