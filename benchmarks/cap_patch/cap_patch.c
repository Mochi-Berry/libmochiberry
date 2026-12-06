/* ------------------------------------------------------------------------
 * cap_patch.c -- copy-and-patch JIT prototype vs. switch-dispatch interpreter
 *
 * Standalone C (Windows/MinGW only). No external deps. Single file.
 *
 * Bytecode (stack machine, int64 values, int locals[16]):
 *   00 CONST  i32    push imm (sign-extended)
 *   01 ADD           a b -> a+b
 *   02 SUB           a b -> a-b
 *   03 MUL           a b -> a*b
 *   04 DIV           a b -> a/b   (C truncation == x86 idiv)
 *   05 NEG           a -> -a
 *   06 LLOC  u8      push local[i]
 *   07 SLOC  u8      store top-of-stack into local[i] (pop)
 *   08 CMP_LT        a b -> (a<b) ? 1 : 0    (after: pop b, pop a)
 *   09 CMP_GE        a b -> (a>=b) ? 1 : 0
 *   0A JMP  rel32    target = (addr after operand) + rel32
 *   0B JZ   rel32    pop cond; jump if zero
 *   0C JNZ  rel32    pop cond; jump if nonzero
 *   0D HALT          pop result into rax, restore rbx, ret
 *
 * C&P tier: one machine-code stencil per opcode, memcpy'd into a
 * PAGE_EXECUTE_READWRITE buffer with operand holes patched at runtime
 * (immediate, local-slot displacement, rel32 jump fixups). Machine value
 * stack is the x86 stack; locals live in a caller-provided context struct
 * at [rbx]; ctx pointer arrives in rcx (Windows x64 ABI). Stencil bytes are
 * hand-emitted but were *derived from and verified against* GNU as output
 * (see stencil_check/ and README.md).
 * ------------------------------------------------------------------------ */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <windows.h>

typedef int64_t i64;
typedef int32_t i32;
typedef uint8_t  u8;
typedef uint32_t u32;
typedef unsigned long long u64;

/* ============================ bytecode helpers ========================= */

#define MAX_LOCALS 16
#define STK_MAX    4096

typedef struct { i64 locals[MAX_LOCALS]; } Ctx;

typedef struct {
    u8  *code;
    size_t n;
} Prog;

/* emitter (only used at "compile time" in main(); tiny growable array) */
typedef struct { u8 *p; size_t n, cap; } Buf;
static void buf_u8 (Buf *b, u8 v) {
    if (b->n == b->cap) { b->cap = b->cap ? b->cap*2 : 64; b->p = realloc(b->p, b->cap); }
    b->p[b->n++] = v;
}
static void buf_i32(Buf *b, i32 v) { u32 u; memcpy(&u,&v,4);
    buf_u8(b,u&255); buf_u8(b,(u>>8)&255); buf_u8(b,(u>>16)&255); buf_u8(b,(u>>24)&255); }
static size_t buf_n(const Buf *b) { return b->n; }
static void buf_u8_at(Buf *b, size_t at, u8 v) { b->p[at] = v; }
static i32  buf_i32_at(const Buf *b, size_t at) { i32 v; memcpy(&v,b->p+at,4); return v; }

/* opcodes */
enum { OP_CONST, OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_NEG,
       OP_LLOC, OP_SLOC, OP_CMP_LT, OP_CMP_GE,
       OP_JMP, OP_JZ, OP_JNZ, OP_HALT, OP_COUNT };

static const int k_op_len[OP_COUNT] = { 5, 1, 1, 1, 1, 1, 2, 2, 1, 1, 5, 5, 5, 1 };

static void emit_op(Buf *b, int op, i64 imm) {
    buf_u8(b, (u8)op);
    switch (op) {
    case OP_CONST: buf_i32(b, (i32)imm); break;
    case OP_LLOC:
    case OP_SLOC:  buf_u8(b, (u8)imm); break;
    case OP_JMP: case OP_JZ: case OP_JNZ: buf_i32(b, (i32)imm); break;
    default: break;
    }
}

