/*
 * mb-lli.h - MochiLLI: the MochiBerry Low-Level Interpreter (Tier 0).
 *
 * This is an INTERNAL part of the engine core, not a plugin and not a
 * separate process (unlike mochijitty, which compiles hot blocks to native
 * code). It executes MochiBerry bytecode directly, in the same address
 * space, with the same value representation as the rest of the VM, so a
 * tier-up to native code needs no marshalling at all.
 *
 * Design (see docs: MochiLLI notes in mb-lli.c):
 *
 *   1. Threaded dispatch - every opcode is a small static function with a
 *      uniform signature. Each one ends in a tail call to the next opcode,
 *      so the CPU's return-stack predictor has one indirect branch per
 *      instruction instead of one central switch. Falls back to a switch
 *      interpreter where the compiler has no musttail.
 *
 *   2. Top-of-stack caching - the logical top of the operand stack lives in a
 *      function argument (a register), not in memory. `sp` points at the next
 *      free slot; the value below the top is reached as sp[-1]. A binary
 *      operation therefore writes nothing back to memory.
 *
 *   3. Exact MochiBerry value layout - the 16-byte tagged value layout and
 *      the tag numbers match MBJSValue on 64-bit builds, so arguments and
 *      return values cross the LLI boundary without conversion.
 *
 *   4. Engine bytecode front end - the native JS bytecode (mbjs-opcode.h) is
 *      translated by mb_lli_compile_mbjs() into a smaller, explicitly checked
 *      LLI program. The checked ops deoptimize (vm->deopt) on anything that
 *      is not an int32 fast path; the engine then reruns the function on the
 *      portable stack interpreter, which owns the full JS semantics.
 *
 * Runtime selection (engine side, see MBJS_SetMochiLLI in mbjs.h):
 *   MBJS_MOCHILLI_AUTO  - TurboJet first, then MochiLLI, then interpreter
 *   MBJS_MOCHILLI_FULL  - MochiLLI first; unsupported code -> stack interpreter
 *   MBJS_MOCHILLI_OFF   - 100% pure stack-based interpreter, LLI never runs
 *
 * Copyright (c) 2026 MochiBerry. MIT license.
 */
#ifndef MB_LLI_H
#define MB_LLI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- value representation (matches MBJSValue on 64-bit builds) ---- */
typedef struct MbLliValue {
    uint64_t u;   /* payload: int32 in low bits, or double bits */
    int64_t  tag; /* MbLliTag */
} MbLliValue;

enum {
    MB_LLI_TAG_INT           = 0,
    MB_LLI_TAG_BOOL          = 1,
    MB_LLI_TAG_NULL          = 2,
    MB_LLI_TAG_UNDEFINED     = 3,
    MB_LLI_TAG_UNINITIALIZED = 4,
    MB_LLI_TAG_FLOAT64       = 8
};

/* ---- LLI instruction set ----------------------------------------------
 *
 * Opcodes 1..16 are the original untyped "certified" subset: they assume the
 * assembler or a trusted caller only feeds them safe int32 values, and they
 * are the only ones tier 0b (copy-and-patch) knows how to turn into machine
 * code. They use the same *number* as the matching entry in the LLI enum,
 * NOT the mbjs-opcode.h enum: the engine bytecode is translated by
 * mb_lli_compile_mbjs() instead of being fed to LLI raw.
 *
 * Opcodes 17.. are the checked ops emitted for real engine bytecode. They
 * carry the int32 fast path with JS-exact guards (tag checks, overflow,
 * negative zero, TDZ) and set vm->deopt instead of guessing when the slow
 * path is needed. Nothing in this range compiles in tier 0b, so a program
 * containing any of them always runs on the portable tier 0a.
 */
enum {
    MB_LLI_OP_invalid      = 0,
    MB_LLI_OP_push_i32     = 1,
    MB_LLI_OP_get_loc      = 2,
    MB_LLI_OP_put_loc      = 3,
    MB_LLI_OP_if_false     = 4,
    MB_LLI_OP_goto         = 5,
    MB_LLI_OP_inc_loc      = 6,
    MB_LLI_OP_add          = 7,
    MB_LLI_OP_mul          = 8,
    MB_LLI_OP_mod          = 9,
    MB_LLI_OP_lt           = 10,
    MB_LLI_OP_return       = 11,
    MB_LLI_OP_drop         = 12,
    MB_LLI_OP_dup          = 13,
    MB_LLI_OP_undefined    = 14,
    MB_LLI_OP_sub          = 15,
    MB_LLI_OP_nop          = 16,

