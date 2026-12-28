/*
 * mb-lli.c - MochiLLI, the MochiBerry Low-Level Interpreter (Tier 0).
 *
 * INTERNAL to the engine core. Not a plugin, not a subprocess. It shares the
 * value layout and stack discipline with the rest of the VM so that a tier-up
 * to native code (mochijitty / .mbcd) never marshals anything.
 *
 * Why this exists
 * ---------------
 * A `while (1) { switch (*pc++) { ... } }` interpreter has ONE indirect
 * branch site for the whole program. Every opcode returns to it, so the
 * branch predictor sees a single, effectively random target and the CPU
 * stalls on every dispatch. MochiLLI removes that site:
 *
 *   - each opcode is its own static function with a uniform signature;
 *   - each ends with a tail call to the next opcode, so the indirect branch
 *     is per-instruction and the return-stack predictor can follow it
 *     (the same trick as LLInt / threaded-code interpreters);
 *   - the logical top of the operand stack is carried in one packed scalar
 *     argument (payload in the low 32 bits, tag in the high 32 bits), i.e.
 *     in a register, so a binary op never writes a result back to memory.
 *
 * Why the TOS is packed into one scalar
 * --------------------------------------
 * Measured, not assumed: gcc rejects `musttail` when an argument is a struct
 * passed by value ("cannot tail-call: argument must be passed by copying"),
 * while a single uint64_t scalar argument compiles and does not grow the
 * stack over 300k dispatches. A packed 64-bit TOS also keeps the handler
 * signature at four arguments, so on Win64 all of them travel in registers
 * (a fifth integer argument is spilled to and reloaded from the stack on
 * every dispatch). The operand stack below TOS stores the same packed form.
 *
 * Two opcode families
 * -------------------
 *   1..16  certified untyped subset: the original micro-benchmark IR. Values
 *          are assumed to be int32; `add`/`sub`/`mul` wrap, `mod` by zero
 *          yields undefined. These are the only ops tier 0b (copy-and-patch)
 *          compiles, and the assembler in this file emits exactly them.
 *   17..   checked ops used for real engine bytecode (mb-lli-mbjs.c). Every
 *          arithmetic op checks tags, int32 overflow, negative zero and the
 *          engine's own fast-path preconditions. When the real JS semantics
 *          need the slow path (floats, strings, objects, TDZ error, ...) the
 *          handler sets vm->deopt and stops; the engine then runs the same
 *          function on its portable stack interpreter. Checked programs are
 *          side-effect free (locals/args only), so deoptimizing and rerunning
 *          is always safe.
 *
 * Portability
 * -----------
 * Plain C99 + a GNU attribute. `musttail` is used where available; otherwise
 * the macro is empty and correctness is unchanged - only dispatch cost
 * differs. mb_lli_has_musttail() reports which happened so a benchmark can
 * label its numbers honestly. The switch interpreter below is the reference
 * used to prove the threaded path computes the same answer.
 *
 * Copyright (c) 2026 MochiBerry. MIT license.
 */
#include "mb-lli.h"

#if defined(__clang__)
#  define MB_LLI_TAIL_OK 1
#  define MB_LLI_MUSTTAIL __attribute__((musttail))
#elif defined(__GNUC__) && (__GNUC__ >= 14)
#  define MB_LLI_TAIL_OK 1
#  define MB_LLI_MUSTTAIL __attribute__((musttail))
#else
#  define MB_LLI_TAIL_OK 0
#  define MB_LLI_MUSTTAIL
#endif

#include <string.h>

/* Portable branch hints (lane tier hot path): __builtin_expect on
 * GCC/Clang (Linux/Unix/Apple/MinGW), plain C99 identity elsewhere
 * (MSVC, tcc). No native asm; deopt guards are the cold side. */
#if defined(__GNUC__) || defined(__clang__)
#  define LLI_LIKELY(x)   __builtin_expect(!!(x), 1)
#  define LLI_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#  define LLI_LIKELY(x)   (x)
#  define LLI_UNLIKELY(x) (x)
#endif

int mb_lli_has_musttail(void)
{
    return MB_LLI_TAIL_OK;
}

/* ------------------------------------------------------------------ */
/* values                                                             */
/* ------------------------------------------------------------------ */

static MbLliValue lli_undef(void)
{
    MbLliValue v;
    v.u = 0;
    v.tag = MB_LLI_TAG_UNDEFINED;
    return v;
}

static MbLliValue lli_int(int32_t x)
{
    MbLliValue v;
    v.u = (uint64_t)(uint32_t)x;
    v.tag = MB_LLI_TAG_INT;
    return v;
}

static MbLliValue lli_bool(int b)
{
    MbLliValue v;
    v.u = b ? 1u : 0u;
    v.tag = MB_LLI_TAG_BOOL;
    return v;
}

static int32_t lli_as_i32(MbLliValue v)
{
    return (int32_t)v.u;
}

/* Original certified-subset truthiness (any unknown tag: non-zero payload). */
static int lli_truthy(MbLliValue v)
{
    switch (v.tag) {
    case MB_LLI_TAG_INT:       return lli_as_i32(v) != 0;
    case MB_LLI_TAG_BOOL:      return (int)v.u != 0;
    case MB_LLI_TAG_NULL:
    case MB_LLI_TAG_UNDEFINED: return 0;
    default:                   return (int)v.u != 0;
    }
}

/* Checked truthiness: only the primitive tags the engine itself fast-paths
 * (tag <= UNDEFINED) are accepted; anything else reports "deopt". */
static int lli_cond_checked(uint64_t u, int64_t tag, int *truth)
{
    if (tag == MB_LLI_TAG_INT) {
        *truth = (int32_t)u != 0;
        return 1;
    }
    if (tag == MB_LLI_TAG_BOOL) {
        *truth = (uint32_t)u != 0;
        return 1;
    }
    if (tag == MB_LLI_TAG_NULL || tag == MB_LLI_TAG_UNDEFINED) {
        *truth = 0;
        return 1;
    }
    return 0;
}

static int lli_ret_tag_ok(int64_t tag)
{
    return tag == MB_LLI_TAG_INT || tag == MB_LLI_TAG_BOOL ||
           tag == MB_LLI_TAG_NULL || tag == MB_LLI_TAG_UNDEFINED;
}

/* little-endian readers, matching the engine's get_u16 / get_i32 */
static uint16_t lli_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static int32_t lli_i32(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return (int32_t)u;
}

/* ------------------------------------------------------------------ */
/* threaded dispatch                                                  */
/* ------------------------------------------------------------------ */
/*
 * Invariant: the logical operand stack is stack[0..sp) followed by the
 * top-of-stack, which lives in the packed `tos` argument (payload low 32
 * bits, tag high 32 bits); every slot in stack[] uses the same packed form.
 *
 *   push(x): *sp++ = pack(tos); tos = x
 *   pop():   v = tos;           tos = *--sp
 *   binary:  op2 = tos; sp--; op1 = *sp; tos = op1 OP op2
 *
 * A binary op therefore writes nothing to the stack array: the result stays
 * in registers until something forces it out.
 */
#define MB_LLI_STACK MB_LLI_MAX_STACK

/* The top of stack is passed as one packed 64-bit value: payload in the low
 * 32 bits, tag in the high 32 bits. Keeping the handler signature at four
 * arguments means all of them travel in registers on Win64 (the fifth integer
 * argument would otherwise be spilled to and reloaded from the stack on every
 * single dispatch). All LLI values are int32/bool/null/undefined payloads. */
