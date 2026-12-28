/* MochiRountine impl: stackful fiber, stack pool+guard, M:N work-stealing.
 * STATEFUL/STACKFUL PENUH: tiap rountine punya stack utuh sendiri.
 * Bukan stackless generator/async state machine: local, call frame, nested
 * call hidup apa adanya di stack; yield dari kedalaman berapa pun;
 * resume persis di titik yield, termasuk sesudah migrasi thread. */
#define _GNU_SOURCE
#include "mochirountine.h"
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#if defined(MR_USE_UCONTEXT) || (!defined(__x86_64__) && !defined(__aarch64__) && !(defined(__riscv) && __riscv_xlen == 64))
#define MR_UCONTEXT 1
#include <ucontext.h>
#endif

/* ---------- context switch ----------
 * Portable assembly ala .mbcd (mochijitty/docs/MBCD-FORMAT.md): .mbcd bukan
 * bahasa assembly portabel, isinya kode mesin PIC per-arch yang ditag arch
 * (1 x86_64, 2 aarch64, 3 riscv64, 4 arm) dan loader menolak mismatch.
 * Pola yang sama dipakai di sini: satu API C portabel, backend asm kecil
 * per-arch dipilih saat compile, fallback ucontext untuk arch lain.
 * Switch TIDAK bisa satu assembly untuk semua arch: register callee-saved
 * dan ABI tiap arch beda, jadi snippet per-arch adalah bentuk portabelnya.
 *
 * Optimasi under-10ns (versi-berry31), akar 26,8ns lama dari objdump:
 *  1. __tls_get_addr dipanggil 2x per mr_yield (TLS global-dynamic di .so)
 *     -> tls_model initial-exec, akses TLS jadi offset fs langsung.
 *  2. call mr_ctx_switch@plt per switch -> inline asm di jalur yield/resume.
 *  3. push/pop berantai dependensi rsp -> lea + store/load offset paralel.
 * Yang disimpan hanya callee-saved wajib SysV: rbx,rbp,r12-r15 + rsp
 * (rip hidup sebagai return address di stack). Caller-saved tidak disimpan:
 * compiler sudah menganggapnya mati melewati call mr_yield/mr_resume. */
#if defined(__GNUC__) && !defined(MR_UCONTEXT)
#define MR_TLS __attribute__((tls_model("initial-exec")))
#else
#define MR_TLS
#endif
#if defined(MR_UCONTEXT)
const char *mr_backend(void) { return "ucontext"; }
#elif defined(__x86_64__)
const char *mr_backend(void) { return "asm-x86_64"; }
__asm__(
".text\n.globl mr_ctx_switch\n.type mr_ctx_switch,@function\n"
"mr_ctx_switch:\n"
" lea -48(%rsp),%rsp\n"
" mov %rbx,0(%rsp)\n mov %rbp,8(%rsp)\n mov %r12,16(%rsp)\n"
" mov %r13,24(%rsp)\n mov %r14,32(%rsp)\n mov %r15,40(%rsp)\n"
" mov %rsp,(%rdi)\n mov %rsi,%rsp\n"
" mov 0(%rsp),%rbx\n mov 8(%rsp),%rbp\n mov 16(%rsp),%r12\n"
" mov 24(%rsp),%r13\n mov 32(%rsp),%r14\n mov 40(%rsp),%r15\n"
" lea 48(%rsp),%rsp\n ret\n"
".size mr_ctx_switch,.-mr_ctx_switch\n");
extern void mr_ctx_switch(void **old_sp, void *new_sp);
/* inline: tanpa call/PLT. Operand dipin rdi/rsi (caller-saved) supaya
 * tidak dialokasikan ke callee-saved yang sedang disimpan. Callee-saved
 * sengaja TIDAK di-clobber: nilainya dipulihkan dari stack konteks ini
 * saat resume, jadi dari sisi compiler register itu utuh melewati asm. */
