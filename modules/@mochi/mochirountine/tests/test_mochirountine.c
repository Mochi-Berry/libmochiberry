#define _GNU_SOURCE
#include "../native/mochirountine.h"
#include <assert.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(x) do{ if(!(x)){ printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#x); exit(1);} }while(0)

/* PROBE STACKFUL: local + nested 3 lapis + rekursi utuh sesudah yield berkali-kali.
 * Generator stackless tidak bisa ini tanpa memecah state ke heap manual. */
static long deep3(long acc, int depth) {
    long local = acc * 10 + depth;              /* local hidup di stack fiber */
    char buf[64]; snprintf(buf, sizeof buf, "frame-%d-%ld", depth, local);
    void *back = mr_yield((void *)(intptr_t)local);   /* yield dari nested dalam */
    CHECK((intptr_t)back == local + 1000);             /* resume persis di sini */
    char expect[64]; snprintf(expect, sizeof expect, "frame-%d-%ld", depth, local);
    CHECK(strcmp(buf, expect) == 0);
    if (depth == 0) return local;
    return deep3(local, depth - 1) + local;
}
static void *probe_fn(void *arg) {
    (void)arg;
    long r = deep3(12, 3);
    return (void *)(intptr_t)r;
}
static long fib_yield(int n) {                   /* rekursi + yield tiap level */
    long a = n;
    mr_yield((void *)(intptr_t)n);
    if (n < 2) return a;
    long x = fib_yield(n - 1);
    long y = fib_yield(n - 2);
    return x + y;
}
static void *fib_fn(void *arg) { return (void *)(intptr_t)fib_yield((int)(intptr_t)arg); }

static void test_stackful(void) {
    mr_fiber *f;
    void *v; int yields;
    /* pola bersih: send = yield_terakhir + 1000 */
    f = mr_fiber_create(probe_fn, NULL, MR_STACK_SMALL);
    void *send = NULL; yields = 0;
    for (;;) {
        int r = mr_resume(f, send, &v);
        if (r == MR_DONE) break;
        yields++;
        send = (void *)((intptr_t)v + 1000);
    }
    printf("stackful nested: yields=%d result=%ld stack_used=%zu\n",
           yields, (long)(intptr_t)v, mr_fiber_stack_used(f));
    CHECK(yields == 4);
    mr_fiber_destroy(f);

    f = mr_fiber_create(fib_fn, (void *)(intptr_t)10, MR_STACK_MED);
    send = NULL; yields = 0;
    for (;;) { int r = mr_resume(f, send, &v); if (r == MR_DONE) break; yields++; }
    printf("stackful rekursi fib(10)=%ld yields=%d\n", (long)(intptr_t)v, yields);
    CHECK((long)(intptr_t)v == 55);
    mr_fiber_destroy(f);
}

/* migrasi thread: fiber yield di scheduler 4 worker, catat thread id berubah,
   local tetap utuh */
static int seen_w[64]; static int seen_n;
static void *migrate_fn(void *arg) {
    long local = (long)(intptr_t)arg;
    for (int i = 0; i < 100; i++) {
        int t = mr_worker_id();
        int found = 0;
        for (int j = 0; j < seen_n; j++) if (seen_w[j] == t) found = 1;
        if (!found && seen_n < 64) seen_w[seen_n++] = t;
        local += 1;
        mr_sleep_ms(1);   /* bangun di worker mana pun yang bebas: migrasi */
        if (local != (long)(intptr_t)arg + i + 1) return (void *)(intptr_t)-1;
    }
    return (void *)(intptr_t)local;
}
static void *counter_fn(void *arg) {
    long n = (long)(intptr_t)arg, s = 0;
    for (long i = 0; i < n; i++) { s += i; if ((i & 1023) == 0) mr_yield(NULL); }
    return (void *)(intptr_t)s;
}
static mr_chan *ping_chan, *pong_chan;
static void *ping_fn(void *arg) {
    long n = (long)(intptr_t)arg;
    for (long i = 0; i < n; i++) { void *v; mr_chan_send(ping_chan, (void *)(intptr_t)i);
                                    mr_chan_recv(pong_chan, &v); CHECK((long)(intptr_t)v == i); }
    return (void *)(intptr_t)n;
}
static void *pong_fn(void *arg) {
    long n = (long)(intptr_t)arg;
    for (long i = 0; i < n; i++) { void *v; mr_chan_recv(ping_chan, &v);
                                    mr_chan_send(pong_chan, v); }
    return (void *)(intptr_t)n;
}
static void *sleep_fn(void *arg) { mr_sleep_ms((int)(intptr_t)arg); return arg; }

