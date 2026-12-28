/*
 * mb-lli-cp.c - MochiLLI tier 0b: native copy-and-patch codegen (x86-64).
 *
 * The threaded interpreter still pays one indirect branch per opcode. This
 * tier removes dispatch entirely: a program is turned into native x86-64
 * code (stencil-style emission with patchable immediates / rel32 branches)
 * and called as an ordinary function.
 *
 * Scope
 * -----
 *   - certified untyped opcodes 1..16 (trusted callers, benchmark programs)
 *   - checked opcodes 17..57 (emitted by mb_lli_compile_mbjs for real engine
 *     bytecode). Checked guards (tag checks, overflow, negative zero, TDZ,
 *     checked truthiness) jump to a shared bailout stub that sets
 *     vm->deopt = 1 and returns, so the engine reruns the function on the
 *     portable stack interpreter. Tier 0b is therefore usable INSIDE the
 *     interpreter, not only for hand-written benchmark bytecode.
 *
 * Value model (matches tier 0a exactly)
 * -------------------------------------
 *   rax = TOS payload (low 32 bits used by arithmetic), rdx = TOS tag
 *   [rsi] = operand stack below TOS (16-byte slots, grows upward)
 *   locals live in vm->locals[] (16 bytes each: u64 payload, i64 tag)
 *
 * Generated function contract
 * ---------------------------
 *   void (*)(MbLliVM *vm)
 *     rcx (Win64) / rdi (SysV) = vm -> copied to rbx (callee-saved)
 *   Writes vm->ret and vm->halted like tier 0a; sets vm->deopt on guard
 *   failure. Backward branches poll the engine's interrupt handler through
 *   mb_lli_cp_poll() so an interrupt / budget stop still deoptimizes.
 *
 * Honest scope: x86-64 only. Anything else returns 0 from
 * mb_lli_cp_compile() and the caller keeps tier 0a (threaded interpreter).
 * Instruction budgets (vm->max_steps) are enforced by tier 0a only.
 *
 * Copyright (c) 2026 MochiBerry. MIT license.
 */
#include "mb-lli.h"

#if defined(__x86_64__) || defined(_M_X64)

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <sys/mman.h>
#endif

/* ------------------------------------------------------------------ */
/* VM layout addressed directly by generated code                     */
/* ------------------------------------------------------------------ */
#define CP_OFF_LOCALS      ((int32_t)offsetof(MbLliVM, locals))
#define CP_OFF_NLOCALS     ((int32_t)offsetof(MbLliVM, nlocals))
#define CP_OFF_RET         ((int32_t)offsetof(MbLliVM, ret))
#define CP_OFF_HALTED      ((int32_t)offsetof(MbLliVM, halted))
#define CP_OFF_DEOPT       ((int32_t)offsetof(MbLliVM, deopt))
#define CP_OFF_POLL        ((int32_t)offsetof(MbLliVM, poll))
#define CP_OFF_POLL_COUNTER ((int32_t)offsetof(MbLliVM, poll_counter))

_Static_assert(offsetof(MbLliVM, locals) == 0, "cp: locals offset");
_Static_assert(sizeof(MbLliValue) == 16, "cp: value must be 16 bytes");

#define CP_STACK_BYTES 4096
#define CP_BUF_BYTES   (512 * 1024)

enum {
    RAX = 0, RCX = 1, RDX = 2, RBX = 3, RSP = 4, RBP = 5, RSI = 6, RDI = 7,
    R8 = 8, R9 = 9, R10 = 10, R11 = 11, R12 = 12, R13 = 13, R14 = 14, R15 = 15
};

#if defined(_WIN32)
#  define CP_ARGREG RCX
#else
#  define CP_ARGREG RDI
#endif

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

#define CP_MAX_PATCH 8192
#define CP_MAX_MARK  8192
#define CP_MAX_BC    8192
#define CP_STACK_WORDS (MB_LLI_MAX_STACK / 64)

typedef struct { int32_t bc_off; uint32_t code_off; } CpMark;
typedef struct {
    uint32_t rel_at;
    int32_t  bc_target;   /* kind 0: bytecode label */
    int      kind;        /* 0 label, 1 absolute code offset, 2 bailout */
    int32_t  abs_target;  /* kind 1: code offset (filled in later) */
} CpPatch;

typedef struct {
    uint8_t *buf;
    size_t   used;
    size_t   cap;
    int      failed;

    CpMark   marks[CP_MAX_MARK];
    int      nmarks;

    CpPatch  patches[CP_MAX_PATCH];
    int      npatches;

    int32_t  target[CP_MAX_MARK];
    int      ntargets;

    int32_t  bail_off;

    /* Local slots whose value is known to be a constant int32 for the whole
     * run (written once, in the leading straight-line prologue). Lets the
     * fusion switch turn `get_loc K; mod` into magic-number modulo. */
    int32_t  lconst[MB_LLI_MAX_LOCALS];
    uint8_t  lconst_ok[MB_LLI_MAX_LOCALS];

    /* "Definitely INT" abstract state at each instruction start: bit i of
     * type_loc says local i is INT, type_tos says the top of stack is INT,
     * type_under says the value that a pop would restore is INT. */
    uint64_t type_loc[CP_MAX_BC];
    uint8_t  type_tos[CP_MAX_BC];
    uint8_t  type_under[CP_MAX_BC];
    uint64_t cur_loc_int;
    int      cur_tos_int;
    int      cur_under_int;
    /* Set while emitting a -0-producing checked op whose result is
     * consumed by an instruction that cannot observe zero sign
     * (cp_nz_consumer_at): the -0 bail is then skipped and int 0 is
     * kept. See lli_nz_consumer in mb-lli.c for the exactness argument. */
    int      nz_ok;
} CpEmit;

static int32_t cp_rd_i32(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return (int32_t)u;
}

static uint16_t cp_rd_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static int cp_is_target(const CpEmit *e, int32_t bc_off)
{
    int i;
    for (i = 0; i < e->ntargets; i++)
        if (e->target[i] == bc_off) return 1;
    return 0;
}

static void cp_add_target(CpEmit *e, int32_t off)
{
    if (e->ntargets < CP_MAX_MARK) e->target[e->ntargets++] = off;
}

static void cp_put(CpEmit *e, const void *p, size_t n)
{
    if (e->failed) return;
    if (e->used + n > e->cap) { e->failed = 1; return; }
    memcpy(e->buf + e->used, p, n);
    e->used += n;
}

static void cp_u8(CpEmit *e, uint8_t v) { cp_put(e, &v, 1); }
static void cp_u32(CpEmit *e, uint32_t v) { cp_put(e, &v, 4); }
static void cp_i32(CpEmit *e, int32_t v) { cp_put(e, &v, 4); }
static void cp_u64(CpEmit *e, uint64_t v) { cp_put(e, &v, 8); }