static inline void mr_switch_inline(void **old_sp, void *new_sp) {
    register void **old_r __asm__("rdi") = old_sp;
    register void *new_r __asm__("rsi") = new_sp;
    /* Frame di rsp-184..rsp-128: slot di dasar frame (offset 0..48),
     * di BAWAH red zone 128B. Versi lama menaruh slot di offset
     * 128..176 = rsp-56..rsp-8, masih di dalam red zone: local leaf
     * function di red zone bisa tertimpa (terbukti di eksperimen
     * fast-path versi-berry32, counter [rsp-8] tertimpa continuation).
     * Slot terakhir = continuation (label 1) supaya switch pertama ke
     * fiber baru bisa lompat ke trampoline, bukan fallthrough. */
    __asm__ volatile(
        "lea -184(%%rsp),%%rsp\n\t"
        "mov %%rbx,0(%%rsp)\n\tmov %%rbp,8(%%rsp)\n\tmov %%r12,16(%%rsp)\n\t"
        "mov %%r13,24(%%rsp)\n\tmov %%r14,32(%%rsp)\n\tmov %%r15,40(%%rsp)\n\t"
        "lea 1f(%%rip),%%rax\n\tmov %%rax,48(%%rsp)\n\t"
        "mov %%rsp,(%%rdi)\n\tmov %%rsi,%%rsp\n\t"
        "mov 0(%%rsp),%%rbx\n\tmov 8(%%rsp),%%rbp\n\tmov 16(%%rsp),%%r12\n\t"
        "mov 24(%%rsp),%%r13\n\tmov 32(%%rsp),%%r14\n\tmov 40(%%rsp),%%r15\n\t"
        "mov 48(%%rsp),%%rax\n\tlea 184(%%rsp),%%rsp\n\tjmp *%%rax\n\t"
        "1:\n\t"
        /* caller-saved WAJIB clobber: konteks lain bebas mengacaknya,
         * sama seperti melewati call biasa. Callee-saved tidak: dipulihkan. */
        : "+r"(old_r), "+r"(new_r)
        : : "memory", "cc", "rax", "rcx", "rdx", "r8", "r9", "r10", "r11",
            "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
            "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
}
#elif defined(__aarch64__)
const char *mr_backend(void) { return "asm-aarch64"; }
/* AAPCS64 callee-saved: x19-x28, x29/x30, sp, DAN d8-d15 (64-bit bawah
 * v8-v15). Versi awal hanya simpan integer: fiber lain bisa menimpa
 * d8-d15 milik fiber yang yield di tengah hitungan FP (compiler menganggap
 * d8-d15 utuh melewati call mr_yield). Frame 160B: integer 0..95,
 * d8-d15 di 96..159, sp tetap 16-byte aligned.
 * Catatan PAC/BTI: x30 disimpan apa adanya dan di-ret tanpa autentikasi,
 * jadi library wajib dibangun -mbranch-protection=none (build.sh);
 * x30 bertanda milik fungsi user hidup di frame stack-nya sendiri dan
 * diautentikasi epilogue-nya, bukan oleh switch ini. */
__asm__(
".text\n.globl mr_ctx_switch\n.hidden mr_ctx_switch\n.type mr_ctx_switch,%function\n"
"mr_ctx_switch:\n"
" stp x19,x20,[sp,#-160]!\n stp x21,x22,[sp,#16]\n stp x23,x24,[sp,#32]\n"
" stp x25,x26,[sp,#48]\n stp x27,x28,[sp,#64]\n stp x29,x30,[sp,#80]\n"
" stp d8,d9,[sp,#96]\n stp d10,d11,[sp,#112]\n"
" stp d12,d13,[sp,#128]\n stp d14,d15,[sp,#144]\n"
" mov x2,sp\n str x2,[x0]\n mov sp,x1\n"
" ldp d14,d15,[sp,#144]\n ldp d12,d13,[sp,#128]\n"
" ldp d10,d11,[sp,#112]\n ldp d8,d9,[sp,#96]\n"
" ldp x29,x30,[sp,#80]\n ldp x27,x28,[sp,#64]\n ldp x25,x26,[sp,#48]\n"
" ldp x23,x24,[sp,#32]\n ldp x21,x22,[sp,#16]\n ldp x19,x20,[sp],#160\n ret\n"
".size mr_ctx_switch,.-mr_ctx_switch\n");
extern void mr_ctx_switch(void **old_sp, void *new_sp);
static inline void mr_switch_inline(void **old_sp, void *new_sp) {
    mr_ctx_switch(old_sp, new_sp); /* hidden: call langsung, tanpa PLT */
}
#elif defined(__riscv) && __riscv_xlen == 64
const char *mr_backend(void) { return "asm-riscv64"; }
/* callee-saved riscv64: ra, s0-s11 + sp. Belum dites hardware. */
__asm__(
".text\n.globl mr_ctx_switch\n.hidden mr_ctx_switch\n.type mr_ctx_switch,@function\n"
"mr_ctx_switch:\n"
" addi sp,sp,-112\n"
" sd ra,0(sp)\n sd s0,8(sp)\n sd s1,16(sp)\n sd s2,24(sp)\n sd s3,32(sp)\n"
" sd s4,40(sp)\n sd s5,48(sp)\n sd s6,56(sp)\n sd s7,64(sp)\n sd s8,72(sp)\n"
" sd s9,80(sp)\n sd s10,88(sp)\n sd s11,96(sp)\n"
" sd sp,0(a0)\n mv sp,a1\n"
" ld ra,0(sp)\n ld s0,8(sp)\n ld s1,16(sp)\n ld s2,24(sp)\n ld s3,32(sp)\n"
" ld s4,40(sp)\n ld s5,48(sp)\n ld s6,56(sp)\n ld s7,64(sp)\n ld s8,72(sp)\n"
" ld s9,80(sp)\n ld s10,88(sp)\n ld s11,96(sp)\n"
" addi sp,sp,112\n ret\n"
".size mr_ctx_switch,.-mr_ctx_switch\n");
extern void mr_ctx_switch(void **old_sp, void *new_sp);
static inline void mr_switch_inline(void **old_sp, void *new_sp) {
    mr_ctx_switch(old_sp, new_sp); /* hidden: call langsung, tanpa PLT */
}
#endif

/* ---------- fiber ---------- */
enum { FS_NEW, FS_READY, FS_RUNNING, FS_BLOCKED, FS_DONE };
enum { DEF_NONE, DEF_READY, DEF_TIMER, DEF_SEND_WAIT, DEF_RECV_WAIT, DEF_JOIN_WAIT };
/* stack dinamis: reservasi virtual besar RW (MAP_NORESERVE) + guard page
 * PROT_NONE di dasar. Tumbuh via demand paging kernel: halaman anonim
 * yang belum disentuh tidak resident, jadi RSS hanya yang dipakai.
 * committed = watermark pemakaian (di-update dari sp saat switch-out),
 * menyusut via madvise(MADV_DONTNEED) saat yield dangkal/release.
 * Desain lama tumbuh via SIGSEGV handler + mprotect PROT_NONE: rapuh
 * (qemu-user aarch64 mati internal saat fault dengan sp di area
 * PROT_NONE, terbukti 2026-12-28; handler tetap dipasang untuk guard
 * page + chaining handler lama). Tradeoff RW: tulis liar di dalam
 * reservasi di bawah sp tidak segfault, guard hanya di dasar reservasi. */
struct mr_stack {
    char *map_base; size_t map_size;   /* mmap utuh, halaman pertama = guard */
    volatile size_t committed;         /* byte RW dari ujung atas */
    size_t init_commit;
    struct mr_stack *pool_next;
    mr_fiber *owner;
    size_t page;               /* ukuran halaman OS (aarch64 bisa 16K/64K) */
};
struct mr_fiber {
    /* hot: satu cache line pertama, disentuh tiap switch */
    void *sp;
    void *yield_val, *send_val;
    volatile int state; int started;
    int running;               /* sedang dieksekusi thread mana pun */
    volatile int inqueue;      /* sudah ada entri deque: anti double-enqueue */
    int registered;            /* sudah masuk waitlist (timer/chan/join) */
    int cancel_wake_pending;   /* cancel datang saat deferred belum terdaftar */
    int block_kind; void *block_ptr;
    pthread_mutex_t mu;        /* klaim wake: tepat satu pihak yang enqueue */
    mr_sched *sched;
    struct mr_stack *stk;
    size_t committed_cache, shrink_at; /* cermin stk->committed untuk cek shrink 1 cache line */
    mr_fn fn; void *arg; void *result;
    char *stack; size_t stack_size; /* stack = awal area usable (sesudah guard), size = reservasi */
#ifdef MR_UCONTEXT
    ucontext_t uc;
#endif
    volatile int cancelled;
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
    volatile int closed; int ack_pending;
    mr_fiber *send_wait, *recv_wait;
    pthread_mutex_t mu;
};
static MR_TLS __thread mr_fiber *tls_self;
#ifndef MR_UCONTEXT
static MR_TLS __thread void *tls_worker_sp;
#endif
/* Akses TLS internal WAJIB lewat accessor noinline: di aarch64 alamat
 * TLS dimaterialisasi ke register (tpidr_el0+offset) dan compiler boleh
 * men-cache alamat itu di callee-saved melewati switch. Fiber yang
 * migrasi ke worker lain lalu membaca TLS thread lama (tls_worker_sp
 * terbaca 0 -> sp=0 segfault, terbukti gdb qemu arm64 2026-12-28).
 * x86_64 aman karena %fs implisit, tapi accessor sama dipakai semua arch.
 * Nilai fiber pointer hasil get boleh di-cache: itu memang identitasnya. */
static __attribute__((noinline)) mr_fiber *tls_self_get(void) { return tls_self; }
static __attribute__((noinline)) void tls_self_set(mr_fiber *f) { tls_self = f; }
#ifndef MR_UCONTEXT
static __attribute__((noinline)) void *tls_worker_sp_get(void) { return tls_worker_sp; }
static __attribute__((noinline)) void tls_worker_sp_set(void *sp) { tls_worker_sp = sp; }
static __attribute__((noinline)) void **tls_worker_sp_addr(void) { return &tls_worker_sp; }
#endif
#ifdef MR_UCONTEXT
static __thread ucontext_t tls_worker_uc;
#endif
mr_fiber *mr_self(void) { return tls_self_get(); }
unsigned mr_abi_version(void) { return MR_ABI_VERSION; }
size_t mr_fiber_overhead_bytes(void) { return sizeof(mr_fiber); }
int mr_fiber_done(mr_fiber *f) { return f && f->state == FS_DONE; }
void *mr_fiber_result(mr_fiber *f) { return f ? f->result : NULL; }
int mr_cancelled(void) { mr_fiber *f = tls_self_get(); return f && f->cancelled; }
size_t mr_fiber_stack_used(mr_fiber *f) {
    if (!f || !f->stk) return 0;
    char *top = f->stk->map_base + f->stk->map_size;
    const unsigned char *p = (const unsigned char *)(top - f->stk->committed);
    size_t i = 0; while (i < f->stk->committed && p[i] == 0) i++;
    return f->stk->committed - i;
}
size_t mr_fiber_stack_committed(mr_fiber *f) { return f && f->stk ? f->stk->committed : 0; }
size_t mr_fiber_stack_reserved(mr_fiber *f) { return f ? f->stack_size : 0; }

/* kelas: commit awal -> reservasi virtual (batas tumbuh). Pool dinamis:
 * stack bekas menyusut ke commit awal lalu dipakai ulang, bukan bocor. */
#define MR_POOL_CLASSES 4
static const size_t pool_init[MR_POOL_CLASSES] = {16<<10, 32<<10, 64<<10, 256<<10};
static const size_t pool_reserve[MR_POOL_CLASSES] = {1<<20, 4<<20, 16<<20, 64<<20};
static struct mr_stack *pool_head[MR_POOL_CLASSES];
static pthread_mutex_t pool_mu = PTHREAD_MUTEX_INITIALIZER;
static size_t pool_count, pool_bytes;
static size_t class_of(size_t n) {
    for (int i = 0; i < MR_POOL_CLASSES; i++) if (n <= pool_init[i]) return (size_t)i;
    return MR_POOL_CLASSES - 1;
}
/* registry reservasi untuk SIGSEGV handler (baca tanpa lock di handler;
 * entri stabil, tambah/hapus di bawah mutex, count diterbitkan terakhir) */
#define MR_REG_CAP 262144
static struct mr_stack *reg_items[MR_REG_CAP]; /* tetap: handler baca tanpa lock,
 * realloc lama bisa memindah array saat handler jalan (use-after-free) */
static volatile size_t reg_count;
static struct sigaction prev_segv;
static void mr_segv_handler(int sig, siginfo_t *info, void *uctx) {
    char *addr = (char *)info->si_addr;
    size_t n = reg_count;
    for (size_t i = 0; i < n; i++) {
        struct mr_stack *st = reg_items[i];
        char *lo = st->map_base + st->page;          /* sesudah guard */
        char *hi = st->map_base + st->map_size;
        if (addr < lo || addr >= hi) continue;
        char *commit_bottom = hi - st->committed;
        if (addr >= commit_bottom) break;            /* fault di area commit: bug asli */
        /* tumbuh: commit sampai halaman fault, minimal dobel */
        size_t step = st->committed / 2 > 65536 ? st->committed / 2 : 65536;
        size_t want = st->committed + ((step + 4095) & ~(size_t)4095);
        char *nb = hi - want;
        char *fault_page = (char *)((uintptr_t)addr & ~(uintptr_t)4095);
        if (fault_page < nb) nb = fault_page;
        if (nb < lo) nb = lo;
        if (mprotect(nb, (size_t)(commit_bottom - nb), PROT_READ|PROT_WRITE) == 0) {
            st->committed = (size_t)(hi - nb);
            if (st->owner) st->owner->committed_cache = st->committed;
            return;                                  /* instruksi diulang, stack tumbuh */
        }
        break;
    }
    /* bukan stack kita / guard / reservasi habis: serahkan ke handler lama */
    if (prev_segv.sa_flags & SA_SIGINFO) {
        if (prev_segv.sa_sigaction) { prev_segv.sa_sigaction(sig, info, uctx); return; }
    } else if (prev_segv.sa_handler && prev_segv.sa_handler != SIG_DFL &&
               prev_segv.sa_handler != SIG_IGN) {
        prev_segv.sa_handler(sig); return;
    }
    signal(SIGSEGV, SIG_DFL);                        /* fault ulang -> mati SIGSEGV */
}
static pthread_once_t segv_once = PTHREAD_ONCE_INIT;
static void install_segv(void) {
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = mr_segv_handler; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &prev_segv);
}
/* handler WAJIB di altstack: stack fiber sedang habis saat fault tumbuh */
static MR_TLS __thread int tls_altstack_done;
static void ensure_altstack(void) {
    if (tls_altstack_done) return;
    stack_t cur;
    if (sigaltstack(NULL, &cur) == 0 && !(cur.ss_flags & SS_DISABLE) &&
        cur.ss_size >= 32768) { tls_altstack_done = 1; return; }
    void *mem = malloc(65536); if (!mem) return; /* coba lagi panggilan berikut */
    stack_t ss; ss.ss_sp = mem; ss.ss_size = 65536; ss.ss_flags = 0;
    if (sigaltstack(&ss, NULL) == 0) tls_altstack_done = 1;
    else free(mem);           /* bocor per thread bila sukses: umur thread */
}
static int reg_add(struct mr_stack *st) {
    pthread_mutex_lock(&pool_mu);
    if (reg_count >= MR_REG_CAP) { pthread_mutex_unlock(&pool_mu); return -1; }
    reg_items[reg_count] = st;
    __sync_synchronize();              /* entri terlihat sebelum count naik */
    reg_count++;
    pthread_mutex_unlock(&pool_mu);
    return 0;
}
static void stack_shrink_to(struct mr_stack *st, size_t target) {
    if (st->committed <= target) return;
    char *hi = st->map_base + st->map_size;
    char *old_bottom = hi - st->committed;
    char *new_bottom = hi - target;
    /* cukup madvise: halaman kembali ke kernel, akses berikutnya
     * demand-fault halaman nol. Tanpa mprotect PROT_NONE (lihat atas). */
    madvise(old_bottom, (size_t)(new_bottom - old_bottom), MADV_DONTNEED);
    st->committed = target;
    if (st->owner) st->owner->committed_cache = target;
}
static struct mr_stack *stack_acquire(size_t n) {
    size_t c = class_of(n);
    pthread_once(&segv_once, install_segv);
    pthread_mutex_lock(&pool_mu);
    struct mr_stack *st = pool_head[c];
    if (st) { pool_head[c] = st->pool_next; pool_count--; pool_bytes -= pool_reserve[c]; }
    pthread_mutex_unlock(&pool_mu);
    if (st) return st;                               /* sudah menyusut ke init saat release */
    long page = sysconf(_SC_PAGESIZE);
    size_t map_size = pool_reserve[c] + (size_t)page;
    char *base = mmap(NULL, map_size, PROT_READ|PROT_WRITE,
                      MAP_PRIVATE|MAP_ANONYMOUS|MAP_STACK|MAP_NORESERVE, -1, 0);
    if (base == MAP_FAILED) return NULL;
    /* guard = halaman pertama PROT_NONE: overflow melewati reservasi mati */
    if (mprotect(base, (size_t)page, PROT_NONE) != 0) { munmap(base, map_size); return NULL; }
    st = calloc(1, sizeof *st);
    if (!st) { munmap(base, map_size); return NULL; }
    st->map_base = base; st->map_size = map_size; st->page = (size_t)page;
    st->committed = st->init_commit = pool_init[c];
    if (reg_add(st) != 0) { free(st); munmap(base, map_size); return NULL; }
    return st;
}
static void stack_release(struct mr_stack *st) {
    st->owner = NULL;
    size_t c = class_of(st->init_commit);
    stack_shrink_to(st, st->init_commit);            /* idle ringan sebelum pool */
    pthread_mutex_lock(&pool_mu);
    st->pool_next = pool_head[c]; pool_head[c] = st;
    pool_count++; pool_bytes += pool_reserve[c];
    pthread_mutex_unlock(&pool_mu);
}
void mr_pool_stats(size_t *pooled, size_t *bytes) {
    pthread_mutex_lock(&pool_mu);
    if (pooled) *pooled = pool_count;
    if (bytes) *bytes = pool_bytes;
    pthread_mutex_unlock(&pool_mu);
}
/* menyusut saat yield dangkal: commit jauh di atas kebutuhan -> lepas.
 * Cek cepat satu compare di jalur panas; kerja hanya bila memang membengkak. */
