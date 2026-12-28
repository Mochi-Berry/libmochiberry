/* Jalur integrasi semi-permanen MochiRountine <-> compiler Mochi.
 *
 * (1) MochiCC/mcc (cmochicode) emit — SUDAH JALAN (versi-berry30):
 *     Intrinsic global JS (tanpa import, hanya bila nama tidak dideklarasi
 *     user) di-lowering codegen (tools/mochicc/src/codegen/expr.js) jadi
 *     panggilan native di fiber stack asli — local + frame utuh, tanpa
 *     CPS/state machine:
 *       mr_yield(v)            -> mr_yield_num(v)      (yield bebas nested)
 *       mr_go(fn, arg)         -> mr_go_num(tramp_fn, arg)   -> handle id
 *       mr_fiber_create(fn,arg)-> mr_fiber_create_num(tramp_fn, arg) -> id
 *       mr_resume(id, send)    -> mr_resume_num(id, send) -> nilai yield/return
 *       mr_fiber_done(id)      -> mr_fiber_done_num(id)   -> 0/1
 *       mr_join(id)            -> mr_join_num(id)         -> hasil fiber
 *       mr_sleep(ms)           -> mr_sleep_ms(ms)
 *     fn harus identifier fungsi user; codegen emit trampoline
 *     void*(*)(void*) per fn. Subset numerik: argumen/nilai yield/hasil
 *     lewat intptr_t (bilangan bulat aman; pecahan terpotong — jujur).
 *     Link hasil emit: mochirountine.c + -pthread, include dir native/.
 *
 * (2) mbjsc bytecode OP_MR_* — RANCANGAN LAMA TABRAKAN, belum di-emit:
 *     Desain awal memakai opcode 0xD0-0xD7, padahal mbjs-opcode.h sudah
 *     berisi 252 DEF (ruang u8 nyaris penuh; 0xD0 = get_loc1 dst), jadi
 *     8 opcode baru tidak muat tanpa rework ruang opcode (escape prefix
 *     atau BC_VERSION naik + tabel dispatch). Enum MR_OP_* di bawah
 *     dipertahankan sebagai penanda desain, BUKAN opcode mbjs yang sah.
 *     Jalur bytecode yang sudah jalan hari ini: JS di .mbc/.mbcc memanggil
 *     modul @mochi/mochirountine (binding mochirountine_mbjs.c), closure
 *     jalan di fiber stack native. OP_MR_* asli = pekerjaan berikutnya
 *     dengan escape prefix, bukan klaim selesai.
 *
 * (3) ABI: mr_abi_version() == MR_ABI_VERSION. Compiler/runtime wajib cek
 *     versi saat load; perubahan ABI menaikkan versi, tidak diam-diam.
 */
#ifndef MOCHIROUNTINE_INTRINSIC_H
#define MOCHIROUNTINE_INTRINSIC_H
#include "mochirountine.h"
#include <stdint.h>
enum {
    MR_OP_SPAWN = 0xD0, MR_OP_YIELD = 0xD1, MR_OP_RESUME = 0xD2,
    MR_OP_SLEEP = 0xD3, MR_OP_CHAN_SEND = 0xD4, MR_OP_CHAN_RECV = 0xD5,
    MR_OP_JOIN = 0xD6, MR_OP_CANCEL = 0xD7
};
static inline int mr_abi_check(unsigned expected) {
    return mr_abi_version() == expected ? MR_OK : MR_ERR;
}

/* ---- helper emit compiler (satu TU hasil generate; tabel handle lokal) ---- */
#define MR_EMIT_MAX_FIBERS 1024
static mr_fiber *mr_emit_fibers[MR_EMIT_MAX_FIBERS];
static int mr_emit_nfibers = 0;
static mr_sched *mr_emit_sched = 0;

static inline int mr_emit_register(mr_fiber *f) {
    if (!f || mr_emit_nfibers >= MR_EMIT_MAX_FIBERS) return -1;
    mr_emit_fibers[mr_emit_nfibers] = f;
    return mr_emit_nfibers++;
}
static inline mr_fiber *mr_emit_lookup(double id) {
    int i = (int)id;
    if (i < 0 || i >= mr_emit_nfibers) return 0;
    return mr_emit_fibers[i];
}
static inline double mr_yield_num(double v) {
    return (double)(intptr_t)mr_yield((void *)(intptr_t)(long long)v);
}
static inline double mr_go_num(mr_fn fn, double arg) {
    if (!mr_emit_sched) mr_emit_sched = mr_sched_create(1);
    if (!mr_emit_sched) return -1;
    return (double)mr_emit_register(
        mr_go(mr_emit_sched, fn, (void *)(intptr_t)(long long)arg,
              MR_STACK_MED));
}
static inline double mr_run_num(void) {
    if (!mr_emit_sched) return 0;
    return (double)mr_sched_run(mr_emit_sched);
}
static inline double mr_fiber_create_num(mr_fn fn, double arg) {
    return (double)mr_emit_register(
        mr_fiber_create(fn, (void *)(intptr_t)(long long)arg, MR_STACK_MED));
}
static inline double mr_resume_num(double id, double send) {
    mr_fiber *f = mr_emit_lookup(id);
    void *recv = 0;
    if (!f) return -1;
    mr_resume(f, (void *)(intptr_t)(long long)send, &recv);
    return (double)(intptr_t)recv;
}
static inline double mr_fiber_done_num(double id) {
    mr_fiber *f = mr_emit_lookup(id);
    return f && mr_fiber_done(f) ? 1 : 0;
}
static inline double mr_join_num(double id) {
    mr_fiber *f = mr_emit_lookup(id);
    void *result = 0;
    if (!f) return -1;
    if (mr_join(f, &result) != MR_OK && !mr_fiber_done(f)) return -1;
    return (double)(intptr_t)result;
}
static inline double mr_cancel_num(double id) {
    mr_fiber *f = mr_emit_lookup(id);
    return f ? (double)mr_cancel(f) : -1;
}
#endif
