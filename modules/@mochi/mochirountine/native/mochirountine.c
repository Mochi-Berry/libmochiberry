/* MochiRountine impl: stackful fiber, stack pool+guard, M:N work-stealing.
 * STATEFUL/STACKFUL PENUH: tiap rountine punya stack utuh sendiri.
 * Bukan stackless generator/async state machine: local, call frame, nested
 * call hidup apa adanya di stack; yield dari kedalaman berapa pun;
 * resume persis di titik yield, termasuk sesudah migrasi thread. */
#define _GNU_SOURCE
#include "mochirountine.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#if defined(MR_USE_UCONTEXT) || (!defined(__x86_64__) && !defined(__aarch64__))
#define MR_UCONTEXT 1
#include <ucontext.h>
#endif

/* ---------- context switch ---------- */
#if defined(MR_UCONTEXT)
const char *mr_backend(void) { return "ucontext"; }
#elif defined(__x86_64__)
const char *mr_backend(void) { return "asm-x86_64"; }
/* simpan callee-saved + rsp; frame fiber tetap utuh di stack-nya */
__asm__(
".text\n.globl mr_ctx_switch\n.type mr_ctx_switch,@function\n"
"mr_ctx_switch:\n"
" push %rbx\n push %rbp\n push %r12\n push %r13\n push %r14\n push %r15\n"
" mov %rsp,(%rdi)\n mov %rsi,%rsp\n"
" pop %r15\n pop %r14\n pop %r13\n pop %r12\n pop %rbp\n pop %rbx\n ret\n"
".size mr_ctx_switch,.-mr_ctx_switch\n");
extern void mr_ctx_switch(void **old_sp, void *new_sp);
#elif defined(__aarch64__)
const char *mr_backend(void) { return "asm-aarch64"; }
__asm__(
".text\n.globl mr_ctx_switch\n.type mr_ctx_switch,%function\n"
"mr_ctx_switch:\n"
" stp x19,x20,[sp,#-96]!\n stp x21,x22,[sp,#16]\n stp x23,x24,[sp,#32]\n"
" stp x25,x26,[sp,#48]\n stp x27,x28,[sp,#64]\n stp x29,x30,[sp,#80]\n"
" mov x2,sp\n str x2,[x0]\n mov sp,x1\n"
" ldp x29,x30,[sp,#80]\n ldp x27,x28,[sp,#64]\n ldp x25,x26,[sp,#48]\n"
" ldp x23,x24,[sp,#32]\n ldp x21,x22,[sp,#16]\n ldp x19,x20,[sp],#96\n ret\n"
".size mr_ctx_switch,.-mr_ctx_switch\n");
extern void mr_ctx_switch(void **old_sp, void *new_sp);
#endif

/* ---------- fiber ---------- */
enum { FS_NEW, FS_READY, FS_RUNNING, FS_BLOCKED, FS_DONE };
enum { DEF_NONE, DEF_READY, DEF_TIMER, DEF_SEND_WAIT, DEF_RECV_WAIT, DEF_JOIN_WAIT };
struct mr_fiber {
    mr_fn fn; void *arg; void *result;
    char *stack; size_t stack_size; /* stack = awal area usable (sesudah guard) */
    void *sp;
#ifdef MR_UCONTEXT
    ucontext_t uc;
#endif
    int state, started, cancelled;
    void *send_val, *yield_val;
    mr_sched *sched;
    mr_fiber *qnext;          /* antrian ready/wait/timer */
    mr_fiber *join_waiters;
    long wake_ms;
    int block_result;
    void **chan_slot;         /* rendezvous ack */
    int deferred; void *deferred_ptr; /* aksi worker SESUDAH switch-out (anti race resume ganda) */
};
struct mr_chan {
    size_t cap, head, count;
    void **buf;
    int closed, ack_pending;
    mr_fiber *send_wait, *recv_wait;
    pthread_mutex_t mu;
};
static __thread mr_fiber *tls_self;
#ifndef MR_UCONTEXT
static __thread void *tls_worker_sp;
#endif
#ifdef MR_UCONTEXT
static __thread ucontext_t tls_worker_uc;
#endif
mr_fiber *mr_self(void) { return tls_self; }
unsigned mr_abi_version(void) { return MR_ABI_VERSION; }
size_t mr_fiber_overhead_bytes(void) { return sizeof(mr_fiber); }
int mr_fiber_done(mr_fiber *f) { return f && f->state == FS_DONE; }
void *mr_fiber_result(mr_fiber *f) { return f ? f->result : NULL; }
int mr_cancelled(void) { return tls_self && tls_self->cancelled; }
size_t mr_fiber_stack_used(mr_fiber *f) {
    if (!f || !f->stack) return 0;
    const unsigned char *p = (const unsigned char *)f->stack;
    size_t i = 0; while (i < f->stack_size && p[i] == 0) i++; /* halaman belum disentuh = nol */
    return f->stack_size - i;
}

