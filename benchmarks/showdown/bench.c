/*
 * bench.c — C99 reference for the MochiBerry showdown (gcc / mcc).
 * Prints: BENCH <name> <best_ms> <checksum>
 *
 * clock() resolution on Windows is ~1ms, so each measurement repeats the
 * workload K times inside the timed region (K grown until >= 40 ms) and
 * reports the per-single-run time. Works identically for gcc and mcc.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

static double now_ms(void)
{
    return (double)clock() * 1000.0 / (double)CLOCKS_PER_SEC;
}

static int32_t w1(int n)
{
    int32_t s = 0, i;
    for (i = 0; i < n; i++)
        s = (s * 31 + i) % 1000003;
    return s;
}

static int32_t w2(int n)
{
    int32_t *arr = (int32_t *)malloc((size_t)n * sizeof(int32_t));
    int32_t sum = 0, i;
    if (!arr) return -1;
    for (i = 0; i < n; i++)
        arr[i] = (int32_t)(((uint32_t)i ^ ((uint32_t)i >> 3)) & 0xffffu);
    for (i = 0; i < n; i++)
        sum = (sum + arr[i]) % 1000003;
    free(arr);
    return sum;
}

static int32_t stepHash(int32_t acc, int32_t x)
{
    return (int32_t)(((uint32_t)acc << 5) - (uint32_t)acc + (uint32_t)x);
}

static int32_t w3(int n)
{
    int32_t h = 17, i;
    for (i = 0; i < n; i++)
        h = stepHash(h, i);
    return h;
}

static int32_t fib(int n)
{
    return n < 2 ? n : fib(n - 1) + fib(n - 2);
}

static uint64_t sumTo(int n)
{
    uint64_t s = 0;
    int i;
    for (i = 1; i <= n; i++)
        s += (uint64_t)i;
    return s;
}

static void run_i32(const char *name, int32_t (*fn)(int), int arg)
{
    int32_t ref = fn(arg);
    int k = 1, rep;
    double best = 1e18, dt;
    for (rep = 0; rep < 3; rep++) {
        dt = now_ms();
        {
            int j;
            for (j = 0; j < k; j++) {
                if (fn(arg) != ref) { printf("BENCH %s MISMATCH\n", name); return; }
            }
        }
        dt = now_ms() - dt;
        while (dt < 40.0 && k < 4096) {
            k *= 2;
            dt = now_ms();
            {
                int j;
                for (j = 0; j < k; j++) {
                    if (fn(arg) != ref) { printf("BENCH %s MISMATCH\n", name); return; }
                }
            }
            dt = now_ms() - dt;
        }
        if (dt / k < best) best = dt / k;
    }
    printf("BENCH %s %.3f %d\n", name, best, (int)ref);
}

static void run_u64(const char *name, uint64_t arg)
{
    uint64_t ref = sumTo((int)arg);
    int k = 1, rep;
    double best = 1e18, dt;
    for (rep = 0; rep < 3; rep++) {
        dt = now_ms();
        {
            int j;
            for (j = 0; j < k; j++) {
                if (sumTo((int)arg) != ref) { printf("BENCH %s MISMATCH\n", name); return; }
            }
        }
        dt = now_ms() - dt;
        while (dt < 40.0 && k < 4096) {
            k *= 2;
            dt = now_ms();
            {
                int j;
                for (j = 0; j < k; j++) {
                    if (sumTo((int)arg) != ref) { printf("BENCH %s MISMATCH\n", name); return; }
                }
            }
            dt = now_ms() - dt;
        }
        if (dt / k < best) best = dt / k;
    }
    printf("BENCH %s %.3f %llu\n", name, best, (unsigned long long)ref);
}

int main(void)
{
    run_i32("w1_int_acc_1m", w1, 1000000);
    run_i32("w2_arr_dense_1m", w2, 1000000);
    run_i32("w3_call_ret_1m", w3, 1000000);
    run_i32("w4_fib28", fib, 28);
    run_u64("w5_sumto_10m", 10000000ULL);
    return 0;
}