__attribute__((noinline,cold)) static void stack_maybe_shrink_slow(mr_fiber *f) {
    struct mr_stack *st = f->stk;
    if (!st || st->committed <= st->init_commit * 2) return;
    char *hi = st->map_base + st->map_size;
    uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    size_t used = (size_t)(hi - (char *)sp) + 16384; /* frame yield + margin */
    size_t target = st->init_commit;
    while (target < used) target *= 2;
    if (target < st->committed / 2) stack_shrink_to(st, target);
}

static void fiber_trampoline(void);
mr_fiber *mr_fiber_create(mr_fn fn, void *arg, size_t stack_size) {
    mr_fiber *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->fn = fn; f->arg = arg; f->state = FS_NEW;
    pthread_mutex_init(&f->mu, NULL);
    f->stk = stack_acquire(stack_size ? stack_size : MR_STACK_SMALL);
    if (!f->stk) { pthread_mutex_destroy(&f->mu); free(f); return NULL; }
    f->stk->owner = f; f->committed_cache = f->stk->committed;
    f->shrink_at = f->stk->init_commit * 2;
    f->stack = f->stk->map_base + f->stk->page;
    f->stack_size = f->stk->map_size - f->stk->page; /* reservasi = batas tumbuh */
    char *top0 = f->stk->map_base + f->stk->map_size;
#ifdef MR_UCONTEXT
    getcontext(&f->uc);
    f->uc.uc_stack.ss_sp = top0 - f->stk->init_commit;
    f->uc.uc_stack.ss_size = f->stk->init_commit;
    f->uc.uc_link = NULL;
    makecontext(&f->uc, fiber_trampoline, 0);
#elif defined(__x86_64__)
    uintptr_t top = ((uintptr_t)top0) & ~(uintptr_t)15;
    /* frame switch 184B di dasar: slot 0..48, rsp masuk trampoline
     * = sp+184 = top-8, rsp%16==8 (ABI) */
    uintptr_t *sp = (uintptr_t *)(top - 8 - 184);
    sp[0] = 0;                 /* rbx */
    sp[1] = 0;                 /* rbp */
    sp[2] = (uintptr_t)f;      /* r12 = fiber */
    sp[3] = 0; sp[4] = 0; sp[5] = 0;  /* r13 r14 r15 */
    sp[6] = (uintptr_t)fiber_trampoline;
    f->sp = sp;
#elif defined(__aarch64__)
    uintptr_t top = ((uintptr_t)top0) & ~(uintptr_t)15;
    uintptr_t *sp = (uintptr_t *)(top - 160); /* frame switch 160B */
    memset(sp, 0, 160);
    sp[0] = (uintptr_t)f;                 /* x19 = fiber */
    sp[11] = (uintptr_t)fiber_trampoline; /* x30 */
    f->sp = sp;
#elif defined(__riscv) && __riscv_xlen == 64
    uintptr_t top = ((uintptr_t)top0) & ~(uintptr_t)15;
    uintptr_t *sp = (uintptr_t *)(top - 112);
    memset(sp, 0, 112);
    sp[0] = (uintptr_t)fiber_trampoline;  /* ra */
    sp[1] = (uintptr_t)f;                 /* s0 = fiber */
    f->sp = sp;
#endif
    return f;
}
void mr_fiber_destroy(mr_fiber *f) {
    if (!f) return;
    /* Guard: destroy fiber berjalan/ter-suspend = stack dipakai ulang saat
     * frame-nya masih hidup (terbukti segfault). No-op, bukan crash;
     * selesaikan/cancel sampai done dulu. */
    if (f->running || (f->started && f->state != FS_DONE)) return;
    if (f->stk) { f->stk->owner = NULL; stack_release(f->stk); }
    pthread_mutex_destroy(&f->mu);
    free(f);
}
static inline void switch_to_fiber(mr_fiber *f) {
    /* Simpan konteks pemanggil: mr_resume bersarang (fiber resume fiber
     * manual lain) harus memulihkan tls_self_get()/sp pemanggil, bukan NULL. */
    mr_fiber *prev_self = tls_self_get();
    f->running = 1;
    tls_self_set(f); f->state = FS_RUNNING;
#ifdef MR_UCONTEXT
    ucontext_t prev_uc = tls_worker_uc;
    swapcontext(&tls_worker_uc, &f->uc);
    tls_worker_uc = prev_uc;
#else
    void *prev_sp = tls_worker_sp_get();
    mr_switch_inline(tls_worker_sp_addr(), f->sp);
    tls_worker_sp_set(prev_sp);
#endif
    f->running = 0;
    tls_self_set(prev_self);
}
static inline void switch_to_worker(mr_fiber *f) {
    /* watermark committed dari sp saat ini (demand paging sudah
     * menumbuhkan RSS; ini akuntansinya untuk shrink/stats) */
    if (f->stk) {
        char *hi = f->stk->map_base + f->stk->map_size;
        char *sp = (char *)__builtin_frame_address(0);
        if (sp >= f->stk->map_base && sp < hi) {
            size_t used = (size_t)(hi - sp) + 16384;
            size_t pg = f->stk->page;
            used = (used + pg - 1) & ~(pg - 1);
            if (used > f->stk->committed) {
                f->stk->committed = used;
                f->committed_cache = used;
            }
        }
    }
#ifdef MR_UCONTEXT
    swapcontext(&f->uc, &tls_worker_uc);
#else
    mr_switch_inline(&f->sp, tls_worker_sp_get());
#endif
}
static void fiber_trampoline(void) {
#if !defined(MR_UCONTEXT) && defined(__x86_64__)
    register mr_fiber *f __asm__("r12");
#elif !defined(MR_UCONTEXT) && defined(__aarch64__)
    register mr_fiber *f __asm__("x19");
#elif !defined(MR_UCONTEXT) && defined(__riscv) && __riscv_xlen == 64
    register mr_fiber *f __asm__("s0");
#else
    mr_fiber *f = tls_self_get();
#endif
    f->started = 1;
    f->result = f->fn(f->arg);   /* seluruh call tree hidup di stack fiber ini */
    f->state = FS_DONE;
    switch_to_worker(f);
    abort();                     /* fiber done tidak pernah di-resume */
}
int mr_resume(mr_fiber *f, void *send, void **recv) {
    ensure_altstack();
    if (!f || f->state == FS_DONE) return MR_DONE;
    if (f->running) return MR_ERR; /* resume diri/berjalan: korupsi stack */
    if (f->sched) return MR_ERR; /* fiber scheduler hanya jalan via scheduler */
    f->send_val = send;
    switch_to_fiber(f);
    if (recv) *recv = (f->state == FS_DONE) ? f->result : f->yield_val;
    return (f->state == FS_DONE) ? MR_DONE : MR_OK;
}
void *mr_yield(void *value); /* fwd: definisi sesudah scheduler (perlu requeue) */