/* stack pool per kelas ukuran: mmap sekali, pakai ulang; guard page PROT_NONE */
#define MR_POOL_CLASSES 4
static const size_t pool_sizes[MR_POOL_CLASSES] = {16<<10, 32<<10, 64<<10, 256<<10};
static char *pool_head[MR_POOL_CLASSES];
static pthread_mutex_t pool_mu = PTHREAD_MUTEX_INITIALIZER;
static size_t pool_count, pool_bytes;
static size_t class_of(size_t n) {
    for (int i = 0; i < MR_POOL_CLASSES; i++) if (n <= pool_sizes[i]) return (size_t)i;
    return MR_POOL_CLASSES - 1;
}
static char *stack_acquire(size_t n, size_t *out_size) {
    size_t c = class_of(n); *out_size = pool_sizes[c];
    pthread_mutex_lock(&pool_mu);
    char *s = pool_head[c];
    if (s) { pool_head[c] = *(char **)s; pool_count--; pool_bytes -= pool_sizes[c]; }
    pthread_mutex_unlock(&pool_mu);
    if (s) return s;
    long page = sysconf(_SC_PAGESIZE);
    char *base = mmap(NULL, pool_sizes[c] + (size_t)page, PROT_READ|PROT_WRITE,
                      MAP_PRIVATE|MAP_ANONYMOUS|MAP_STACK, -1, 0);
    if (base == MAP_FAILED) return NULL;
    mprotect(base, (size_t)page, PROT_NONE);          /* guard: overflow = SIGSEGV jelas */
    return base + page;
}
static void stack_release(char *s, size_t n) {
    size_t c = class_of(n);
    madvise(s, pool_sizes[c], MADV_DONTNEED); /* kembalikan RSS, stack pool tetap virtual */
    pthread_mutex_lock(&pool_mu);
    *(char **)s = pool_head[c]; pool_head[c] = s; pool_count++; pool_bytes += pool_sizes[c];
    pthread_mutex_unlock(&pool_mu);
}
void mr_pool_stats(size_t *pooled, size_t *bytes) {
    pthread_mutex_lock(&pool_mu);
    if (pooled) *pooled = pool_count;
    if (bytes) *bytes = pool_bytes;
    pthread_mutex_unlock(&pool_mu);
}