/* ============================ interpreter ============================= */

static i64 run_interp(u8 *code, size_t n) {
    i64 stk[STK_MAX];
    int sp = 0;
    i64 loc[MAX_LOCALS] = {0};
    size_t pc = 0;
    for (;;) {
        u8 op = code[pc++];
        switch (op) {
        case OP_CONST: stk[sp++] = (i64)(i32)( (u32)code[pc] | ((u32)code[pc+1]<<8)
                                             | ((u32)code[pc+2]<<16) | ((u32)code[pc+3]<<24) );
                        pc += 4; break;
        case OP_ADD:  { i64 r = stk[sp-2] + stk[sp-1]; stk[sp-2] = r; sp--; break; }
        case OP_SUB:  { i64 r = stk[sp-2] - stk[sp-1]; stk[sp-2] = r; sp--; break; }
        case OP_MUL:  { i64 r = stk[sp-2] * stk[sp-1]; stk[sp-2] = r; sp--; break; }
        case OP_DIV:  { i64 r = stk[sp-2] / stk[sp-1]; stk[sp-2] = r; sp--; break; }
        case OP_NEG:  { stk[sp-1] = -stk[sp-1]; break; }
        case OP_LLOC: { stk[sp++] = loc[code[pc++]]; break; }
        case OP_SLOC: { loc[code[pc++]] = stk[sp-1]; sp--; break; }
        case OP_CMP_LT:{ i64 r = (stk[sp-2] <  stk[sp-1]) ? 1 : 0; stk[sp-2] = r; sp--; break; }
        case OP_CMP_GE:{ i64 r = (stk[sp-2] >= stk[sp-1]) ? 1 : 0; stk[sp-2] = r; sp--; break; }
        case OP_JMP:  { i32 rel; memcpy(&rel, code+pc, 4); pc += 4 + rel; break; }
        case OP_JZ:   { i32 rel; memcpy(&rel, code+pc, 4); pc += 4; i64 c = stk[sp-1]; sp--; if (!c) pc += rel; break; }
        case OP_JNZ:  { i32 rel; memcpy(&rel, code+pc, 4); pc += 4; i64 c = stk[sp-1]; sp--; if (c)  pc += rel; break; }
        case OP_HALT: return stk[sp-1];
        default: fprintf(stderr, "interp: bad opcode %d at pc=%zu\n", op, pc-1); return 0;
        }
    }
}

/* ====================== copy-and-patch stencils ========================
 * Each stencil body below matches Mach to the bytes shown; every 'XX..XX'
 * hole is patched at runtime.
 */

/* fixed bytes */
static const u8 S_HALT[]   = { 0x58, 0x5B, 0xC3 };                 /* pop rax; pop rbx; ret      */
static const u8 S_AD[]     = { 0x59, 0x48, 0x01, 0x0C, 0x24 };    /* pop rcx; add [rsp],rcx     */
static const u8 SB_SU[]    = { 0x59, 0x48, 0x29, 0x0C, 0x24 };    /* pop rcx; sub [rsp],rcx     */
static const u8 S_MUL[]    = { 0x59, 0x58, 0x48, 0x0F, 0xAF, 0xC1, 0x50 };
static const u8 S_DIV[]    = { 0x59, 0x58, 0x48, 0x99, 0x48, 0xF7, 0xF9, 0x50 };
static const u8 S_NEG[]    = { 0x48, 0xF7, 0x1C, 0x24 };           /* neg qword [rsp]            */
static const u8 S_ELOC[]   = { 0x59, 0x58, 0x48, 0x39, 0xC8, 0x0F, 0x9C, 0xC0,
                               0x48, 0x0F, 0xB6, 0xC0, 0x50 };     /* pop rcx; pop rax; cmp rax,rcx; setl al; movzx rax,al; push rax */
static const u8 S_TELL[]   = { 0x59, 0x58, 0x48, 0x39, 0xC8, 0x0F, 0x9D, 0xC0,
                               0x48, 0x0F, 0xB6, 0xC0, 0x50 };     /* setge al                   */