typedef void (*MbLliOp)(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                        uint64_t tos);

#define LLI_PACK(u, tag) ((uint64_t)(uint32_t)(u) | ((uint64_t)(uint32_t)(tag) << 32))
#define LLI_PU(t) ((uint64_t)(uint32_t)(t))
#define LLI_PT(t) ((int64_t)((t) >> 32))

static MbLliOp lli_table[256]; /* any byte value must be a valid index */

static void lli_op_invalid(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos);

/* Slow path requested (non-int operand, overflow, TDZ, ...). */
static void lli_deopt(MbLliVM *vm)
{
    vm->deopt = 1;
    vm->error = "deopt";
    vm->halted = 1;
}

/* Ask the embedder whether execution should stop (Ctrl-C, timeout, ...) on a
 * backward branch. Returns 0 when the VM must stop (deopt flag set). */
static int lli_backedge(MbLliVM *vm, const uint8_t *from, const uint8_t *to)
{
    if (LLI_UNLIKELY(to < from && vm->poll)) {
        int interval = vm->poll_interval;
        if (interval <= 0)
            interval = 4096;
        if (--vm->poll_counter <= 0) {
            vm->poll_counter = interval;
            if (vm->poll(vm->poll_opaque)) {
                lli_deopt(vm);
                return 0;
            }
        }
    }
    return 1;
}

/*
 * Contract: a handler receives `pc` pointing AT its own opcode byte, and
 * dispatches to the address of the next opcode's byte. Passing `pc` unchanged
 * (or passing an already-advanced pc while still reading operands relative to
 * the opcode) re-executes the same instruction forever and overflows the
 * operand stack.
 */
#define LLI_DISPATCH(next_pc)                                                 \
    do {                                                                      \
        const uint8_t *lli_next_ = (next_pc);                                 \
        MB_LLI_MUSTTAIL return lli_table[*lli_next_](lli_next_, vm, sp,       \
            (uint64_t)(uint32_t)tos_u | ((uint64_t)(uint32_t)tos_tag << 32)); \
    } while (0)

static void lli_op_invalid(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    (void)pc; (void)sp; (void)tos_u; (void)tos_tag;
    if (!vm->error) vm->error = "invalid opcode";
    vm->halted = 1;
}

/* ---------------- certified untyped subset (1..16) ---------------- */

static void lli_op_nop(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                       uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    LLI_DISPATCH(pc + 1);
}

static void lli_op_push_i32(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                            uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = (uint64_t)(uint32_t)lli_i32(pc + 1);
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 5);
}

static void lli_op_get_loc(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = vm->locals[idx].u;
    tos_tag = vm->locals[idx].tag;
    LLI_DISPATCH(pc + 3);
}

static void lli_op_put_loc(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    vm->locals[idx].u = tos_u;
    vm->locals[idx].tag = tos_tag;
    { uint64_t lli_t_ = *--sp; tos_u = (uint64_t)(uint32_t)lli_t_; tos_tag = (int64_t)(lli_t_ >> 32); }
    LLI_DISPATCH(pc + 3);
}

static void lli_op_inc_loc(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint8_t idx = pc[1];
    int32_t v = (int32_t)vm->locals[idx].u;
    vm->locals[idx].u = (uint64_t)(uint32_t)(v + 1);
    vm->locals[idx].tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 2);
}

static void lli_op_if_false(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                            uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t off = lli_i32(pc + 1);
    MbLliValue cond;
    const uint8_t *next = pc + 5;

    cond.u = tos_u;
    cond.tag = tos_tag;
    { uint64_t lli_t_ = *--sp; tos_u = (uint64_t)(uint32_t)lli_t_; tos_tag = (int64_t)(lli_t_ >> 32); }
    if (!lli_truthy(cond)) next += off;
    if (!lli_backedge(vm, pc, next)) return;
    LLI_DISPATCH(next);
}

static void lli_op_goto(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                        uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t off = lli_i32(pc + 1);
    const uint8_t *next = pc + 5 + off;
    if (!lli_backedge(vm, pc, next)) return;
    LLI_DISPATCH(next);
}

static void lli_op_drop(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                        uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    { uint64_t lli_t_ = *--sp; tos_u = (uint64_t)(uint32_t)lli_t_; tos_tag = (int64_t)(lli_t_ >> 32); }
    LLI_DISPATCH(pc + 1);
}

static void lli_op_dup(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                       uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    *sp++ = LLI_PACK(tos_u, tos_tag);
    LLI_DISPATCH(pc + 1);
}