static void test_scheduler(void) {
    mr_sched *s = mr_sched_create(4);
    mr_fiber *mig = mr_go(s, migrate_fn, (void *)(intptr_t)1000, MR_STACK_SMALL);
    enum { N = 64 };
    mr_fiber *fs[N];
    for (int i = 0; i < N; i++) fs[i] = mr_go(s, counter_fn, (void *)(intptr_t)10000, MR_STACK_TINY);
    ping_chan = mr_chan_create(0); pong_chan = mr_chan_create(0);   /* rendezvous */
    mr_fiber *p1 = mr_go(s, ping_fn, (void *)(intptr_t)5000, MR_STACK_SMALL);
    mr_fiber *p2 = mr_go(s, pong_fn, (void *)(intptr_t)5000, MR_STACK_SMALL);
    mr_fiber *sl = mr_go(s, sleep_fn, (void *)(intptr_t)30, MR_STACK_TINY);
    mr_sched_run(s);
    void *r;
    CHECK(mr_join(mig, &r) == MR_OK && (long)(intptr_t)r == 1100);
    printf("migrasi: fiber jalan di %d thread berbeda, local utuh\n", seen_n);
    for (int i = 0; i < N; i++) { CHECK(mr_join(fs[i], &r) == MR_OK);
        CHECK((long)(intptr_t)r == 10000L * 9999 / 2); mr_fiber_destroy(fs[i]); }
    CHECK(mr_join(p1, &r) == MR_OK && (long)(intptr_t)r == 5000);
    CHECK(mr_join(p2, &r) == MR_OK && (long)(intptr_t)r == 5000);
    CHECK(mr_join(sl, &r) == MR_OK);
    printf("scheduler: 64 fiber paralel + channel rendezvous 5000 pingpong + sleep OK, switches=%llu\n",
           (unsigned long long)mr_switch_count(s));
    mr_fiber_destroy(mig); mr_fiber_destroy(p1); mr_fiber_destroy(p2); mr_fiber_destroy(sl);
    mr_chan_destroy(ping_chan); mr_chan_destroy(pong_chan);
    mr_sched_destroy(s);
}

static void *noop_fn(void *arg) { mr_yield(arg); return arg; }
static void test_10k(void) {
    enum { N = 10000 };
    mr_fiber **fs = malloc(sizeof(void *) * N);
    for (int i = 0; i < N; i++) fs[i] = mr_fiber_create(noop_fn, (void *)(intptr_t)i, MR_STACK_TINY);
    for (int i = 0; i < N; i++) { void *v; CHECK(mr_resume(fs[i], NULL, &v) == MR_OK);
                                  CHECK((long)(intptr_t)v == i); }
    for (int i = 0; i < N; i++) { void *v; CHECK(mr_resume(fs[i], NULL, &v) == MR_DONE); }
    for (int i = 0; i < N; i++) mr_fiber_destroy(fs[i]);
    free(fs);
    size_t pooled, bytes; mr_pool_stats(&pooled, &bytes);
    printf("10k fiber: OK, pool sesudah destroy=%zu stack (%zu MiB reservasi virtual)\n", pooled, bytes >> 20);
}

