/*
 * lli_test.c - MochiLLI verification and benchmark.
 *
 * Two things are checked, in this order:
 *   1. correctness - the threaded interpreter and the switch reference
 *      interpreter must both compute the same answer as node for
 *      s = (s*31 + i) % 1000003 over 1M iterations (256782);
 *   2. speed - the same program is run through both, so the dispatch cost of
 *      the threaded form can be reported against the switch form on this
 *      machine rather than quoted from a paper.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#  include <windows.h>
static double now_ms(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e3 / (double)f.QuadPart;
}
#else
static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
#endif

#include "mb-lli.h"

static int fails;
#define CHECK(cond, name)                                                     \
    do {                                                                      \
        if (cond) printf("PASS %s\n", name);                                   \
        else { printf("FAIL %s\n", name); fails++; }                           \
    } while (0)

#define NITER 1000000
#define MODULUS 1000003

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    static uint8_t code[512];
    size_t len;
    MbLliVM vm;
    int32_t got_threaded, got_switch;

    len = mb_lli_build_mod_loop(code, sizeof code, NITER, MODULUS);
    CHECK(len > 0, "assembler produced a program");

    /* ---- correctness: threaded ---- */
    memset(&vm, 0, sizeof vm);
    mb_lli_exec_threaded(&vm, code);
    CHECK(vm.halted, "threaded: halted at return");
    CHECK(vm.error == NULL, "threaded: no interpreter error");
    CHECK(vm.ret.tag == MB_LLI_TAG_INT, "threaded: result is an integer");
    got_threaded = (int32_t)vm.ret.u;

    /* ---- correctness: switch reference ---- */
    {
        MbLliVM vm2;
        memset(&vm2, 0, sizeof vm2);
        mb_lli_exec_switch(&vm2, code);
        CHECK(vm2.halted, "switch: halted at return");
        CHECK(vm2.error == NULL, "switch: no interpreter error");
        got_switch = (int32_t)vm2.ret.u;
    }

    printf("threaded=%d switch=%d expected=256782 (node)\n",
           got_threaded, got_switch);
    CHECK(got_threaded == 256782, "threaded matches node oracle (256782)");
    CHECK(got_switch == 256782, "switch matches node oracle (256782)");
    CHECK(got_threaded == got_switch, "threaded and switch agree");

    /* ---- tier 0b: copy-and-patch ---- */
    {
        void *fn = NULL, *buf = NULL;
        size_t sz = 0;
        int ok = mb_lli_cp_compile(code, &fn, &buf, &sz);
        if (!ok) {
            /* Portability is a feature, not a failure: on a target without
             * stencils the caller must keep using tier 0a. Say so rather than
             * pretend the test passed. */
            printf("SKIP copy-and-patch: no stencils for this target\n");
        } else {
            MbLliVM v;
            memset(&v, 0, sizeof v);
            ((void (*)(MbLliVM *))fn)(&v);
            printf("copy-and-patch=%d expected=256782\n", (int32_t)v.ret.u);
            CHECK(v.halted, "cp: halted at return");
            CHECK(v.ret.tag == MB_LLI_TAG_INT, "cp: result is an integer");
            CHECK((int32_t)v.ret.u == 256782, "cp matches node oracle (256782)");
            CHECK((int32_t)v.ret.u == got_threaded, "cp agrees with threaded");

            if ((int32_t)v.ret.u == got_threaded) {
                double best = 1e9;
                int k2;
                for (k2 = 0; k2 < 5; k2++) {
                    double a, c;
                    MbLliVM vv;
                    memset(&vv, 0, sizeof vv);
                    a = now_ms();
                    ((void (*)(MbLliVM *))fn)(&vv);
                    c = now_ms();
                    if (c - a < best) best = c - a;
                }
                printf("  cp       : %.3f ms  (%.2f ns/iter)\n", best,
                       best * 1e6 / (double)NITER);
            }
            mb_lli_cp_free(buf, sz);
        }
    }

    /* ---- regression: constant-local mod, mod by zero, switch false ---- */
    {
        static const uint8_t p_false[] = { MB_LLI_OP_false, MB_LLI_OP_return };
        static const uint8_t p_mod[] = {
            MB_LLI_OP_push_i32, 7, 0, 0, 0,
            MB_LLI_OP_put_loc, 0, 0,
            MB_LLI_OP_push_i32, 100, 0, 0, 0,
            MB_LLI_OP_get_loc, 0, 0,
            MB_LLI_OP_mod,
            MB_LLI_OP_return
        };
        static const uint8_t p_mod0[] = {
            MB_LLI_OP_push_i32, 0, 0, 0, 0,
            MB_LLI_OP_put_loc, 0, 0,
            MB_LLI_OP_push_i32, 100, 0, 0, 0,
            MB_LLI_OP_get_loc, 0, 0,
            MB_LLI_OP_mod,
            MB_LLI_OP_return
        };
        MbLliVM m1, m2, m3;
        void *fn = NULL, *buf = NULL;
        size_t sz = 0;

        memset(&m1, 0, sizeof m1);
        mb_lli_exec_threaded(&m1, p_false);
        memset(&m2, 0, sizeof m2);
        mb_lli_exec_switch(&m2, p_false);
        CHECK(m1.ret.tag == MB_LLI_TAG_BOOL && m1.ret.u == 0,
              "threaded: false is a boolean");
        CHECK(m2.ret.tag == MB_LLI_TAG_BOOL && m2.ret.u == 0,
              "switch: false is a boolean");

        memset(&m1, 0, sizeof m1);
        mb_lli_exec_threaded(&m1, p_mod);
        memset(&m2, 0, sizeof m2);
        mb_lli_exec_switch(&m2, p_mod);
        CHECK(m1.ret.tag == MB_LLI_TAG_INT && (int32_t)m1.ret.u == 2,
              "threaded: constant-local mod");
        CHECK(m2.ret.tag == MB_LLI_TAG_INT && (int32_t)m2.ret.u == 2,
              "switch: constant-local mod");
        if (mb_lli_cp_compile(p_mod, &fn, &buf, &sz)) {
            memset(&m3, 0, sizeof m3);
            ((void (*)(MbLliVM *))fn)(&m3);
            mb_lli_cp_free(buf, sz);
            CHECK(m3.ret.tag == MB_LLI_TAG_INT && (int32_t)m3.ret.u == 2,
                  "cp: constant-local mod");
        }

        memset(&m1, 0, sizeof m1);
        mb_lli_exec_threaded(&m1, p_mod0);
        memset(&m2, 0, sizeof m2);
        mb_lli_exec_switch(&m2, p_mod0);
        CHECK(m1.ret.tag == MB_LLI_TAG_UNDEFINED,
              "threaded: mod by zero is undefined");
        CHECK(m2.ret.tag == MB_LLI_TAG_UNDEFINED,
              "switch: mod by zero is undefined");
        if (mb_lli_cp_compile(p_mod0, &fn, &buf, &sz)) {
            memset(&m3, 0, sizeof m3);
            ((void (*)(MbLliVM *))fn)(&m3);
            mb_lli_cp_free(buf, sz);
            CHECK(m3.ret.tag == MB_LLI_TAG_UNDEFINED,
                  "cp: mod by zero is undefined");
        }
    }

    /* ---- guard rails behave ---- */
    {
        MbLliVM v3;
        memset(&v3, 0, sizeof v3);
        v3.max_steps = 100;
        mb_lli_exec_threaded(&v3, code);
        CHECK(v3.error != NULL, "instruction budget is enforced");
    }
    {
        MbLliVM v4;
        static const uint8_t bad[8] = { 200, 0, 0, 0, 0, 0, 0, 0 };
        memset(&v4, 0, sizeof v4);
        mb_lli_exec_threaded(&v4, bad);
        CHECK(v4.error != NULL, "invalid opcode is reported");
    }

    /* ---- benchmark ---- */
    if (fails == 0) {
        double best_t = 1e9, best_s = 1e9;
        int k;
        for (k = 0; k < 5; k++) {
            double a, b;
            MbLliVM v;
            memset(&v, 0, sizeof v);
            a = now_ms();
            mb_lli_exec_threaded(&v, code);
            b = now_ms();
            if (b - a < best_t) best_t = b - a;

            memset(&v, 0, sizeof v);
            a = now_ms();
            mb_lli_exec_switch(&v, code);
            b = now_ms();
            if (b - a < best_s) best_s = b - a;
        }
        printf("\n1M iterations of (s*31+i)%%1000003\n");
        printf("  threaded : %.3f ms  (%.2f ns/iter)\n", best_t,
               best_t * 1e6 / (double)NITER);
        printf("  switch   : %.3f ms  (%.2f ns/iter)\n", best_s,
               best_s * 1e6 / (double)NITER);
        printf("  ratio    : %.2fx %s\n", best_s / best_t,
               best_s > best_t ? "(threaded faster)" : "(threaded slower)");
        printf("  musttail : %s\n", mb_lli_has_musttail() ? "active" : "unavailable");
    }

    if (fails) { printf("\n%d CHECK(S) FAILED\n", fails); return 1; }
    printf("\nALL MOCHILLI TESTS PASSED\n");
    return 0;
}
