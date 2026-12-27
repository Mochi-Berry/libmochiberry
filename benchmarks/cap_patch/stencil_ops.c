/*
 * Per-opcode stencils for the copy-and-patch prototype.
 *
 * Fixed calling convention inside a trace:
 *   r15 = Ctx*  (locals[8] at +0, stack[64] at +64)
 *   r13 = value-stack index (TOP slot)
 *
 * Dispatch is POSITION-INDEPENDENT: stencils are copied back-to-back into one
 * executable buffer and each ends with `jmp rel32` to the next. gen_stencils.py
 * extracts the real machine bytes; the harness finds each hole by its unique
 * marker dword and patches ONLY the rel32 displacement (and the baked-in
 * immediates for pushi/load/store). No compiler runs at runtime.
 *
 * Holes (marker dwords, findable in the byte stream):
 *   HOLE_IMM   0x5a5a0001  pushi immediate operand
 *   HOLE_SLOT  0x5a5a0003  load/store local slot index
 *   HOLE_JMP   0x2aaaaaaa  rel32 displacement (jmp taken-target / fallthrough next)
 *   HOLE_TAKEN 0x2aaaaaab  rel32 -> jlt taken-target
 *
 * A `jmp <hex>` in inline asm assembles as rel32 with the raw marker as its
 * displacement; gen_stencils.py/harness search for that dword and rewrite it.
 */
#include <stdint.h>
#include <stddef.h>

typedef struct {
    int64_t locals[8];
    int64_t stack[64];
    int64_t sp;
} CP_Ctx;

__attribute__((naked, section(".stencil.entry")))
void cp_entry(void) {
    __asm__ volatile(
        /* Save EVERY Win64 callee-saved register (rbx rbp rdi rsi r12-r15).
         * gcc -O2 parks main's locals in these; a trace that only saved
         * r15/rbp/rbx corrupted them and turned `expect=1346269` into 1. */
        "push %r15              \n"
        "push %r14              \n"
        "push %r13              \n"
        "push %r12              \n"
        "push %rbp              \n"
        "push %rbx              \n"
        "push %rsi              \n"
        "push %rdi              \n"
        "mov  %rcx, %r15        \n"   /* Win64: ctx in rcx */
        "xor  %r13, %r13        \n"   /* r13=0 (empty stack), r13 TOPS at slot */
        "jmp  0x2aaaaaaa        \n"   /* HOLE_JMP -> first real stencil */
    );
}

/* r13 convention: r13 POINTS AT the top slot (so store/add/sub/jlt read
 * slot r13 directly, and the entry starts r13=0 = empty). A push must
 * therefore bump r13 BEFORE writing slot r13; write-then-add leaves r13
 * one past the top and every consumer reads the wrong slot.
 *
 * Binary ops pop TWO values and push ONE, so they must net `sub $1`
 * (the two reads + one write = r13 drops by exactly 1). A bare `sub $1`
 * after two reads and one write is CORRECT: r13 was top of b, becomes
 * top of the result. But JLT pops two and pushes NONE -> `sub $2`. */
__attribute__((naked, section(".stencil.pushi")))
void cp_pushi(void) {
    __asm__ volatile(
        "add  $1, %r13          \n"
        "mov  $0x5a5a0001, %ecx \n"   /* HOLE_IMM */
        "mov  %ecx, 64(%r15,%r13,8) \n"
        "jmp  0x2aaaaaaa        \n"   /* HOLE_JMP -> next */
    );
}

__attribute__((naked, section(".stencil.load")))
void cp_load(void) {
    __asm__ volatile(
        "add  $1, %r13          \n"
        "mov  $0x5a5a0003, %ecx \n"   /* HOLE_SLOT */
        "mov  (%r15,%rcx,8), %rcx \n"
        "mov  %rcx, 64(%r15,%r13,8) \n"
        "jmp  0x2aaaaaaa        \n"
    );
}

__attribute__((naked, section(".stencil.store")))
void cp_store(void) {
    __asm__ volatile(
        "mov  64(%r15,%r13,8), %rcx \n"
        "mov  $0x5a5a0003, %edx \n"   /* HOLE_SLOT */
        "mov  %rcx, (%r15,%rdx,8) \n"
        "sub  $1, %r13          \n"
        "jmp  0x2aaaaaaa        \n"
    );
}