static const u8 S_JMP[]    = { 0xE9, 0x00, 0x00, 0x00, 0x00 };     /* jmp rel32; HR?             */
static const u8 S_JZ[]     = { 0x59, 0x48, 0x85, 0xC9, 0x0F, 0x84, 0x00, 0x00, 0x00, 0x00 };
static const u8 S_JNZ[]    = { 0x59, 0x48, 0x85, 0xC9, 0x0F, 0x85, 0x00, 0x00, 0x00, 0x00 };
static const u8 S_LCST[]   = { 0x68, 0x00, 0x00, 0x00, 0x00 };     /* push imm32                 */
static const u8 S_LADR[]   = { 0x48, 0x89, 0xCB, 0x48, 0x8B, 0x83, 0x00, 0x00, 0x00, 0x00 }; /* mov [rbx+disp32],rax; local slot */
static const u8 S_PADR[]   = { 0x48, 0x89, 0x83, 0x00, 0x00, 0x00, 0x00, 0x50 }; /* mov [rbx+disp32],rax; pus pass */
static const u8 S_ELST[]   = { 0x58, 0x48, 0x89, 0x83, 0x00, 0x00, 0x00, 0x00 }; /* pop rax; mov [rbx+disp32],rax (SLOC) */
static const u8 S_ENREG[]  = { 0x48, 0x8B, 0x83, 0x00, 0x00, 0x00, 0x00, 0x50 };  /* mov rax,[rbx+disp32]; push (LLOC) */
static const u8 S_PRO[]    = { 0x53, 0x48, 0x89, 0xCB };           /* push rbx; mov rbx,rcx      */

typedef struct { u8 *dst; size_t cap; } CodeBuf;

/* emit stencils + prologue/epilogue, patching holes */
static size_t stlen(int op) {
    switch (op) {
    case OP_CONST: return 5;
    case OP_ADD:   return 5;
    case OP_SUB:   return 5;
    case OP_MUL:   return 7;
    case OP_DIV:   return 8;
    case OP_NEG:   return 4;
    case OP_LLOC:  return 8;
    case OP_SLOC:  return 8;
    case OP_CMP_LT:return 13;
    case OP_CMP_GE:return 13;
    case OP_JMP:   return 5;
    case OP_JZ:    return 10;
    case OP_JNZ:   return 10;
    case OP_HALT:  return 3;
    default:       return 0;
    }
}

static void emit_stencil(CodeBuf *cb, size_t *at, int op, const u8 *imm_bytes) {
    switch (op) {
    case OP_CONST: memcpy(cb->dst+*at, S_LCST, 5);
                   memcpy(cb->dst+*at+1, imm_bytes, 4);         /* imm32 hole */
                   *at += 5; break;
    case OP_ADD:   memcpy(cb->dst+*at, S_AD, 5);   *at += 5; break;
    case OP_SUB:   memcpy(cb->dst+*at, SB_SU, 5);  *at += 5; break;
    case OP_MUL:   memcpy(cb->dst+*at, S_MUL, 7);   *at += 7; break;
    case OP_DIV:   memcpy(cb->dst+*at, S_DIV, 8);   *at += 8; break;
    case OP_NEG:   memcpy(cb->dst+*at, S_NEG, 4);   *at += 4; break;
    case OP_LLOC:  { i32 d = (i32)(*imm_bytes) * 8;            /* local slot * 8 */
                     u8 b[4]; memcpy(b, &d, 4);
                     memcpy(cb->dst+*at, S_ENREG, 8);
                     memcpy(cb->dst+*at+3, b, 4);   *at += 8; break; }
    case OP_SLOC:  { i32 d = (i32)(*imm_bytes) * 8;
                     u8 b[4]; memcpy(b, &d, 4);
                     memcpy(cb->dst+*at, S_ELST, 8);
                     memcpy(cb->dst+*at+4, b, 4);   *at += 8; break; }
    case OP_CMP_LT:memcpy(cb->dst+*at, S_ELOC, 13); *at += 13; break;
    case OP_CMP_GE:memcpy(cb->dst+*at, S_TELL, 13); *at += 13; break;
    case OP_JMP:   memcpy(cb->dst+*at, S_JMP, 5);   *at += 5; break;   /* rel32hole patched later */
    case OP_JZ:    memcpy(cb->dst+*at, S_JZ, 10);   *at += 10; break;
    case OP_JNZ:   memcpy(cb->dst+*at, S_JNZ, 10);  *at += 10; break;
    case OP_HALT:  memcpy(cb->dst+*at, S_HALT, 3);  *at += 3; break;
    default: break;
    }
}

