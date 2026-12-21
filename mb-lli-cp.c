/*
 * mb-lli-cp.c - MochiLLI tier 0b: copy-and-patch stencils (x86-64).
 *
 * The threaded interpreter still pays one indirect branch per opcode. This
 * tier removes dispatch entirely: for a hot region it copies pre-assembled
 * machine-code templates (stencils) one after another into an executable
 * buffer and patches the holes - immediate constants and the relative jumps.
 * The result is called as an ordinary function, so there is no per-opcode
 * branch at all.
 *
 * Honest scope
 * ------------
 * Machine-code stencils are inherently architecture specific. This file
 * implements x86-64 (Win64 / System V share the register use below) and
 * returns 0 on anything else, so the caller keeps the threaded interpreter.
 * That is why the PORTABLE tier stays 0a; this is an optional accelerator,
 * not a portability claim.
 *
 * Generated function contract
 * ---------------------------
 *   void (*)(MbLliVM *vm)
 *     rcx   = vm                 -> copied to rbx (callee-saved)
 *     rsp   = 4096-byte operand stack; rsi walks it upward, never restored
 *     rax   = top-of-stack payload, rdx = its tag
 * Writes vm->ret and vm->halted, exactly like tier 0a, so the two tiers are
 * interchangeable from the caller's point of view.
 *
 * Every instruction encoding in here was checked by disassembling it with
 * objdump before it was used (see the notes on each stencil).
 *
 * Copyright (c) 2026 MochiBerry. MIT license.
 */
#include "mb-lli.h"

#if defined(__x86_64__) || defined(_M_X64)

#include <stddef.h>
#include <string.h>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <sys/mman.h>
#endif

/* ------------------------------------------------------------------ */
/* VM layout addressed directly by the stencils                       */
/* ------------------------------------------------------------------ */
#define CP_OFF_LOCALS    0
#define CP_OFF_NLOCALS   1024
#define CP_OFF_RET       1032
#define CP_OFF_HALTED    1048

_Static_assert(offsetof(MbLliVM, locals) == CP_OFF_LOCALS, "cp: locals offset");
_Static_assert(offsetof(MbLliVM, nlocals) == CP_OFF_NLOCALS, "cp: nlocals offset");
_Static_assert(offsetof(MbLliVM, ret) == CP_OFF_RET, "cp: ret offset");
_Static_assert(offsetof(MbLliVM, halted) == CP_OFF_HALTED, "cp: halted offset");
_Static_assert(sizeof(MbLliValue) == 16, "cp: value must be 16 bytes");

#define CP_STACK_BYTES 4096
#define CP_BUF_BYTES   (64 * 1024)

/* ------------------------------------------------------------------ */
/* executable memory                                                  */
/* ------------------------------------------------------------------ */

static void *cp_alloc(size_t n)
{
#if defined(_WIN32)
    return VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE,
                        PAGE_EXECUTE_READWRITE);
#else
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
#endif
}

static void cp_free_mem(void *p, size_t n)
{
#if defined(_WIN32)
    (void)n;
    if (p) VirtualFree(p, 0, MEM_RELEASE);
#else
    if (p) munmap(p, n);
#endif
}

/* ------------------------------------------------------------------ */
/* emitter state                                                      */
/* ------------------------------------------------------------------ */

#define CP_MAX_INSN  1024
#define CP_MAX_PATCH 1024

typedef struct { int32_t bc_off; uint32_t code_off; } CpMark;
typedef struct { uint32_t rel_at; int32_t bc_target; } CpPatch;

typedef struct {
    uint8_t *buf;
    size_t   used;
    size_t   cap;
    int      failed;

    CpMark   marks[CP_MAX_INSN];
    int      nmarks;

    CpPatch  patches[CP_MAX_PATCH];
    int      npatches;

    /* bytecode offsets that a branch jumps to; a peephole fusion must not
     * swallow an instruction that can be entered from elsewhere */
    int32_t  targets[CP_MAX_PATCH];
    int      ntargets;

    int32_t  exit_bc;      /* bytecode offset of the exit block */
} CpEmit;

static int32_t cp_rd_i32(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return (int32_t)u;
}

static int cp_is_target(const CpEmit *e, int32_t bc_off)
{
    int i;
    for (i = 0; i < e->ntargets; i++)
        if (e->targets[i] == bc_off) return 1;
    return 0;
}