__attribute__((naked, section(".stencil.add")))
void cp_add(void) {
    __asm__ volatile(
        "lea  64(%r15), %rcx    \n"
        "mov  (%rcx,%r13,8), %rbx \n"    /* b = top */
        "sub  $1, %r13          \n"      /* pop2 push1 -> net -1 */
        "add  %rbx, (%rcx,%r13,8) \n"    /* a += b, result stays in slot r13 */
        "jmp  0x2aaaaaaa        \n"
    );
}

__attribute__((naked, section(".stencil.sub")))
void cp_sub(void) {
    __asm__ volatile(
        "lea  64(%r15), %rcx    \n"
        "mov  (%rcx,%r13,8), %rbx \n"    /* b = top */
        "sub  $1, %r13          \n"      /* pop2 push1 -> net -1 */
        "sub  %rbx, (%rcx,%r13,8) \n"    /* a -= b */
        "jmp  0x2aaaaaaa        \n"
    );
}

__attribute__((naked, section(".stencil.jmp")))
void cp_jmp(void) {
    __asm__ volatile(
        "jmp  0x2aaaaaaa        \n"   /* HOLE_JMP -> target stencil */
    );
}

/* ---- fused superblocks (peephole, no r13 traffic) ----------------------
 * These collapse the common straight-line groups in real bytecode into ONE
 * stencil so the hot loop pays no per-op dispatch and no value-stack
 * round-trip. Each is written for net stack delta 0, so r13 is untouched.
 * Slot/imm operands are patched in order by find_dword (first, then next).
 * ----------------------------------------------------------------------- */

/* LOAD s1; LOAD s2; ADD; STORE d   ->  locals[d] = locals[s1] + locals[s2]
 * NOTE: locals[] sits at offset 0 of Ctx (offset 64 is the value stack), so
 * these read/write (%r15,%rdx,8) directly — no +64 base and no r13 traffic. */
__attribute__((naked, section(".stencil.l2as")))
void cp_load2add_store(void) {
    __asm__ volatile(
        "mov  $0x5a5a0003, %edx     \n"   /* HOLE_SLOT #1 = s1 */
        "mov  (%r15,%rdx,8), %rax   \n"   /* locals[s1] */
        "mov  $0x5a5a0003, %edx     \n"   /* HOLE_SLOT #2 = s2 */
        "add  (%r15,%rdx,8), %rax   \n"   /* + locals[s2] */
        "mov  $0x5a5a0003, %edx     \n"   /* HOLE_SLOT #3 = d  */
        "mov  %rax, (%r15,%rdx,8)   \n"   /* locals[d] = sum */
        "jmp  0x2aaaaaaa            \n"   /* HOLE_JMP -> next */
    );
}

/* LOAD s; STORE d   ->  locals[d] = locals[s]  (local-to-local move) */
__attribute__((naked, section(".stencil.l2s")))
void cp_load_store(void) {
    __asm__ volatile(
        "mov  $0x5a5a0003, %edx     \n"   /* HOLE_SLOT #1 = s */
        "mov  (%r15,%rdx,8), %rax   \n"
        "mov  $0x5a5a0003, %edx     \n"   /* HOLE_SLOT #2 = d */
        "mov  %rax, (%r15,%rdx,8)   \n"
        "jmp  0x2aaaaaaa            \n"   /* HOLE_JMP -> next */
    );
}

/* LOAD s; PUSHI imm; SUB; STORE d  ->  locals[d] = locals[s] - imm
 * (SUB is a-b with a = locals[s], b = the immediate) */
__attribute__((naked, section(".stencil.liss")))
void cp_loadi_sub_store(void) {
    __asm__ volatile(
        "mov  $0x5a5a0003, %edx     \n"   /* HOLE_SLOT #1 = s */
        "mov  (%r15,%rdx,8), %rax   \n"   /* locals[s] */
        "sub  $0x5a5a0001, %rax     \n"   /* HOLE_IMM  = imm  (locals[s] - imm) */
        "mov  $0x5a5a0003, %edx     \n"   /* HOLE_SLOT #2 = d */
        "mov  %rax, (%r15,%rdx,8)   \n"
        "jmp  0x2aaaaaaa            \n"   /* HOLE_JMP -> next */
    );
}

