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
void      mr_fiber_destroy(mr_fiber *f);            /* hanya bila done/belum jalan */
/* resume: kirim send, terima *recv nilai yield/return. MR_OK=yield, MR_DONE=selesai */
int       mr_resume(mr_fiber *f, void *send, void **recv);
/* dari dalam fiber: serahkan nilai, terima nilai resume berikutnya */
void     *mr_yield(void *value);
mr_fiber *mr_self(void);                            /* NULL di luar fiber */
int       mr_fiber_done(mr_fiber *f);
void     *mr_fiber_result(mr_fiber *f);
size_t    mr_fiber_stack_used(mr_fiber *f);         /* watermark kasar */
/* stack DINAMIS: reservasi virtual besar, commit awal kecil, tumbuh saat
 * rekursi dalam menyentuh halaman baru (SIGSEGV handler mprotect),
 * menyusut saat yield dangkal/idle. stack_size di create = commit awal. */
size_t    mr_fiber_stack_committed(mr_fiber *f);    /* byte ter-commit saat ini */
size_t    mr_fiber_stack_reserved(mr_fiber *f);     /* batas tumbuh (reservasi) */

/* ---- scheduler M:N work-stealing ---- */
mr_sched *mr_sched_create(int workers);             /* 0 = jumlah CPU */
void      mr_sched_destroy(mr_sched *s);
mr_fiber *mr_go(mr_sched *s, mr_fn fn, void *arg, size_t stack_size);
int       mr_sched_run(mr_sched *s);                /* blokir sampai semua fiber selesai */
void      mr_sleep_ms(int ms);                      /* di dalam fiber scheduler */
int       mr_join(mr_fiber *f, void **result);      /* di dalam fiber / main sesudah run */
int       mr_cancel(mr_fiber *f);                   /* kooperatif: yield/sleep/chan -> MR_CANCELLED */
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