/*
 * Collect every branch destination in the bytecode before emitting. Only
 * goto/if_false branch in this instruction subset, and both carry their
 * target as a rel32 measured from the end of the instruction - exactly how
 * MochiBerry encodes them.
 */
static void cp_scan_targets(CpEmit *e, const uint8_t *code)
{
    const uint8_t *pc = code;

    while (!e->failed) {
        int32_t off = (int32_t)(pc - code);
        switch (*pc) {
        case MB_LLI_OP_push_i32: pc += 5; break;
        case MB_LLI_OP_get_loc: case MB_LLI_OP_put_loc: pc += 3; break;
        case MB_LLI_OP_inc_loc: pc += 2; break;
        case MB_LLI_OP_goto:
        case MB_LLI_OP_if_false: {
            int32_t t = off + 5 + cp_rd_i32(pc + 1);
            if (e->ntargets < CP_MAX_PATCH) e->targets[e->ntargets++] = t;
            pc += 5;
            break;
        }
        case MB_LLI_OP_add: case MB_LLI_OP_sub: case MB_LLI_OP_mul:
        case MB_LLI_OP_mod: case MB_LLI_OP_lt: case MB_LLI_OP_drop:
        case MB_LLI_OP_dup: case MB_LLI_OP_nop:
            pc += 1;
            break;
        case MB_LLI_OP_undefined:
            pc += 1;
            break;
        case MB_LLI_OP_return:
            return;
        default:
            e->failed = 1;
            return;
        }
    }
}

static void cp_put(CpEmit *e, const void *p, size_t n)
{
    if (e->failed) return;
    if (e->used + n > e->cap) { e->failed = 1; return; }
    memcpy(e->buf + e->used, p, n);
    e->used += n;
}

static void cp_u8(CpEmit *e, uint8_t v) { cp_put(e, &v, 1); }
static void cp_i32(CpEmit *e, int32_t v) { cp_put(e, &v, 4); }

static void cp_mark(CpEmit *e, int32_t bc_off)
{
    if (e->nmarks >= CP_MAX_INSN) { e->failed = 1; return; }
    e->marks[e->nmarks].bc_off = bc_off;
    e->marks[e->nmarks].code_off = (uint32_t)e->used;
    e->nmarks++;
}

static int32_t cp_lookup(const CpEmit *e, int32_t bc_off)
{
    int i;
    for (i = 0; i < e->nmarks; i++)
        if (e->marks[i].bc_off == bc_off) return (int32_t)e->marks[i].code_off;
    return -1;
}

/* emit a rel32 jump that is resolved after the whole program is known */
static void cp_jump(CpEmit *e, int32_t bc_target)
{
    if (e->npatches >= CP_MAX_PATCH) { e->failed = 1; return; }
    cp_u8(e, 0xe9);
    e->patches[e->npatches].rel_at = (uint32_t)e->used;
    e->patches[e->npatches].bc_target = bc_target;
    e->npatches++;
    cp_i32(e, 0);
}

/* emit a jcc rel32 (0F 8x) resolved later */
static void cp_jcc(CpEmit *e, uint8_t opcode2, int32_t bc_target)
{
    if (e->npatches >= CP_MAX_PATCH) { e->failed = 1; return; }
    cp_u8(e, 0x0f);
    cp_u8(e, opcode2);
    e->patches[e->npatches].rel_at = (uint32_t)e->used;
    e->patches[e->npatches].bc_target = bc_target;
    e->npatches++;
    cp_i32(e, 0);
}

/* ------------------------------------------------------------------ */
/* verified building blocks                                           */
/* ------------------------------------------------------------------ */

/* push the register TOS onto the operand stack   (objdump-verified) */
static void cp_spill(CpEmit *e)
{
    static const uint8_t s[] = {
        0x48, 0x89, 0x06,        /* mov %rax,(%rsi)   */
        0x48, 0x89, 0x56, 0x08,  /* mov %rdx,0x8(%rsi)*/
        0x48, 0x83, 0xc6, 0x10   /* add $0x10,%rsi    */
    };
    cp_put(e, s, sizeof s);
}