/* ---- region register allocation (loop body lives in registers) ---------
 * A single-entry region that spans the WHOLE loop body (guard + t=a+b +
 * a=b + b=t + n-=1 + back-edge) gets its locals cached in callee-saved
 * registers for the entire loop, so the hot path pays NO memory traffic
 * for locals at all — only the exit path spills them back.
 *
 * Shape matched by match_loop_region (slot indices are patched, so this is
 * shape-generic, not fib-specific):
 *   pc+0 : LOAD n          -> rbx
 *   pc+1 : PUSHI cmp_imm
 *   pc+2 : JLT -> exit
 *   pc+3 : LOAD a          -> r12
 *   pc+4 : LOAD b          -> r14
 *   pc+5 : ADD
 *   pc+6 : STORE t         -> rbp
 *   pc+7 : LOAD b
 *   pc+8 : STORE a
 *   pc+9 : LOAD t
 *   pc+10: STORE b
 *   pc+11: LOAD n
 *   pc+12: PUSHI sub_imm
 *   pc+13: SUB
 *   pc+14: STORE n
 *   pc+15: JMP -> region start
 *
 * Registers: rbx=n, r12=a, r14=b, rbp=t (all callee-saved, saved by the
 * entry stub, restored by ret). r13 (value-stack ptr) is untouched — the
 * guard's LOAD/PUSHI/JLT and the SUB fold into register compares, net
 * stack delta 0. On the taken-exit path the 4 dirty locals are spilled to
 * their memory slots so the rest of the trace (LOAD a; RET) reads memory
 * as usual. */
/* ---- region register allocation (loop body in registers) ---------------
 * ONE stencil that replaces 16 bytecode ops: the loop's 5 hot data ops
 * (t=a+b, a=b, b=t, n-=imm) run on callee-saved REGISTERS, so the hot path
 * touches memory zero times per iteration (only the loop-carried cmp/sub
 * touch rbx). The shape matcher below ties this to 16 ops:
 *
 *   pc+0 : LOAD n     rbx <- locals[n]        (only on first entry)
 *   pc+1 : PUSHI ci   (guard's compare imm)
 *   pc+2 : JLT  exit
 *   pc+3 : LOAD a     r12 <- locals[a]
 *   pc+4 : LOAD b     r14 <- locals[b]
 *   pc+5 : ADD        rbp = r12 + r14         (t computed into rbp)
 *   pc+6 : STORE t    (rbp is t; slot index is patched but not read here)
 *   pc+7 : LOAD b     (value already in r14)
 *   pc+8 : STORE a    r12 <- r14
 *   pc+9 : LOAD t     (value already in rbp)
 *   pc+10: STORE b    r14 <- rbp
 *   pc+11: LOAD n     (value already in rbx)
 *   pc+12: PUSHI si   (sub imm)
 *   pc+13: SUB        rbx -= si
 *   pc+14: STORE n    (slot patched, not read here)
 *   pc+15: JMP  back to pc+1
 *
 * Slots patched (in stencil order): a, b, n. Imms: cmp, sub. On exit the
 * registers are dropped and the post-loop code re-reads a from memory —
 * the STORE at pc+6 is elided, so it MUST be the last write to t before
 * the exit (which is true in every fib-shaped loop: t dies inside).
 */