static volatile char sink;
static void *overflow_fn(void *arg) {
    char buf[8192]; memset(buf, 1, sizeof buf); sink = buf[0];
    void *r = overflow_fn(arg); sink += buf[1]; return r;   /* rekursi tanpa henti -> guard page */
}
static void test_guard(void) {
    pid_t pid = fork();
    if (pid == 0) {
        mr_fiber *f = mr_fiber_create(overflow_fn, NULL, MR_STACK_TINY);
        void *v; mr_resume(f, NULL, &v);
        _exit(42);             /* tidak boleh sampai sini */
    }
    int st; waitpid(pid, &st, 0);
    printf("guard page: child mati signal=%d (SIGSEGV=%d)\n",
           WIFSIGNALED(st) ? WTERMSIG(st) : -1, SIGSEGV);
    CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV);
}
/* STACK DINAMIS: commit awal TINY 16KiB, rekursi dalam menyentuh ~512KiB
 * -> tumbuh otomatis; balik dangkal + yield -> menyusut; idle ringan. */
static volatile char dyn_sink;
static long dyn_deep(int depth) {
    char buf[4096]; memset(buf, depth & 0x7f, sizeof buf); dyn_sink = buf[depth & 1023];
    if (depth == 0) { mr_yield((void *)(intptr_t)1234); return buf[0]; }
    long r = dyn_deep(depth - 1);
    return r + buf[1];
}
static void *dyn_fn(void *arg) {
    (void)arg;
    long r = dyn_deep(128);            /* ~128 frame x 4KiB = ~512KiB stack */
    mr_yield((void *)(intptr_t)r);     /* yield dangkal: shrink di sini */
    return (void *)(intptr_t)99;
}
static void test_dynamic_stack(void) {
    mr_fiber *f = mr_fiber_create(dyn_fn, NULL, MR_STACK_TINY);
    size_t c0 = mr_fiber_stack_committed(f), res = mr_fiber_stack_reserved(f);
    void *v;
    CHECK(mr_resume(f, NULL, &v) == MR_OK && (long)(intptr_t)v == 1234);
    size_t c_deep = mr_fiber_stack_committed(f);
    CHECK(mr_resume(f, NULL, &v) == MR_OK);
    size_t c_shallow = mr_fiber_stack_committed(f);
    printf("stack dinamis: commit awal=%zuKiB reservasi=%zuKiB tumbuh=%zuKiB menyusut=%zuKiB\n",
           c0/1024, res/1024, c_deep/1024, c_shallow/1024);
    CHECK(c0 == 16*1024 && res >= 1024*1024);
    CHECK(c_deep >= 512*1024);                 /* tumbuh melewati commit awal */
    CHECK(c_shallow <= 64*1024);               /* menyusut sesudah dangkal */
    CHECK(mr_resume(f, NULL, &v) == MR_DONE && (long)(intptr_t)v == 99);
    mr_fiber_destroy(f);
    /* idle ringan: 1000 fiber TINY belum jalan, commit kecil per fiber */
    enum { M = 1000 }; mr_fiber **fs = malloc(sizeof(void *) * M);
    for (int i = 0; i < M; i++) fs[i] = mr_fiber_create(noop_fn, NULL, MR_STACK_TINY);
    size_t tot = 0; for (int i = 0; i < M; i++) tot += mr_fiber_stack_committed(fs[i]);
    printf("idle: %d fiber commit total=%zuKiB (%zuKiB/fiber, reservasi virtual saja)\n",
           M, tot/1024, tot/M/1024);
    CHECK(tot == (size_t)M * 16 * 1024);
    for (int i = 0; i < M; i++) mr_fiber_destroy(fs[i]);
    free(fs);
}
#ifdef MR_FAST_AVAILABLE
/* FAST-PATH naked: pingpong nilai, nested rekursi yield tiap level,
 * local hidup, stack dinamis tumbuh, entry return -> done. */
