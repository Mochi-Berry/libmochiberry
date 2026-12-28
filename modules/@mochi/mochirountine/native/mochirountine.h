/* MochiRountine - stackful fiber runtime (C99 API, POSIX impl).
 * Yield bebas dari nested call mana pun: fiber punya stack sendiri.
 * Hybrid: mochi_modules JS package + shared lib libMochiRountine.so. */
#ifndef MOCHIROUNTINE_H
#define MOCHIROUNTINE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct mr_fiber mr_fiber;
typedef struct mr_chan mr_chan;
typedef struct mr_sched mr_sched;
typedef void *(*mr_fn)(void *arg);

enum { MR_OK = 0, MR_DONE = 1, MR_CANCELLED = -2, MR_ERR = -1 };
enum { MR_STACK_TINY = 16 * 1024, MR_STACK_SMALL = 32 * 1024,
       MR_STACK_MED = 64 * 1024, MR_STACK_LARGE = 256 * 1024 };

/* ---- fiber inti (manual resume/yield, tanpa scheduler) ---- */
mr_fiber *mr_fiber_create(mr_fn fn, void *arg, size_t stack_size);
void      mr_fiber_destroy(mr_fiber *f);            /* done/belum jalan; selain itu no-op (guard) */
/* resume: kirim send, terima *recv nilai yield/return. MR_OK=yield, MR_DONE=selesai */
int       mr_resume(mr_fiber *f, void *send, void **recv);
/* dari dalam fiber: serahkan nilai, terima nilai resume berikutnya */
void     *mr_yield(void *value);
mr_fiber *mr_self(void);                            /* NULL di luar fiber */
int       mr_fiber_done(mr_fiber *f);
void     *mr_fiber_result(mr_fiber *f);
size_t    mr_fiber_stack_used(mr_fiber *f);         /* watermark kasar */
/* stack DINAMIS: reservasi virtual besar RW + guard page, tumbuh via
 * demand paging kernel saat rekursi dalam (RSS hanya halaman disentuh),
 * menyusut via madvise saat yield dangkal/idle. committed = watermark.
 * stack_size di create = commit awal (kelas pool). */
size_t    mr_fiber_stack_committed(mr_fiber *f);    /* byte ter-commit saat ini */
size_t    mr_fiber_stack_reserved(mr_fiber *f);     /* batas tumbuh (reservasi) */

/* ---- fast-path naked (x86_64 GNU saja, opsional) ----
 * Switch inline di caller: tanpa call/PLT/TLS/scheduler, yang disimpan
 * hanya rsp + continuation + rbp. Callee-saved lain (rbx,r12-r15)
 * dinyatakan clobber ke compiler, jadi nilai live di-spill compiler ke
 * stack sendiri sebelum asm: aman dari sisi C, bayar hanya bila live.
 * Terukur VM EPYC (core ~2,85GHz): pingpong panas 1,1-1,6 ns/switch
 * (<3ns), 64 fiber round-robin ~5,3 ns, API penuh mr_resume/mr_yield
 * ~12,7 ns. Angka pingpong = best case (L1 panas, branch predictor
 * hafal target); beban nyata lebih lambat.
 * Syarat pakai:
 *  - pola slot: caller mr_fast_switch(&ctx->caller_sp, ctx->sp);
 *    fiber  mr_fast_switch(&ctx->sp, ctx->caller_sp);
 *  - entry boleh return: sesudah itu done=1 dan switch terakhir balik
 *    ke caller_sp; jangan resume lagi sesudah done.
 *  - stack tetap DINAMIS (reservasi+commit awal, tumbuh via handler),
 *    tapi fast-path tidak cek shrink: menyusut saat destroy/pool.
 *  - panggil mr_fast_prepare() di thread yang menjalankan fiber
 *    (altstack untuk handler tumbuh). mr_fast_create memanggilnya di
 *    thread pembuat.
 *  - jangan campur dengan scheduler/mr_yield di fiber yang sama.
 * Arch lain: MR_FAST_AVAILABLE tidak terdefinisi, pakai API penuh. */