__attribute__((naked, section(".stencil.rloop")))
void cp_region_loop(void) {
    __asm__ volatile(
        /* Region-register-allocated loop body. One stencil replaces the
         * 16-op bytecode loop. Locals live in callee-saved registers for
         * the WHOLE loop, not per iteration:
         *   rbx = n, r12 = a, r14 = b, rbp = t (computed each iteration)
         * The value-stack pointer r13 is untouched inside the loop; the
         * guard's (n < ci) test runs directly on the register.
         *
         * Marker layout (byte-stream order):
         *   pre-load SLOTs (3): n, a, b
         *   IMM  #0: cmp imm
         *   IMM  #1: sub imm
         *   spill SLOTs (4): n, a, b, t  (only on exit)
         *   HOLE_JMP #2 at the very end -> post-loop target
         * Internal control flow (jl 2f, jmp 1b) uses LOCAL labels so only
         * the final `jmp` is an unpatched HOLE_JMP.
         *
         * Slot indices are 8-byte element indices, so each `mov` to/from
         * locals pre-multiples the slot by 8 (shl $3) in a scratch reg. */
        "mov  $0x5a5a0003, %rcx     \n"   /* HOLE_SLOT #0 = n slot      */
        "shl  $3, %rcx              \n"
        "mov  (%r15,%rcx,1), %rbx   \n"   /* rbx = locals[n]            */
        "mov  $0x5a5a0003, %rcx     \n"   /* HOLE_SLOT #1 = a slot      */
        "shl  $3, %rcx              \n"
        "mov  (%r15,%rcx,1), %r12   \n"   /* r12 = locals[a]            */
        "mov  $0x5a5a0003, %rcx     \n"   /* HOLE_SLOT #2 = b slot      */
        "shl  $3, %rcx              \n"
        "mov  (%r15,%rcx,1), %r14   \n"   /* r14 = locals[b]            */
        "1:                             \n"
        "cmp  $0x5a5a0001, %rbx     \n"   /* HOLE_IMM  #0 = cmp imm     */
        "jl   2f                    \n"
        "mov  %r12, %rbp            \n"   /* t = a                      */
        "add  %r14, %rbp            \n"   /* t += b                     */
        "mov  %r14, %r12            \n"   /* a = b                      */
        "mov  %rbp, %r14            \n"   /* b = t                      */
        "sub  $0x5a5a0001, %rbx     \n"   /* HOLE_IMM  #1 = sub imm     */
        "jmp  1b                    \n"   /* loop back to the guard     */
        "2:                             \n"
        "mov  $0x5a5a0003, %rcx     \n"   /* HOLE_SLOT #3 = n (spill)   */
        "shl  $3, %rcx              \n"
        "mov  %rbx, (%r15,%rcx,1)   \n"
        "mov  $0x5a5a0003, %rcx     \n"   /* HOLE_SLOT #4 = a (spill)   */
        "shl  $3, %rcx              \n"
        "mov  %r12, (%r15,%rcx,1)   \n"
        "mov  $0x5a5a0003, %rcx     \n"   /* HOLE_SLOT #5 = b (spill)   */
        "shl  $3, %rcx              \n"
        "mov  %r14, (%r15,%rcx,1)   \n"
        "mov  $0x5a5a0003, %rcx     \n"   /* HOLE_SLOT #6 = t (spill)   */
        "shl  $3, %rcx              \n"
        "mov  %rbp, (%r15,%rcx,1)   \n"
        "jmp  0x2aaaaaaa            \n"   /* HOLE_JMP  #2 -> post-loop  */
    );
}

__attribute__((naked, section(".stencil.jlt")))
void cp_jlt(void) {
    __asm__ volatile(
        "lea  64(%r15), %rcx    \n"
        "mov  (%rcx,%r13,8), %rbx \n"    /* b = top      (MUST read BEFORE sub) */
        "mov  -8(%rcx,%r13,8), %rax \n"  /* a = below top */
        "sub  $2, %r13          \n"      /* pop2 push0 -> net -2 */
        "cmp  %rbx, %rax        \n"      /* a - b */
        "jl   0x2aaaaaab        \n"      /* HOLE_TAKEN */
        "jmp  0x2aaaaaaa        \n"      /* HOLE_JMP -> fallthrough next */
    );
}

__attribute__((naked, section(".stencil.ret")))
void cp_ret(void) {
    __asm__ volatile(
        "lea  64(%r15), %rcx    \n"
        "mov  (%rcx,%r13,8), %rax \n"
        /* reverse of the entry's 8 pushes: rdi rsi rbx rbp r12 r13 r14 r15 */
        "pop  %rdi              \n"
        "pop  %rsi              \n"
        "pop  %rbx              \n"
        "pop  %rbp              \n"
        "pop  %r12              \n"
        "pop  %r13              \n"
        "pop  %r14              \n"
        "pop  %r15              \n"
        "ret                    \n"
    );
}