static void fiber_trampoline(void);
mr_fiber *mr_fiber_create(mr_fn fn, void *arg, size_t stack_size) {
    mr_fiber *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->fn = fn; f->arg = arg; f->state = FS_NEW;
    f->stack = stack_acquire(stack_size ? stack_size : MR_STACK_SMALL, &f->stack_size);
    if (!f->stack) { free(f); return NULL; }
    /* stack demand-paged: tidak di-memset, RSS hanya halaman yang dipakai */
#ifdef MR_UCONTEXT
    getcontext(&f->uc);
    f->uc.uc_stack.ss_sp = f->stack; f->uc.uc_stack.ss_size = f->stack_size;
    f->uc.uc_link = NULL;
    makecontext(&f->uc, fiber_trampoline, 0);
#elif defined(__x86_64__)
    uintptr_t top = ((uintptr_t)(f->stack + f->stack_size)) & ~(uintptr_t)15;
    uintptr_t *sp = (uintptr_t *)top;
    *--sp = 0;                 /* pad: rsp%16==8 saat masuk trampoline (ABI) */
    *--sp = (uintptr_t)fiber_trampoline;
    *--sp = 0;                 /* rbx */
    *--sp = 0;                 /* rbp */
    *--sp = (uintptr_t)f;      /* r12 = fiber */
    *--sp = 0; *--sp = 0; *--sp = 0;  /* r13 r14 r15 */
    f->sp = sp;
#elif defined(__aarch64__)
    uintptr_t top = ((uintptr_t)(f->stack + f->stack_size)) & ~(uintptr_t)15;
    uintptr_t *sp = (uintptr_t *)(top - 96);
    memset(sp, 0, 96);
    sp[0] = (uintptr_t)f;                 /* x19 = fiber */
    sp[11] = (uintptr_t)fiber_trampoline; /* x30 */
    f->sp = sp;
#endif
    return f;
}
void mr_fiber_destroy(mr_fiber *f) {
    if (!f) return;
    if (f->stack) stack_release(f->stack, f->stack_size);
    free(f);
}
static void switch_to_fiber(mr_fiber *f) {
    tls_self = f; f->state = FS_RUNNING;
#ifdef MR_UCONTEXT
    swapcontext(&tls_worker_uc, &f->uc);
#else
    mr_ctx_switch(&tls_worker_sp, f->sp);
#endif
    tls_self = NULL;
}
static void switch_to_worker(mr_fiber *f) {
#ifdef MR_UCONTEXT
    swapcontext(&f->uc, &tls_worker_uc);
#else
    mr_ctx_switch(&f->sp, tls_worker_sp);
#endif
}
static void fiber_trampoline(void) {
#if !defined(MR_UCONTEXT) && defined(__x86_64__)
    register mr_fiber *f __asm__("r12");
#elif !defined(MR_UCONTEXT) && defined(__aarch64__)
    register mr_fiber *f __asm__("x19");
#else
    mr_fiber *f = tls_self;
#endif
    f->started = 1;
    f->result = f->fn(f->arg);   /* seluruh call tree hidup di stack fiber ini */
    f->state = FS_DONE;
    switch_to_worker(f);
    abort();                     /* fiber done tidak pernah di-resume */
}
int mr_resume(mr_fiber *f, void *send, void **recv) {
    if (!f || f->state == FS_DONE) return MR_DONE;
    if (f->sched) return MR_ERR; /* fiber scheduler hanya jalan via scheduler */
    f->send_val = send;
    switch_to_fiber(f);
    if (recv) *recv = (f->state == FS_DONE) ? f->result : f->yield_val;
    return (f->state == FS_DONE) ? MR_DONE : MR_OK;
}
void *mr_yield(void *value); /* fwd: definisi sesudah scheduler (perlu requeue) */