typedef i64 (*JitFn)(Ctx *);

/* two-pass translate: map bytecode offsets -> code offsets, then emit */
static JitFn jit_build(const Prog *pr) {
    size_t n = pr->n;
    u8 *code = pr->code;

    /* pass 1: per-opcode length with (unpatched) operands; build offset map */
    size_t *b2c = malloc((n+1) * sizeof(size_t));      /* bytecode pc -> code offset */
    if (!b2c) { fprintf(stderr,"oom\n"); exit(1); }
    size_t coden = 4; /* prologue */
    for (size_t pc = 0; pc < n; ) {
        b2c[pc] = coden;
        int op = code[pc];
        coden += stlen(op);
        pc += k_op_len[op];
    }
    b2c[n] = coden;

    /* allocate executable memory */
    coden += 5; /* epilogue: HALT-like pad, actually appended below */
    u8 *mem = (u8*)VirtualAlloc(NULL, coden, MEM_COMMIT|MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) { fprintf(stderr,"VirtualAlloc RWX failed: %lu\n", GetLastError()); exit(1); }

    /* prologue: push rbx; mov rbx,rcx */
    size_t at = 0;
    memcpy(mem, S_PRO, 4); at = 4;

    /* pass 2: emit */
    for (size_t pc = 0; pc < n; ) {
        int op = code[pc];
        size_t op_end = pc + k_op_len[op];
        if (op == OP_CONST || op == OP_LLOC || op == OP_SLOC) {
            emit_stencil(&(CodeBuf){ .dst=mem, .cap=coden }, &at, op, code+pc+1);
        } else if (op == OP_JMP || op == OP_JZ || op == OP_JNZ) {
            emit_stencil(&(CodeBuf){ .dst=mem, .cap=coden }, &at, op, NULL);
            /* patch rel32 */
            i32 rel; memcpy(&rel, code+pc+1, 4);
            size_t tgt_pc = op_end + rel;              /* bytecode target */
            size_t tgt_off = b2c[tgt_pc];              /* code offset of target */
            i32 mach_rel;
            if (op == OP_JMP) {
                mach_rel = (i32)(tgt_off - (at - 5 + 5));
            } else {
                mach_rel = (i32)(tgt_off - (at - 10 + 10));
            }
            size_t hole = (op==OP_JMP) ? (at-5+1) : (at-10+6);
            memcpy(mem+hole, &mach_rel, 4);
        } else {
            emit_stencil(&(CodeBuf){ .dst=mem, .cap=coden }, &at, op, NULL);
        }
        pc = op_end;
    }

    /* epilogue: pop rbx; ret  (if program lacked HALT, code still returns safely,
       though the data stack top would be wrong; benchmark/test programs all end in HALT) */
    static const u8 EPI[] = { 0x5B, 0xC3 };
    memcpy(mem+at, EPI, 2);

    free(b2c);
    return (JitFn)mem;
}

/* measure memcpy-style patch cost in isolation: prebuilt -> patched copy */
static size_t jit_patch_only(const Prog *pr, u8 **out) {
    /* rebuild twice into plain buffers to isolate construction cost
       (no VirtualAlloc round trip; allocation cost counted separately by wall clock) */
    return 0; /* not used; main() measures jit_build wall clock directly */
}

/* ============================ timing =================================== */