static void cp_mark(CpEmit *e, int32_t bc_off)
{
    if (e->nmarks >= CP_MAX_MARK) { e->failed = 1; return; }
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

static int cp_add_patch(CpEmit *e, uint32_t rel_at, int kind, int32_t target)
{
    if (e->npatches >= CP_MAX_PATCH) { e->failed = 1; return -1; }
    e->patches[e->npatches].rel_at = rel_at;
    e->patches[e->npatches].kind = kind;
    e->patches[e->npatches].bc_target = (kind == 0) ? target : 0;
    e->patches[e->npatches].abs_target = (kind == 1) ? target : 0;
    return e->npatches++;
}

/* ------------------------------------------------------------------ */
/* tiny encoders (only what the stencils need)                        */
/* ------------------------------------------------------------------ */

static void cp_rex(CpEmit *e, int w, int reg, int rm)
{
    unsigned rex = 0x40;
    if (w) rex |= 0x08;
    if (reg >= 8) rex |= 0x04;
    if (rm >= 8) rex |= 0x01;
    if (rex != 0x40) cp_u8(e, (uint8_t)rex);
}

/* mov r/m, r (ModRM reg=src, rm=dst) */
static void cp_mov_rr(CpEmit *e, int dst, int src, int wide)
{
    if (dst == src) return;
    cp_rex(e, wide, src, dst);
    cp_u8(e, 0x89);
    cp_u8(e, (uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
}

/* mov r32, r/m32 / mov r64, r/m64 from [base+disp32] */
static void cp_ld(CpEmit *e, int dst, int base, int32_t disp, int wide)
{
    cp_rex(e, wide, dst, base);
    cp_u8(e, 0x8B);
    cp_u8(e, (uint8_t)(0x80 | ((dst & 7) << 3) | (base & 7)));
    cp_u32(e, (uint32_t)disp);
}

/* mov [base+disp32], r */
static void cp_st(CpEmit *e, int base, int32_t disp, int src, int wide)
{
    cp_rex(e, wide, src, base);
    cp_u8(e, 0x89);
    cp_u8(e, (uint8_t)(0x80 | ((src & 7) << 3) | (base & 7)));
    cp_u32(e, (uint32_t)disp);
}

/* ALU r/m32, r32: opcodes add=01 or=09 and=21 sub=29 xor=31 cmp=39 test=85 */
static void cp_alu_rr32(CpEmit *e, uint8_t opcode, int dst, int src)
{
    cp_rex(e, 0, src, dst);
    cp_u8(e, opcode);
    cp_u8(e, (uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
}

/* ALU r32, r/m32: 03 add, 0B or, 23 and, 2B sub, 33 xor, 3B cmp */
static void cp_alu_rm32(CpEmit *e, uint8_t opcode, int dst, int base,
                        int32_t disp)
{
    cp_rex(e, 0, dst, base);
    cp_u8(e, opcode);
    cp_u8(e, (uint8_t)(0x80 | ((dst & 7) << 3) | (base & 7)));
    cp_u32(e, (uint32_t)disp);
}

/* 81 /digit r32, imm32 (add=0 or=1 and=4 sub=5 xor=6 cmp=7) */
static void cp_alu_imm32(CpEmit *e, int digit, int dst, uint32_t imm)
{
    cp_rex(e, 0, 0, dst);
    cp_u8(e, 0x81);
    cp_u8(e, (uint8_t)(0xC0 | ((digit & 7) << 3) | (dst & 7)));
    cp_u32(e, imm);
}

/* 83 /digit dword [base+disp32], imm8 (add=0 cmp=7) */
static void cp_alu_mem32_imm8(CpEmit *e, int digit, int base, int32_t disp,
                              int8_t imm)
{
    cp_rex(e, 0, 0, base);
    cp_u8(e, 0x83);
    cp_u8(e, (uint8_t)(0x80 | ((digit & 7) << 3) | (base & 7)));
    cp_u32(e, (uint32_t)disp);
    cp_u8(e, (uint8_t)imm);
}

static void cp_imul_rr32(CpEmit *e, int dst, int src)
{
    cp_rex(e, 0, dst, src);
    cp_u8(e, 0x0F); cp_u8(e, 0xAF);
    cp_u8(e, (uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
}

static void cp_imul_rm32(CpEmit *e, int dst, int base, int32_t disp)
{
    cp_rex(e, 0, dst, base);
    cp_u8(e, 0x0F); cp_u8(e, 0xAF);
    cp_u8(e, (uint8_t)(0x80 | ((dst & 7) << 3) | (base & 7)));
    cp_u32(e, (uint32_t)disp);
}

static void cp_setcc(CpEmit *e, int cc)
{
    /* setcc al */
    cp_u8(e, 0x0F); cp_u8(e, (uint8_t)(0x90 + cc)); cp_u8(e, 0xC0);
}

static void cp_movzx_al_eax(CpEmit *e)
{
    /* movzbl %al, %eax */
    cp_u8(e, 0x0F); cp_u8(e, 0xB6); cp_u8(e, 0xC0);
}

static void cp_zero32(CpEmit *e, int r)
{
    cp_rex(e, 0, r, r);
    cp_u8(e, 0x31);
    cp_u8(e, (uint8_t)(0xC0 | ((r & 7) << 3) | (r & 7)));
}

static void cp_mov_imm32(CpEmit *e, int dst, uint32_t v)
{
    cp_rex(e, 0, 0, dst);
    cp_u8(e, (uint8_t)(0xB8 + (dst & 7)));
    cp_u32(e, v);
}

static void cp_mov_imm64(CpEmit *e, int dst, uint64_t v)
{
    cp_rex(e, 1, 0, dst);
    cp_u8(e, (uint8_t)(0xB8 + (dst & 7)));
    cp_u64(e, v);
}

static void cp_push(CpEmit *e, int r)
{
    if (r >= 8) cp_u8(e, 0x41);
    cp_u8(e, (uint8_t)(0x50 + (r & 7)));
}

static void cp_pop(CpEmit *e, int r)
{
    if (r >= 8) cp_u8(e, 0x41);
    cp_u8(e, (uint8_t)(0x58 + (r & 7)));
}

static void cp_jmp_bc(CpEmit *e, int32_t bc_target)
{
    cp_u8(e, 0xE9);
    cp_add_patch(e, (uint32_t)e->used, 0, bc_target);
    cp_u32(e, 0);
}

static void cp_jcc_bc(CpEmit *e, int cc, int32_t bc_target)
{
    cp_u8(e, 0x0F); cp_u8(e, (uint8_t)(0x80 + cc));
    cp_add_patch(e, (uint32_t)e->used, 0, bc_target);
    cp_u32(e, 0);
}

/* jump to bailout stub */
static void cp_jcc_bail(CpEmit *e, int cc)
{
    cp_u8(e, 0x0F); cp_u8(e, (uint8_t)(0x80 + cc));
    cp_add_patch(e, (uint32_t)e->used, 2, 0);
    cp_u32(e, 0);
}

static void cp_jmp_bail(CpEmit *e)
{
    cp_u8(e, 0xE9);
    cp_add_patch(e, (uint32_t)e->used, 2, 0);
    cp_u32(e, 0);
}

#define CC_E  0x4
#define CC_NE 0x5
#define CC_L  0xC
#define CC_GE 0xD
#define CC_LE 0xE
#define CC_G  0xF
#define CC_B  0x2
#define CC_AE 0x3
#define CC_A  0x7
#define CC_BE 0x6
#define CC_S  0x8
#define CC_NS 0x9

/* ------------------------------------------------------------------ */
/* value helpers                                                      */
/* ------------------------------------------------------------------ */

/* spill TOS (rax, rdx) to the operand stack at rsi, rsi += 16.
 * rsi is a 64-bit pointer: the adjustment MUST be a 64-bit op (a 32-bit
 * add would zero-extend esi and corrupt the stack pointer). */
static void cp_spill(CpEmit *e)
{
    cp_st(e, RSI, 0, RAX, 1);
    cp_st(e, RSI, 8, RDX, 1);
    cp_u8(e, 0x48); cp_u8(e, 0x83); cp_u8(e, 0xC6); cp_u8(e, 0x10); /* add rsi,16 */
}

/* pop the operand stack into TOS: rsi -= 16; rax=[rsi]; rdx=[rsi+8] */
static void cp_fill(CpEmit *e)
{
    cp_u8(e, 0x48); cp_u8(e, 0x83); cp_u8(e, 0xEE); cp_u8(e, 0x10); /* sub rsi,16 */
    cp_ld(e, RAX, RSI, 0, 1);
    cp_ld(e, RDX, RSI, 8, 1);
}

static void cp_prologue(CpEmit *e)
{
    static const uint8_t p[] = {
        0x53,                                     /* push rbx             */
        0x56,                                     /* push rsi             */
        0x57,                                     /* push rdi             */
        0x48, 0x81, 0xec,                         /* sub $imm32,%rsp       */
        0x00, 0x10, 0x00, 0x00,                   /*   4096                */
        0x48, 0x89, 0xcb,                         /* mov %rcx,%rbx         */
        0x48, 0x89, 0xe6,                         /* mov %rsp,%rsi         */
        0x31, 0xc0,                               /* xor %eax,%eax         */
        0xba, 0x03, 0x00, 0x00, 0x00              /* mov $3,%edx (undef)   */
    };
    cp_put(e, p, sizeof p);
#if !defined(_WIN32)
    /* System V: the vm arrives in rdi, not rcx */
    cp_mov_rr(e, RBX, RDI, 1);
#endif
}

static void cp_epilogue(CpEmit *e)
{
    cp_st(e, RBX, CP_OFF_RET, RAX, 1);
    cp_st(e, RBX, CP_OFF_RET + 8, RDX, 1);
    cp_u8(e, 0xC7); cp_u8(e, 0x83);
    cp_u32(e, (uint32_t)CP_OFF_HALTED); cp_u32(e, 1);   /* mov dword [rbx+H],1 */
    cp_u8(e, 0x48); cp_u8(e, 0x81); cp_u8(e, 0xC4);
    cp_u32(e, CP_STACK_BYTES);                  /* add rsp, 4096 */
    cp_u8(e, 0x5F);                             /* pop rdi */
    cp_u8(e, 0x5E);                             /* pop rsi */
    cp_u8(e, 0x5B);                             /* pop rbx */
    cp_u8(e, 0xC3);                             /* ret      */
}

/* bailout: checked guard failed -> vm->deopt = 1, halted stays 0 */
static void cp_bailout_stub(CpEmit *e)
{
    cp_u8(e, 0xC7); cp_u8(e, 0x83);
    cp_u32(e, (uint32_t)CP_OFF_DEOPT); cp_u32(e, 1);
    cp_u8(e, 0xC7); cp_u8(e, 0x83);
    cp_u32(e, (uint32_t)CP_OFF_HALTED); cp_u32(e, 0);
    cp_u8(e, 0x48); cp_u8(e, 0x81); cp_u8(e, 0xC4);
    cp_u32(e, CP_STACK_BYTES);
    cp_u8(e, 0x5F);
    cp_u8(e, 0x5E);
    cp_u8(e, 0x5B);
    cp_u8(e, 0xC3);
}

/* Cooperative poll helper called from generated code on backward branches. */
int mb_lli_cp_poll(MbLliVM *vm)
{
    int interval = vm->poll_interval > 0 ? vm->poll_interval : 4096;
    vm->poll_counter = interval;
    if (vm->poll)
        return vm->poll(vm->poll_opaque);
    return 0;
}

/* Emit the poll fast path (+ slow call) inline. Preserves rax/rdx (TOS).
 * The fast path is only the counter decrement: the poll pointer is tested in
 * the slow path (once per poll_interval backedges), so a tight loop pays
 * two instructions per iteration instead of a load+test+je+dec+jg. */
static void cp_emit_poll(CpEmit *e)
{
    int idx[6];
    int n = 0;
    /* dec dword [rbx+POLL_COUNTER] : FF /1 */
    cp_u8(e, 0xFF); cp_u8(e, 0x8B);
    cp_u32(e, (uint32_t)CP_OFF_POLL_COUNTER);
    /* jg skip */
    cp_u8(e, 0x0F); cp_u8(e, 0x8F);
    idx[n++] = cp_add_patch(e, (uint32_t)e->used, 1, 0);
    cp_u32(e, 0);
    /* slow path: preserve TOS across the C call. Three pushes + an 8-byte
     * pad keep rsp 16-byte aligned at the call site (Win64/SysV ABI). */
    cp_push(e, R10);
    cp_push(e, RAX);
    cp_push(e, RDX);
    cp_u8(e, 0x48); cp_u8(e, 0x83); cp_u8(e, 0xEC); cp_u8(e, 0x08); /* sub rsp,8 */
    cp_mov_rr(e, CP_ARGREG, RBX, 1);
    cp_mov_imm64(e, RAX, (uint64_t)(uintptr_t)&mb_lli_cp_poll);
    cp_u8(e, 0xFF); cp_u8(e, 0xD0);             /* call rax */
    cp_mov_rr(e, R11, RAX, 0);                  /* result in r11d (free scratch) */
    cp_u8(e, 0x48); cp_u8(e, 0x83); cp_u8(e, 0xC4); cp_u8(e, 0x08); /* add rsp,8 */
    cp_pop(e, RDX);
    cp_pop(e, RAX);
    cp_pop(e, R10);
    cp_alu_rr32(e, 0x85, R11, R11);
    cp_jcc_bail(e, CC_NE);
    /* patch skips to here */
    for (n--; n >= 0; n--) {
        int32_t here = (int32_t)e->used;
        int32_t rel = here - ((int32_t)e->patches[idx[n]].rel_at + 4);
        memcpy(e->buf + e->patches[idx[n]].rel_at, &rel, 4);
        e->patches[idx[n]].kind = -1;           /* already resolved */
    }
}

/* ------------------------------------------------------------------ */
/* local access helpers                                               */
/* ------------------------------------------------------------------ */

static int32_t cp_ldisp(int idx)
{
    return CP_OFF_LOCALS + 16 * idx;
}

/* load local idx into TOS: eax = payload (zero-extended), edx = tag */
static void cp_local_get(CpEmit *e, int idx)
{
    cp_ld(e, RAX, RBX, cp_ldisp(idx), 0);
    cp_ld(e, RDX, RBX, cp_ldisp(idx) + 8, 0);
}

/* store TOS into local idx */
static void cp_local_put(CpEmit *e, int idx)
{
    cp_st(e, RBX, cp_ldisp(idx), RAX, 1);
    cp_st(e, RBX, cp_ldisp(idx) + 8, RDX, 1);
}

/* store int32 immediate K (tag INT=0) into local idx */
static void cp_local_put_const(CpEmit *e, int idx, int32_t k)
{
    cp_mov_imm32(e, R10, (uint32_t)k);
    cp_st(e, RBX, cp_ldisp(idx), R10, 1);
    cp_mov_imm32(e, R10, 0);
    cp_st(e, RBX, cp_ldisp(idx) + 8, R10, 1);
}

/* bail out unless local tag == tag */
static void cp_check_local_tag(CpEmit *e, int idx, uint32_t tag)
{
    if (tag == MB_LLI_TAG_INT && idx >= 0 && idx < MB_LLI_MAX_LOCALS &&
        ((e->cur_loc_int >> idx) & 1u))
        return;                                   /* proven INT */
    if (tag <= 127) {
        cp_alu_mem32_imm8(e, 7, RBX, cp_ldisp(idx) + 8, (int8_t)tag);
    } else {
        cp_alu_imm32(e, 7, R10, 0);
        cp_ld(e, R10, RBX, cp_ldisp(idx) + 8, 0);
        cp_alu_imm32(e, 7, R10, tag);
    }
    cp_jcc_bail(e, CC_NE);
}

/* bail out unless RDX tag == tag; known_int says RDX is already INT */
static void cp_check_rdx_tag(CpEmit *e, uint32_t tag, int known_int)
{
    if (tag == MB_LLI_TAG_INT && known_int)
        return;
    cp_alu_imm32(e, 7, RDX, tag);
    cp_jcc_bail(e, CC_NE);
}

/* bail out unless TOS tag == tag */
static void cp_check_tos_tag(CpEmit *e, uint32_t tag)
{
    cp_check_rdx_tag(e, tag, e->cur_tos_int);
}

/* result of a comparison in TOS: bool flag in al -> packed BOOL */
static void cp_tos_bool(CpEmit *e, int cc)
{
    cp_setcc(e, cc);
    cp_movzx_al_eax(e);
    cp_mov_imm32(e, RDX, MB_LLI_TAG_BOOL);
}

/* bail out on signed overflow (OF) */
static void cp_jo_bail(CpEmit *e)
{
    cp_u8(e, 0x0F); cp_u8(e, 0x80);             /* jo rel32 */
    cp_add_patch(e, (uint32_t)e->used, 2, 0);
    cp_u32(e, 0);
}

/* mov dword [base+disp32], imm32 (C7 /0) */
static void cp_st_mem32_imm(CpEmit *e, int base, int32_t disp, uint32_t imm)
{
    cp_rex(e, 0, 0, base);
    cp_u8(e, 0xC7);
    cp_u8(e, (uint8_t)(0x80 | (base & 7)));
    cp_u32(e, (uint32_t)disp);
    cp_u32(e, imm);
}

static void cp_store_local_i32(CpEmit *e, int idx, int src32)
{
    /* zero-extend payload into the u64 slot, tag = INT (0) */
    cp_mov_rr(e, R10, src32, 0);
    cp_st(e, RBX, cp_ldisp(idx), R10, 1);
    cp_mov_imm32(e, R10, 0);
    cp_st(e, RBX, cp_ldisp(idx) + 8, R10, 1);
}

static void cp_patch_here(CpEmit *e, int pidx)
{
    int32_t here = (int32_t)e->used;
    int32_t rel;
    if (pidx < 0 || pidx >= e->npatches) return;
    rel = here - ((int32_t)e->patches[pidx].rel_at + 4);
    memcpy(e->buf + e->patches[pidx].rel_at, &rel, 4);
    e->patches[pidx].kind = -1;
}

/* idiv r32 for a register (r8/r10 etc.) */
static void cp_idiv_reg(CpEmit *e, int r)
{
    cp_rex(e, 0, 0, r);
    cp_u8(e, 0xF7);
    cp_u8(e, (uint8_t)(0xC0 | (7 << 3) | (r & 7)));
}

/* Nonnegative 32-bit modulo by a compile-time constant.
 *
 * For 0 <= a < 2^31 and d > 0 pick b = ceil(log2 d), s = 31 + b and
 * M = ceil(2^s / d). Then M < 2^32, a*M < 2^63 and
 *   floor(a*M / 2^s) == floor(a / d)
 * because a*(M*d - 2^s) < 2^31 * d <= 2^s. Remainder = a - q*d.
 * Replaces a ~20-cycle idiv with one 64-bit imul, a shift, and a 32-bit
 * imul/sub, all emitted as plain x86-64 bytes (no assembler). */
static int cp_mod_magic(uint32_t d, uint32_t *out_m, int *out_s)
{
    uint64_t p = 1, num, m;
    int b = 0, s;
    if (d == 0)
        return 0;
    while (p < (uint64_t)d) {
        p <<= 1;
        b++;
    }
    s = 31 + b;
    num = ((uint64_t)1 << s) + (uint64_t)d - 1;
    m = num / (uint64_t)d;
    if (m > 0xffffffffULL)
        return 0;
    *out_m = (uint32_t)m;
    *out_s = s;
    return 1;
}

static void cp_imul_rr64(CpEmit *e, int dst, int src)
{
    cp_rex(e, 1, dst, src);
    cp_u8(e, 0x0F);
    cp_u8(e, 0xAF);
    cp_u8(e, (uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
}

/* TOS payload rax >= 0 (32-bit), tag rdx must end as INT. */
static void cp_emit_mod_magic(CpEmit *e, uint32_t d)
{
    uint32_t m;
    int s;
    if (!cp_mod_magic(d, &m, &s)) {
        cp_mov_imm32(e, R8, d);
        cp_u8(e, 0x99);
        cp_idiv_reg(e, R8);
        cp_mov_rr(e, RAX, RDX, 0);
        cp_zero32(e, RDX);
        return;
    }
    /* mov eax, eax (zero-extend a into rax); mov r10d, eax (save a) */
    cp_alu_rr32(e, 0x89, RAX, RAX);
    cp_mov_rr(e, R10, RAX, 0);
    /* mov r8d, M; imul rax, r8 */
    cp_mov_imm32(e, R8, m);
    cp_imul_rr64(e, RAX, R8);
    /* mov ecx, s; shr rax, cl */
    cp_mov_imm32(e, RCX, (uint32_t)s);
    cp_rex(e, 1, 0, RAX);
    cp_u8(e, 0xD3);
    cp_u8(e, 0xE8);
    /* imul eax, eax, d; sub r10d, eax; mov eax, r10d */
    cp_u8(e, 0x69);
    cp_u8(e, 0xC0);
    cp_i32(e, (int32_t)d);
    cp_alu_rr32(e, 0x29, R10, RAX);
    cp_mov_rr(e, RAX, R10, 0);
    cp_zero32(e, RDX);
}

/* ------------------------------------------------------------------ */
/* instruction decoding (validation + branch targets)                 */
/* ------------------------------------------------------------------ */

static int cp_insn_size(uint8_t op)
{
    switch (op) {
    case MB_LLI_OP_push_i32: return 5;
    case MB_LLI_OP_get_loc: case MB_LLI_OP_put_loc: return 3;
    case MB_LLI_OP_inc_loc: return 2;
    case MB_LLI_OP_if_false: case MB_LLI_OP_goto: return 5;
    case MB_LLI_OP_add: case MB_LLI_OP_mul: case MB_LLI_OP_mod:
    case MB_LLI_OP_lt: case MB_LLI_OP_return: case MB_LLI_OP_drop:
    case MB_LLI_OP_dup: case MB_LLI_OP_undefined: case MB_LLI_OP_sub:
    case MB_LLI_OP_nop:
        return 1;

    case MB_LLI_OP_checked_nop: return 1;
    case MB_LLI_OP_get_arg: case MB_LLI_OP_put_arg: case MB_LLI_OP_set_arg:
    case MB_LLI_OP_set_loc: case MB_LLI_OP_get_loc_check:
    case MB_LLI_OP_put_loc_check: case MB_LLI_OP_put_loc_check_init:
    case MB_LLI_OP_set_loc_uninit:
        return 3;
    case MB_LLI_OP_dec_loc: case MB_LLI_OP_add_loc:
    case MB_LLI_OP_checked_inc_loc: return 2;
    case MB_LLI_OP_post_inc: case MB_LLI_OP_post_dec: return 1;
    case MB_LLI_OP_lte: case MB_LLI_OP_gt: case MB_LLI_OP_gte:
    case MB_LLI_OP_eq: case MB_LLI_OP_neq: case MB_LLI_OP_strict_eq:
    case MB_LLI_OP_strict_neq: case MB_LLI_OP_shl: case MB_LLI_OP_sar:
    case MB_LLI_OP_shr: case MB_LLI_OP_and: case MB_LLI_OP_xor:
    case MB_LLI_OP_or: case MB_LLI_OP_neg: case MB_LLI_OP_bitnot:
    case MB_LLI_OP_lnot: case MB_LLI_OP_true: case MB_LLI_OP_false:
    case MB_LLI_OP_null: case MB_LLI_OP_checked_add:
    case MB_LLI_OP_checked_sub: case MB_LLI_OP_checked_mul:
    case MB_LLI_OP_checked_mod: case MB_LLI_OP_checked_lt:
    case MB_LLI_OP_checked_return:
        return 1;
    case MB_LLI_OP_if_true: case MB_LLI_OP_checked_if_false: return 5;
    default: return 0;
    }
}

static int cp_op_branch(uint8_t op)
{
    return op == MB_LLI_OP_if_false || op == MB_LLI_OP_goto ||
           op == MB_LLI_OP_if_true || op == MB_LLI_OP_checked_if_false;
}

/* Returns program length, or 0 on unsupported / malformed bytecode. */
static size_t cp_scan(CpEmit *e, const uint8_t *code, size_t len)
{
    size_t off = 0;
    while (off < len) {
        int sz = cp_insn_size(code[off]);
        if (sz <= 0) return 0;
        if (cp_op_branch(code[off])) {
            int32_t t = (int32_t)off + 5 + cp_rd_i32(code + off + 1);
            if (t < 0 || (size_t)t >= len) return 0;
            cp_add_target(e, t);
        }
        off += (size_t)sz;
    }
    return off;
}

/* ------------------------------------------------------------------ */
/* checked condition helper: truth value of TOS -> r10d (0/1)         */
/* ------------------------------------------------------------------ */

static void cp_tos_truth_r10(CpEmit *e)
{
    int skip;
    cp_alu_imm32(e, 7, RDX, 3);                 /* cmp edx, 3 */
    cp_jcc_bail(e, CC_A);                       /* tag > 3 -> deopt */
    cp_zero32(e, R10);                 /* xor r10d, r10d */
    cp_alu_imm32(e, 7, RDX, 2);                 /* cmp edx, 2 */
    cp_u8(e, 0x0F); cp_u8(e, 0x83);             /* jae skip */
    skip = cp_add_patch(e, (uint32_t)e->used, 1, 0);
    cp_u32(e, 0);
    cp_alu_rr32(e, 0x85, RAX, RAX);             /* test eax, eax */
    cp_setcc(e, CC_NE);
    cp_movzx_al_eax(e);
    cp_mov_rr(e, R10, RAX, 0);                  /* r10d = truth */
    cp_patch_here(e, skip);
}

/* ------------------------------------------------------------------ */
/* fusion helpers                                                     */
/* ------------------------------------------------------------------ */

static int cp_is_getloc(uint8_t op)
{
    return op == MB_LLI_OP_get_loc || op == MB_LLI_OP_get_arg;
}

static int cp_is_putloc(uint8_t op)
{
    return op == MB_LLI_OP_put_loc || op == MB_LLI_OP_put_arg ||
           op == MB_LLI_OP_set_loc || op == MB_LLI_OP_set_arg ||
           op == MB_LLI_OP_put_loc_check ||
           op == MB_LLI_OP_put_loc_check_init;
}


/* True when the instruction at bc_off consumes TOS without observing
 * zero sign. A jump target there is still fine: the peephole only
 * changes the value this producer leaves, and every path that reaches
 * the consumer from this producer goes through it. */
static int cp_nz_consumer_at(const uint8_t *code, size_t len, int32_t bc_off)
{
    if (bc_off < 0 || (size_t)bc_off >= len)
        return 0;
    switch (code[bc_off]) {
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

static int cp_local_const(const CpEmit *e, int idx, int32_t *out)
{
    if (idx < 0 || idx >= MB_LLI_MAX_LOCALS) return 0;
    if (!e->lconst_ok[idx]) return 0;
    *out = e->lconst[idx];
    return 1;
}

/* Signed modulo by a positive constant k. Non-negative inputs use the
 * magic-number sequence; negative inputs fall back to idiv (matching C/JS
 * truncation toward zero, which is what the untyped mod op does). */
static void cp_emit_const_mod_signed(CpEmit *e, uint32_t k)
{
    int pneg, pdone;
    cp_alu_rr32(e, 0x85, RAX, RAX);
    cp_u8(e, 0x0F); cp_u8(e, 0x88);             /* js slow */
    pneg = cp_add_patch(e, (uint32_t)e->used, 1, 0);
    cp_u32(e, 0);
    cp_emit_mod_magic(e, k);
    cp_u8(e, 0xE9);
    pdone = cp_add_patch(e, (uint32_t)e->used, 1, 0);
    cp_u32(e, 0);
    cp_patch_here(e, pneg);
    cp_mov_rr(e, R10, RAX, 0);
    cp_mov_imm32(e, R8, k);
    cp_u8(e, 0x99);                              /* cdq */
    cp_idiv_reg(e, R8);
    cp_mov_rr(e, RAX, RDX, 0);
    cp_zero32(e, RDX);
    cp_patch_here(e, pdone);
}

/* Checked JS int32 remainder, all signs: eax = a, divisor in breg.
 * Bails (deopt) only where the JS result is not int32: b == 0 -> NaN,
 * exact division of a negative dividend -> -0 (incl. INT32_MIN % -1,
 * which would also trap idiv). Result eax, tag edx = INT. */
static void cp_emit_checked_mod_reg(CpEmit *e, int breg)
{
    int ok1, ok2 = -1;
    cp_mov_rr(e, R10, RAX, 0);                  /* save a */
    cp_alu_rr32(e, 0x85, breg, breg);
    cp_jcc_bail(e, CC_E);                       /* b == 0 */
    cp_alu_imm32(e, 7, RAX, 0x80000000u);       /* cmp eax, INT32_MIN */
    cp_u8(e, 0x0F); cp_u8(e, 0x85);             /* jne ok1 */
    ok1 = cp_add_patch(e, (uint32_t)e->used, 1, 0);
    cp_u32(e, 0);
    cp_alu_imm32(e, 7, breg, 0xffffffffu);      /* cmp breg, -1 */
    cp_jcc_bail(e, CC_E);
    cp_patch_here(e, ok1);
    cp_u8(e, 0x99);                             /* cdq */
    cp_idiv_reg(e, breg);
    if (!e->nz_ok) {
        cp_alu_rr32(e, 0x85, RDX, RDX);
        cp_u8(e, 0x0F); cp_u8(e, 0x85);         /* jne ok2 */
        ok2 = cp_add_patch(e, (uint32_t)e->used, 1, 0);
        cp_u32(e, 0);
        cp_alu_rr32(e, 0x85, R10, R10);
        cp_jcc_bail(e, CC_S);                   /* r == 0, a < 0: -0 */
        cp_patch_here(e, ok2);
    }
    cp_mov_rr(e, RAX, RDX, 0);
    cp_zero32(e, RDX);
}

/* Checked JS int32 remainder by a nonzero constant k, eax = a.
 * Magnitude via magic multiply (or mask for power-of-two |k|), sign of
 * the dividend reapplied; bails on -0 results and a == INT32_MIN on
 * the negative path (magnitude 2^31 is outside the magic proof). */
static void cp_emit_checked_const_mod(CpEmit *e, int32_t k)
{
    uint32_t d;
    int pneg, pdone;
    if (k == INT32_MIN) {
        int ok;
        cp_alu_imm32(e, 7, RAX, 0x80000000u);
        if (!e->nz_ok) {
            cp_jcc_bail(e, CC_E);               /* a == INT32_MIN: -0 */
            cp_zero32(e, RDX);                  /* result is a itself */
            return;
        }
        /* a == INT32_MIN gives -0, kept as int 0 for the consumer */
        cp_u8(e, 0x0F); cp_u8(e, 0x85);         /* jne ok */
        ok = cp_add_patch(e, (uint32_t)e->used, 1, 0);
        cp_u32(e, 0);
        cp_zero32(e, RAX);
        cp_patch_here(e, ok);
        cp_zero32(e, RDX);
        return;
    }
    d = k < 0 ? (uint32_t)-k : (uint32_t)k;
    if (d == 1) {
        if (!e->nz_ok) {
            cp_alu_rr32(e, 0x85, RAX, RAX);
            cp_jcc_bail(e, CC_S);               /* a < 0: -0 */
        }
        cp_zero32(e, RAX);
        cp_zero32(e, RDX);
        return;
    }
    cp_alu_rr32(e, 0x85, RAX, RAX);
    cp_u8(e, 0x0F); cp_u8(e, 0x88);             /* js neg */
    pneg = cp_add_patch(e, (uint32_t)e->used, 1, 0);
    cp_u32(e, 0);
    if ((d & (d - 1)) == 0) {
        cp_alu_imm32(e, 4, RAX, d - 1);         /* and eax, d-1 */
        cp_zero32(e, RDX);
    } else {
        cp_emit_mod_magic(e, d);
    }
    cp_u8(e, 0xE9);
    pdone = cp_add_patch(e, (uint32_t)e->used, 1, 0);
    cp_u32(e, 0);
    cp_patch_here(e, pneg);
    cp_alu_imm32(e, 7, RAX, 0x80000000u);
    cp_jcc_bail(e, CC_E);                       /* a == INT32_MIN */
    cp_u8(e, 0xF7); cp_u8(e, 0xD8);             /* neg eax: |a| */
    if ((d & (d - 1)) == 0) {
        cp_alu_imm32(e, 4, RAX, d - 1);
        cp_zero32(e, RDX);
    } else {
        cp_emit_mod_magic(e, d);
    }
    if (!e->nz_ok) {
        cp_alu_rr32(e, 0x85, RAX, RAX);
        cp_jcc_bail(e, CC_E);                   /* r == 0, a < 0: -0 */
    }
    cp_u8(e, 0xF7); cp_u8(e, 0xD8);             /* neg eax */
    cp_zero32(e, RDX);
    cp_patch_here(e, pdone);
}

static void cp_fused_local_imm(CpEmit *e, uint8_t op, int a, int32_t k);
static void cp_fused_imm_bin(CpEmit *e, uint8_t op, int32_t k);

/* emit an untyped binary op on TOS with local A and local B */
static void cp_fused_ll_bin(CpEmit *e, uint8_t op, int a, int b)
{
    int32_t kb;
    cp_spill(e);                                /* old TOS below result */
    cp_ld(e, RAX, RBX, cp_ldisp(a), 0);
    if (cp_local_const(e, b, &kb)) {
        if (op == MB_LLI_OP_mod) {
            if (kb == 0) {
                cp_zero32(e, RAX);
                cp_mov_imm32(e, RDX, MB_LLI_TAG_UNDEFINED);
            } else if (kb > 0) {
                cp_emit_const_mod_signed(e, (uint32_t)kb);
            } else {
                cp_mov_rr(e, R10, RAX, 0);
                cp_mov_imm32(e, R8, (uint32_t)kb);
                cp_u8(e, 0x99);
                cp_idiv_reg(e, R8);
                cp_mov_rr(e, RAX, RDX, 0);
                cp_zero32(e, RDX);
            }
            return;
        }
        if (op == MB_LLI_OP_lt) {
            cp_alu_imm32(e, 7, RAX, (uint32_t)kb);
            cp_tos_bool(e, CC_L);
            return;
        }
        cp_fused_imm_bin(e, op, kb);
        return;
    }
    switch (op) {
    case MB_LLI_OP_add:
        cp_alu_rm32(e, 0x03, RAX, RBX, cp_ldisp(b));
        cp_zero32(e, RDX);
        break;
    case MB_LLI_OP_sub:
        cp_alu_rm32(e, 0x2B, RAX, RBX, cp_ldisp(b));
        cp_zero32(e, RDX);
        break;
    case MB_LLI_OP_mul:
        cp_imul_rm32(e, RAX, RBX, cp_ldisp(b));
        cp_zero32(e, RDX);
        break;
    case MB_LLI_OP_mod: {
        int p1, p2;
        cp_mov_rr(e, R10, RAX, 0);              /* a */
        cp_ld(e, R11, RBX, cp_ldisp(b), 0);     /* b */
        cp_alu_rr32(e, 0x85, R11, R11);
        cp_u8(e, 0x0F); cp_u8(e, 0x84);         /* je b==0 -> undef */
        p1 = cp_add_patch(e, (uint32_t)e->used, 1, 0);
        cp_u32(e, 0);
        cp_mov_rr(e, RAX, R10, 0);
        cp_u8(e, 0x99);                          /* cdq */
        cp_idiv_reg(e, R11);
        cp_mov_rr(e, RAX, RDX, 0);              /* remainder */
        cp_zero32(e, RDX);
        cp_u8(e, 0xE9);
        p2 = cp_add_patch(e, (uint32_t)e->used, 1, 0);
        cp_u32(e, 0);
        cp_patch_here(e, p1);
        cp_zero32(e, RAX);             /* eax = 0 */
        cp_mov_imm32(e, RDX, MB_LLI_TAG_UNDEFINED);
        cp_patch_here(e, p2);
        break;
    }
    case MB_LLI_OP_lt: {
        cp_ld(e, R10, RBX, cp_ldisp(b), 0);
        cp_alu_rr32(e, 0x39, RAX, R10);         /* cmp eax, r10d = a - b */
        cp_tos_bool(e, CC_L);
        break;
    }
    default: e->failed = 1; break;
    }
}

/* checked variant: get_loc A; get_loc B; checked_op */
static void cp_fused_ll_cbin(CpEmit *e, uint8_t op, int a, int b)
{
    cp_spill(e);
    cp_check_local_tag(e, a, MB_LLI_TAG_INT);
    cp_check_local_tag(e, b, MB_LLI_TAG_INT);
    cp_ld(e, RAX, RBX, cp_ldisp(a), 0);
    cp_ld(e, R11, RBX, cp_ldisp(b), 0);
    cp_mov_rr(e, R8, R11, 0);                   /* b payload in r8d */
    switch (op) {
    case MB_LLI_OP_checked_add:
        cp_alu_rr32(e, 0x01, RAX, R8); cp_jo_bail(e); break;
    case MB_LLI_OP_checked_sub:
        cp_alu_rr32(e, 0x29, RAX, R8); cp_jo_bail(e); break;
    case MB_LLI_OP_checked_mul: {
        int ok;
        if (!e->nz_ok) cp_mov_rr(e, R10, RAX, 0);
        cp_imul_rr32(e, RAX, R8);
        cp_jo_bail(e);
        if (!e->nz_ok) {
        cp_alu_rr32(e, 0x85, RAX, RAX);
        cp_u8(e, 0x0F); cp_u8(e, 0x85);         /* jne ok */
        ok = cp_add_patch(e, (uint32_t)e->used, 1, 0);
        cp_u32(e, 0);
        cp_alu_rr32(e, 0x09, R10, R8);
        cp_alu_rr32(e, 0x85, R10, R10);
        cp_jcc_bail(e, CC_S);
        cp_patch_here(e, ok);
        }
        break;
    }
    case MB_LLI_OP_checked_mod:
        cp_emit_checked_mod_reg(e, R8);
        return;
    case MB_LLI_OP_checked_lt:
        cp_alu_rr32(e, 0x39, RAX, R8);
        cp_tos_bool(e, CC_L);
        return;
    default: e->failed = 1; return;
    }
    cp_zero32(e, RDX);                 /* tag = INT */
}

/* push_i32 K + binary: previous TOS (eax/edx) op K */
static void cp_fused_imm_bin(CpEmit *e, uint8_t op, int32_t k)
{
    switch (op) {
    case MB_LLI_OP_add:
        cp_alu_imm32(e, 0, RAX, (uint32_t)k); cp_zero32(e, RDX); break;
    case MB_LLI_OP_sub:
        cp_alu_imm32(e, 5, RAX, (uint32_t)k); cp_zero32(e, RDX); break;
    case MB_LLI_OP_mul:
        cp_u8(e, 0x69); cp_u8(e, 0xC0); cp_i32(e, k);
        cp_zero32(e, RDX); break;
    case MB_LLI_OP_checked_add:
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        cp_alu_imm32(e, 0, RAX, (uint32_t)k); cp_jo_bail(e);
        cp_zero32(e, RDX); break;
    case MB_LLI_OP_checked_sub:
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        cp_alu_imm32(e, 5, RAX, (uint32_t)k); cp_jo_bail(e);
        cp_zero32(e, RDX); break;
    case MB_LLI_OP_checked_mul: {
        int ok;
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        if (k <= 0 && !e->nz_ok) cp_mov_rr(e, R10, RAX, 0);
        cp_u8(e, 0x69); cp_u8(e, 0xC0); cp_i32(e, k);
        cp_jo_bail(e);
        if (k <= 0 && !e->nz_ok) {
            /* k > 0 can never produce -0 (0 * k = +0), so only k <= 0
             * needs the negative-zero guard. */
            cp_alu_rr32(e, 0x85, RAX, RAX);
            cp_u8(e, 0x0F); cp_u8(e, 0x85);
            ok = cp_add_patch(e, (uint32_t)e->used, 1, 0);
            cp_u32(e, 0);
            cp_mov_imm32(e, R11, (uint32_t)k);
            cp_alu_rr32(e, 0x09, R10, R11);
            cp_alu_rr32(e, 0x85, R10, R10);
            cp_jcc_bail(e, CC_S);
            cp_patch_here(e, ok);
        }
        cp_zero32(e, RDX); break;
    }
    case MB_LLI_OP_checked_mod: {
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        if (k == 0) { cp_jmp_bail(e); break; }  /* NaN */
        cp_emit_checked_const_mod(e, k);
        break;
    }
    case MB_LLI_OP_lt:
        cp_alu_imm32(e, 7, RAX, (uint32_t)k);
        cp_tos_bool(e, CC_L);
        break;
    case MB_LLI_OP_checked_lt:
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        cp_alu_imm32(e, 7, RAX, (uint32_t)k);
        cp_tos_bool(e, CC_L);
        break;
    default: e->failed = 1; break;
    }
}

/* get_loc A; push_i32 K; op */
static void cp_fused_local_imm(CpEmit *e, uint8_t op, int a, int32_t k)
{
    int checked = (op == MB_LLI_OP_checked_add || op == MB_LLI_OP_checked_sub ||
                   op == MB_LLI_OP_checked_mul || op == MB_LLI_OP_checked_mod ||
                   op == MB_LLI_OP_checked_lt);
    cp_spill(e);
    if (checked) cp_check_local_tag(e, a, MB_LLI_TAG_INT);
    cp_ld(e, RAX, RBX, cp_ldisp(a), 0);
    switch (op) {
    case MB_LLI_OP_add: case MB_LLI_OP_checked_add:
        cp_alu_imm32(e, 0, RAX, (uint32_t)k);
        if (op == MB_LLI_OP_checked_add) cp_jo_bail(e);
        cp_zero32(e, RDX); break;
    case MB_LLI_OP_sub: case MB_LLI_OP_checked_sub:
        cp_alu_imm32(e, 5, RAX, (uint32_t)k);
        if (op == MB_LLI_OP_checked_sub) cp_jo_bail(e);
        cp_zero32(e, RDX); break;
    case MB_LLI_OP_mul: case MB_LLI_OP_checked_mul: {
        int ok;
        if (op == MB_LLI_OP_checked_mul && k <= 0 && !e->nz_ok)
            cp_mov_rr(e, R10, RAX, 0);
        cp_u8(e, 0x69); cp_u8(e, 0xC0); cp_i32(e, k);
        if (op == MB_LLI_OP_checked_mul) {
            cp_jo_bail(e);
            if (k <= 0 && !e->nz_ok) {
                /* k > 0 can never produce -0 (0 * k = +0). */
                cp_alu_rr32(e, 0x85, RAX, RAX);
                cp_u8(e, 0x0F); cp_u8(e, 0x85);
                ok = cp_add_patch(e, (uint32_t)e->used, 1, 0);
                cp_u32(e, 0);
                cp_mov_imm32(e, R11, (uint32_t)k);
                cp_alu_rr32(e, 0x09, R10, R11);
                cp_alu_rr32(e, 0x85, R10, R10);
                cp_jcc_bail(e, CC_S);
                cp_patch_here(e, ok);
            }
        }
        cp_zero32(e, RDX); break;
    }
    case MB_LLI_OP_mod: case MB_LLI_OP_checked_mod: {
        if (op == MB_LLI_OP_checked_mod) {
            if (k == 0) { cp_jmp_bail(e); break; }  /* NaN */
            cp_emit_checked_const_mod(e, k);
            break;
        }
        if (k == 0) {
            cp_zero32(e, RAX);
            cp_mov_imm32(e, RDX, MB_LLI_TAG_UNDEFINED);
            break;
        }
        if (k > 0) {
            cp_emit_const_mod_signed(e, (uint32_t)k);
            break;
        }
        cp_mov_rr(e, R10, RAX, 0);
        cp_mov_imm32(e, R8, (uint32_t)k);
        cp_u8(e, 0x99);
        cp_idiv_reg(e, R8);
        cp_mov_rr(e, RAX, RDX, 0);
        cp_zero32(e, RDX);
        break;
    }
    case MB_LLI_OP_lt: case MB_LLI_OP_checked_lt:
        cp_alu_imm32(e, 7, RAX, (uint32_t)k);
        cp_tos_bool(e, CC_L);
        break;
    default: e->failed = 1; break;
    }
}


/* get_loc A; <binop>  -> TOS = TOS op localA (stack depth unchanged) */
static void cp_fused_tos_local(CpEmit *e, uint8_t op, int a)
{
    int32_t k;
    if (cp_local_const(e, a, &k)) {
        if (op == MB_LLI_OP_mod && k > 0) {
            cp_emit_const_mod_signed(e, (uint32_t)k);
            return;
        }
        if (op == MB_LLI_OP_add || op == MB_LLI_OP_sub ||
            op == MB_LLI_OP_mul || op == MB_LLI_OP_lt ||
            op == MB_LLI_OP_checked_add || op == MB_LLI_OP_checked_sub ||
            op == MB_LLI_OP_checked_mul || op == MB_LLI_OP_checked_mod ||
            op == MB_LLI_OP_checked_lt) {
            cp_fused_imm_bin(e, op, k);
            return;
        }
    }
    cp_ld(e, R11, RBX, cp_ldisp(a), 0);        /* b = local A payload */
    switch (op) {
    case MB_LLI_OP_add:
        cp_alu_rr32(e, 0x01, RAX, R11); cp_zero32(e, RDX); break;
    case MB_LLI_OP_sub:
        cp_alu_rr32(e, 0x29, RAX, R11); cp_zero32(e, RDX); break;
    case MB_LLI_OP_mul:
        cp_imul_rr32(e, RAX, R11); cp_zero32(e, RDX); break;
    case MB_LLI_OP_lt:
        cp_alu_rr32(e, 0x39, RAX, R11); cp_tos_bool(e, CC_L); break;
    case MB_LLI_OP_mod: {
        int p1, p2;
        cp_alu_rr32(e, 0x85, R11, R11);
        cp_u8(e, 0x0F); cp_u8(e, 0x84);
        p1 = cp_add_patch(e, (uint32_t)e->used, 1, 0);
        cp_u32(e, 0);
        cp_u8(e, 0x99);
        cp_idiv_reg(e, R11);
        cp_mov_rr(e, RAX, RDX, 0);
        cp_zero32(e, RDX);
        cp_u8(e, 0xE9);
        p2 = cp_add_patch(e, (uint32_t)e->used, 1, 0);
        cp_u32(e, 0);
        cp_patch_here(e, p1);
        cp_zero32(e, RAX);
        cp_mov_imm32(e, RDX, MB_LLI_TAG_UNDEFINED);
        cp_patch_here(e, p2);
        break;
    }
    case MB_LLI_OP_checked_add:
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        cp_check_local_tag(e, a, MB_LLI_TAG_INT);
        cp_alu_rr32(e, 0x01, RAX, R11); cp_jo_bail(e); cp_zero32(e, RDX); break;
    case MB_LLI_OP_checked_sub:
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        cp_check_local_tag(e, a, MB_LLI_TAG_INT);
        cp_alu_rr32(e, 0x29, RAX, R11); cp_jo_bail(e); cp_zero32(e, RDX); break;
    case MB_LLI_OP_checked_mul: {
        int ok;
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        cp_check_local_tag(e, a, MB_LLI_TAG_INT);
        if (!e->nz_ok) cp_mov_rr(e, R10, RAX, 0);
        cp_imul_rr32(e, RAX, R11);
        cp_jo_bail(e);
        if (!e->nz_ok) {
        cp_alu_rr32(e, 0x85, RAX, RAX);
        cp_u8(e, 0x0F); cp_u8(e, 0x85);
        ok = cp_add_patch(e, (uint32_t)e->used, 1, 0);
        cp_u32(e, 0);
        cp_alu_rr32(e, 0x09, R10, R11);
        cp_alu_rr32(e, 0x85, R10, R10);
        cp_jcc_bail(e, CC_S);
        cp_patch_here(e, ok);
        }
        cp_zero32(e, RDX); break;
    }
    case MB_LLI_OP_checked_mod:
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        cp_check_local_tag(e, a, MB_LLI_TAG_INT);
        cp_emit_checked_mod_reg(e, R11);
        break;
    case MB_LLI_OP_checked_lt:
        cp_check_tos_tag(e, MB_LLI_TAG_INT);
        cp_check_local_tag(e, a, MB_LLI_TAG_INT);
        cp_alu_rr32(e, 0x39, RAX, R11); cp_tos_bool(e, CC_L); break;
    default: e->failed = 1; break;
    }
}

/* ------------------------------------------------------------------ */
/* compile                                                            */
/* ------------------------------------------------------------------ */

/* Abstract interpretation: which locals and stack slots are definitely INT
 * at each instruction start. The lattice is a bitset of "definitely INT"
 * facts; merges intersect. A checked op's tag guard is skipped when the
 * operand is proven INT on every path reaching it; unknown/conflicting
 * states simply leave the bits clear, so the guard is emitted as before. */
#define CP_BIT_GET(arr, idx)                                                 \
    (((idx) >= 0 && (idx) < MB_LLI_MAX_STACK)                                \
         ? (int)(((arr)[(idx) >> 6] >> ((idx) & 63)) & 1u) : 0)
#define CP_BIT_SET(arr, idx, v)                                              \
    do {                                                                      \
        if ((idx) >= 0 && (idx) < MB_LLI_MAX_STACK) {                        \
            if (v) (arr)[(idx) >> 6] |= (uint64_t)1 << ((idx) & 63);         \
            else (arr)[(idx) >> 6] &= ~((uint64_t)1 << ((idx) & 63));        \
        }                                                                     \
    } while (0)

static void cp_find_int_types(CpEmit *e, const uint8_t *code, size_t len)
{
    uint64_t loc_int[CP_MAX_BC];
    uint64_t stk_int[CP_MAX_BC][CP_STACK_WORDS];
    int16_t  depth[CP_MAX_BC];
    uint8_t  tos_int[CP_MAX_BC];
    uint8_t  seen[CP_MAX_BC];
    uint8_t  poison[CP_MAX_BC];
    uint8_t  is_start[CP_MAX_BC];
    size_t   off;
    int i, pass, converged = 0;

    for (i = 0; i < CP_MAX_BC; i++) {
        e->type_loc[i] = 0;
        e->type_tos[i] = 0;
        e->type_under[i] = 0;
    }
    if (!code || len == 0 || len > CP_MAX_BC) return;

    for (i = 0; i < (int)len; i++) is_start[i] = 0;
    {
        size_t off = 0;
        while (off < len) {
            int sz = cp_insn_size(code[off]);
            if (sz <= 0) return;
            is_start[off] = 1;
            off += (size_t)sz;
        }
    }

    for (i = 0; i < (int)len; i++) {
        int w;
        loc_int[i] = 0;
        depth[i] = 0;
        tos_int[i] = 0;
        seen[i] = 0;
        poison[i] = 0;
        for (w = 0; w < CP_STACK_WORDS; w++) stk_int[i][w] = 0;
    }
    seen[0] = 1;

    for (pass = 0; pass < 32; pass++) {
        int changed = 0;
        size_t off = 0;
        while (off < len) {
            uint8_t op = code[off];
            int sz = cp_insn_size(op);
            uint64_t ol;
            uint64_t os[CP_STACK_WORDS];
            int od, ot, opz, w;
            int32_t succ[2];
            int nsucc = 0, si;

            if (sz <= 0) break;
            if (!seen[off]) { off += (size_t)sz; continue; }
            ol = loc_int[off];
            for (w = 0; w < CP_STACK_WORDS; w++) os[w] = stk_int[off][w];
            od = depth[off];
            ot = tos_int[off];
            opz = poison[off];

            if (!opz) {
                switch (op) {
                case MB_LLI_OP_nop: case MB_LLI_OP_checked_nop:
                case MB_LLI_OP_goto:
                    break;
                case MB_LLI_OP_push_i32:
                    if (od < MB_LLI_MAX_STACK) {
                        if (od >= 1) CP_BIT_SET(os, od - 1, ot);
                        ot = 1; od++;
                    } else opz = 1;
                    break;
                case MB_LLI_OP_true: case MB_LLI_OP_false:
                case MB_LLI_OP_null: case MB_LLI_OP_undefined:
                    if (od < MB_LLI_MAX_STACK) {
                        if (od >= 1) CP_BIT_SET(os, od - 1, ot);
                        ot = 0; od++;
                    } else opz = 1;
                    break;
                case MB_LLI_OP_get_loc: case MB_LLI_OP_get_arg:
                case MB_LLI_OP_get_loc_check: {
                    int idx = cp_rd_u16(code + off + 1);
                    int isint = (idx >= 0 && idx < MB_LLI_MAX_LOCALS)
                                     ? (int)((ol >> idx) & 1u) : 0;
                    if (od < MB_LLI_MAX_STACK) {
                        if (od >= 1) CP_BIT_SET(os, od - 1, ot);
                        ot = isint; od++;
                    } else opz = 1;
                    break;
                }
                case MB_LLI_OP_dup:
                    if (od >= 1 && od < MB_LLI_MAX_STACK) {
                        CP_BIT_SET(os, od - 1, ot);
                        od++;
                    } else opz = 1;
                    break;
                case MB_LLI_OP_post_inc: case MB_LLI_OP_post_dec:
                    if (od < MB_LLI_MAX_STACK) {
                        if (od >= 1) CP_BIT_SET(os, od - 1, ot);
                        ot = 1; od++;
                    } else opz = 1;
                    break;
                case MB_LLI_OP_put_loc: case MB_LLI_OP_put_arg:
                case MB_LLI_OP_put_loc_check:
                case MB_LLI_OP_put_loc_check_init: {
                    int idx = cp_rd_u16(code + off + 1);
                    if (idx >= 0 && idx < MB_LLI_MAX_LOCALS) {
                        if (ot) ol |= (uint64_t)1 << idx;
                        else ol &= ~((uint64_t)1 << idx);
                    }
                    if (od >= 1) {
                        ot = (od >= 2) ? CP_BIT_GET(os, od - 2) : 0;
                        od--;
                    } else opz = 1;
                    break;
                }
                case MB_LLI_OP_set_loc: case MB_LLI_OP_set_arg: {
                    int idx = cp_rd_u16(code + off + 1);
                    if (idx >= 0 && idx < MB_LLI_MAX_LOCALS) {
                        if (ot) ol |= (uint64_t)1 << idx;
                        else ol &= ~((uint64_t)1 << idx);
                    }
                    break;
                }
                case MB_LLI_OP_set_loc_uninit: {
                    int idx = cp_rd_u16(code + off + 1);
                    if (idx >= 0 && idx < MB_LLI_MAX_LOCALS)
                        ol &= ~((uint64_t)1 << idx);
                    break;
                }
                case MB_LLI_OP_inc_loc: case MB_LLI_OP_dec_loc:
                case MB_LLI_OP_checked_inc_loc: {
                    int idx = code[off + 1];
                    if (idx < MB_LLI_MAX_LOCALS)
                        ol |= (uint64_t)1 << idx;
                    break;
                }
                case MB_LLI_OP_add_loc: {
                    int idx = code[off + 1];
                    if (idx < MB_LLI_MAX_LOCALS)
                        ol |= (uint64_t)1 << idx;
                    if (od >= 1) {
                        ot = (od >= 2) ? CP_BIT_GET(os, od - 2) : 0;
                        od--;
                    } else opz = 1;
                    break;
                }
                case MB_LLI_OP_drop:
                case MB_LLI_OP_if_false: case MB_LLI_OP_if_true:
                case MB_LLI_OP_checked_if_false:
                    if (od >= 1) {
                        ot = (od >= 2) ? CP_BIT_GET(os, od - 2) : 0;
                        od--;
                    } else opz = 1;
                    break;
                case MB_LLI_OP_add: case MB_LLI_OP_sub:
                case MB_LLI_OP_mul:
                case MB_LLI_OP_checked_add: case MB_LLI_OP_checked_sub:
                case MB_LLI_OP_checked_mul: case MB_LLI_OP_checked_mod:
                case MB_LLI_OP_shl: case MB_LLI_OP_sar: case MB_LLI_OP_shr:
                case MB_LLI_OP_and: case MB_LLI_OP_xor: case MB_LLI_OP_or:
                    if (od >= 2) { od--; ot = 1; } else opz = 1;
                    break;
                case MB_LLI_OP_mod:
                    /* untyped mod by zero yields undefined, not INT */
                    if (od >= 2) { od--; ot = 0; } else opz = 1;
                    break;
                case MB_LLI_OP_lt: case MB_LLI_OP_checked_lt:
                case MB_LLI_OP_lte: case MB_LLI_OP_gt:
                case MB_LLI_OP_gte: case MB_LLI_OP_eq: case MB_LLI_OP_neq:
                case MB_LLI_OP_strict_eq: case MB_LLI_OP_strict_neq:
                    if (od >= 2) { od--; ot = 0; } else opz = 1;
                    break;
                case MB_LLI_OP_neg: case MB_LLI_OP_bitnot:
                    if (od >= 1) ot = 1; else opz = 1;
                    break;
                case MB_LLI_OP_lnot:
                    ot = 0;
                    break;
                case MB_LLI_OP_return: case MB_LLI_OP_checked_return:
                    break;
                default:
                    opz = 1;
                    break;
                }
            }

            if (op == MB_LLI_OP_goto) {
                succ[nsucc++] = off + 5 + cp_rd_i32(code + off + 1);
            } else if (op == MB_LLI_OP_if_false || op == MB_LLI_OP_if_true ||
                       op == MB_LLI_OP_checked_if_false) {
                succ[nsucc++] = (int32_t)off + 5;
                succ[nsucc++] = (int32_t)off + 5 + cp_rd_i32(code + off + 1);
            } else if (op != MB_LLI_OP_return &&
                       op != MB_LLI_OP_checked_return) {
                succ[nsucc++] = (int32_t)off + sz;
            }

            for (si = 0; si < nsucc; si++) {
                int32_t t = succ[si];
                if (t < 0 || (size_t)t >= len || !is_start[t]) continue;
                if (!seen[t]) {
                    seen[t] = 1;
                    loc_int[t] = ol;
                    depth[t] = (int16_t)od;
                    tos_int[t] = (uint8_t)ot;
                    poison[t] = (uint8_t)opz;
                    for (w = 0; w < CP_STACK_WORDS; w++)
                        stk_int[t][w] = os[w];
                    changed = 1;
                } else {
                    uint64_t nl = loc_int[t] & ol;
                    int nt = tos_int[t] & ot;
                    int np = poison[t] | opz;
                    uint64_t ns[CP_STACK_WORDS];
                    int nd = depth[t];
                    for (w = 0; w < CP_STACK_WORDS; w++) {
                        ns[w] = stk_int[t][w] & os[w];
                        if (ns[w] != stk_int[t][w]) changed = 1;
                    }
                    if (depth[t] != od) np = 1;
                    if (nl != loc_int[t] || nt != tos_int[t] ||
                        np != poison[t] || nd != od) changed = 1;
                    loc_int[t] = nl;
                    tos_int[t] = (uint8_t)nt;
                    poison[t] = (uint8_t)np;
                    for (w = 0; w < CP_STACK_WORDS; w++)
                        stk_int[t][w] = ns[w];
                }
            }
            off += (size_t)sz;
        }
        if (!changed) { converged = 1; break; }
    }
    if (!converged) return;

    for (off = 0; off < len; ) {
        int sz = cp_insn_size(code[off]);
        if (sz <= 0) break;
        if (seen[off] && !poison[off]) {
            e->type_loc[off] = loc_int[off];
            e->type_tos[off] = tos_int[off];
            if (depth[off] >= 2) {
                int slot = depth[off] - 2;
                e->type_under[off] =
                    (uint8_t)((stk_int[off][slot >> 6] >> (slot & 63)) & 1u);
            }
        }
        off += (size_t)sz;
    }
}

#undef CP_BIT_GET
#undef CP_BIT_SET

/* Find locals that hold a known int32 constant for the whole run: the
 * leading straight-line prologue is a sequence of `push_i32 K; put_loc idx`
 * (plus nop markers), and the local is written nowhere else in the program.
 * Branch targets inside the prologue are harmless (the value is either not
 * yet written or already equal to K), and every execution starts at offset 0,
 * so the read is always after the single write. */
static void cp_find_consts(CpEmit *e, const uint8_t *code, size_t len)
{
    int wcount[MB_LLI_MAX_LOCALS];
    int i;
    size_t off = 0;

    for (i = 0; i < MB_LLI_MAX_LOCALS; i++) {
        wcount[i] = 0;
        e->lconst[i] = 0;
        e->lconst_ok[i] = 0;
    }

    while (off < len) {
        uint8_t op = code[off];
        int sz = cp_insn_size(op);
        if (sz <= 0) break;
        if (op == MB_LLI_OP_nop || op == MB_LLI_OP_checked_nop) {
            off += (size_t)sz;
            continue;
        }
        if (op == MB_LLI_OP_push_i32 && off + 5 < len) {
            int32_t k = cp_rd_i32(code + off + 1);
            size_t off1 = off + 5;
            uint8_t op1 = code[off1];
            if (cp_is_putloc(op1) && cp_insn_size(op1) == 3 &&
                off1 + 3 <= len) {
                int idx = cp_rd_u16(code + off1 + 1);
                if (idx < MB_LLI_MAX_LOCALS && !e->lconst_ok[idx]) {
                    e->lconst_ok[idx] = 1;
                    e->lconst[idx] = k;
                }
                off = off1 + 3;
                continue;
            }
        }
        break;
    }

    off = 0;
    while (off < len) {
        uint8_t op = code[off];
        int sz = cp_insn_size(op);
        int idx = -1;
        if (sz <= 0) break;
        switch (op) {
        case MB_LLI_OP_put_loc: case MB_LLI_OP_put_arg:
        case MB_LLI_OP_set_loc: case MB_LLI_OP_set_arg:
        case MB_LLI_OP_put_loc_check: case MB_LLI_OP_put_loc_check_init:
        case MB_LLI_OP_set_loc_uninit:
            if (off + 2 < len) idx = cp_rd_u16(code + off + 1);
            break;
        case MB_LLI_OP_dec_loc: case MB_LLI_OP_add_loc:
        case MB_LLI_OP_inc_loc: case MB_LLI_OP_checked_inc_loc:
            if (off + 1 < len) idx = code[off + 1];
            break;
        default: break;
        }
        if (idx >= 0 && idx < MB_LLI_MAX_LOCALS) wcount[idx]++;
        off += (size_t)sz;
    }
    for (i = 0; i < MB_LLI_MAX_LOCALS; i++)
        if (e->lconst_ok[i] && wcount[i] != 1) e->lconst_ok[i] = 0;
}

int mb_lli_cp_compile_len(const uint8_t *code, size_t len, void **out_fn,
                          void **out_buf, size_t *out_size)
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
    e.bail_off = -1;

    if (!len || cp_scan(&e, code, len) != len) { cp_free_mem(mem, CP_BUF_BYTES); return 0; }
    if (e.failed) { cp_free_mem(mem, CP_BUF_BYTES); return 0; }

    cp_find_consts(&e, code, len);
    cp_find_int_types(&e, code, len);

    cp_prologue(&e);

    for (pc = code; !e.failed && (size_t)(pc - code) < len; ) {
        int32_t off = (int32_t)(pc - code);
        uint8_t op = *pc;
        int sz = cp_insn_size(op);
        cp_mark(&e, off);
        if (off >= 0 && off < CP_MAX_BC) {
            e.cur_loc_int = e.type_loc[off];
            e.cur_tos_int = e.type_tos[off];
            e.cur_under_int = e.type_under[off];
        } else {
            e.cur_loc_int = 0;
            e.cur_tos_int = 0;
            e.cur_under_int = 0;
        }

        /* ---------------- fusions ---------------- */
        if (cp_is_getloc(op) && off + sz < (int32_t)len) {
            int idxA = cp_rd_u16(pc + 1);
            int32_t off1 = off + sz;
            uint8_t op1 = code[off1];

            /* get_loc A; <binop> -> TOS op= local A */
            if (!cp_is_target(&e, off1) && cp_insn_size(op1) == 1) {
                int isbin = 0;
                switch (op1) {
                case MB_LLI_OP_add: case MB_LLI_OP_sub: case MB_LLI_OP_mul:
                case MB_LLI_OP_mod: case MB_LLI_OP_lt:
                case MB_LLI_OP_checked_add: case MB_LLI_OP_checked_sub:
                case MB_LLI_OP_checked_mul: case MB_LLI_OP_checked_mod:
                case MB_LLI_OP_checked_lt:
                    isbin = 1; break;
                default: break;
                }
                if (isbin) {
                    e.nz_ok = cp_nz_consumer_at(code, len, off1 + 1);
                    cp_fused_tos_local(&e, op1, idxA);
                    e.nz_ok = 0;
                    pc = code + off1 + 1;
                    continue;
                }
            }

            /* get_loc A; add_loc B -> B += A, TOS unchanged. Without this
             * fusion get_loc spills TOS and add_loc fills it back (4 memory
             * ops) on every loop iteration of `s += i`. */
            if (op1 == MB_LLI_OP_add_loc && !cp_is_target(&e, off1) &&
                off1 + 2 <= (int32_t)len) {
                int idxB = code[off1 + 1];
                cp_check_local_tag(&e, idxA, MB_LLI_TAG_INT);
                cp_check_local_tag(&e, idxB, MB_LLI_TAG_INT);
                cp_ld(&e, R10, RBX, cp_ldisp(idxA), 0);
                cp_ld(&e, R11, RBX, cp_ldisp(idxB), 0);
                cp_alu_rr32(&e, 0x01, R11, R10); /* add r11d, r10d */
                cp_jo_bail(&e);
                cp_store_local_i32(&e, idxB, R11);
                pc = code + off1 + 2;
                continue;
            }

            /* get_loc A; get_loc B; <compare>; if_false/checked_if_false */
            if (cp_is_getloc(op1) && !cp_is_target(&e, off1) &&
                off1 + 3 < (int32_t)len) {
                int idxB = cp_rd_u16(code + off1 + 1);
                int32_t off2 = off1 + 3;
                uint8_t op2 = code[off2];
                /* Compare+branch fusion. Untyped lt pairs with if_false;
                 * checked_lt/lte/gt/gte pair with checked_if_false. The
                 * branch condition is the FALSY side of `a op b`. */
                int cmpi = -1, needs_check = 0;
                uint8_t want_if = 0;
                if (op2 == MB_LLI_OP_lt) {
                    cmpi = CC_GE; needs_check = 0; want_if = MB_LLI_OP_if_false;
                } else if (op2 == MB_LLI_OP_checked_lt) {
                    cmpi = CC_GE; needs_check = 1; want_if = MB_LLI_OP_checked_if_false;
                } else if (op2 == MB_LLI_OP_lte) {
                    cmpi = CC_G; needs_check = 1; want_if = MB_LLI_OP_checked_if_false;
                } else if (op2 == MB_LLI_OP_gt) {
                    cmpi = CC_LE; needs_check = 1; want_if = MB_LLI_OP_checked_if_false;
                } else if (op2 == MB_LLI_OP_gte) {
                    cmpi = CC_L; needs_check = 1; want_if = MB_LLI_OP_checked_if_false;
                }
                if (cmpi >= 0 && off2 + 1 + 5 <= (int32_t)len &&
                    code[off2 + 1] == want_if) {
                    int32_t off3 = off2 + 1;
                    int32_t tgt = off3 + 5 + cp_rd_i32(code + off3 + 1);
                    int32_t kb;
                    int bconst = cp_local_const(&e, idxB, &kb);
                    if (tgt < off) cp_emit_poll(&e);
                    if (needs_check) {
                        cp_check_local_tag(&e, idxA, MB_LLI_TAG_INT);
                        if (!bconst)
                            cp_check_local_tag(&e, idxB, MB_LLI_TAG_INT);
                    }
                    /* Use scratch registers only: the condition leaves TOS
                     * untouched, and RAX/RDX hold it for later ops. */
                    cp_ld(&e, R10, RBX, cp_ldisp(idxA), 0);
                    if (bconst) {
                        cp_alu_imm32(&e, 7, R10, (uint32_t)kb);
                    } else {
                        cp_ld(&e, R11, RBX, cp_ldisp(idxB), 0);
                        cp_alu_rr32(&e, 0x39, R10, R11);
                    }
                    cp_jcc_bc(&e, cmpi, tgt);
                    pc = code + off3 + 5;
                    continue;
                }
                /* get_loc A; get_loc B; <binop> */
                {
                    uint8_t un = 0, chk = 0;
                    switch (op2) {
                    case MB_LLI_OP_add: un = op2; chk = MB_LLI_OP_checked_add; break;
                    case MB_LLI_OP_sub: un = op2; chk = MB_LLI_OP_checked_sub; break;
                    case MB_LLI_OP_mul: un = op2; chk = MB_LLI_OP_checked_mul; break;
                    case MB_LLI_OP_mod: un = op2; chk = MB_LLI_OP_checked_mod; break;
                    case MB_LLI_OP_lt: un = op2; chk = MB_LLI_OP_checked_lt; break;
                    case MB_LLI_OP_checked_add: chk = op2; break;
                    case MB_LLI_OP_checked_sub: chk = op2; break;
                    case MB_LLI_OP_checked_mul: chk = op2; break;
                    case MB_LLI_OP_checked_mod: chk = op2; break;
                    case MB_LLI_OP_checked_lt: chk = op2; break;
                    default: break;
                    }
                    if ((op2 == un || op2 == chk) && !cp_is_target(&e, off2) &&
                        (un || chk) && off2 + 1 <= (int32_t)len) {
                        e.nz_ok = cp_nz_consumer_at(code, len, off2 + 1);
                        if (op2 == chk && chk != un)
                            cp_fused_ll_cbin(&e, op2, idxA, idxB);
                        else
                            cp_fused_ll_bin(&e, op2, idxA, idxB);
                        e.nz_ok = 0;
                        pc = code + off2 + 1;
                        continue;
                    }
                }
            }

            /* get_loc A; push_i32 K; <binop> */
            if (op1 == MB_LLI_OP_push_i32 && !cp_is_target(&e, off1) &&
                off1 + 5 < (int32_t)len) {
                int32_t k = cp_rd_i32(code + off1 + 1);
                int32_t off2 = off1 + 5;
                uint8_t op2 = code[off2];
                int isimm = 0;
                switch (op2) {
                case MB_LLI_OP_add: case MB_LLI_OP_sub: case MB_LLI_OP_mul:
                case MB_LLI_OP_mod: case MB_LLI_OP_lt:
                case MB_LLI_OP_checked_add: case MB_LLI_OP_checked_sub:
                case MB_LLI_OP_checked_mul: case MB_LLI_OP_checked_mod:
                case MB_LLI_OP_checked_lt:
                    isimm = 1; break;
                default: break;
                }
                if (isimm && !cp_is_target(&e, off2)) {
                    e.nz_ok = cp_nz_consumer_at(code, len, off2 + 1);
                    cp_fused_local_imm(&e, op2, idxA, k);
                    e.nz_ok = 0;
                    pc = code + off2 + 1;
                    continue;
                }
            }

            /* get_loc A; put_loc/set_loc B  -> local copy */
            if (cp_is_putloc(op1) && !cp_is_target(&e, off1) &&
                off1 + 3 <= (int32_t)len) {
                int idxB = cp_rd_u16(code + off1 + 1);
                if (op1 == MB_LLI_OP_put_loc_check ||
                    op1 == MB_LLI_OP_put_loc_check_init) {
                    cp_alu_mem32_imm8(&e, 7, RBX, cp_ldisp(idxB) + 8,
                                      (int8_t)MB_LLI_TAG_UNINITIALIZED);
                    cp_jcc_bail(&e, op1 == MB_LLI_OP_put_loc_check_init ? CC_NE : CC_E);
                }
                if (op1 == MB_LLI_OP_set_loc || op1 == MB_LLI_OP_set_arg) {
                    /* get_loc spills old TOS; set_loc leaves localA in TOS */
                    cp_spill(&e);
                    cp_ld(&e, RAX, RBX, cp_ldisp(idxA), 0);
                    cp_ld(&e, RDX, RBX, cp_ldisp(idxA) + 8, 0);
                    cp_st(&e, RBX, cp_ldisp(idxB), RAX, 1);
                    cp_st(&e, RBX, cp_ldisp(idxB) + 8, RDX, 1);
                } else {
                    cp_ld(&e, R10, RBX, cp_ldisp(idxA), 0);
                    cp_ld(&e, R11, RBX, cp_ldisp(idxA) + 8, 0);
                    cp_st(&e, RBX, cp_ldisp(idxB), R10, 1);
                    cp_st(&e, RBX, cp_ldisp(idxB) + 8, R11, 1);
                }
                pc = code + off1 + 3;
                continue;
            }
        }

        if (op == MB_LLI_OP_push_i32 && off + 5 < (int32_t)len) {
            int32_t k = cp_rd_i32(pc + 1);
            int32_t off1 = off + 5;
            uint8_t op1 = code[off1];
            if (!cp_is_target(&e, off1)) {
                if (op1 == MB_LLI_OP_add || op1 == MB_LLI_OP_sub ||
                    op1 == MB_LLI_OP_mul || op1 == MB_LLI_OP_checked_add ||
                    op1 == MB_LLI_OP_checked_sub || op1 == MB_LLI_OP_checked_mul ||
                    op1 == MB_LLI_OP_checked_mod) {
                    e.nz_ok = cp_nz_consumer_at(code, len, off1 + 1);
                    cp_fused_imm_bin(&e, op1, k);
                    e.nz_ok = 0;
                    pc = code + off1 + 1;
                    continue;
                }
                if (cp_is_putloc(op1) && off1 + 3 <= (int32_t)len) {
                    int idxB = cp_rd_u16(code + off1 + 1);
                    if (op1 == MB_LLI_OP_put_loc_check ||
                        op1 == MB_LLI_OP_put_loc_check_init) {
                        cp_alu_mem32_imm8(&e, 7, RBX, cp_ldisp(idxB) + 8,
                                          (int8_t)MB_LLI_TAG_UNINITIALIZED);
                        cp_jcc_bail(&e, op1 == MB_LLI_OP_put_loc_check_init ? CC_NE : CC_E);
                    }
                    cp_local_put_const(&e, idxB, k);
                    if (op1 == MB_LLI_OP_set_loc || op1 == MB_LLI_OP_set_arg) {
                        /* push K + set_loc leaves K in TOS and grows the
                         * operand stack by one: spill the old TOS first. */
                        cp_spill(&e);
                        cp_mov_imm32(&e, RAX, (uint32_t)k);
                        cp_zero32(&e, RDX);
                    }
                    pc = code + off1 + 3;
                    continue;
                }
            }
        }

        /* ---------------- single instruction ---------------- */
        switch (op) {
        case MB_LLI_OP_nop:
        case MB_LLI_OP_checked_nop:
            break;

        case MB_LLI_OP_push_i32: {
            int32_t k = cp_rd_i32(pc + 1);
            cp_spill(&e);
            cp_mov_imm32(&e, RAX, (uint32_t)k);
            cp_zero32(&e, RDX);
            break;
        }
        case MB_LLI_OP_get_loc:
        case MB_LLI_OP_get_arg: {
            int idx = cp_rd_u16(pc + 1);
            cp_spill(&e);
            cp_local_get(&e, idx);
            break;
        }
        case MB_LLI_OP_get_loc_check: {
            int idx = cp_rd_u16(pc + 1);
            cp_alu_mem32_imm8(&e, 7, RBX, cp_ldisp(idx) + 8,
                              (int8_t)MB_LLI_TAG_UNINITIALIZED);
            cp_jcc_bail(&e, CC_E);
            cp_spill(&e);
            cp_local_get(&e, idx);
            break;
        }
        case MB_LLI_OP_put_loc:
        case MB_LLI_OP_put_arg: {
            int idx = cp_rd_u16(pc + 1);
            cp_local_put(&e, idx);
            cp_fill(&e);
            break;
        }
        case MB_LLI_OP_set_loc:
        case MB_LLI_OP_set_arg: {
            int idx = cp_rd_u16(pc + 1);
            cp_local_put(&e, idx);
            break;
        }
        case MB_LLI_OP_put_loc_check:
        case MB_LLI_OP_put_loc_check_init: {
            int idx = cp_rd_u16(pc + 1);
            cp_alu_mem32_imm8(&e, 7, RBX, cp_ldisp(idx) + 8,
                              (int8_t)MB_LLI_TAG_UNINITIALIZED);
            cp_jcc_bail(&e, op == MB_LLI_OP_put_loc_check_init ? CC_NE : CC_E);
            cp_local_put(&e, idx);
            cp_fill(&e);
            break;
        }
        case MB_LLI_OP_set_loc_uninit: {
            int idx = cp_rd_u16(pc + 1);
            cp_mov_imm32(&e, R10, 0);
            cp_st(&e, RBX, cp_ldisp(idx), R10, 1);
            cp_mov_imm32(&e, R10, MB_LLI_TAG_UNINITIALIZED);
            cp_st(&e, RBX, cp_ldisp(idx) + 8, R10, 1);
            break;
        }
        case MB_LLI_OP_inc_loc: {
            int idx = pc[1];
            cp_alu_mem32_imm8(&e, 0, RBX, cp_ldisp(idx), 1);
            cp_st_mem32_imm(&e, RBX, cp_ldisp(idx) + 8, 0);
            break;
        }
        case MB_LLI_OP_checked_inc_loc: {
            int idx = pc[1];
            cp_check_local_tag(&e, idx, MB_LLI_TAG_INT);
            cp_u8(&e, 0x81); cp_u8(&e, 0xBB);
            cp_u32(&e, (uint32_t)cp_ldisp(idx));
            cp_u32(&e, 0x7fffffffu);
            cp_jcc_bail(&e, CC_E);
            cp_alu_mem32_imm8(&e, 0, RBX, cp_ldisp(idx), 1);
            break;
        }
        case MB_LLI_OP_dec_loc: {
            int idx = pc[1];
            cp_check_local_tag(&e, idx, MB_LLI_TAG_INT);
            cp_u8(&e, 0x81); cp_u8(&e, 0xBB);
            cp_u32(&e, (uint32_t)cp_ldisp(idx));
            cp_u32(&e, 0x80000000u);
            cp_jcc_bail(&e, CC_E);
            cp_alu_mem32_imm8(&e, 5, RBX, cp_ldisp(idx), 1);
            cp_st_mem32_imm(&e, RBX, cp_ldisp(idx) + 8, 0);
            break;
        }
        case MB_LLI_OP_add_loc: {
            int idx = pc[1];
            cp_check_local_tag(&e, idx, MB_LLI_TAG_INT);
            cp_check_tos_tag(&e, MB_LLI_TAG_INT);
            cp_ld(&e, R10, RBX, cp_ldisp(idx), 0);
            cp_alu_rr32(&e, 0x01, R10, RAX);
            cp_jo_bail(&e);
            cp_store_local_i32(&e, idx, R10);
            cp_fill(&e);
            break;
        }
        case MB_LLI_OP_post_inc:
        case MB_LLI_OP_post_dec: {
            cp_check_tos_tag(&e, MB_LLI_TAG_INT);
            cp_mov_rr(&e, R10, RAX, 0);
            if (op == MB_LLI_OP_post_inc) {
                cp_alu_imm32(&e, 7, RAX, 0x7fffffffu);
                cp_jcc_bail(&e, CC_E);
                cp_spill(&e);
                cp_alu_imm32(&e, 0, RAX, 1);
            } else {
                cp_alu_imm32(&e, 7, RAX, 0x80000000u);
                cp_jcc_bail(&e, CC_E);
                cp_spill(&e);
                cp_alu_imm32(&e, 5, RAX, 1);
            }
            cp_zero32(&e, RDX);
            break;
        }
        case MB_LLI_OP_goto: {
            int32_t tgt = off + 5 + cp_rd_i32(pc + 1);
            if (tgt < off) cp_emit_poll(&e);
            cp_jmp_bc(&e, tgt);
            break;
        }
        case MB_LLI_OP_if_false: {
            int32_t tgt = off + 5 + cp_rd_i32(pc + 1);
            int p1, p2, p3, pdone;
            /* Both sides must restore the value below the condition, so
             * test TOS first and only fill after deciding which path. */
            cp_alu_imm32(&e, 7, RDX, 2);
            cp_u8(&e, 0x0F); cp_u8(&e, 0x84);
            p1 = cp_add_patch(&e, (uint32_t)e.used, 1, 0);
            cp_u32(&e, 0);
            cp_alu_imm32(&e, 7, RDX, 3);
            cp_u8(&e, 0x0F); cp_u8(&e, 0x84);
            p2 = cp_add_patch(&e, (uint32_t)e.used, 1, 0);
            cp_u32(&e, 0);
            cp_alu_rr32(&e, 0x85, RAX, RAX);
            cp_u8(&e, 0x0F); cp_u8(&e, 0x84);
            p3 = cp_add_patch(&e, (uint32_t)e.used, 1, 0);
            cp_u32(&e, 0);
            /* truthy: fill and fall through */
            cp_fill(&e);
            cp_u8(&e, 0xE9);
            pdone = cp_add_patch(&e, (uint32_t)e.used, 1, 0);
            cp_u32(&e, 0);
            /* falsy: fill and branch to target */
            cp_patch_here(&e, p1);
            cp_patch_here(&e, p2);
            cp_patch_here(&e, p3);
            cp_fill(&e);
            cp_jmp_bc(&e, tgt);
            cp_patch_here(&e, pdone);
            break;
        }
        case MB_LLI_OP_checked_if_false:
        case MB_LLI_OP_if_true: {
            int32_t tgt = off + 5 + cp_rd_i32(pc + 1);
            if (tgt < off) cp_emit_poll(&e);
            cp_tos_truth_r10(&e);
            cp_fill(&e);
            cp_alu_rr32(&e, 0x85, R10, R10);
            cp_jcc_bc(&e, op == MB_LLI_OP_checked_if_false ? CC_E : CC_NE, tgt);
            break;
        }
        case MB_LLI_OP_drop:
            cp_fill(&e);
            break;
        case MB_LLI_OP_dup:
            cp_spill(&e);
            break;
        case MB_LLI_OP_undefined:
            cp_spill(&e);
            cp_zero32(&e, RAX);
            cp_mov_imm32(&e, RDX, MB_LLI_TAG_UNDEFINED);
            break;
        case MB_LLI_OP_true:
            cp_spill(&e);
            cp_mov_imm32(&e, RAX, 1);
            cp_mov_imm32(&e, RDX, MB_LLI_TAG_BOOL);
            break;
        case MB_LLI_OP_false:
            cp_spill(&e);
            cp_zero32(&e, RAX);
            cp_mov_imm32(&e, RDX, MB_LLI_TAG_BOOL);
            break;
        case MB_LLI_OP_null:
            cp_spill(&e);
            cp_zero32(&e, RAX);
            cp_mov_imm32(&e, RDX, MB_LLI_TAG_NULL);
            break;

        /* ---------------- untyped binary ---------------- */
        case MB_LLI_OP_add: {
            cp_u8(&e, 0x48); cp_u8(&e, 0x83); cp_u8(&e, 0xEE); cp_u8(&e, 0x10);
            cp_alu_rm32(&e, 0x03, RAX, RSI, 0);
            cp_zero32(&e, RDX);
            break;
        }
        case MB_LLI_OP_sub: {
            cp_u8(&e, 0x48); cp_u8(&e, 0x83); cp_u8(&e, 0xEE); cp_u8(&e, 0x10);
            cp_mov_rr(&e, R10, RAX, 0);
            cp_ld(&e, RAX, RSI, 0, 0);
            cp_alu_rr32(&e, 0x29, RAX, R10);
            cp_zero32(&e, RDX);
            break;
        }
        case MB_LLI_OP_mul: {
            cp_u8(&e, 0x48); cp_u8(&e, 0x83); cp_u8(&e, 0xEE); cp_u8(&e, 0x10);
            cp_imul_rm32(&e, RAX, RSI, 0);
            cp_zero32(&e, RDX);
            break;
        }
        case MB_LLI_OP_mod: {
            int p1, p2;
            cp_u8(&e, 0x48); cp_u8(&e, 0x83); cp_u8(&e, 0xEE); cp_u8(&e, 0x10);
            cp_mov_rr(&e, R10, RAX, 0);         /* b */
            cp_ld(&e, RAX, RSI, 0, 0);          /* a */
            cp_alu_rr32(&e, 0x85, R10, R10);
            cp_u8(&e, 0x0F); cp_u8(&e, 0x84);
            p1 = cp_add_patch(&e, (uint32_t)e.used, 1, 0);
            cp_u32(&e, 0);
            cp_u8(&e, 0x99);
            cp_idiv_reg(&e, R10);
            cp_mov_rr(&e, RAX, RDX, 0);
            cp_zero32(&e, RDX);
            cp_u8(&e, 0xE9);
            p2 = cp_add_patch(&e, (uint32_t)e.used, 1, 0);
            cp_u32(&e, 0);
            cp_patch_here(&e, p1);
            cp_zero32(&e, RAX);
            cp_mov_imm32(&e, RDX, MB_LLI_TAG_UNDEFINED);
            cp_patch_here(&e, p2);
            break;
        }
        case MB_LLI_OP_lt: {
            cp_u8(&e, 0x48); cp_u8(&e, 0x83); cp_u8(&e, 0xEE); cp_u8(&e, 0x10);
            cp_ld(&e, R10, RSI, 0, 0);
            cp_alu_rr32(&e, 0x39, R10, RAX);
            cp_tos_bool(&e, CC_L);
            break;
        }

        /* ---------------- unary checked ---------------- */
        case MB_LLI_OP_neg: {
            cp_check_tos_tag(&e, MB_LLI_TAG_INT);
            if (!cp_nz_consumer_at(code, len, off + 1) &&
                !(off + 7 < (int32_t)len &&
                  code[off + 1] == MB_LLI_OP_push_i32 &&
                  (code[off + 6] == MB_LLI_OP_checked_mod ||
                   code[off + 6] == MB_LLI_OP_checked_mul) &&
                  cp_nz_consumer_at(code, len, off + 7)) &&
                !(off + 2 < (int32_t)len &&
                  (code[off + 1] == MB_LLI_OP_checked_mod ||
                   code[off + 1] == MB_LLI_OP_checked_mul) &&
                  cp_nz_consumer_at(code, len, off + 2))) {
                cp_alu_rr32(&e, 0x85, RAX, RAX);
                cp_jcc_bail(&e, CC_E);          /* -0 */
            }
            cp_alu_imm32(&e, 7, RAX, 0x80000000u);
            cp_jcc_bail(&e, CC_E);
            cp_u8(&e, 0xF7); cp_u8(&e, 0xD8);   /* neg eax */
            cp_zero32(&e, RDX);
            break;
        }
        case MB_LLI_OP_bitnot:
            cp_check_tos_tag(&e, MB_LLI_TAG_INT);
            cp_u8(&e, 0xF7); cp_u8(&e, 0xD0);   /* not eax */
            cp_zero32(&e, RDX);
            break;
        case MB_LLI_OP_lnot:
            cp_tos_truth_r10(&e);
            cp_alu_imm32(&e, 6, R10, 1);
            cp_mov_rr(&e, RAX, R10, 0);
            cp_mov_imm32(&e, RDX, MB_LLI_TAG_BOOL);
            break;

        /* ---------------- checked binary ---------------- */
        case MB_LLI_OP_lte: case MB_LLI_OP_gt: case MB_LLI_OP_gte:
        case MB_LLI_OP_eq: case MB_LLI_OP_neq: case MB_LLI_OP_strict_eq:
        case MB_LLI_OP_strict_neq: case MB_LLI_OP_and: case MB_LLI_OP_xor:
        case MB_LLI_OP_or: case MB_LLI_OP_shl: case MB_LLI_OP_sar:
        case MB_LLI_OP_shr: case MB_LLI_OP_checked_add:
        case MB_LLI_OP_checked_sub: case MB_LLI_OP_checked_mul:
        case MB_LLI_OP_checked_mod: case MB_LLI_OP_checked_lt: {
            cp_check_tos_tag(&e, MB_LLI_TAG_INT);
            cp_mov_rr(&e, R8, RAX, 0);          /* b payload */
            cp_fill(&e);                        /* a -> rax/rdx */
            cp_check_rdx_tag(&e, MB_LLI_TAG_INT, e.cur_under_int);
            e.nz_ok = cp_nz_consumer_at(code, len, off + 1);
            switch (op) {
            case MB_LLI_OP_lte: cp_alu_rr32(&e, 0x39, RAX, R8); cp_tos_bool(&e, CC_LE); break;
            case MB_LLI_OP_gt:  cp_alu_rr32(&e, 0x39, RAX, R8); cp_tos_bool(&e, CC_G); break;
            case MB_LLI_OP_gte: cp_alu_rr32(&e, 0x39, RAX, R8); cp_tos_bool(&e, CC_GE); break;
            case MB_LLI_OP_eq: case MB_LLI_OP_strict_eq:
                cp_alu_rr32(&e, 0x39, RAX, R8); cp_tos_bool(&e, CC_E); break;
            case MB_LLI_OP_neq: case MB_LLI_OP_strict_neq:
                cp_alu_rr32(&e, 0x39, RAX, R8); cp_tos_bool(&e, CC_NE); break;
            case MB_LLI_OP_and:
                cp_alu_rr32(&e, 0x21, RAX, R8); cp_zero32(&e, RDX); break;
            case MB_LLI_OP_xor:
                cp_alu_rr32(&e, 0x31, RAX, R8); cp_zero32(&e, RDX); break;
            case MB_LLI_OP_or:
                cp_alu_rr32(&e, 0x09, RAX, R8); cp_zero32(&e, RDX); break;
            case MB_LLI_OP_shl:
                cp_mov_rr(&e, RCX, R8, 0);
                cp_u8(&e, 0xD3); cp_u8(&e, 0xE0);
                cp_zero32(&e, RDX); break;
            case MB_LLI_OP_sar:
                cp_mov_rr(&e, RCX, R8, 0);
                cp_u8(&e, 0xD3); cp_u8(&e, 0xF8);
                cp_zero32(&e, RDX); break;
            case MB_LLI_OP_shr:
                cp_mov_rr(&e, RCX, R8, 0);
                cp_u8(&e, 0xD3); cp_u8(&e, 0xE8);
                cp_jcc_bail(&e, CC_S);      /* result > INT32_MAX */
                cp_zero32(&e, RDX); break;
            case MB_LLI_OP_checked_add:
                cp_alu_rr32(&e, 0x01, RAX, R8); cp_jo_bail(&e);
                cp_zero32(&e, RDX); break;
            case MB_LLI_OP_checked_sub:
                cp_alu_rr32(&e, 0x29, RAX, R8); cp_jo_bail(&e);
                cp_zero32(&e, RDX); break;
            case MB_LLI_OP_checked_mul: {
                int ok;
                if (!e.nz_ok) cp_mov_rr(&e, R10, RAX, 0);
                cp_imul_rr32(&e, RAX, R8);
                cp_jo_bail(&e);
                if (!e.nz_ok) {
                cp_alu_rr32(&e, 0x85, RAX, RAX);
                cp_u8(&e, 0x0F); cp_u8(&e, 0x85);
                ok = cp_add_patch(&e, (uint32_t)e.used, 1, 0);
                cp_u32(&e, 0);
                cp_alu_rr32(&e, 0x09, R10, R8);
                cp_alu_rr32(&e, 0x85, R10, R10);
                cp_jcc_bail(&e, CC_S);
                cp_patch_here(&e, ok);
                }
                cp_zero32(&e, RDX); break;
            }
            case MB_LLI_OP_checked_mod:
                cp_emit_checked_mod_reg(&e, R8);
                break;
            case MB_LLI_OP_checked_lt:
                cp_alu_rr32(&e, 0x39, RAX, R8); cp_tos_bool(&e, CC_L); break;
            default: e.failed = 1; break;
            }
            e.nz_ok = 0;
            break;
        }

        case MB_LLI_OP_return:
            cp_epilogue(&e);
            if (off + 1 < (int32_t)len) { /* keep emitting later blocks */ }
            break;
        case MB_LLI_OP_checked_return:
            cp_alu_imm32(&e, 7, RDX, 3);
            cp_jcc_bail(&e, CC_A);
            cp_epilogue(&e);
            break;

        default:
            e.failed = 1;
            break;
        }
        if (e.failed) break;
        pc += sz;
    }

    if (e.failed) { cp_free_mem(mem, CP_BUF_BYTES); return 0; }

    /* require the last instruction to terminate control flow */
    {
        uint8_t last_op = code[len - 1];
        if (last_op != MB_LLI_OP_return && last_op != MB_LLI_OP_checked_return) {
            cp_free_mem(mem, CP_BUF_BYTES);
            return 0;
        }
    }

    /* bailout stub after the main body */
    e.bail_off = (int32_t)e.used;
    cp_bailout_stub(&e);
    if (e.failed) { cp_free_mem(mem, CP_BUF_BYTES); return 0; }

    /* resolve all patches */
    for (i = 0; i < e.npatches; i++) {
        CpPatch *p = &e.patches[i];
        int32_t target;
        int32_t rel;
        if (p->kind == -1) continue;
        if (p->kind == 2) target = e.bail_off;
        else if (p->kind == 1) target = p->abs_target;
        else {
            target = cp_lookup(&e, p->bc_target);
            if (target < 0) { cp_free_mem(mem, CP_BUF_BYTES); return 0; }
        }
        rel = target - ((int32_t)p->rel_at + 4);
        memcpy(e.buf + p->rel_at, &rel, 4);
    }

    *out_fn = (void *)e.buf;
    *out_buf = (void *)e.buf;
    *out_size = e.cap;
    return 1;
}

int mb_lli_cp_compile(const uint8_t *code, void **out_fn, void **out_buf,
                      size_t *out_size)
{
    size_t off = 0;
    if (!code) return 0;
    while (off < MB_LLI_MAX_BC * 4) {
        int sz = cp_insn_size(code[off]);
        if (sz <= 0) return 0;
        if (code[off] == MB_LLI_OP_return ||
            code[off] == MB_LLI_OP_checked_return)
            return mb_lli_cp_compile_len(code, off + 1, out_fn, out_buf,
                                         out_size);
        off += (size_t)sz;
    }
    return 0;
}

void mb_lli_cp_free(void *buf, size_t size)
{
    if (buf) cp_free_mem(buf, size);
}

#else /* !x86-64 */

int mb_lli_cp_compile(const uint8_t *code, void **out_fn, void **out_buf,
                      size_t *out_size)
{
    (void)code; (void)out_fn; (void)out_buf; (void)out_size;
    return 0;
}

int mb_lli_cp_compile_len(const uint8_t *code, size_t len, void **out_fn,
                          void **out_buf, size_t *out_size)
{
    (void)code; (void)len; (void)out_fn; (void)out_buf; (void)out_size;
    return 0; /* no native tier on this arch: caller keeps tier 0a */
}

void mb_lli_cp_free(void *buf, size_t size)
{
    (void)buf; (void)size;
}

#endif