/* ---------- scheduler M:N work-stealing ---------- */
typedef struct { mr_fiber *head, *tail; pthread_mutex_t mu; } deque;
struct mr_sched {
    int workers, stopping;
    deque *deques;
    pthread_t *threads;
    pthread_mutex_t mu; pthread_cond_t cond;
    long active;                 /* fiber belum done */
    mr_fiber *timers;
    uint64_t switches; unsigned wake_rr;
};
static __thread mr_sched *tls_sched;
static __thread int tls_worker_id;
static long now_ms(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
static void deque_push(deque *d, mr_fiber *f) {
    pthread_mutex_lock(&d->mu);
    f->qnext = NULL;
    if (d->tail) d->tail->qnext = f; else d->head = f;
    d->tail = f;
    pthread_mutex_unlock(&d->mu);
}
static mr_fiber *deque_pop(deque *d) {           /* pemilik: dari head (FIFO) */
    pthread_mutex_lock(&d->mu);
    mr_fiber *f = d->head;
    if (f) { d->head = f->qnext; if (!d->head) d->tail = NULL; f->qnext = NULL; }
    pthread_mutex_unlock(&d->mu);
    return f;
}
static mr_fiber *deque_steal(deque *d) {         /* pencuri: dari tail */
    pthread_mutex_lock(&d->mu);
    mr_fiber *f = NULL;
    if (d->head) {
        if (d->head == d->tail) { f = d->head; d->head = d->tail = NULL; }
        else { mr_fiber *p = d->head; while (p->qnext != d->tail) p = p->qnext;
               f = d->tail; d->tail = p; p->qnext = NULL; }
        f->qnext = NULL;
    }
    pthread_mutex_unlock(&d->mu);
    return f;
}
static void sched_wake(mr_sched *s) {
    pthread_mutex_lock(&s->mu); pthread_cond_broadcast(&s->cond); pthread_mutex_unlock(&s->mu);
}
static void sched_enqueue(mr_sched *s, mr_fiber *f) {
    f->state = FS_READY;
    unsigned rr = __sync_fetch_and_add(&s->wake_rr, 1); /* sebar wake: multicontext/migrasi */
    deque_push(&s->deques[rr % (unsigned)s->workers], f);
    sched_wake(s);
}
mr_sched *mr_sched_create(int workers) {
#ifdef MR_UCONTEXT
    workers = 1; /* fallback portabel: pin 1 worker, migrasi ucontext tidak stabil O2 */
#endif
    if (workers <= 0) { long n = sysconf(_SC_NPROCESSORS_ONLN); workers = n > 0 ? (int)n : 1; }
    mr_sched *s = calloc(1, sizeof *s);
    s->workers = workers;
    s->deques = calloc((size_t)workers, sizeof(deque));
    s->threads = calloc((size_t)workers, sizeof(pthread_t));
    for (int i = 0; i < workers; i++) pthread_mutex_init(&s->deques[i].mu, NULL);
    pthread_mutex_init(&s->mu, NULL); pthread_cond_init(&s->cond, NULL);
    return s;
}
void mr_sched_destroy(mr_sched *s) {
    if (!s) return;
    for (int i = 0; i < s->workers; i++) pthread_mutex_destroy(&s->deques[i].mu);
    free(s->deques); free(s->threads); free(s);
}
mr_fiber *mr_go(mr_sched *s, mr_fn fn, void *arg, size_t stack_size) {
    mr_fiber *f = mr_fiber_create(fn, arg, stack_size);
    if (!f) return NULL;
    f->sched = s;
    pthread_mutex_lock(&s->mu); s->active++; pthread_mutex_unlock(&s->mu);
    sched_enqueue(s, f);
    return f;
}
uint64_t mr_switch_count(mr_sched *s) { return s ? s->switches : 0; }
int mr_worker_id(void) { return tls_sched ? tls_worker_id : -1; }
int mr_cancel(mr_fiber *f) {
    if (!f || f->state == FS_DONE) return MR_ERR;
    f->cancelled = 1;
    return MR_OK;
}
static void fiber_finish(mr_sched *s, mr_fiber *f) {
    pthread_mutex_lock(&s->mu);
    s->active--;
    mr_fiber *w = f->join_waiters; f->join_waiters = NULL;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);
    while (w) { mr_fiber *n = w->qnext; w->block_result = MR_OK; sched_enqueue(s, w); w = n; }
}
static void *worker_main(void *arg) {
    mr_sched *s = tls_sched; int id = tls_worker_id; (void)arg;
    for (;;) {
        /* bangunkan timer jatuh tempo */
        pthread_mutex_lock(&s->mu);
        long t = now_ms(); mr_fiber **pp = &s->timers; mr_fiber *due = NULL;
        while (*pp) { if ((*pp)->wake_ms <= t) { mr_fiber *f = *pp; *pp = f->qnext; f->qnext = due; due = f; }
                      else pp = &(*pp)->qnext; }
        long done = (s->active == 0);
        pthread_mutex_unlock(&s->mu);
        while (due) { mr_fiber *n = due->qnext; due->block_result = due->cancelled ? MR_CANCELLED : MR_OK;
                      sched_enqueue(s, due); due = n; }
        if (done) break;
        mr_fiber *f = deque_pop(&s->deques[id]);
        if (!f && s->active > 0) { /* jeda steal: beri pemilik deque kesempatan, migrasi nyata */
            struct timespec ts = {0, 200000}; nanosleep(&ts, NULL);
            f = deque_pop(&s->deques[id]);
        }
        if (!f) for (int i = 0; i < s->workers && !f; i++)
                    if (i != id) f = deque_steal(&s->deques[i]);   /* migrasi thread di sini */
        if (!f) {
            pthread_mutex_lock(&s->mu);
            if (s->active > 0) {
                struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_nsec += 1000000L; if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
                pthread_cond_timedwait(&s->cond, &s->mu, &ts);
            }
            pthread_mutex_unlock(&s->mu);
            continue;
        }
        s->switches++;
        switch_to_fiber(f);
        int was_done = (f->state == FS_DONE); /* tangkap sebelum enqueue: worker lain bisa finish duluan */
        int def = f->deferred; void *defp = f->deferred_ptr;
        f->deferred = DEF_NONE; f->deferred_ptr = NULL; /* bersihkan SEBELUM enqueue: worker lain bisa resume */
        if (def == DEF_READY) { /* yield: lempar ke worker berikutnya, migrasi/multicontext nyata */
            f->state = FS_READY;
            deque_push(&s->deques[(id + 1) % s->workers], f);
            sched_wake(s);
        }
        else if (def == DEF_TIMER) {
            pthread_mutex_lock(&s->mu); f->qnext = s->timers; s->timers = f;
            pthread_mutex_unlock(&s->mu); sched_wake(s);
        } else if (def == DEF_SEND_WAIT || def == DEF_RECV_WAIT) {
            mr_chan *c = defp;
            pthread_mutex_lock(&c->mu);
            if (def == DEF_RECV_WAIT && c->count > 0) {
                pthread_mutex_unlock(&c->mu); sched_enqueue(s, f); /* nilai datang sebelum wait terdaftar */
            } else if (def == DEF_SEND_WAIT && !f->chan_slot && c->count < (c->cap ? c->cap : 1)) {
                pthread_mutex_unlock(&c->mu); sched_enqueue(s, f); /* ruang bebas sebelum wait terdaftar */
            } else if (def == DEF_SEND_WAIT && c->ack_pending) {
                c->ack_pending = 0;
                if (f->chan_slot) { *(int *)f->chan_slot = 1; f->chan_slot = NULL; }
                pthread_mutex_unlock(&c->mu);
                sched_enqueue(s, f);
            } else {
                mr_fiber **list = def == DEF_SEND_WAIT ? &c->send_wait : &c->recv_wait;
                f->qnext = *list; *list = f;
                pthread_mutex_unlock(&c->mu);
            }
        } else if (def == DEF_JOIN_WAIT) {
            mr_fiber *t = defp;
            if (t->state == FS_DONE) sched_enqueue(s, f);
            else { pthread_mutex_lock(&s->mu); f->qnext = t->join_waiters; t->join_waiters = f;
                   pthread_mutex_unlock(&s->mu); }
        }
        if (was_done) fiber_finish(s, f);
        /* READY sudah di-enqueue oleh yield; BLOCKED menunggu wake */
    }
    return NULL;
}
typedef struct { mr_sched *s; int id; } worker_arg;
static void *worker_entry(void *p) {
    worker_arg *a = p; tls_sched = a->s; tls_worker_id = a->id;
    return worker_main(NULL);
}
int mr_sched_run(mr_sched *s) {
    worker_arg *args = calloc((size_t)s->workers, sizeof(worker_arg));
    for (int i = 0; i < s->workers; i++) {
        args[i].s = s; args[i].id = i;
        pthread_create(&s->threads[i], NULL, worker_entry, &args[i]);
    }
    for (int i = 0; i < s->workers; i++) pthread_join(s->threads[i], NULL);
    free(args);
    return MR_OK;
}
void *mr_yield(void *value) {
    mr_fiber *f = tls_self;
    if (!f) return NULL;
    f->yield_val = value;
    if (f->sched) { f->state = FS_READY; f->deferred = DEF_READY; } /* enqueue sesudah switch-out */
    switch_to_worker(f);
    return f->send_val;
}
void mr_sleep_ms(int ms) {
    mr_fiber *f = tls_self;
    if (!f || !f->sched) { struct timespec ts = { ms/1000, (ms%1000)*1000000L }; nanosleep(&ts, NULL); return; }
    f->wake_ms = now_ms() + ms; f->state = FS_BLOCKED; f->deferred = DEF_TIMER;
    switch_to_worker(f);
}
int mr_join(mr_fiber *f, void **result) {
    if (!f) return MR_ERR;
    if (f->state != FS_DONE && tls_self && tls_self->sched) {
        mr_fiber *me = tls_self; me->state = FS_BLOCKED;
        me->deferred = DEF_JOIN_WAIT; me->deferred_ptr = f;
        switch_to_worker(me);
    }
    if (result) *result = f->result;
    return f->state == FS_DONE ? MR_OK : MR_ERR;
}