static mr_fast *fast_ctx;
static long fast_val;
static long fast_rec(long depth, long acc) {
    long a = acc + depth, b = depth * 3, c = depth * 7, d = depth * 11;
    if (depth == 0) { mr_fast_switch(&fast_ctx->sp, fast_ctx->caller_sp); return a + b + c + d; }
    long r = fast_rec(depth - 1, a);
    mr_fast_switch(&fast_ctx->sp, fast_ctx->caller_sp);
    return r + b + c + d;
}
static long fast_expected(long depth, long acc) {
    long a = acc + depth, b = depth * 3, c = depth * 7, d = depth * 11;
    if (depth == 0) return a + b + c + d;
    return fast_expected(depth - 1, a) + b + c + d;
}
static long fast_result;
static void fast_entry(void *arg) {
    long n = (long)(intptr_t)arg;
    for (long i = 0; i < n; i++) { fast_val++; mr_fast_switch(&fast_ctx->sp, fast_ctx->caller_sp); }
    fast_result = fast_rec(100, 0);
}
static volatile char fast_sink;
static long fast_deep(int depth) {
    char buf[4096]; memset(buf, depth & 0x7f, sizeof buf); fast_sink = buf[depth & 1023];
    if (depth == 0) { mr_fast_switch(&fast_ctx->sp, fast_ctx->caller_sp); return buf[0]; }
    long r = fast_deep(depth - 1);
    return r + buf[1];
}
static void fast_deep_entry(void *arg) { (void)arg; fast_result = fast_deep(128); }
static void test_fast(void) {
    fast_val = 0;
    fast_ctx = mr_fast_create(fast_entry, (void *)(intptr_t)100000, MR_STACK_SMALL);
    CHECK(fast_ctx != NULL);
    for (long i = 0; i < 100000; i++) mr_fast_switch(&fast_ctx->caller_sp, fast_ctx->sp);
    CHECK(fast_val == 100000);
    int resumes = 0;
    while (!fast_ctx->done && resumes < 1000) { mr_fast_switch(&fast_ctx->caller_sp, fast_ctx->sp); resumes++; }
    CHECK(fast_ctx->done);
    CHECK(fast_result == fast_expected(100, 0));
    printf("fast-path: pingpong 100000 nilai OK, nested100 hasil=%ld done OK\n", fast_result);
    mr_fast_destroy(fast_ctx);
    /* stack dinamis di fast-path: commit awal 16KiB, rekursi ~512KiB tumbuh */
    fast_ctx = mr_fast_create(fast_deep_entry, NULL, MR_STACK_TINY);
    CHECK(fast_ctx != NULL);
    size_t c0 = mr_fast_stack_committed(fast_ctx);
    mr_fast_switch(&fast_ctx->caller_sp, fast_ctx->sp);   /* sampai yield di dasar */
    size_t c_deep = mr_fast_stack_committed(fast_ctx);
    mr_fast_switch(&fast_ctx->caller_sp, fast_ctx->sp);   /* selesai -> done */
    CHECK(fast_ctx->done);
    printf("fast-path stack dinamis: commit awal=%zuKiB tumbuh=%zuKiB\n", c0/1024, c_deep/1024);
    CHECK(c0 == 16*1024 && c_deep >= 512*1024);
    mr_fast_destroy(fast_ctx);
    fast_ctx = NULL;
}
#endif
/* FP callee-saved hidup melewati yield: di aarch64 d8-d15 wajib disimpan
 * switch (AAPCS64), fiber lain yang menimpa d8-d15 tidak boleh merusak. */