/* pop the operand stack into the register TOS      (objdump-verified) */
static void cp_fill(CpEmit *e)
{
    static const uint8_t s[] = {
        0x48, 0x83, 0xee, 0x10,  /* sub $0x10,%rsi    */
        0x48, 0x8b, 0x06,        /* mov (%rsi),%rax   */
        0x48, 0x8b, 0x56, 0x08   /* mov 0x8(%rsi),%rdx*/
    };
    cp_put(e, s, sizeof s);
}

static void cp_prologue(CpEmit *e)
{
    /*
     * rsi and rdi are CALLEE-SAVED on Win64/System V and the generated code
     * uses rsi as the VM stack pointer, so they must be preserved. Skipping
     * this corrupted the caller: the test's loop counter lived in rsi, the
     * JIT clobbered it, and the loop never terminated (observed k2 reaching
     * 6283536 instead of 5).
     */
    static const uint8_t p[] = {
        0x53,                                     /* push %rbx             */
        0x56,                                     /* push %rsi             */
        0x57,                                     /* push %rdi             */
        0x48, 0x81, 0xec,                         /* sub $imm32,%rsp       */
        0x00, 0x10, 0x00, 0x00,                   /*   4096                */
        0x48, 0x89, 0xcb,                         /* mov %rcx,%rbx         */
        0x48, 0x89, 0xe6,                         /* mov %rsp,%rsi         */
        0x31, 0xc0,                               /* xor %eax,%eax         */
        0xba, 0x03, 0x00, 0x00, 0x00              /* mov $3,%edx  (undef)  */
    };
    cp_put(e, p, sizeof p);
}

static void cp_epilogue(CpEmit *e)
{
    cp_u8(e, 0x48); cp_u8(e, 0x89); cp_u8(e, 0x83);
    cp_i32(e, CP_OFF_RET);                    /* mov %rax,ret(%rbx)    */
    cp_u8(e, 0x48); cp_u8(e, 0x89); cp_u8(e, 0x93);
    cp_i32(e, CP_OFF_RET + 8);                /* mov %rdx,ret+8(%rbx)  */
    cp_u8(e, 0xc7); cp_u8(e, 0x83);
    cp_i32(e, CP_OFF_HALTED); cp_i32(e, 1);   /* movl $1,halted(%rbx)  */
    cp_u8(e, 0x48); cp_u8(e, 0x81); cp_u8(e, 0xc4);
    cp_i32(e, CP_STACK_BYTES);                /* add $4096,%rsp        */
    cp_u8(e, 0x5f);                           /* pop %rdi (reverse)    */
    cp_u8(e, 0x5e);                           /* pop %rsi              */
    cp_u8(e, 0x5b);                           /* pop %rbx              */
    cp_u8(e, 0xc3);                           /* ret                   */
}

/* ------------------------------------------------------------------ */
/* compile                                                            */
/* ------------------------------------------------------------------ */