static double now_ms(void) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}
static double ms_since(LARGE_INTEGER t0, LARGE_INTEGER f) {
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)(c.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
}
static int cmp_u64(const void *a, const void *b) {
    u64 x = *(const u64*)a, y = *(const u64*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

/* helpers to build programs */
typedef struct { Buf b; } B;
static Buf mk(void) { Buf b = {0}; return b; }
static u8 *bc_dup(Buf *b, size_t *out_n) { *out_n = b->n; u8 *p = malloc(b->n); memcpy(p, b->p, b->n); return p; }

/* assemble the benchmark loop program:
     acc=0; i=0;
   loop: if (i < N) { acc += i; i = i + 1; goto loop; }
     return acc;                                   */
static Buf build_sum_loop(i32 N) {
    Buf b = mk();
    emit_op(&b, OP_CONST, 0);      /*  0 */ emit_op(&b, OP_SLOC, 0);   /* acc = 0 */
    emit_op(&b, OP_CONST, 0);      /* 10 */ emit_op(&b, OP_SLOC, 1);   /* i = 0   */
    size_t loop = buf_n(&b);       /* 20 */ 
    emit_op(&b, OP_LLOC, 1);       /* i */
    emit_op(&b, OP_CONST, N);
    emit_op(&b, OP_CMP_LT, 0);
    emit_op(&b, OP_JZ, 0);         /* placeholder rel32, patched below */
    size_t jz_at = buf_n(&b) - 4;
    emit_op(&b, OP_LLOC, 0);
    emit_op(&b, OP_LLOC, 1);
    emit_op(&b, OP_ADD, 0);
    emit_op(&b, OP_SLOC, 0);       /* acc += i */
    emit_op(&b, OP_LLOC, 1);
    emit_op(&b, OP_CONST, 1);
    emit_op(&b, OP_ADD, 0);
    emit_op(&b, OP_SLOC, 1);       /* i += 1 */
    emit_op(&b, OP_JMP, 0);        /* back to loop, rel32 placeholder */
    size_t jmp_at = buf_n(&b) - 4;
    size_t end = buf_n(&b);
    /* patch JZ -> end, JMP -> loop_start; rel32 base = end of jump insn */
    i32 rel_end = (i32)(end - (jz_at + 4));
    i32 rel_loop = (i32)(loop - (jmp_at + 4));
    memcpy(b.p + jz_at, &rel_end, 4);
    memcpy(b.p + jmp_at, &rel_loop, 4);
    emit_op(&b, OP_LLOC, 0);       /* push acc */
    emit_op(&b, OP_HALT, 0);
    return b;
}

static Buf build_arith(void) {
    Buf b = mk();   /* (7*6 - 20/4) + (-3*5) = 42-5-15 = 22 */
    emit_op(&b, OP_CONST, 7);
    emit_op(&b, OP_CONST, 6);
    emit_op(&b, OP_MUL, 0);
    emit_op(&b, OP_CONST, 20);
    emit_op(&b, OP_CONST, 4);
    emit_op(&b, OP_DIV, 0);
    emit_op(&b, OP_SUB, 0);
    emit_op(&b, OP_CONST, -3);
    emit_op(&b, OP_CONST, 5);
    emit_op(&b, OP_MUL, 0);
    emit_op(&b, OP_ADD, 0);
    emit_op(&b, OP_HALT, 0);
    return b;
}

static Buf build_locals_test(void) {
    Buf b = mk();   /* locals: a=17, b=25, c=a+b=42; return c*2 - b = 59 */
    emit_op(&b, OP_CONST, 17); emit_op(&b, OP_SLOC, 0);
    emit_op(&b, OP_CONST, 25); emit_op(&b, OP_SLOC, 1);
    emit_op(&b, OP_LLOC, 0);   emit_op(&b, OP_LLOC, 1); emit_op(&b, OP_ADD, 0); emit_op(&b, OP_SLOC, 2);
    emit_op(&b, OP_LLOC, 2);   emit_op(&b, OP_CONST, 2); emit_op(&b, OP_MUL, 0);
    emit_op(&b, OP_LLOC, 1);   emit_op(&b, OP_SUB, 0);
    emit_op(&b, OP_HALT, 0);
    return b;
}

static Buf build_neg_cmp(void) {
    Buf b = mk();   /* acc=-7; (acc < 0) ? 100 : 0  → CMP_LT path, expect 100 */
    emit_op(&b, OP_CONST, -7);  emit_op(&b, OP_SLOC, 0);
    emit_op(&b, OP_LLOC, 0);    emit_op(&b, OP_CONST, 0); emit_op(&b, OP_CMP_LT, 0);
    emit_op(&b, OP_CONST, 100); emit_op(&b, OP_MUL, 0);
    emit_op(&b, OP_HALT, 0);
    return b;
}

static int check(const char *name, Buf *b, i64 expect) {
    Prog pr; pr.code = b->p; pr.n = b->n;
    i64 ri = run_interp(b->p, b->n);
    /* JIT: copy prog (jit_build reads code) */
    JitFn fn = jit_build(&pr);
    Ctx ctx = {0};
    i64 rj = fn(&ctx);
    int ok = (ri == expect) && (rj == expect);
    printf("%-24s interp=%lld jit=%lld expect=%lld  %s\n", name,
           (long long)ri, (long long)rj, (long long)expect, ok ? "OK" : "FAIL");
    VirtualFree((void*)fn, 0, MEM_RELEASE);
    return ok ? 0 : 1;
}

int main(void) {
    int fails = 0;

    printf("== correctness ==\n");
    { Buf b = build_arith();     fails += check("arith (22)", &b, 22); }
    { Buf b = build_locals_test(); fails += check("locals/locals (59)", &b, 59); }
    { Buf b = build_neg_cmp();   fails += check("cmp_lt neg (100)", &b, 100); }
    { Buf b = build_sum_loop(1000); fails += check("sum_loop(1000) (499500)", &b, 499500); }

    printf("\n== benchmark: sum_loop(N), median of 5 runs ==\n");
    {
        const i32 N = 20000000;   /* 20M iterations */
        Buf b = build_sum_loop(N);
        Prog pr; pr.code = b.p; pr.n = b.n;

        double ti[5];
        for (int r = 0; r < 5; r++) {
            LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&t0);
            volatile i64 sink = run_interp(b.p, b.n);
            QueryPerformanceCounter(&t1);
            ti[r] = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
            (void)sink;
        }
        for (int i=1;i<5;i++) for (int j=i;j>0 && ti[j]<ti[j-1];--j) { double t=ti[j]; ti[j]=ti[j-1]; ti[j-1]=t; }

        double tj[5];
        JitFn fn = jit_build(&pr);   /* build once; measure pure execution */
        for (int r = 0; r < 5; r++) {
            Ctx ctx = {0};
            LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&t0);
            volatile i64 sink = fn(&ctx);
            QueryPerformanceCounter(&t1);
            tj[r] = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
            (void)sink;
        }
        for (int i=1;i<5;i++) for (int j=i;j>0 && tj[j]<tj[j-1];--j) { double t=tj[j]; tj[j]=tj[j-1]; tj[j-1]=t; }

        /* patch/build cost: average wall time of 200 jit_build calls (incl. VirtualAlloc) */
        double build_ms;
        {
            LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&t0);
            int reps = 200;
            for (int r = 0; r < reps; r++) { JitFn g = jit_build(&pr); VirtualFree((void*)g, 0, MEM_RELEASE); }
            QueryPerformanceCounter(&t1);
            build_ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart / reps;
        }

        printf("N = %d per run\n", N);
        printf("interp  ms: min=%.2f med=%.2f\n", ti[0], ti[2]);
        printf("jit     ms: min=%.2f med=%.2f\n", tj[0], tj[2]);
        printf("speedup    : %.2fx (med)\n", ti[2]/tj[2]);
        printf("jit_build wall per call: %.3f ms (200 reps, incl VirtualAlloc)\n", build_ms);
        VirtualFree((void*)fn, 0, MEM_RELEASE);
    }

    printf("\n%s\n", fails ? "FAILURES PRESENT" : "ALL CORRECTNESS TESTS PASSED");
    return fails;
}