    /* ---- checked ops: engine JS bytecode front end ---- */
    MB_LLI_OP_checked_nop    = 17, /* marker: tier 0b must not touch this */
    MB_LLI_OP_get_arg        = 18, /* u16 */
    MB_LLI_OP_put_arg        = 19, /* u16 */
    MB_LLI_OP_set_arg        = 20, /* u16 */
    MB_LLI_OP_set_loc        = 21, /* u16 */
    MB_LLI_OP_dec_loc        = 22, /* u8  */
    MB_LLI_OP_add_loc        = 23, /* u8  */
    MB_LLI_OP_post_inc       = 24,
    MB_LLI_OP_post_dec       = 25,
    MB_LLI_OP_get_loc_check  = 26, /* u16, TDZ checked */
    MB_LLI_OP_put_loc_check  = 27, /* u16, TDZ checked */
    MB_LLI_OP_put_loc_check_init = 28, /* u16, must be uninitialized */
    MB_LLI_OP_set_loc_uninit = 29, /* u16 */
    MB_LLI_OP_lte            = 30,
    MB_LLI_OP_gt             = 31,
    MB_LLI_OP_gte            = 32,
    MB_LLI_OP_eq             = 33,
    MB_LLI_OP_neq            = 34,
    MB_LLI_OP_strict_eq      = 35,
    MB_LLI_OP_strict_neq     = 36,
    MB_LLI_OP_shl            = 37,
    MB_LLI_OP_sar            = 38,
    MB_LLI_OP_shr            = 39,
    MB_LLI_OP_and            = 40,
    MB_LLI_OP_xor            = 41,
    MB_LLI_OP_or             = 42,
    MB_LLI_OP_neg            = 43,
    MB_LLI_OP_bitnot         = 44,
    MB_LLI_OP_lnot           = 45,
    MB_LLI_OP_if_true        = 46, /* i32 relative to next instruction */
    MB_LLI_OP_true           = 47,
    MB_LLI_OP_false          = 48,
    MB_LLI_OP_null           = 49,
    /* Checked counterparts of the untyped core ops. Opcodes 4/7/8/9/10/11/15
     * keep their certified untyped meaning; translated JS bytecode uses
     * these instead so a single program never mixes the two contracts. */
    MB_LLI_OP_checked_if_false = 50, /* i32 relative to next instruction */
    MB_LLI_OP_checked_add      = 51,
    MB_LLI_OP_checked_sub      = 52,
    MB_LLI_OP_checked_mul      = 53,
    MB_LLI_OP_checked_mod      = 54,
    MB_LLI_OP_checked_lt       = 55,
    MB_LLI_OP_checked_return   = 56,
    MB_LLI_OP_checked_inc_loc  = 57, /* u8 */
    MB_LLI_OP_COUNT            = 58
};

#define MB_LLI_MAX_LOCALS 64
#define MB_LLI_MAX_STACK  256
#define MB_LLI_MAX_BC     2048  /* largest engine function LLI will translate */

typedef struct MbLliVM {
    MbLliValue locals[MB_LLI_MAX_LOCALS];
    int        nlocals;
    MbLliValue ret;      /* value produced by OP_return */
    int        halted;
    int        steps;    /* instruction budget guard */
    int        max_steps;
    int        deopt;    /* checked op needs the engine slow path */
    const char *error;   /* set on invalid opcode / budget exceeded */

    /* Cooperative interrupt poll, called on backward branches only. When it
     * returns non-zero the VM deoptimizes and the engine's stack interpreter
     * (which polls natively and owns exception delivery) takes over. */
    int      (*poll)(void *opaque);
    void       *poll_opaque;
    int        poll_counter;
    int        poll_interval;
} MbLliVM;

/* Interpreter entry points. Both execute the same bytecode and must agree. */

/* Tier 0a: threaded dispatch with cached TOS (musttail where available). */
void mb_lli_exec_threaded(MbLliVM *vm, const uint8_t *code);

/* Reference: plain switch interpreter over the same bytecode. Used by the
 * tests and the benchmark to prove the threaded path is correct. */
void mb_lli_exec_switch(MbLliVM *vm, const uint8_t *code);

/* True when the build actually got tail calls (rather than a fallback). */
int mb_lli_has_musttail(void);

/* Assemble a small, known program: s = (s*31 + i) % M for i in [0, n).
 * Local 0 = s, local 1 = i. Returns code length, writes into `out`. */
size_t mb_lli_build_mod_loop(uint8_t *out, size_t cap, int32_t n, int32_t mod);

/* ---- engine bytecode front end (mb-lli-mbjs.c) ----
 *
 * Translate one engine function's final bytecode into LLI IR. `arg_count` is
 * the function's parameter count: arguments are placed in LLI locals
 * [0, arg_count) and engine locals in [arg_count, arg_count + var_count).
 * Returns the IR length, or 0 when the function uses a construct outside the
 * checked LLI subset (calls, globals, objects, strings, floats, ...). The
 * caller then simply keeps using the engine's stack interpreter.
 */
size_t mb_lli_compile_mbjs(const uint8_t *bc, size_t bc_len, int arg_count,
                           uint8_t *out, size_t out_cap);

/* ---- Tier 0b: copy-and-patch (optional, architecture specific) ----
 *
 * Compiles the same bytecode into native machine code by copying per-opcode
 * stencils and patching their holes, then calls it. On a target without
 * stencils it returns 0 and the caller keeps using the threaded interpreter,
 * so calling it is always safe. Only programs built from the certified
 * untyped subset (opcodes 1..16) are accepted; anything else, including all
 * checked ops, returns 0. The generated code has the signature
 * void (*)(MbLliVM *vm) and writes vm->ret / vm->halted like tier 0a.
 *
 * Release the buffer with mb_lli_cp_free() once the function is not needed.
 */
int  mb_lli_cp_compile(const uint8_t *code, void **out_fn, void **out_buf,
                       size_t *out_size);
int  mb_lli_cp_compile_len(const uint8_t *code, size_t len, void **out_fn,
                           void **out_buf, size_t *out_size);
void mb_lli_cp_free(void *buf, size_t size);

#ifdef __cplusplus
}
#endif
#endif /* MB_LLI_H */