static void lli_op_undefined(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                             uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = 0;
    tos_tag = MB_LLI_TAG_UNDEFINED;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_add(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                       uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    sp--;
    tos_u = (uint64_t)(uint32_t)((uint32_t)LLI_PU(*sp) + (uint32_t)tos_u);
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_sub(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                       uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    sp--;
    tos_u = (uint64_t)(uint32_t)((uint32_t)LLI_PU(*sp) - (uint32_t)tos_u);
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_mul(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                       uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    sp--;
    tos_u = (uint64_t)(uint32_t)((uint32_t)LLI_PU(*sp) * (uint32_t)tos_u);
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_mod(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                       uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t a, b;
    sp--;
    a = (int32_t)LLI_PU(*sp);
    b = (int32_t)tos_u;
    if (b == 0) {
        tos_u = 0;
        tos_tag = MB_LLI_TAG_UNDEFINED;
    } else if (a == INT32_MIN && b == -1) {
        tos_u = 0; /* avoid C UB; JS result is -0, int lane keeps 0 */
        tos_tag = MB_LLI_TAG_INT;
    } else {
        tos_u = (uint64_t)(uint32_t)(a % b);
        tos_tag = MB_LLI_TAG_INT;
    }
    LLI_DISPATCH(pc + 1);
}

static void lli_op_lt(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                      uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t a, b;
    sp--;
    a = (int32_t)LLI_PU(*sp);
    b = (int32_t)tos_u;
    tos_u = (uint64_t)(a < b ? 1u : 0u);
    tos_tag = MB_LLI_TAG_BOOL;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_return(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                          uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    (void)pc; (void)sp;
    vm->ret.u = tos_u;
    vm->ret.tag = tos_tag;
    vm->halted = 1;
}

/* ---------------- checked ops for engine bytecode (17..) ---------------- */

static void lli_op_checked_nop(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                               uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    LLI_DISPATCH(pc + 1);
}

/* get_arg / get_loc_check behave like get_loc after the checks. */
static void lli_op_get_arg(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = vm->locals[idx].u;
    tos_tag = vm->locals[idx].tag;
    LLI_DISPATCH(pc + 3);
}

static void lli_op_put_arg(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    vm->locals[idx].u = tos_u;
    vm->locals[idx].tag = tos_tag;
    { uint64_t lli_t_ = *--sp; tos_u = (uint64_t)(uint32_t)lli_t_; tos_tag = (int64_t)(lli_t_ >> 32); }
    LLI_DISPATCH(pc + 3);
}

static void lli_op_set_arg(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    vm->locals[idx].u = tos_u;
    vm->locals[idx].tag = tos_tag;
    LLI_DISPATCH(pc + 3);
}

static void lli_op_set_loc(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    vm->locals[idx].u = tos_u;
    vm->locals[idx].tag = tos_tag;
    LLI_DISPATCH(pc + 3);
}

static void lli_op_dec_loc(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint8_t idx = pc[1];
    int32_t v;
    if (LLI_UNLIKELY(vm->locals[idx].tag != MB_LLI_TAG_INT)) { lli_deopt(vm); return; }
    v = (int32_t)vm->locals[idx].u;
    if (LLI_UNLIKELY(v == INT32_MIN)) { lli_deopt(vm); return; }
    vm->locals[idx].u = (uint64_t)(uint32_t)(v - 1);
    vm->locals[idx].tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 2);
}

static void lli_op_add_loc(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                           uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint8_t idx = pc[1];
    int32_t a, b;
    int64_t r;
    if (LLI_UNLIKELY((tos_tag | vm->locals[idx].tag) != MB_LLI_TAG_INT))
        { lli_deopt(vm); return; }
    b = (int32_t)tos_u;
    a = (int32_t)vm->locals[idx].u;
    r = (int64_t)a + b;
    if (LLI_UNLIKELY((uint64_t)(r - (int64_t)INT32_MIN) > 0xFFFFFFFFu))
        { lli_deopt(vm); return; }
    vm->locals[idx].u = (uint64_t)(uint32_t)(int32_t)r;
    vm->locals[idx].tag = MB_LLI_TAG_INT;
    { uint64_t lli_t_ = *--sp; tos_u = (uint64_t)(uint32_t)lli_t_; tos_tag = (int64_t)(lli_t_ >> 32); }
    LLI_DISPATCH(pc + 2);
}

static void lli_op_post_inc(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                            uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t v;
    if (LLI_UNLIKELY(tos_tag != MB_LLI_TAG_INT)) { lli_deopt(vm); return; }
    v = (int32_t)tos_u;
    if (LLI_UNLIKELY(v == INT32_MAX)) { lli_deopt(vm); return; }
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = (uint64_t)(uint32_t)(v + 1);
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_post_dec(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                            uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t v;
    if (LLI_UNLIKELY(tos_tag != MB_LLI_TAG_INT)) { lli_deopt(vm); return; }
    v = (int32_t)tos_u;
    if (LLI_UNLIKELY(v == INT32_MIN)) { lli_deopt(vm); return; }
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = (uint64_t)(uint32_t)(v - 1);
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_get_loc_check(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                                 uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    if (vm->locals[idx].tag == MB_LLI_TAG_UNINITIALIZED) {
        lli_deopt(vm);
        return;
    }
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = vm->locals[idx].u;
    tos_tag = vm->locals[idx].tag;
    LLI_DISPATCH(pc + 3);
}

static void lli_op_put_loc_check(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                                 uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    if (vm->locals[idx].tag == MB_LLI_TAG_UNINITIALIZED) {
        lli_deopt(vm);
        return;
    }
    vm->locals[idx].u = tos_u;
    vm->locals[idx].tag = tos_tag;
    { uint64_t lli_t_ = *--sp; tos_u = (uint64_t)(uint32_t)lli_t_; tos_tag = (int64_t)(lli_t_ >> 32); }
    LLI_DISPATCH(pc + 3);
}

static void lli_op_put_loc_check_init(const uint8_t *pc, MbLliVM *vm,
                                      uint64_t *sp, uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    if (vm->locals[idx].tag != MB_LLI_TAG_UNINITIALIZED) {
        lli_deopt(vm);
        return;
    }
    vm->locals[idx].u = tos_u;
    vm->locals[idx].tag = tos_tag;
    { uint64_t lli_t_ = *--sp; tos_u = (uint64_t)(uint32_t)lli_t_; tos_tag = (int64_t)(lli_t_ >> 32); }
    LLI_DISPATCH(pc + 3);
}

static void lli_op_set_loc_uninit(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                                  uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint16_t idx = lli_u16(pc + 1);
    vm->locals[idx].u = 0;
    vm->locals[idx].tag = MB_LLI_TAG_UNINITIALIZED;
    LLI_DISPATCH(pc + 3);
}

/* Checked int32 binary op: both operands must be INT, else deopt. */
#define LLI_DEF_INT_BIN(fn, OP)                                               \
static void fn(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,                \
               uint64_t tos)                                                  \
{                                                                             \
    uint64_t tos_u = (uint64_t)(uint32_t)tos;                                 \
    int64_t tos_tag = (int64_t)(tos >> 32);                                  \
    int32_t a, b, r;                                                           \
    sp--;                                                                     \
    if (LLI_UNLIKELY((tos_tag | LLI_PT(*sp)) != 0)) { lli_deopt(vm); return; }                  \
    a = (int32_t)LLI_PU(*sp);                                                       \
    b = (int32_t)tos_u;                                                       \
    if (LLI_UNLIKELY(__builtin_ ## OP ## _overflow(a, b, &r))) { lli_deopt(vm); return; }  \
    tos_u = (uint64_t)(uint32_t)r;                                            \
    tos_tag = MB_LLI_TAG_INT;                                                 \
    LLI_DISPATCH(pc + 1);                                                     \
}

/* True when the next instruction consumes TOS in a way that cannot
 * observe the sign of a zero result: add/sub with an int operand
 * (x + -0 == x, x - -0 == x), add_loc, comparisons/equality (-0 == 0,
 * -0 === 0), truthiness, bitwise/shift (ToInt32(-0) == 0), or drop.
 * A -0-producing checked op may then keep int 0 instead of deopting;
 * if the consumer itself deopts (non-int other operand, overflow) the
 * whole function reruns in the interpreter, so semantics stay exact.
 * This is what keeps `s += (-i) % 97` on the fast lane at exact
 * multiples instead of deopting every 97 iterations. */
static int lli_nz_consumer_op(uint8_t op)
{
    switch (op) {
    case MB_LLI_OP_checked_add: case MB_LLI_OP_checked_sub:
    case MB_LLI_OP_add_loc:
    case MB_LLI_OP_checked_lt: case MB_LLI_OP_lte:
    case MB_LLI_OP_gt: case MB_LLI_OP_gte:
    case MB_LLI_OP_eq: case MB_LLI_OP_neq:
    case MB_LLI_OP_strict_eq: case MB_LLI_OP_strict_neq:
    case MB_LLI_OP_shl: case MB_LLI_OP_sar: case MB_LLI_OP_shr:
    case MB_LLI_OP_and: case MB_LLI_OP_xor: case MB_LLI_OP_or:
    case MB_LLI_OP_bitnot: case MB_LLI_OP_lnot:
    case MB_LLI_OP_if_true: case MB_LLI_OP_checked_if_false:
    case MB_LLI_OP_drop:
        return 1;
    default:
        return 0;
    }
}

static int lli_nz_consumer(const uint8_t *pc)
{
    return lli_nz_consumer_op(pc[1]);
}

/* For OP_neg: -0 also stays unobservable through a following
 * push_i32 K; checked_mod/checked_mul whose own result is consumed
 * sign-insensitively (-0 % K == -0, -0 * K == +-0). Without this,
 * `(-i) % 97` would still deopt on the very first iteration (i == 0)
 * of every call. */
static int lli_neg_nz_consumer(const uint8_t *pc)
{
    if (lli_nz_consumer(pc))
        return 1;
    if (pc[1] == MB_LLI_OP_push_i32 &&
        (pc[6] == MB_LLI_OP_checked_mod || pc[6] == MB_LLI_OP_checked_mul))
        return lli_nz_consumer_op(pc[7]);
    if (pc[1] == MB_LLI_OP_checked_mod || pc[1] == MB_LLI_OP_checked_mul)
        return lli_nz_consumer_op(pc[2]);
    return 0;
}

LLI_DEF_INT_BIN(lli_op_c_add, add)
LLI_DEF_INT_BIN(lli_op_c_sub, sub)

static void lli_op_c_mul(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                         uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t a, b, r;
    sp--;
    if (LLI_UNLIKELY((tos_tag | LLI_PT(*sp)) != 0)) { lli_deopt(vm); return; }
    a = (int32_t)LLI_PU(*sp);
    b = (int32_t)tos_u;
    if (LLI_UNLIKELY(__builtin_mul_overflow(a, b, &r))) { lli_deopt(vm); return; }
    if (LLI_UNLIKELY(r == 0 && (a | b) < 0 && !lli_nz_consumer(pc)))
        { lli_deopt(vm); return; } /* -0 */
    tos_u = (uint64_t)(uint32_t)r;
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

/* JS int32 remainder, all signs: C99 % truncates toward zero exactly
 * like JS, sign of the dividend. Returns 0 (deopt) only where the JS
 * result is not an int32: b == 0 -> NaN, exact division of a negative
 * dividend -> -0 (incl. INT32_MIN % -1, also C UB). Power-of-two
 * divisors strength-reduce to a mask on the magnitude. */
static int lli_mod_i32(int32_t a, int32_t b, int32_t *out, int allow_nz)
{
    uint32_t ua, ub, r;
    if (b == 0)
        return 0;
    if (b == INT32_MIN) {
        if (a == INT32_MIN) {
            if (!allow_nz)
                return 0; /* -0 */
            *out = 0;
            return 1;
        }
        *out = a;
        return 1;
    }
    ua = a < 0 ? (uint32_t)(-(int64_t)a) : (uint32_t)a;
    ub = b < 0 ? (uint32_t)-b : (uint32_t)b;
    r = (ub & (ub - 1)) == 0 ? ua & (ub - 1) : ua % ub;
    if (r == 0 && a < 0 && !allow_nz)
        return 0; /* -0 */
    *out = a < 0 ? -(int32_t)r : (int32_t)r;
    return 1;
}

static void lli_op_c_mod(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                         uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t a, b, r;
    sp--;
    if (LLI_UNLIKELY((tos_tag | LLI_PT(*sp)) != 0)) { lli_deopt(vm); return; }
    a = (int32_t)LLI_PU(*sp);
    b = (int32_t)tos_u;
    if (LLI_UNLIKELY(!lli_mod_i32(a, b, &r, lli_nz_consumer(pc)))) { lli_deopt(vm); return; }
    tos_u = (uint64_t)(uint32_t)r;
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

#define LLI_DEF_INT_CMP(fn, CMP)                                              \
static void fn(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,                \
               uint64_t tos)                                                  \
{                                                                             \
    uint64_t tos_u = (uint64_t)(uint32_t)tos;                                 \
    int64_t tos_tag = (int64_t)(tos >> 32);                                  \
    int32_t a, b;                                                             \
    sp--;                                                                     \
    if (LLI_UNLIKELY((tos_tag | LLI_PT(*sp)) != 0)) { lli_deopt(vm); return; }                  \
    a = (int32_t)LLI_PU(*sp);                                                       \
    b = (int32_t)tos_u;                                                       \
    tos_u = (a CMP b) ? 1u : 0u;                                              \
    tos_tag = MB_LLI_TAG_BOOL;                                                \
    LLI_DISPATCH(pc + 1);                                                     \
}

LLI_DEF_INT_CMP(lli_op_c_lt, <)
LLI_DEF_INT_CMP(lli_op_c_lte, <=)
LLI_DEF_INT_CMP(lli_op_c_gt, >)
LLI_DEF_INT_CMP(lli_op_c_gte, >=)
LLI_DEF_INT_CMP(lli_op_c_eq, ==)
LLI_DEF_INT_CMP(lli_op_c_neq, !=)
LLI_DEF_INT_CMP(lli_op_c_strict_eq, ==)
LLI_DEF_INT_CMP(lli_op_c_strict_neq, !=)

static void lli_op_c_shl(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                         uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t a, b;
    sp--;
    if (LLI_UNLIKELY((tos_tag | LLI_PT(*sp)) != 0)) { lli_deopt(vm); return; }
    a = (int32_t)LLI_PU(*sp);
    b = (int32_t)tos_u & 0x1f;
    tos_u = (uint64_t)(uint32_t)((uint32_t)a << b);
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_c_sar(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                         uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t a, b;
    sp--;
    if (LLI_UNLIKELY((tos_tag | LLI_PT(*sp)) != 0)) { lli_deopt(vm); return; }
    a = (int32_t)LLI_PU(*sp);
    b = (int32_t)tos_u & 0x1f;
    tos_u = (uint64_t)(uint32_t)(a >> b);
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_c_shr(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                         uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t a, b;
    uint32_t r;
    sp--;
    if (LLI_UNLIKELY((tos_tag | LLI_PT(*sp)) != 0)) { lli_deopt(vm); return; }
    a = (int32_t)LLI_PU(*sp);
    b = (int32_t)tos_u & 0x1f;
    r = (uint32_t)a >> b;
    /* Engine's mbjs_uint32() promotes results > INT32_MAX to float64. */
    if (LLI_UNLIKELY(r > INT32_MAX)) { lli_deopt(vm); return; }
    tos_u = (uint64_t)r;
    tos_tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 1);
}

#define LLI_DEF_INT_LOGIC(fn, OP)                                             \
static void fn(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,                \
               uint64_t tos)                               \
{                                                                             \
    uint64_t tos_u = (uint64_t)(uint32_t)tos;                                 \
    int64_t tos_tag = (int64_t)(tos >> 32);                                  \
    int32_t a, b;                                                             \
    sp--;                                                                     \
    if (LLI_UNLIKELY((tos_tag | LLI_PT(*sp)) != 0)) { lli_deopt(vm); return; }                  \
    a = (int32_t)LLI_PU(*sp);                                                       \
    b = (int32_t)tos_u;                                                       \
    tos_u = (uint64_t)(uint32_t)(a OP b);                                     \
    tos_tag = MB_LLI_TAG_INT;                                                 \
    LLI_DISPATCH(pc + 1);                                                     \
}

LLI_DEF_INT_LOGIC(lli_op_c_and, &)
LLI_DEF_INT_LOGIC(lli_op_c_xor, ^)
LLI_DEF_INT_LOGIC(lli_op_c_or, |)

static void lli_op_c_inc_loc(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                             uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    uint8_t idx = pc[1];
    int32_t v;
    if (LLI_UNLIKELY(vm->locals[idx].tag != MB_LLI_TAG_INT)) { lli_deopt(vm); return; }
    v = (int32_t)vm->locals[idx].u;
    if (LLI_UNLIKELY(v == INT32_MAX)) { lli_deopt(vm); return; }
    vm->locals[idx].u = (uint64_t)(uint32_t)(v + 1);
    vm->locals[idx].tag = MB_LLI_TAG_INT;
    LLI_DISPATCH(pc + 2);
}

static void lli_op_c_neg(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                         uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t a;
    if (LLI_UNLIKELY(tos_tag != MB_LLI_TAG_INT)) { lli_deopt(vm); return; }
    a = (int32_t)tos_u;
    /* -0.0 and -(INT32_MIN) are float64 results in the engine. */
    if (LLI_UNLIKELY(a == INT32_MIN || (a == 0 && !lli_neg_nz_consumer(pc)))) { lli_deopt(vm); return; }
    tos_u = (uint64_t)(uint32_t)(-a);
    LLI_DISPATCH(pc + 1);
}

static void lli_op_c_bitnot(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                            uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    if (LLI_UNLIKELY(tos_tag != MB_LLI_TAG_INT)) { lli_deopt(vm); return; }
    tos_u = (uint64_t)(uint32_t)(~(int32_t)tos_u);
    LLI_DISPATCH(pc + 1);
}

static void lli_op_c_lnot(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                          uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int truth;
    if (LLI_UNLIKELY(!lli_cond_checked(tos_u, tos_tag, &truth))) { lli_deopt(vm); return; }
    tos_u = truth ? 0u : 1u;
    tos_tag = MB_LLI_TAG_BOOL;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_c_if_false(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                              uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t off = lli_i32(pc + 1);
    int truth;
    const uint8_t *next = pc + 5;
    if (LLI_UNLIKELY(!lli_cond_checked(tos_u, tos_tag, &truth))) { lli_deopt(vm); return; }
    { uint64_t lli_t_ = *--sp; tos_u = (uint64_t)(uint32_t)lli_t_; tos_tag = (int64_t)(lli_t_ >> 32); }
    if (!truth) next += off;
    if (!lli_backedge(vm, pc, next)) return;
    LLI_DISPATCH(next);
}

static void lli_op_c_if_true(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                             uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    int32_t off = lli_i32(pc + 1);
    int truth;
    const uint8_t *next = pc + 5;
    if (LLI_UNLIKELY(!lli_cond_checked(tos_u, tos_tag, &truth))) { lli_deopt(vm); return; }
    { uint64_t lli_t_ = *--sp; tos_u = (uint64_t)(uint32_t)lli_t_; tos_tag = (int64_t)(lli_t_ >> 32); }
    if (truth) next += off;
    if (!lli_backedge(vm, pc, next)) return;
    LLI_DISPATCH(next);
}

static void lli_op_c_return(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                            uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    (void)pc; (void)sp;
    if (LLI_UNLIKELY(!lli_ret_tag_ok(tos_tag))) { lli_deopt(vm); return; }
    vm->ret.u = tos_u;
    vm->ret.tag = tos_tag;
    vm->halted = 1;
}

static void lli_op_true(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                        uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = 1u;
    tos_tag = MB_LLI_TAG_BOOL;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_false(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                         uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = 0u;
    tos_tag = MB_LLI_TAG_BOOL;
    LLI_DISPATCH(pc + 1);
}

static void lli_op_null(const uint8_t *pc, MbLliVM *vm, uint64_t *sp,
                        uint64_t tos)
{
    uint64_t tos_u = (uint64_t)(uint32_t)tos;
    int64_t tos_tag = (int64_t)(tos >> 32);
    *sp++ = LLI_PACK(tos_u, tos_tag);
    tos_u = 0u;
    tos_tag = MB_LLI_TAG_NULL;
    LLI_DISPATCH(pc + 1);
}

static void lli_init_table(void)
{
    static int done;
    int i;

    if (done) return;
    for (i = 0; i < 256; i++) lli_table[i] = lli_op_invalid;
    lli_table[MB_LLI_OP_nop]          = lli_op_nop;
    lli_table[MB_LLI_OP_push_i32]     = lli_op_push_i32;
    lli_table[MB_LLI_OP_get_loc]      = lli_op_get_loc;
    lli_table[MB_LLI_OP_put_loc]      = lli_op_put_loc;
    lli_table[MB_LLI_OP_if_false]     = lli_op_if_false;
    lli_table[MB_LLI_OP_goto]         = lli_op_goto;
    lli_table[MB_LLI_OP_inc_loc]      = lli_op_inc_loc;
    lli_table[MB_LLI_OP_add]          = lli_op_add;
    lli_table[MB_LLI_OP_mul]          = lli_op_mul;
    lli_table[MB_LLI_OP_mod]          = lli_op_mod;
    lli_table[MB_LLI_OP_lt]           = lli_op_lt;
    lli_table[MB_LLI_OP_return]       = lli_op_return;
    lli_table[MB_LLI_OP_drop]         = lli_op_drop;
    lli_table[MB_LLI_OP_dup]          = lli_op_dup;
    lli_table[MB_LLI_OP_undefined]    = lli_op_undefined;
    lli_table[MB_LLI_OP_sub]          = lli_op_sub;

    lli_table[MB_LLI_OP_checked_nop]  = lli_op_checked_nop;
    lli_table[MB_LLI_OP_get_arg]      = lli_op_get_arg;
    lli_table[MB_LLI_OP_put_arg]      = lli_op_put_arg;
    lli_table[MB_LLI_OP_set_arg]      = lli_op_set_arg;
    lli_table[MB_LLI_OP_set_loc]      = lli_op_set_loc;
    lli_table[MB_LLI_OP_dec_loc]      = lli_op_dec_loc;
    lli_table[MB_LLI_OP_add_loc]      = lli_op_add_loc;
    lli_table[MB_LLI_OP_post_inc]     = lli_op_post_inc;
    lli_table[MB_LLI_OP_post_dec]     = lli_op_post_dec;
    lli_table[MB_LLI_OP_get_loc_check] = lli_op_get_loc_check;
    lli_table[MB_LLI_OP_put_loc_check] = lli_op_put_loc_check;
    lli_table[MB_LLI_OP_put_loc_check_init] = lli_op_put_loc_check_init;
    lli_table[MB_LLI_OP_set_loc_uninit] = lli_op_set_loc_uninit;
    lli_table[MB_LLI_OP_lte]          = lli_op_c_lte;
    lli_table[MB_LLI_OP_gt]           = lli_op_c_gt;
    lli_table[MB_LLI_OP_gte]          = lli_op_c_gte;
    lli_table[MB_LLI_OP_eq]           = lli_op_c_eq;
    lli_table[MB_LLI_OP_neq]          = lli_op_c_neq;
    lli_table[MB_LLI_OP_strict_eq]    = lli_op_c_strict_eq;
    lli_table[MB_LLI_OP_strict_neq]   = lli_op_c_strict_neq;
    lli_table[MB_LLI_OP_shl]          = lli_op_c_shl;
    lli_table[MB_LLI_OP_sar]          = lli_op_c_sar;
    lli_table[MB_LLI_OP_shr]          = lli_op_c_shr;
    lli_table[MB_LLI_OP_and]          = lli_op_c_and;
    lli_table[MB_LLI_OP_xor]          = lli_op_c_xor;
    lli_table[MB_LLI_OP_or]           = lli_op_c_or;
    lli_table[MB_LLI_OP_neg]          = lli_op_c_neg;
    lli_table[MB_LLI_OP_bitnot]       = lli_op_c_bitnot;
    lli_table[MB_LLI_OP_lnot]         = lli_op_c_lnot;
    lli_table[MB_LLI_OP_if_true]      = lli_op_c_if_true;
    lli_table[MB_LLI_OP_true]         = lli_op_true;
    lli_table[MB_LLI_OP_false]        = lli_op_false;
    lli_table[MB_LLI_OP_null]         = lli_op_null;
    lli_table[MB_LLI_OP_checked_if_false] = lli_op_c_if_false;
    lli_table[MB_LLI_OP_checked_add]  = lli_op_c_add;
    lli_table[MB_LLI_OP_checked_sub]  = lli_op_c_sub;
    lli_table[MB_LLI_OP_checked_mul]  = lli_op_c_mul;
    lli_table[MB_LLI_OP_checked_mod]  = lli_op_c_mod;
    lli_table[MB_LLI_OP_checked_lt]   = lli_op_c_lt;
    lli_table[MB_LLI_OP_checked_return] = lli_op_c_return;
    lli_table[MB_LLI_OP_checked_inc_loc] = lli_op_c_inc_loc;
    done = 1;
}

/* Checked dispatch entry: the first opcode is always checked_nop for programs
 * produced by mb_lli_compile_mbjs(), so route it to the checked handler. The
 * plain OP_if_false / OP_return / OP_add opcodes keep their untyped meaning
 * because the certified micro-benchmark program uses them directly. */
void mb_lli_exec_threaded(MbLliVM *vm, const uint8_t *code)
{
    uint64_t stack[MB_LLI_STACK];
    const uint8_t *pc = code;

    if (!vm || !code) return;
    /* The per-instruction budget guard is only active when the embedder asks
     * for it; the reference switch interpreter enforces it exactly (same
     * counter, same error) without putting a load+test on the hot dispatch
     * path of every single opcode in the threaded interpreter. */
    if (vm->max_steps > 0) {
        mb_lli_exec_switch(vm, code);
        return;
    }
    lli_init_table();
    vm->halted = 0;
    vm->deopt = 0;
    vm->error = NULL;
    vm->steps = 0;
    if (vm->poll_counter <= 0)
        vm->poll_counter = vm->poll_interval > 0 ? vm->poll_interval : 4096;

    /* handler receives pc AT its opcode, per the dispatch contract */
    lli_table[*pc](pc, vm, stack,
                    (uint64_t)MB_LLI_TAG_UNDEFINED << 32);
}

/* ------------------------------------------------------------------ */
/* reference: plain switch interpreter over the same bytecode         */
/* ------------------------------------------------------------------ */

void mb_lli_exec_switch(MbLliVM *vm, const uint8_t *code)
{
    MbLliValue stack[MB_LLI_STACK];
    MbLliValue *sp = stack;
    MbLliValue tos = lli_undef();
    const uint8_t *pc = code;

    if (!vm || !code) return;
    vm->halted = 0;
    vm->deopt = 0;
    vm->error = NULL;
    vm->steps = 0;
    if (vm->poll_counter <= 0)
        vm->poll_counter = vm->poll_interval > 0 ? vm->poll_interval : 4096;

    for (;;) {
        if (vm->max_steps > 0 && ++vm->steps > vm->max_steps) {
            vm->error = "instruction budget exceeded";
            vm->halted = 1;
            return;
        }
        switch (*pc) {
        /* ---------------- certified untyped subset ---------------- */
        case MB_LLI_OP_nop:
        case MB_LLI_OP_checked_nop:
            pc += 1;
            break;
        case MB_LLI_OP_push_i32:
            *sp++ = tos;
            tos = lli_int(lli_i32(pc + 1));
            pc += 5;
            break;
        case MB_LLI_OP_get_loc:
        case MB_LLI_OP_get_arg:
            *sp++ = tos;
            tos = vm->locals[lli_u16(pc + 1)];
            pc += 3;
            break;
        case MB_LLI_OP_get_loc_check: {
            uint16_t idx = lli_u16(pc + 1);
            if (vm->locals[idx].tag == MB_LLI_TAG_UNINITIALIZED) {
                lli_deopt(vm);
                return;
            }
            *sp++ = tos;
            tos = vm->locals[idx];
            pc += 3;
            break;
        }
        case MB_LLI_OP_put_loc:
        case MB_LLI_OP_put_arg:
            vm->locals[lli_u16(pc + 1)] = tos;
            tos = *--sp;
            pc += 3;
            break;
        case MB_LLI_OP_put_loc_check:
        case MB_LLI_OP_put_loc_check_init: {
            uint16_t idx = lli_u16(pc + 1);
            int is_uninit = vm->locals[idx].tag == MB_LLI_TAG_UNINITIALIZED;
            int want_uninit = (*pc == MB_LLI_OP_put_loc_check_init);
            if (is_uninit != want_uninit) {
                lli_deopt(vm);
                return;
            }
            vm->locals[idx] = tos;
            tos = *--sp;
            pc += 3;
            break;
        }
        case MB_LLI_OP_set_loc_uninit: {
            uint16_t idx = lli_u16(pc + 1);
            vm->locals[idx].u = 0;
            vm->locals[idx].tag = MB_LLI_TAG_UNINITIALIZED;
            pc += 3;
            break;
        }
        case MB_LLI_OP_set_loc:
        case MB_LLI_OP_set_arg:
            vm->locals[lli_u16(pc + 1)] = tos;
            pc += 3;
            break;
        case MB_LLI_OP_inc_loc:
            vm->locals[pc[1]] = lli_int(lli_as_i32(vm->locals[pc[1]]) + 1);
            pc += 2;
            break;
        case MB_LLI_OP_dec_loc: {
            uint8_t idx = pc[1];
            if (vm->locals[idx].tag != MB_LLI_TAG_INT ||
                (int32_t)vm->locals[idx].u == INT32_MIN) {
                lli_deopt(vm);
                return;
            }
            vm->locals[idx] = lli_int((int32_t)vm->locals[idx].u - 1);
            pc += 2;
            break;
        }
        case MB_LLI_OP_add_loc: {
            uint8_t idx = pc[1];
            int32_t a, b;
            int64_t r;
            if (tos.tag != MB_LLI_TAG_INT ||
                vm->locals[idx].tag != MB_LLI_TAG_INT) {
                lli_deopt(vm);
                return;
            }
            a = (int32_t)vm->locals[idx].u;
            b = (int32_t)tos.u;
            r = (int64_t)a + b;
            if (r < INT32_MIN || r > INT32_MAX) {
                lli_deopt(vm);
                return;
            }
            vm->locals[idx] = lli_int((int32_t)r);
            tos = *--sp;
            pc += 2;
            break;
        }
        case MB_LLI_OP_post_inc:
        case MB_LLI_OP_post_dec: {
            int32_t v;
            if (tos.tag != MB_LLI_TAG_INT) {
                lli_deopt(vm);
                return;
            }
            v = (int32_t)tos.u;
            if ((*pc == MB_LLI_OP_post_inc && v == INT32_MAX) ||
                (*pc == MB_LLI_OP_post_dec && v == INT32_MIN)) {
                lli_deopt(vm);
                return;
            }
            *sp++ = tos;
            tos = lli_int(*pc == MB_LLI_OP_post_inc ? v + 1 : v - 1);
            pc += 1;
            break;
        }
        case MB_LLI_OP_if_false: {
            int32_t off = lli_i32(pc + 1);
            MbLliValue cond = tos;
            const uint8_t *from = pc;
            tos = *--sp;
            pc += 5;
            if (!lli_truthy(cond)) pc += off;
            if (!lli_backedge(vm, from, pc)) return;
            break;
        }
        case MB_LLI_OP_goto: {
            const uint8_t *from = pc;
            pc += 5 + lli_i32(pc + 1);
            if (!lli_backedge(vm, from, pc)) return;
            break;
        }
        case MB_LLI_OP_drop:
            tos = *--sp;
            pc += 1;
            break;
        case MB_LLI_OP_dup:
            *sp++ = tos;
            pc += 1;
            break;
        case MB_LLI_OP_undefined:
            *sp++ = tos;
            tos = lli_undef();
            pc += 1;
            break;
        case MB_LLI_OP_true:
        case MB_LLI_OP_false:
        case MB_LLI_OP_null: {
            MbLliValue nv;
            nv = lli_undef();
            if (*pc == MB_LLI_OP_true) nv = lli_bool(1);
            else if (*pc == MB_LLI_OP_false) nv = lli_bool(0);
            else if (*pc == MB_LLI_OP_null) nv.tag = MB_LLI_TAG_NULL;
            *sp++ = tos;
            tos = nv;
            pc += 1;
            break;
        }
        case MB_LLI_OP_add:
        case MB_LLI_OP_sub:
        case MB_LLI_OP_mul:
        case MB_LLI_OP_mod:
        case MB_LLI_OP_lt: {
            uint8_t op = *pc;
            MbLliValue op1;
            if (op == MB_LLI_OP_mod) {
                int32_t b = (int32_t)tos.u;
                sp--;
                op1 = *sp;
                tos = (b == 0) ? lli_undef()
                      : (lli_as_i32(op1) == INT32_MIN && b == -1)
                          ? lli_int(0) /* avoid C UB */
                          : lli_int(lli_as_i32(op1) % b);
            } else if (op == MB_LLI_OP_lt) {
                int32_t b = (int32_t)tos.u;
                sp--;
                op1 = *sp;
                tos.tag = MB_LLI_TAG_BOOL;
                tos.u = (uint64_t)(lli_as_i32(op1) < b ? 1u : 0u);
            } else {
                uint32_t b = (uint32_t)tos.u;
                sp--;
                op1 = *sp;
                if (op == MB_LLI_OP_add)
                    tos.u = (uint64_t)(uint32_t)((uint32_t)op1.u + b);
                else if (op == MB_LLI_OP_sub)
                    tos.u = (uint64_t)(uint32_t)((uint32_t)op1.u - b);
                else
                    tos.u = (uint64_t)(uint32_t)((uint32_t)op1.u * b);
                tos.tag = MB_LLI_TAG_INT;
            }
            pc += 1;
            break;
        }
        /* ---------------- checked ops ---------------- */
        case MB_LLI_OP_lte:
        case MB_LLI_OP_gt:
        case MB_LLI_OP_gte:
        case MB_LLI_OP_eq:
        case MB_LLI_OP_neq:
        case MB_LLI_OP_strict_eq:
        case MB_LLI_OP_strict_neq:
        case MB_LLI_OP_shl:
        case MB_LLI_OP_sar:
        case MB_LLI_OP_shr:
        case MB_LLI_OP_and:
        case MB_LLI_OP_xor:
        case MB_LLI_OP_or: {
            uint8_t op = *pc;
            int32_t a, b = 0;
            MbLliValue op1;
            if (tos.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            sp--;
            op1 = *sp;
            if (op1.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            a = (int32_t)op1.u;
            b = (int32_t)tos.u;
            switch (op) {
            case MB_LLI_OP_lte: tos = lli_bool(a <= b); break;
            case MB_LLI_OP_gt:  tos = lli_bool(a > b); break;
            case MB_LLI_OP_gte: tos = lli_bool(a >= b); break;
            case MB_LLI_OP_eq:
            case MB_LLI_OP_strict_eq: tos = lli_bool(a == b); break;
            case MB_LLI_OP_neq:
            case MB_LLI_OP_strict_neq: tos = lli_bool(a != b); break;
            case MB_LLI_OP_shl: tos = lli_int((int32_t)((uint32_t)a << (b & 31))); break;
            case MB_LLI_OP_sar: tos = lli_int(a >> (b & 31)); break;
            case MB_LLI_OP_shr: {
                uint32_t r = (uint32_t)a >> (b & 31);
                if (r > INT32_MAX) { lli_deopt(vm); return; }
                tos = lli_int((int32_t)r);
                break;
            }
            case MB_LLI_OP_and: tos = lli_int(a & b); break;
            case MB_LLI_OP_xor: tos = lli_int(a ^ b); break;
            default: tos = lli_int(a | b); break;
            }
            pc += 1;
            break;
        }
        case MB_LLI_OP_neg: {
            int32_t a;
            if (tos.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            a = (int32_t)tos.u;
            if (a == INT32_MIN || (a == 0 && !lli_neg_nz_consumer(pc))) { lli_deopt(vm); return; }
            tos = lli_int(-a);
            pc += 1;
            break;
        }
        case MB_LLI_OP_bitnot:
            if (tos.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            tos = lli_int(~(int32_t)tos.u);
            pc += 1;
            break;
        case MB_LLI_OP_lnot: {
            int truth;
            if (!lli_cond_checked(tos.u, tos.tag, &truth)) {
                lli_deopt(vm);
                return;
            }
            tos = lli_bool(!truth);
            pc += 1;
            break;
        }
        case MB_LLI_OP_if_true: {
            int is_true = 1;
            int32_t off = lli_i32(pc + 1);
            int truth;
            const uint8_t *from = pc;
            if (!lli_cond_checked(tos.u, tos.tag, &truth)) {
                lli_deopt(vm);
                return;
            }
            tos = *--sp;
            pc += 5;
            if (truth == is_true) pc += off;
            if (!lli_backedge(vm, from, pc)) return;
            break;
        }
        case MB_LLI_OP_checked_if_false: {
            int32_t off = lli_i32(pc + 1);
            int truth;
            const uint8_t *from = pc;
            if (!lli_cond_checked(tos.u, tos.tag, &truth)) {
                lli_deopt(vm);
                return;
            }
            tos = *--sp;
            pc += 5;
            if (!truth) pc += off;
            if (!lli_backedge(vm, from, pc)) return;
            break;
        }
        case MB_LLI_OP_checked_add: {
            int32_t a, b;
            int64_t r;
            MbLliValue op1;
            if (tos.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            op1 = *--sp;
            if (op1.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            a = (int32_t)op1.u;
            b = (int32_t)tos.u;
            r = (int64_t)a + b;
            if (LLI_UNLIKELY((uint64_t)(r - (int64_t)INT32_MIN) > 0xFFFFFFFFu))
                { lli_deopt(vm); return; }
            tos = lli_int((int32_t)r);
            pc += 1;
            break;
        }
        case MB_LLI_OP_checked_sub: {
            int32_t a, b;
            int64_t r;
            MbLliValue op1;
            if (tos.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            op1 = *--sp;
            if (op1.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            a = (int32_t)op1.u;
            b = (int32_t)tos.u;
            r = (int64_t)a - b;
            if (LLI_UNLIKELY((uint64_t)(r - (int64_t)INT32_MIN) > 0xFFFFFFFFu))
                { lli_deopt(vm); return; }
            tos = lli_int((int32_t)r);
            pc += 1;
            break;
        }
        case MB_LLI_OP_checked_mul: {
            int32_t a, b;
            int64_t r;
            MbLliValue op1;
            if (tos.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            op1 = *--sp;
            if (op1.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            a = (int32_t)op1.u;
            b = (int32_t)tos.u;
            r = (int64_t)a * b;
            if (LLI_UNLIKELY((uint64_t)(r - (int64_t)INT32_MIN) > 0xFFFFFFFFu))
                { lli_deopt(vm); return; }
            if (r == 0 && (a | b) < 0 && !lli_nz_consumer(pc)) { lli_deopt(vm); return; }
            tos = lli_int((int32_t)r);
            pc += 1;
            break;
        }
        case MB_LLI_OP_checked_mod: {
            int32_t a, b, r;
            MbLliValue op1;
            if (tos.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            op1 = *--sp;
            if (op1.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            a = (int32_t)op1.u;
            b = (int32_t)tos.u;
            if (!lli_mod_i32(a, b, &r, lli_nz_consumer(pc))) { lli_deopt(vm); return; }
            tos = lli_int(r);
            pc += 1;
            break;
        }
        case MB_LLI_OP_checked_lt: {
            int32_t a, b;
            MbLliValue op1;
            if (tos.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            op1 = *--sp;
            if (op1.tag != MB_LLI_TAG_INT) { lli_deopt(vm); return; }
            a = (int32_t)op1.u;
            b = (int32_t)tos.u;
            tos = lli_bool(a < b);
            pc += 1;
            break;
        }
        case MB_LLI_OP_checked_inc_loc: {
            uint8_t idx = pc[1];
            int32_t v;
            if (vm->locals[idx].tag != MB_LLI_TAG_INT) {
                lli_deopt(vm);
                return;
            }
            v = (int32_t)vm->locals[idx].u;
            if (v == INT32_MAX) { lli_deopt(vm); return; }
            vm->locals[idx] = lli_int(v + 1);
            pc += 2;
            break;
        }
        case MB_LLI_OP_checked_return:
            if (!lli_ret_tag_ok(tos.tag)) { lli_deopt(vm); return; }
            vm->ret = tos;
            vm->halted = 1;
            return;
        case MB_LLI_OP_return:
            vm->ret = tos;
            vm->halted = 1;
            return;
        default:
            vm->error = "invalid opcode";
            vm->halted = 1;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* tiny assembler for the benchmark program                           */
/* ------------------------------------------------------------------ */

static size_t emit_u8(uint8_t *out, size_t p, uint8_t v)
{
    out[p] = v;
    return p + 1;
}

static size_t emit_u16(uint8_t *out, size_t p, uint16_t v)
{
    out[p] = (uint8_t)(v & 0xff);
    out[p + 1] = (uint8_t)(v >> 8);
    return p + 2;
}

static size_t emit_i32(uint8_t *out, size_t p, int32_t v)
{
    uint32_t u = (uint32_t)v;
    out[p] = (uint8_t)(u & 0xff);
    out[p + 1] = (uint8_t)((u >> 8) & 0xff);
    out[p + 2] = (uint8_t)((u >> 16) & 0xff);
    out[p + 3] = (uint8_t)((u >> 24) & 0xff);
    return p + 4;
}

/*
 * Emits:  locals[2]=n ; locals[3]=mod ; i=locals[1]=0 ; s=locals[0]=0
 *         loop: s = (s*31 + i) % mod ; i++ ; while i < n
 *         return s
 * Branch offsets are relative to the byte after the instruction, exactly as
 * MochiBerry encodes OP_if_false / OP_goto.
 */
size_t mb_lli_build_mod_loop(uint8_t *out, size_t cap, int32_t n, int32_t mod)
{
    size_t p = 0;
    size_t goto_patch, iffalse_patch, top;

    if (!out || cap < 64) return 0;

    p = emit_u8(out, p, MB_LLI_OP_push_i32);
    p = emit_i32(out, p, n);
    p = emit_u8(out, p, MB_LLI_OP_put_loc);
    p = emit_u16(out, p, 2);

    p = emit_u8(out, p, MB_LLI_OP_push_i32);
    p = emit_i32(out, p, mod);
    p = emit_u8(out, p, MB_LLI_OP_put_loc);
    p = emit_u16(out, p, 3);

    p = emit_u8(out, p, MB_LLI_OP_push_i32);
    p = emit_i32(out, p, 0);
    p = emit_u8(out, p, MB_LLI_OP_put_loc);
    p = emit_u16(out, p, 1);

    p = emit_u8(out, p, MB_LLI_OP_push_i32);
    p = emit_i32(out, p, 0);
    p = emit_u8(out, p, MB_LLI_OP_put_loc);
    p = emit_u16(out, p, 0);

    top = p;
    p = emit_u8(out, p, MB_LLI_OP_get_loc);
    p = emit_u16(out, p, 1);
    p = emit_u8(out, p, MB_LLI_OP_get_loc);
    p = emit_u16(out, p, 2);
    p = emit_u8(out, p, MB_LLI_OP_lt);
    p = emit_u8(out, p, MB_LLI_OP_if_false);
    iffalse_patch = p;
    p = emit_i32(out, p, 0);

    p = emit_u8(out, p, MB_LLI_OP_get_loc);
    p = emit_u16(out, p, 0);
    p = emit_u8(out, p, MB_LLI_OP_push_i32);
    p = emit_i32(out, p, 31);
    p = emit_u8(out, p, MB_LLI_OP_mul);
    p = emit_u8(out, p, MB_LLI_OP_get_loc);
    p = emit_u16(out, p, 1);
    p = emit_u8(out, p, MB_LLI_OP_add);
    p = emit_u8(out, p, MB_LLI_OP_get_loc);
    p = emit_u16(out, p, 3);
    p = emit_u8(out, p, MB_LLI_OP_mod);
    p = emit_u8(out, p, MB_LLI_OP_put_loc);
    p = emit_u16(out, p, 0);

    p = emit_u8(out, p, MB_LLI_OP_inc_loc);
    p = emit_u8(out, p, 1);

    p = emit_u8(out, p, MB_LLI_OP_goto);
    goto_patch = p;
    p = emit_i32(out, p, 0);

    p = emit_u8(out, p, MB_LLI_OP_get_loc);
    p = emit_u16(out, p, 0);
    p = emit_u8(out, p, MB_LLI_OP_return);

    {
        int32_t back = (int32_t)top - (int32_t)(goto_patch + 4);
        /* exit block is the last two instructions: get_loc (3 bytes) plus
         * return (1 byte), so it starts at p-4 - not p-3, which lands on the
         * `return` opcode's operand area and makes the branch jump into data.
         * Verified by dumping the emitted bytes for a 3-iteration program. */
        int32_t fwd = (int32_t)(p - 4) - (int32_t)(iffalse_patch + 4);
        uint32_t ub = (uint32_t)back, uf = (uint32_t)fwd;
        out[goto_patch + 0] = (uint8_t)(ub & 0xff);
        out[goto_patch + 1] = (uint8_t)((ub >> 8) & 0xff);
        out[goto_patch + 2] = (uint8_t)((ub >> 16) & 0xff);
        out[goto_patch + 3] = (uint8_t)((ub >> 24) & 0xff);
        out[iffalse_patch + 0] = (uint8_t)(uf & 0xff);
        out[iffalse_patch + 1] = (uint8_t)((uf >> 8) & 0xff);
        out[iffalse_patch + 2] = (uint8_t)((uf >> 16) & 0xff);
        out[iffalse_patch + 3] = (uint8_t)((uf >> 24) & 0xff);
    }
    return p;
}