#ifdef MR_FAST_AVAILABLE
/* ---- fast-path naked: lihat kontrak di mochirountine.h ---- */
void mr_fast_prepare(void) { ensure_altstack(); }
size_t mr_fast_stack_committed(mr_fast *c) {
    if (!c || !c->stk) return 0;
    struct mr_stack *st = (struct mr_stack *)c->stk;
    size_t committed = st->committed;
    /* fast-path tidak lewat library saat yield: hitung dari sp tersimpan */
    if (c->sp) {
        char *hi = st->map_base + st->map_size;
        char *sp = (char *)c->sp;
        if (sp >= st->map_base && sp < hi) {
            size_t used = (size_t)(hi - sp);
            used = (used + st->page - 1) & ~(st->page - 1);
            if (used > committed) committed = used;
        }
    }
    return committed;
}
__attribute__((used, visibility("hidden"))) void mr_fast_trampoline_c(mr_fast *c) {
    c->started = 1;
    c->entry(c->arg);
    c->done = 1;
    for (;;) mr_fast_switch(&c->sp, c->caller_sp); /* jangan resume lagi */
}
/* entry stub: rbp awal = ctx (slot rbp frame fast), rsp%16==8 */
__asm__(
".text\n.globl mr_fast_entry_stub\n.hidden mr_fast_entry_stub\n"
".type mr_fast_entry_stub,@function\n"
"mr_fast_entry_stub:\n mov %rbp,%rdi\n jmp mr_fast_trampoline_c\n"
".size mr_fast_entry_stub,.-mr_fast_entry_stub\n");
extern void mr_fast_entry_stub(void);
mr_fast *mr_fast_create(void (*entry)(void *arg), void *arg, size_t stack_size) {
    ensure_altstack();
    mr_fast *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->entry = entry; c->arg = arg;
    struct mr_stack *st = stack_acquire(stack_size ? stack_size : MR_STACK_SMALL);
    if (!st) { free(c); return NULL; }
    c->stk = st; /* owner NULL: handler tumbuh tidak perlu cermin cache */
    char *top0 = st->map_base + st->map_size;
    uintptr_t top = ((uintptr_t)top0) & ~(uintptr_t)15;
    uintptr_t *sp = (uintptr_t *)(top - 8 - 144); /* frame fast 144B */
    sp[0] = (uintptr_t)c;                          /* rbp = ctx */
    sp[1] = (uintptr_t)mr_fast_entry_stub;         /* continuation */
    c->sp = sp;
    return c;
}
void mr_fast_destroy(mr_fast *c) {
    if (!c) return;
    if (c->started && !c->done) return; /* guard sama: stack masih hidup */
    if (c->stk) stack_release((struct mr_stack *)c->stk); /* menyusut ke pool */
    free(c);
}
#endif /* MR_FAST_AVAILABLE */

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
static MR_TLS __thread mr_sched *tls_sched;
static MR_TLS __thread int tls_worker_id;
static long now_ms(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
static void deque_push(deque *d, mr_fiber *f) {
    /* Invariant: satu fiber maksimal satu entri deque. Wake ganda dari
     * jalur mana pun (close/timer/cancel/chan balapan) tidak boleh
     * meng-enqueue fiber yang sudah antre/berjalan: entri ganda berarti
     * fiber jalan di dua worker / di-resume sesudah done (abort
     * trampoline, terbukti stress arm64/qemu 2026-12-28). */
    if (f->running) return;
    if (!__sync_bool_compare_and_swap(&f->inqueue, 0, 1)) return;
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
    if (f) __sync_lock_release(&f->inqueue);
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
    if (f) __sync_lock_release(&f->inqueue);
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
    pthread_mutex_lock(&s->mu); long act = s->active; pthread_mutex_unlock(&s->mu);
    if (act > 0) return; /* fiber masih hidup: no-op, bukan use-after-free */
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
__attribute__((noinline)) int mr_worker_id(void) { return tls_sched ? tls_worker_id : -1; }
/* Klaim wake: tepat satu pihak (timer/chan/close/join/cancel) yang
 * meng-enqueue fiber blocked. Tanpa ini cancel-wake vs wake normal
 * bisa enqueue ganda = fiber jalan di dua worker sekaligus. */
static int wake_claim(mr_fiber *f) {
    pthread_mutex_lock(&f->mu);
    int ok = (f->state == FS_BLOCKED && f->registered);
    if (ok) { f->registered = 0; f->state = FS_READY; }
    pthread_mutex_unlock(&f->mu);
    return ok;
}
static void list_unlink(mr_fiber **list, mr_fiber *f) {
    while (*list) { if (*list == f) { *list = f->qnext; f->qnext = NULL; return; }
                    list = &(*list)->qnext; }
}
/* Cancel membangunkan fiber blocked SEKARANG (sleep/chan/join), bukan
 * menunggu timeout/nilai datang. Dulu: flag saja, cancel saat sleep
 * 5 detik baru terasa 5 detik kemudian, cancel saat chan = hang. */
int mr_cancel(mr_fiber *f) {
    if (!f || f->state == FS_DONE) return MR_ERR;
    f->cancelled = 1;
    if (!f->sched) return MR_OK; /* manual: resumer yang mengendalikan */
    int claim = 0, kind = DEF_NONE; void *ptr = NULL;
    pthread_mutex_lock(&f->mu);
    if (f->state == FS_BLOCKED && f->registered) {
        f->registered = 0; f->state = FS_READY;
        claim = 1; kind = f->block_kind; ptr = f->block_ptr;
    } else if (f->state == FS_BLOCKED) {
        f->cancel_wake_pending = 1; /* worker cek sesudah deferred terdaftar */
    }
    pthread_mutex_unlock(&f->mu);
    if (!claim) return MR_OK;
    mr_sched *s = f->sched;
    if (kind == DEF_TIMER) {
        pthread_mutex_lock(&s->mu); list_unlink(&s->timers, f);
        pthread_mutex_unlock(&s->mu);
    } else if (kind == DEF_JOIN_WAIT) {
        pthread_mutex_lock(&s->mu);
        list_unlink(&((mr_fiber *)ptr)->join_waiters, f);
        pthread_mutex_unlock(&s->mu);
    } else if (kind == DEF_SEND_WAIT || kind == DEF_RECV_WAIT) {
        mr_chan *c = ptr;
        pthread_mutex_lock(&c->mu);
        list_unlink(kind == DEF_SEND_WAIT ? &c->send_wait : &c->recv_wait, f);
        pthread_mutex_unlock(&c->mu);
    }
    f->block_result = MR_CANCELLED;
    sched_enqueue(s, f);
    return MR_OK;
}
static void fiber_finish(mr_sched *s, mr_fiber *f) {
    pthread_mutex_lock(&s->mu);
    s->active--;
    mr_fiber *w = f->join_waiters; f->join_waiters = NULL;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);
    while (w) { mr_fiber *n = w->qnext; if (wake_claim(w)) { w->block_result = MR_OK; sched_enqueue(s, w); } w = n; }
}
/* Cancel datang saat fiber blocked tapi deferred belum terdaftar:
 * worker yang mengklaim wake-nya di sini, bukan registrasi ke waitlist. */
static int deferred_cancel_pending(mr_fiber *f) {
    pthread_mutex_lock(&f->mu);
    int p = f->cancel_wake_pending;
    if (p) { f->cancel_wake_pending = 0; f->state = FS_READY; }
    pthread_mutex_unlock(&f->mu);
    return p;
}
/* Masuk waitlist (mu list TERPEGANG saat masuk, dilepas di sini supaya
 * cek kondisi + registrasi atomik terhadap wake/close), lalu tandai
 * registered; cancel yang menyelinap di antaranya diklaim di sini. */
static int register_wait_locked(mr_fiber *f, mr_fiber **list, pthread_mutex_t *mu) {
    /* Insert + registered=1 atomik di bawah mu list DAN f->mu. Versi
     * sebelumnya registered diset sesudah lepas mu list: wake yang
     * menyelinap di jendela itu meng-unlink waiter, wake_claim gagal
     * (registered masih 0), fiber hilang dari list dan hang selamanya
     * (terbukti stress 8 prod/4 cons/200 sleeper, hang ~40% run). */
    pthread_mutex_lock(&f->mu);
    f->qnext = *list; *list = f;
    f->registered = 1;
    int p = f->cancel_wake_pending;
    if (p) { f->cancel_wake_pending = 0; f->registered = 0; f->state = FS_READY;
             list_unlink(list, f); }
    pthread_mutex_unlock(&f->mu);
    pthread_mutex_unlock(mu);
    return p;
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
        while (due) { mr_fiber *n = due->qnext;
                      if (wake_claim(due)) { due->block_result = due->cancelled ? MR_CANCELLED : MR_OK;
                                             sched_enqueue(s, due); }
                      due = n; }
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
        if ((f->state != FS_READY && f->state != FS_NEW) || f->running) continue; /* entri basi/blocked/done: jangan resume */
        __sync_fetch_and_add(&s->switches, 1);
        switch_to_fiber(f);
        int was_done = (f->state == FS_DONE); /* tangkap sebelum enqueue: worker lain bisa finish duluan */
        int def = f->deferred; void *defp = f->deferred_ptr;
        f->deferred = DEF_NONE; f->deferred_ptr = NULL; /* bersihkan SEBELUM enqueue: worker lain bisa resume */
        if (def == DEF_READY) { /* yield: lempar ke worker berikutnya, migrasi/multicontext nyata */
            f->state = FS_READY;
            deque_push(&s->deques[(id + 1) % s->workers], f);
            sched_wake(s);
        } else if (def != DEF_NONE && deferred_cancel_pending(f)) {
            f->block_result = MR_CANCELLED;   /* cancel menyelinap sebelum terdaftar */
            sched_enqueue(s, f);
        } else if (def == DEF_TIMER) {
            pthread_mutex_lock(&s->mu);
            if (register_wait_locked(f, &s->timers, &s->mu)) {
                f->block_result = MR_CANCELLED; sched_enqueue(s, f);
            } else sched_wake(s);
        } else if (def == DEF_SEND_WAIT || def == DEF_RECV_WAIT) {
            mr_chan *c = defp;
            pthread_mutex_lock(&c->mu);
            if (def == DEF_SEND_WAIT && c->closed) {
                pthread_mutex_unlock(&c->mu);
                f->block_result = MR_DONE; sched_enqueue(s, f); /* close sebelum terdaftar */
            } else if (def == DEF_RECV_WAIT && c->count > 0) {
                pthread_mutex_unlock(&c->mu); sched_enqueue(s, f); /* nilai datang sebelum wait terdaftar */
            } else if (def == DEF_RECV_WAIT && c->closed) {
                pthread_mutex_unlock(&c->mu);
                f->block_result = MR_DONE; sched_enqueue(s, f);
            } else if (def == DEF_SEND_WAIT && !f->chan_slot && c->count < (c->cap ? c->cap : 1)) {
                pthread_mutex_unlock(&c->mu); sched_enqueue(s, f); /* ruang bebas sebelum wait terdaftar */
            } else if (def == DEF_SEND_WAIT && c->ack_pending) {
                c->ack_pending = 0;
                if (f->chan_slot) { *(int *)f->chan_slot = 1; f->chan_slot = NULL; }
                pthread_mutex_unlock(&c->mu);
                sched_enqueue(s, f);
            } else {
                mr_fiber **list = def == DEF_SEND_WAIT ? &c->send_wait : &c->recv_wait;
                if (register_wait_locked(f, list, &c->mu)) {
                    f->block_result = MR_CANCELLED; sched_enqueue(s, f);
                }
            }
        } else if (def == DEF_JOIN_WAIT) {
            mr_fiber *t = defp;
            pthread_mutex_lock(&s->mu);   /* cek done + registrasi atomik vs fiber_finish */
            if (t->state == FS_DONE) { pthread_mutex_unlock(&s->mu); sched_enqueue(s, f); }
            else if (register_wait_locked(f, &t->join_waiters, &s->mu)) {
                f->block_result = MR_CANCELLED; sched_enqueue(s, f);
            }
        }
        if (was_done) fiber_finish(s, f);
        /* READY sudah di-enqueue oleh yield; BLOCKED menunggu wake */
    }
    return NULL;
}
typedef struct { mr_sched *s; int id; } worker_arg;
static void *worker_entry(void *p) {
    worker_arg *a = p; tls_sched = a->s; tls_worker_id = a->id; ensure_altstack();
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
    mr_fiber *f = tls_self_get();
    if (!f) return NULL;
    f->yield_val = value;
    if (__builtin_expect(f->committed_cache > f->shrink_at, 0))
        stack_maybe_shrink_slow(f);
    if (f->sched) { f->state = FS_READY; f->deferred = DEF_READY; } /* enqueue sesudah switch-out */
    switch_to_worker(f);
    return f->send_val;
}
void mr_sleep_ms(int ms) {
    mr_fiber *f = tls_self_get();
    if (!f || !f->sched) { struct timespec ts = { ms/1000, (ms%1000)*1000000L }; nanosleep(&ts, NULL); return; }
    f->wake_ms = now_ms() + ms; f->state = FS_BLOCKED; f->deferred = DEF_TIMER;
    f->block_kind = DEF_TIMER; f->block_ptr = NULL; f->registered = 0;
    switch_to_worker(f);
}
int mr_join(mr_fiber *f, void **result) {
    if (!f || f == tls_self_get()) return MR_ERR; /* self-join = deadlock */
    if (f->state != FS_DONE && tls_self_get() && tls_self_get()->sched) {
        mr_fiber *me = tls_self_get(); me->state = FS_BLOCKED;
        me->deferred = DEF_JOIN_WAIT; me->deferred_ptr = f;
        me->block_kind = DEF_JOIN_WAIT; me->block_ptr = f; me->registered = 0;
        switch_to_worker(me);
        if (f->state != FS_DONE && me->cancelled) return MR_CANCELLED;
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
void mr_chan_destroy(mr_chan *c) {
    if (!c) return;
    pthread_mutex_lock(&c->mu);
    int busy = (c->send_wait || c->recv_wait);
    pthread_mutex_unlock(&c->mu);
    if (busy) return; /* waiter masih menunjuk chan ini: no-op, bukan UAF */
    pthread_mutex_destroy(&c->mu);
    free(c->buf); free(c);
}
void mr_chan_close(mr_chan *c) {
    if (!c) return;
    pthread_mutex_lock(&c->mu); c->closed = 1;
    mr_fiber *w = c->recv_wait; c->recv_wait = NULL;
    mr_fiber *sw = c->send_wait; c->send_wait = NULL; /* sender blocked juga dibangunkan:
     * dulu hanya receiver, sender di chan penuh hang selamanya sesudah close */
    pthread_mutex_unlock(&c->mu);
    while (w) { mr_fiber *n = w->qnext;
                if (wake_claim(w)) { w->block_result = MR_DONE; sched_enqueue(w->sched, w); } w = n; }
    while (sw) { mr_fiber *n = sw->qnext;
                 if (wake_claim(sw)) { sw->block_result = MR_DONE; sched_enqueue(sw->sched, sw); } sw = n; }
}
static void chan_wake_one(mr_fiber **list) { /* c->mu terpegang pemanggil */
    if (!*list) return;
    mr_fiber *w = *list; *list = w->qnext; w->qnext = NULL;
    if (!wake_claim(w)) return; /* cancel sudah mengklaim wake-nya */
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
            if (c->cap == 0 && tls_self_get() && tls_self_get()->sched) {
                /* rendezvous: tunggu diambil (ack dari receiver) */
                int ack = 0;
                mr_fiber *me = tls_self_get(); me->state = FS_BLOCKED; me->chan_slot = (void **)&ack;
                me->deferred = DEF_SEND_WAIT; me->deferred_ptr = c;
                me->block_kind = DEF_SEND_WAIT; me->block_ptr = c; me->registered = 0;
                switch_to_worker(me);
                if (ack) return MR_OK; /* nilai sudah diambil receiver */
                /* Nilai sudah terdeposit di buf: JANGAN kirim ulang (duplikat).
                 * Cancel/close sesudah deposit: nilai tetap bisa diambil
                 * receiver berikutnya, sender berhenti dengan kode ini. */
                if (me->cancelled) return MR_CANCELLED;
                if (c->closed) return MR_DONE;
                return MR_OK; /* wake tak dikenal: deposit selesai, jangan duplikat */

            }
            return MR_OK;
        }
        if (c->closed) return MR_DONE;
        if (!tls_self_get() || !tls_self_get()->sched) return MR_ERR;
        mr_fiber *me = tls_self_get(); me->state = FS_BLOCKED;
        me->deferred = DEF_SEND_WAIT; me->deferred_ptr = c;
        me->block_kind = DEF_SEND_WAIT; me->block_ptr = c; me->registered = 0;
        switch_to_worker(me);
        if (me->cancelled) return MR_CANCELLED;
        if (c->closed) return MR_DONE;
        /* dibangunkan: coba kirim lagi */
    }
}
int mr_chan_recv(mr_chan *c, void **v) {
    for (;;) {
        if (mr_cancelled()) return MR_CANCELLED;
        int r = mr_chan_try_recv(c, v);
        if (r != MR_ERR) return r;
        if (!tls_self_get() || !tls_self_get()->sched) return MR_ERR;
        mr_fiber *me = tls_self_get(); me->state = FS_BLOCKED;
        me->deferred = DEF_RECV_WAIT; me->deferred_ptr = c;
        me->block_kind = DEF_RECV_WAIT; me->block_ptr = c; me->registered = 0;
        switch_to_worker(me);
        if (me->block_result == MR_DONE && !c->count) return MR_DONE;
    }
}
