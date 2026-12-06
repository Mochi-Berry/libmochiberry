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