/* ---------- channel ---------- */
mr_chan *mr_chan_create(size_t cap) {
    mr_chan *c = calloc(1, sizeof *c);
    c->cap = cap; c->buf = calloc(cap ? cap : 1, sizeof(void *));
    pthread_mutex_init(&c->mu, NULL);
    return c;
}
void mr_chan_destroy(mr_chan *c) { if (c) { free(c->buf); free(c); } }
void mr_chan_close(mr_chan *c) {
    pthread_mutex_lock(&c->mu); c->closed = 1;
    mr_fiber *w = c->recv_wait; c->recv_wait = NULL;
    pthread_mutex_unlock(&c->mu);
    while (w) { mr_fiber *n = w->qnext; w->block_result = MR_DONE; sched_enqueue(w->sched, w); w = n; }
}
static void chan_wake_one(mr_fiber **list) {
    if (!*list) return;
    mr_fiber *w = *list; *list = w->qnext; w->qnext = NULL;
    w->block_result = MR_OK;
    if (w->chan_slot) { *(int *)w->chan_slot = 1; w->chan_slot = NULL; }
    if (w->sched) sched_enqueue(w->sched, w);
}
int mr_chan_try_send(mr_chan *c, void *v) {
    pthread_mutex_lock(&c->mu);
    if (c->closed || c->count >= (c->cap ? c->cap : 1)) { pthread_mutex_unlock(&c->mu); return MR_ERR; }
    c->buf[(c->head + c->count) % (c->cap ? c->cap : 1)] = v; c->count++;
    chan_wake_one(&c->recv_wait);
    pthread_mutex_unlock(&c->mu);
    return MR_OK;
}
int mr_chan_try_recv(mr_chan *c, void **v) {
    pthread_mutex_lock(&c->mu);
    if (!c->count) { pthread_mutex_unlock(&c->mu); return c->closed ? MR_DONE : MR_ERR; }
    *v = c->buf[c->head]; c->head = (c->head + 1) % (c->cap ? c->cap : 1); c->count--;
    if (c->cap == 0 && !c->send_wait) c->ack_pending = 1;
    chan_wake_one(&c->send_wait);
    pthread_mutex_unlock(&c->mu);
    return MR_OK;
}
int mr_chan_send(mr_chan *c, void *v) {
    for (;;) {
        if (mr_cancelled()) return MR_CANCELLED;
        if (mr_chan_try_send(c, v) == MR_OK) {
            if (c->cap == 0 && tls_self && tls_self->sched) {
                /* rendezvous: tunggu diambil (ack dari receiver) */
                int ack = 0;
                mr_fiber *me = tls_self; me->state = FS_BLOCKED; me->chan_slot = (void **)&ack;
                me->deferred = DEF_SEND_WAIT; me->deferred_ptr = c;
                switch_to_worker(me);
                if (!ack) continue; /* dibangunkan bukan ack: nilai belum diambil, coba lagi */
                if (me->cancelled) return MR_CANCELLED;
            }
            return MR_OK;
        }
        if (!tls_self || !tls_self->sched) return MR_ERR;
        mr_fiber *me = tls_self; me->state = FS_BLOCKED;
        me->deferred = DEF_SEND_WAIT; me->deferred_ptr = c;
        switch_to_worker(me);
        /* dibangunkan: coba kirim lagi */
    }
}
int mr_chan_recv(mr_chan *c, void **v) {
    for (;;) {
        if (mr_cancelled()) return MR_CANCELLED;
        int r = mr_chan_try_recv(c, v);
        if (r != MR_ERR) return r;
        if (!tls_self || !tls_self->sched) return MR_ERR;
        mr_fiber *me = tls_self; me->state = FS_BLOCKED;
        me->deferred = DEF_RECV_WAIT; me->deferred_ptr = c;
        switch_to_worker(me);
        if (me->block_result == MR_DONE && !c->count) return MR_DONE;
    }
}