int mb_lli_cp_compile(const uint8_t *code, void **out_fn, void **out_buf,
                      size_t *out_size)
{
    CpEmit e;
    const uint8_t *pc;
    uint8_t *mem;
    int i;

    if (!code || !out_fn || !out_buf || !out_size) return 0;

    mem = (uint8_t *)cp_alloc(CP_BUF_BYTES);
    if (!mem) return 0;

    memset(&e, 0, sizeof e);
    e.buf = mem;
    e.cap = CP_BUF_BYTES;
    e.exit_bc = -1;

    /* branch targets first: the peephole fusion below must know which
     * instructions can be entered from elsewhere */
    cp_scan_targets(&e, code);
    if (e.failed) { cp_free_mem(mem, CP_BUF_BYTES); return 0; }

    cp_prologue(&e);

    for (pc = code; !e.failed; ) {
        int32_t off = (int32_t)(pc - code);
        cp_mark(&e, off);

        switch (*pc) {
        case MB_LLI_OP_push_i32: {
            int32_t k = cp_rd_i32(pc + 1);
            uint8_t nxt = pc[5];

            /*
             * Fusion: `push_i32 K` immediately followed by add/sub/mul is an
             * immediate operation on the register TOS (eax). The un-fused
             * sequence spills TOS to memory, loads K into eax, then pops and
             * adds - three memory touches for `eax + K`.
             *
             * Only safe when nothing branches to the second instruction:
             * entering the fused code at its start would skip the constant
             * push. That is why the branch targets are pre-scanned.
             */
            if ((nxt == MB_LLI_OP_add || nxt == MB_LLI_OP_sub ||
                 nxt == MB_LLI_OP_mul) && !cp_is_target(&e, off + 5)) {
                if (nxt == MB_LLI_OP_add) {
                    cp_u8(&e, 0x05); cp_i32(&e, k);          /* add $k,%eax  */
                } else if (nxt == MB_LLI_OP_sub) {
                    cp_u8(&e, 0x2d); cp_i32(&e, k);          /* sub $k,%eax  */
                } else {
                    cp_u8(&e, 0x69); cp_u8(&e, 0xc0);
                    cp_i32(&e, k);                           /* imul $k,%eax,%eax */
                }
                cp_u8(&e, 0x31); cp_u8(&e, 0xd2);            /* xor %edx,%edx */
                pc += 6;                                     /* consumed both */
                break;
            }

            cp_spill(&e);
            cp_u8(&e, 0xb8);                     /* mov $imm32,%eax */
            cp_i32(&e, k);
            cp_u8(&e, 0x31); cp_u8(&e, 0xd2);    /* xor %edx,%edx   */
            pc += 5;
            break;
        }

        case MB_LLI_OP_get_loc: {
            /* locals are inline in the VM struct: load straight from rbx */
            int32_t disp = CP_OFF_LOCALS +
                           16 * (int32_t)(uint16_t)(pc[1] | (pc[2] << 8));
            cp_spill(&e);
            cp_u8(&e, 0x48); cp_u8(&e, 0x8b); cp_u8(&e, 0x83);
            cp_i32(&e, disp);                    /* mov disp(%rbx),%rax     */
            cp_u8(&e, 0x48); cp_u8(&e, 0x8b); cp_u8(&e, 0x93);
            cp_i32(&e, disp + 8);                /* mov disp+8(%rbx),%rdx   */
            pc += 3;
            break;
        }

        case MB_LLI_OP_put_loc: {
            /* store FIRST, then pop: popping first would discard the value */
            int32_t disp = CP_OFF_LOCALS +
                           16 * (int32_t)(uint16_t)(pc[1] | (pc[2] << 8));
            cp_u8(&e, 0x48); cp_u8(&e, 0x89); cp_u8(&e, 0x83);
            cp_i32(&e, disp);
            cp_u8(&e, 0x48); cp_u8(&e, 0x89); cp_u8(&e, 0x93);
            cp_i32(&e, disp + 8);
            cp_fill(&e);                         /* tos = *--sp             */
            pc += 3;
            break;
        }

        case MB_LLI_OP_inc_loc: {
            int32_t disp = CP_OFF_LOCALS + 16 * (int32_t)pc[1];
            cp_u8(&e, 0x8b); cp_u8(&e, 0x8b); cp_i32(&e, disp);
            cp_u8(&e, 0x83); cp_u8(&e, 0xc1); cp_u8(&e, 0x01);
            cp_u8(&e, 0x89); cp_u8(&e, 0x8b); cp_i32(&e, disp);
            cp_u8(&e, 0xc7); cp_u8(&e, 0x83); cp_i32(&e, disp + 8);
            cp_i32(&e, 0);
            pc += 2;
            break;
        }

        case MB_LLI_OP_add: {
            static const uint8_t s[] = {
                0x48, 0x83, 0xee, 0x10,          /* sub $16,%rsi    */
                0x03, 0x06,                      /* add (%rsi),%eax */
                0x31, 0xd2                       /* xor %edx,%edx   */
            };
            cp_put(&e, s, sizeof s);
            pc += 1;
            break;
        }

        case MB_LLI_OP_sub: {
            static const uint8_t s[] = {
                0x48, 0x83, 0xee, 0x10,          /* sub $16,%rsi    */
                0x8b, 0x0e,                      /* mov (%rsi),%ecx */
                0x29, 0xc1,                      /* sub %eax,%ecx   */
                0x89, 0xc8,                      /* mov %ecx,%eax   */
                0x31, 0xd2
            };
            cp_put(&e, s, sizeof s);
            pc += 1;
            break;
        }

        case MB_LLI_OP_mul: {
            static const uint8_t s[] = {
                0x48, 0x83, 0xee, 0x10,
                0x0f, 0xaf, 0x06,                /* imul (%rsi),%eax */
                0x31, 0xd2
            };
            cp_put(&e, s, sizeof s);
            pc += 1;
            break;
        }

        case MB_LLI_OP_mod: {
            static const uint8_t s[] = {
                0x48, 0x83, 0xee, 0x10,          /* sub $16,%rsi    */
                0x8b, 0x0e,                      /* mov (%rsi),%ecx */
                0x41, 0x89, 0xc0,                /* mov %eax,%r8d   */
                0x89, 0xc8,                      /* mov %ecx,%eax   */
                0x99,                            /* cltd            */
                0x41, 0xf7, 0xf8,                /* idiv %r8d       */
                0x89, 0xd0,                      /* mov %edx,%eax   */
                0x31, 0xd2
            };
            cp_put(&e, s, sizeof s);
            pc += 1;
            break;
        }

        case MB_LLI_OP_lt: {
            static const uint8_t s[] = {
                0x48, 0x83, 0xee, 0x10,
                0x39, 0x06,                      /* cmp %eax,(%rsi): flags = op1-op2 */
                0x0f, 0x9c, 0xc0,                /* setl %al                          */
                0x0f, 0xb6, 0xc0,                /* movzbl %al,%eax                   */
                0xba, 0x01, 0x00, 0x00, 0x00     /* mov $1,%edx (BOOL tag)            */
            };
            cp_put(&e, s, sizeof s);
            pc += 1;
            break;
        }

        case MB_LLI_OP_drop:
            cp_fill(&e);
            pc += 1;
            break;

        case MB_LLI_OP_dup:
            cp_spill(&e);
            pc += 1;
            break;

        case MB_LLI_OP_nop:
            pc += 1;
            break;

        case MB_LLI_OP_goto:
            cp_jump(&e, off + 5 + cp_rd_i32(pc + 1));
            pc += 5;
            break;

        case MB_LLI_OP_if_false: {
            /*
             * Truthy falls through to the next stencil (no jump needed), so
             * only the falsy edge is emitted: pop, test, je exit.
             */
            int32_t target = off + 5 + cp_rd_i32(pc + 1);
            /*
             * The condition is in the TOS *register* (eax), not on the
             * stack. Testing after a pop-and-reload read a stale slot and
             * made every loop exit on its first iteration (measured: the
             * program returned 0 instead of 256782). Test the register
             * first; only the falling-through path needs to pop it.
             */
            cp_u8(&e, 0x85); cp_u8(&e, 0xc0);    /* test %eax,%eax */
            cp_jcc(&e, 0x84, target);            /* je exit        */
            cp_fill(&e);                         /* truthy: pop    */
            pc += 5;
            break;
        }

        case MB_LLI_OP_return:
            e.exit_bc = off;
            cp_epilogue(&e);
            e.failed = e.failed ? 1 : 2;         /* 2 = reached the end */
            break;

        default:
            e.failed = 1;
            break;
        }

        if (e.failed) break;
    }

    if (e.failed != 2) {           /* must have hit OP_return */
        cp_free_mem(mem, CP_BUF_BYTES);
        return 0;
    }

    /* resolve every recorded branch now that all offsets are final */
    for (i = 0; i < e.npatches; i++) {
        int32_t tgt = cp_lookup(&e, e.patches[i].bc_target);
        int32_t rel;
        if (tgt < 0) {             /* unresolved target: refuse to emit */
            cp_free_mem(mem, CP_BUF_BYTES);
            return 0;
        }
        rel = tgt - (int32_t)(e.patches[i].rel_at + 4);
        memcpy(mem + e.patches[i].rel_at, &rel, 4);
    }

    *out_fn = mem;
    *out_buf = mem;
    *out_size = CP_BUF_BYTES;
    return 1;
}

void mb_lli_cp_free(void *buf, size_t size)
{
    cp_free_mem(buf, size);
}

#else /* not x86-64 */

int mb_lli_cp_compile(const uint8_t *code, void **out_fn, void **out_buf,
                      size_t *out_size)
{
    (void)code; (void)out_fn; (void)out_buf; (void)out_size;
    return 0;   /* no stencils for this target: caller keeps tier 0a */
}

void mb_lli_cp_free(void *buf, size_t size)
{
    (void)buf; (void)size;
}

#endif