#if defined(__x86_64__) && defined(__GNUC__) && !defined(MR_USE_UCONTEXT)
#define MR_FAST_AVAILABLE 1
typedef struct mr_fast {
    void *sp;          /* sp fiber saat suspended */
    void *caller_sp;   /* slot sp caller (diisi tiap switch masuk) */
    void (*entry)(void *arg);
    void *arg;
    int done;
    void *stk;         /* internal: stack dinamis */
    int started;       /* internal: entry sudah jalan (guard destroy) */
} mr_fast;
mr_fast *mr_fast_create(void (*entry)(void *arg), void *arg, size_t stack_size);
void     mr_fast_destroy(mr_fast *c);   /* hanya bila done/belum jalan */
void     mr_fast_prepare(void);         /* altstack thread ini */
size_t   mr_fast_stack_committed(mr_fast *c);
static inline void mr_fast_switch(void **my_sp, void *peer_sp) {
    register void **my_r __asm__("rdi") = my_sp;
    register void *peer_r __asm__("rsi") = peer_sp;
    /* frame di rsp-144..rsp-128: di BAWAH red zone 128B, supaya local
     * red-zone compiler (leaf function) tidak tertimpa slot switch. */
    __asm__ volatile(
        "lea -144(%%rsp),%%rsp\n\t"
        "mov %%rbp,0(%%rsp)\n\t"
        "lea 1f(%%rip),%%rax\n\tmov %%rax,8(%%rsp)\n\t"
        "mov %%rsp,(%%rdi)\n\tmov %%rsi,%%rsp\n\t"
        "mov 0(%%rsp),%%rbp\n\tmov 8(%%rsp),%%rax\n\t"
        "lea 144(%%rsp),%%rsp\n\tjmp *%%rax\n\t"
        "1:\n\t"
        : "+r"(my_r), "+r"(peer_r)
        : : "memory", "cc", "rax", "rcx", "rdx", "r8", "r9", "r10", "r11",
            "rbx", "r12", "r13", "r14", "r15",
            "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
            "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
}
#endif

/* ---- scheduler M:N work-stealing ----
 * Fiber boleh migrasi antar worker thread. Konsekuensi: variabel
 * __thread milik user (termasuk errno) TIDAK ikut fiber; di aarch64
 * alamat TLS bahkan bisa ter-cache compiler melewati yield. Jangan
 * pegang alamat/nilai __thread melewati yield/block di fiber scheduler.
 * TLS internal library sudah diamankan accessor noinline. */
mr_sched *mr_sched_create(int workers);             /* 0 = jumlah CPU */
void      mr_sched_destroy(mr_sched *s);
mr_fiber *mr_go(mr_sched *s, mr_fn fn, void *arg, size_t stack_size);
int       mr_sched_run(mr_sched *s);                /* blokir sampai semua fiber selesai */
void      mr_sleep_ms(int ms);                      /* di dalam fiber scheduler */
int       mr_join(mr_fiber *f, void **result);      /* di dalam fiber / main sesudah run */
int       mr_cancel(mr_fiber *f);                   /* kooperatif + membangunkan blocked (sleep/chan/join) -> MR_CANCELLED */
int       mr_cancelled(void);
uint64_t  mr_switch_count(mr_sched *s);
int       mr_worker_id(void);                 /* worker saat ini, -1 di luar scheduler */

/* ---- channel / mailbox ---- */
mr_chan *mr_chan_create(size_t capacity);           /* 0 = rendezvous */
void     mr_chan_destroy(mr_chan *c);
int      mr_chan_send(mr_chan *c, void *value);     /* blokir fiber bila penuh */
int      mr_chan_recv(mr_chan *c, void **value);    /* blokir fiber bila kosong */
int      mr_chan_try_send(mr_chan *c, void *value); /* MR_ERR bila penuh */
int      mr_chan_try_recv(mr_chan *c, void **value);
void     mr_chan_close(mr_chan *c);

/* ---- info ---- */
#define MR_ABI_VERSION 1u   /* semi-permanen: naik hanya bila ABI berubah, tidak diam-diam */
unsigned    mr_abi_version(void);
const char *mr_backend(void);                       /* "asm-x86_64" / "asm-aarch64" / "ucontext" */
size_t      mr_fiber_overhead_bytes(void);          /* struct per fiber (di luar stack) */
void        mr_pool_stats(size_t *pooled, size_t *pooled_bytes);

#ifdef __cplusplus
}
#endif
#endif