static void *fp_fn(void *arg) {
    double base = (double)(intptr_t)arg;
    double a0=base+0.5,a1=base+1.5,a2=base+2.5,a3=base+3.5;
    double a4=base+4.5,a5=base+5.5,a6=base+6.5,a7=base+7.5;
    double a8=base+8.5,a9=base+9.5,a10=base+10.5,a11=base+11.5;
    for (int i = 0; i < 3; i++) mr_yield(NULL);
    double s = a0+a1+a2+a3+a4+a5+a6+a7+a8+a9+a10+a11;
    return (void *)(intptr_t)(s * 2);   /* base=100 -> 2*(1200+72)=2544 */
}
#if defined(__aarch64__)
static const double fp_vals[8] = {1,2,4,8,16,32,64,128};
static const double fp_clob[8] = {1000,2000,4000,8000,16000,32000,64000,128000};
static void *fp_asm_fn(void *arg) {
    const double *vals = (const double *)arg;
    double sum;
    __asm__ volatile(
        "ldp d8,d9,[%1]\n\tldp d10,d11,[%1,#16]\n\t"
        "ldp d12,d13,[%1,#32]\n\tldp d14,d15,[%1,#48]\n\t"
        "mov x0,xzr\n\tbl mr_yield\n\t"
        "fadd d0,d8,d9\n\tfadd d0,d0,d10\n\tfadd d0,d0,d11\n\t"
        "fadd d0,d0,d12\n\tfadd d0,d0,d13\n\tfadd d0,d0,d14\n\t"
        "fadd d0,d0,d15\n\tfmov %d0,d0\n\t"
        : "=&w"(sum) : "r"(vals)
        : "x0","x1","x2","x3","x4","x5","x6","x7","x8","x9","x10","x11",
          "x12","x13","x14","x15","x16","x17","x18","x30",
          "d0","d1","d2","d3","d4","d5","d6","d7",
          "d16","d17","d18","d19","d20","d21","d22","d23",
          "d24","d25","d26","d27","d28","d29","d30","d31",
          "memory","cc");
    return (void *)(intptr_t)sum;
}
#endif
static void test_fp(void) {
    mr_fiber *a = mr_fiber_create(fp_fn, (void *)(intptr_t)100, MR_STACK_SMALL);
    mr_fiber *b = mr_fiber_create(fp_fn, (void *)(intptr_t)1000, MR_STACK_SMALL);
    void *va = NULL, *vb = NULL;
    for (int i = 0; i < 10; i++) {
        if (mr_resume(a, NULL, &va) == MR_DONE) break;
        mr_resume(b, NULL, &vb);
    }
    while (mr_resume(b, NULL, &vb) != MR_DONE) {}
    printf("fp callee-saved: a=%ld b=%ld\n", (long)(intptr_t)va, (long)(intptr_t)vb);
    CHECK((intptr_t)va == 2544 && (intptr_t)vb == 24144);
    mr_fiber_destroy(a); mr_fiber_destroy(b);
#if defined(__aarch64__)
    mr_fiber *x = mr_fiber_create(fp_asm_fn, (void *)fp_vals, MR_STACK_SMALL);
    mr_fiber *y = mr_fiber_create(fp_asm_fn, (void *)fp_clob, MR_STACK_SMALL);
    void *vx = NULL, *vy = NULL;
    mr_resume(x, NULL, &vx);            /* x set d8-d15=1..128 lalu yield */
    mr_resume(y, NULL, &vy);            /* y timpa d8-d15=1000..128000, yield */
    CHECK(mr_resume(x, NULL, &vx) == MR_DONE);
    CHECK(mr_resume(y, NULL, &vy) == MR_DONE);
    printf("fp asm d8-d15: x=%ld y=%ld\n", (long)(intptr_t)vx, (long)(intptr_t)vy);
    CHECK((intptr_t)vx == 255 && (intptr_t)vy == 255000);
    mr_fiber_destroy(x); mr_fiber_destroy(y);
#endif
}
int main(void) {
    printf("backend=%s overhead/fiber=%zu B\n", mr_backend(), mr_fiber_overhead_bytes());
    test_fp();
#ifdef MR_FAST_AVAILABLE
    test_fast();
#endif
    test_stackful();
    test_dynamic_stack();
    test_scheduler();
    test_10k();
    test_guard();
    printf("ALL TESTS PASS\n");
    return 0;
}
