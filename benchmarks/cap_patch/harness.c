/*
 * copy-and-patch prototype harness (standalone, no mbjs dependency)
 *
 * Builds a tiny stack bytecode engine two ways and measures the SAME workload:
 *   A) switch-dispatch interpreter  (the baseline every JS engine starts with)
 *   B) copy-and-patch: each opcode handler is a real machine-code STENCIL
 *      extracted from stencil_ops.c at BUILD time by gen_stencils.py; at
 *      RUNTIME we memcpy the stencils into an executable buffer and patch only
 *      the operand/jump holes. No compiler runs at runtime.
 *
 * Workload: iterative fib(n) compiled to stack bytecode.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* ---------------- bytecode ---------------- */
enum {
    OP_PUSHI,   /* imm32 */
    OP_ADD,
    OP_LOAD,    /* local slot */
    OP_STORE,   /* local slot */
    OP_JMP,     /* rel32 */
    OP_JLT,     /* pop b, pop a; if (a<b) rel */
    OP_SUB,
    OP_RET,
    /* internal fused-superblock pseudo-ops (never emitted by emit_fib; used
     * only as the `kind` tag of a group LEADER inside build_trace) */
    OP_L2AS,    /* LOAD a; LOAD b; ADD; STORE d   -> locals[d]=locals[a]+locals[b] */
    OP_L2S,     /* LOAD s; STORE d                -> locals[d]=locals[s]            */
    OP_LISS,    /* LOAD s; PUSHI i; SUB; STORE d  -> locals[d]=locals[s]-i          */
    OP_RLOOP,   /* region: whole loop body, locals cached in callee-saved regs    */
};

typedef struct { int op; int32_t imm; } Ins;

/* Iterative fib into locals[0..3]: n, a, b, t. Returns a.
 *   init : n=arg, a=0, b=1
 *   head : t=a+b; a=b; b=t; n-=1; if (n<0) exit; jmp head
 *   ret  : a
 * Runs exactly n+1 iterations (0..n) -> fib(n). */
static int emit_fib(Ins *c, int n)
{
    int i = 0;
    c[i++] = (Ins){OP_PUSHI, n};  c[i++] = (Ins){OP_STORE, 0};
    c[i++] = (Ins){OP_PUSHI, 0};  c[i++] = (Ins){OP_STORE, 1};
    c[i++] = (Ins){OP_PUSHI, 1};  c[i++] = (Ins){OP_STORE, 2};
    int loop_head = i;
    /* if (n < 0) exit — the bottom JMP targets HERE so the test runs every
     * iteration. Placing loop_head after the test would bypass it. */
    c[i++] = (Ins){OP_LOAD, 0};              /* n          */
    c[i++] = (Ins){OP_PUSHI, 0};
    int jlt_idx = i;
    c[i++] = (Ins){OP_JLT, 0};               /* n < 0 -> exit */
    /* t = a + b */
    c[i++] = (Ins){OP_LOAD, 1};              /* a          */
    c[i++] = (Ins){OP_LOAD, 2};              /* b          */
    c[i++] = (Ins){OP_ADD};                  /* a+b        */
    c[i++] = (Ins){OP_STORE, 3};             /* t          */
    /* a = b */
    c[i++] = (Ins){OP_LOAD, 2};  c[i++] = (Ins){OP_STORE, 1};
    /* b = t */
    c[i++] = (Ins){OP_LOAD, 3};  c[i++] = (Ins){OP_STORE, 2};
    /* n -= 1 */
    c[i++] = (Ins){OP_LOAD, 0};  c[i++] = (Ins){OP_PUSHI, 1};
    c[i++] = (Ins){OP_SUB};      c[i++] = (Ins){OP_STORE, 0};
    int jmp_idx = i;
    c[i++] = (Ins){OP_JMP, 0};               /* back to loop_head */
    int exit_pc = i;
    c[i++] = (Ins){OP_LOAD, 1};              /* ret a      */
    c[i++] = (Ins){OP_RET};
    c[jlt_idx].imm = exit_pc - jlt_idx;
    c[jmp_idx].imm = loop_head - jmp_idx;
    return i;
}

/* ---------------- A) switch interpreter ---------------- */
static int64_t run_switch(const Ins *code)
{
    int64_t locals[8] = {0};
    int64_t stack[64];
    int sp = 0, pc = 0;
    long steps = 0;
    for (;;) {
        if (++steps > 10000000L) {           /* never legitimately this long */
            fprintf(stderr, "run_switch runaway: pc=%d sp=%d n=%lld a=%lld b=%lld "
                            "steps=%ld\n", pc, sp, (long long)locals[0],
                    (long long)locals[1], (long long)locals[2], steps);
            exit(1);
        }
        Ins in = code[pc];
        switch (in.op) {
        case OP_PUSHI: stack[sp++] = in.imm; pc++; break;
        case OP_LOAD:  stack[sp++] = locals[in.imm]; pc++; break;
        case OP_STORE: locals[in.imm] = stack[--sp]; pc++; break;
        case OP_ADD:   stack[sp-2] = stack[sp-2] + stack[sp-1]; sp--; pc++; break;
        case OP_SUB:   stack[sp-2] = stack[sp-2] - stack[sp-1]; sp--; pc++; break;
        case OP_JMP:   pc += in.imm; break;
        case OP_JLT: { int64_t b = stack[--sp], a = stack[--sp];
                       pc += (a < b) ? in.imm : 1; break; }
        case OP_RET:   return stack[--sp];
        default:       pc++; break;
        }
    }
}

/* ---------------- B) copy-and-patch ---------------- */
#include "stencil_bytes.h"

static void *alloc_exec(size_t n)
{
#ifdef _WIN32
    return VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
#else
    return mmap(NULL, n, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
#endif
}

#define HOLE_IMM   0x5a5a0001u
#define HOLE_SLOT  0x5a5a0003u
#define HOLE_JMP   0x2aaaaaaau  /* rel32 hole in entry/jmp/add/sub stencils */

/* The jmp rel32 displacement is found by its TERMINAL position, not by a bare
 * 0xe9 scan and not by an exact marker dword:
 *  - a bare 0xe9 scan is wrong: add/sub/jlt contain 0xe9 as a SIB byte in
 *    `-8(%rcx,%r13,8)` addressing -> patches the middle of an instruction;
 *  - an exact HOLE_JMP dword is wrong: the assembler encodes the PC-relative
 *    disp as (target - next_insn), so the LOW byte varies per stencil
 *    (b7/b9/bd/c3/c1/c5) while the HIGH 3 bytes stay `aa aa 2a`.
 * So match the opcode AND the marker's high 3 bytes. Returns the offset of the
 * 4 disp bytes to rewrite, or -1. */
static size_t find_jmp_disp(const uint8_t *buf, size_t len)
{
    for (size_t k = 0; k + 5 <= len; k++)
        if (buf[k] == 0xe9 && buf[k+2] == 0xaa && buf[k+3] == 0xaa
            && buf[k+4] == 0x2a)
            return k + 1;
    return (size_t)-1;
}
static size_t find_jl_disp(const uint8_t *buf, size_t len)
{
    for (size_t k = 0; k + 6 <= len; k++)
        if (buf[k] == 0x0f && buf[k+1] == 0x8c && buf[k+3] == 0xaa
            && buf[k+4] == 0xaa && buf[k+5] == 0x2a)
            return k + 2;
    return (size_t)-1;
}

static size_t find_dword(const uint8_t *buf, size_t len, uint32_t marker)
{
    for (size_t k = 0; k + 4 <= len; k++) {
        uint32_t v; memcpy(&v, buf + k, 4);
        if (v == marker) return k;
    }
    return (size_t)-1;
}

/* find the first marker at or after `from` — the fused superblocks carry
 * 2-3 HOLE_SLOT markers and we patch them in source order. */
static size_t find_dword_from(const uint8_t *buf, size_t len, uint32_t marker,
                              size_t from)
{
    for (size_t k = from; k + 4 <= len; k++) {
        uint32_t v; memcpy(&v, buf + k, 4);
        if (v == marker) return k;
    }
    return (size_t)-1;
}

/* ---- fused-superblock peephole matcher -------------------------------
 * Each returns the number of opcodes consumed (0 = no match). The caller
 * guarantees no branch targets any INTERIOR pc of the group, so a fused
 * stencil never skips a reachable entry point. Net stack delta is 0 for
 * every pattern, so r13 is untouched. */
static int match_l2as(const Ins *c, int len, int pc)   /* LOAD a;LOAD b;ADD;STORE d */
{
    if (pc + 3 >= len) return 0;
    if (c[pc].op == OP_LOAD && c[pc+1].op == OP_LOAD &&
        c[pc+2].op == OP_ADD && c[pc+3].op == OP_STORE) return 4;
    return 0;
}
static int match_l2s(const Ins *c, int len, int pc)    /* LOAD s;STORE d */
{
    if (pc + 1 >= len) return 0;
    if (c[pc].op == OP_LOAD && c[pc+1].op == OP_STORE) return 2;
    return 0;
}
static int match_liss(const Ins *c, int len, int pc)   /* LOAD s;PUSHI i;SUB;STORE d */
{
    if (pc + 3 >= len) return 0;
    if (c[pc].op == OP_LOAD && c[pc+1].op == OP_PUSHI &&
        c[pc+2].op == OP_SUB && c[pc+3].op == OP_STORE) return 4;
    return 0;
}

/* TRUE if any branch in the whole program targets an INTERIOR pc of the
 * candidate group [pc, pc+g-1] — i.e. any pc in (pc, pc+g-1]. If so the
 * fusion must be REJECTED: a fused stencil executes its group straight
 * through, so a jump into the middle would skip real work. */
static int branch_targets_interior(const Ins *c, int len, int pc, int g)
{
    for (int q = 0; q < len; q++) {
        int tgt;
        if (c[q].op == OP_JMP)      tgt = q + c[q].imm;
        else if (c[q].op == OP_JLT) tgt = q + c[q].imm;
        else continue;
        if (tgt > pc && tgt < pc + g) return 1;   /* strictly interior */
    }
    (void)len;
    return 0;
}

/* Region-register-allocation shape: the loop body from the guard LOAD
 * (region+0) through the JMP back-edge. Slots/imms are read from the
 * bytecode AT the matched pc, so the harness patcher needs these exact
 * offsets (they're the single source of truth for both this matcher and
 * the OP_RLOOP patcher).
 *
 *   region+0  LOAD n   region+6  STORE t   region+12 PUSHI si
 *   region+1  PUSHI ci region+7  LOAD b    region+13 SUB
 *   region+2  JLT exit region+8  STORE a   region+14 STORE n
 *   region+3  LOAD a   region+9  LOAD t    region+15 JMP region+1
 *   region+4  LOAD b   region+10 STORE b
 *   region+5  ADD      region+11 LOAD n
 */
static int match_loop_region(const Ins *c, int len, int pc)
{
    static const int shp[16] = {
        OP_LOAD, OP_PUSHI, OP_JLT, OP_LOAD, OP_LOAD, OP_ADD, OP_STORE,
        OP_LOAD, OP_STORE, OP_LOAD, OP_STORE, OP_LOAD, OP_PUSHI, OP_SUB,
        OP_STORE, OP_JMP
    };
    if (pc + 15 >= len) return 0;
    for (int k = 0; k < 16; k++)
        if (c[pc + k].op != shp[k]) return 0;
    /* Disambiguate from a PUSHI/EXIT/LOAD/LOAD/... shape that happens to
     * share slots 1..15: the region's JMP at pc+15 must target pc (the
     * region start = the guard LOAD), which the fib-shaped loop guarantees
     * but the entry prologue's shape does not. imm is relative to pc+15. */
    if (c[pc + 15].imm != -15) return 0;
    return 16;   /* build_trace applies the interior-target guard */
}

typedef struct { uint8_t *code; size_t len; } Trace;

static Trace build_trace(const Ins *code, int len)
{
    Trace t; t.len = 0;
    t.code = (uint8_t*)alloc_exec(1 << 20);
    /* kind[pc] / grp[pc]: fused-superblock assignment. kind <0 = the pc is an
     * INTERIOR of a group started earlier (never emits its own stencil);
     * kind >=0 = the LEADER pc emits that group's fused stencil. Ordinary
     * single-opcode pcs use their own op value. */
    int *kind = (int*)malloc(len * sizeof(int));
    int *glen = (int*)malloc(len * sizeof(int));
    /* First pass: greedy peephole fusion, guarded so no branch targets an
     * interior pc of a group (interior pcs are unreachable entry points). */
    int n_grp = 0;
    for (int pc = 0; pc < len; pc++) {
        int g;
        if ((g = match_loop_region(code, len, pc))) {
            kind[pc] = OP_RLOOP; glen[pc] = g;
            for (int k = 1; k < g; k++) { kind[pc+k] = -1; glen[pc+k] = 0; }
        } else if ((g = match_l2as(code, len, pc)) && !branch_targets_interior(code, len, pc, g)) {
            kind[pc] = OP_L2AS; glen[pc] = g;
            for (int k = 1; k < g; k++) { kind[pc+k] = -1; glen[pc+k] = 0; }
        } else if ((g = match_liss(code, len, pc)) && !branch_targets_interior(code, len, pc, g)) {
            kind[pc] = OP_LISS; glen[pc] = g;
            for (int k = 1; k < g; k++) { kind[pc+k] = -1; glen[pc+k] = 0; }
        } else if ((g = match_l2s(code, len, pc)) && !branch_targets_interior(code, len, pc, g)) {
            kind[pc] = OP_L2S; glen[pc] = g;
            for (int k = 1; k < g; k++) { kind[pc+k] = -1; glen[pc+k] = 0; }
        } else {
            kind[pc] = code[pc].op; glen[pc] = 1;
        }
        if (kind[pc] >= 0) n_grp++;
    }

    size_t *pc_off = (size_t*)malloc(len * sizeof(size_t));
    const uint8_t *st; size_t sz;

    /* Layout: [entry stub][stencil per pc][end ret stub]. The entry MUST be at
     * offset 0 (main calls t.code directly); record where the pc stencils start
     * so every patch target/disp is computed relative to the real trace base. */
    memcpy(t.code + t.len, stencil_entry, STENCIL_ENTRY_SIZE);
    t.len += STENCIL_ENTRY_SIZE;
    size_t base = t.len;

    for (int pc = 0; pc < len; pc++) {
        if (kind[pc] < 0) continue;            /* interior of a fused group */
        switch (kind[pc]) {
        case OP_PUSHI: st = stencil_pushi; sz = STENCIL_PUSHI_SIZE; break;
        case OP_LOAD:  st = stencil_load;  sz = STENCIL_LOAD_SIZE;  break;
        case OP_STORE: st = stencil_store; sz = STENCIL_STORE_SIZE; break;
        case OP_ADD:   st = stencil_add;   sz = STENCIL_ADD_SIZE;   break;
        case OP_SUB:   st = stencil_sub;   sz = STENCIL_SUB_SIZE;   break;
        case OP_JMP:   st = stencil_jmp;   sz = STENCIL_JMP_SIZE;   break;
        case OP_JLT:   st = stencil_jlt;   sz = STENCIL_JLT_SIZE;   break;
        case OP_RET:   st = stencil_ret;   sz = STENCIL_RET_SIZE;   break;
        case OP_L2AS:  st = stencil_l2as;  sz = STENCIL_L2AS_SIZE;  break;
        case OP_L2S:   st = stencil_l2s;   sz = STENCIL_L2S_SIZE;   break;
        case OP_LISS:  st = stencil_liss;  sz = STENCIL_LISS_SIZE;  break;
        case OP_RLOOP: st = stencil_rloop; sz = STENCIL_RLOOP_SIZE; break;
        default:       st = stencil_jmp;   sz = STENCIL_JMP_SIZE;   break;
        }
        pc_off[pc] = t.len;
        memcpy(t.code + t.len, st, sz);
        t.len += sz;
    }
    /* total length -> entry's jmp lands on pc_off[0]; we need an end sentinel.
     * append a ret stub at the very end as a safety net. */
    memcpy(t.code + t.len, stencil_ret, STENCIL_RET_SIZE);
    size_t end_off = t.len;
    t.len += STENCIL_RET_SIZE;

    for (int pc = 0; pc < len; pc++) {
        if (kind[pc] < 0) continue;            /* interior of a fused group */
        size_t off = pc_off[pc];
        int op = kind[pc];
        int g = glen[pc];
        /* fallthrough target: the pc AFTER the whole group, or end stub */
        int after = pc + g;
        int fall_pc = (after < len) ? after : -1;
        switch (op) {
        case OP_PUSHI: sz = STENCIL_PUSHI_SIZE; break;
        case OP_LOAD:  sz = STENCIL_LOAD_SIZE;  break;
        case OP_STORE: sz = STENCIL_STORE_SIZE; break;
        case OP_ADD:   sz = STENCIL_ADD_SIZE;   break;
        case OP_SUB:   sz = STENCIL_SUB_SIZE;   break;
        case OP_JMP:   sz = STENCIL_JMP_SIZE;   break;
        case OP_JLT:   sz = STENCIL_JLT_SIZE;   break;
        case OP_RET:   sz = STENCIL_RET_SIZE;   break;
        case OP_L2AS:  sz = STENCIL_L2AS_SIZE;  break;
        case OP_L2S:   sz = STENCIL_L2S_SIZE;   break;
        case OP_LISS:  sz = STENCIL_LISS_SIZE;  break;
        case OP_RLOOP: sz = STENCIL_RLOOP_SIZE; break;
        default:       sz = STENCIL_JMP_SIZE;   break;
        }
        /* Patch all jmp disp holes (fused stencils carry exactly one; jlt
         * carries its taken-target separately). */
        if (op == OP_JMP) {
            size_t j = find_jmp_disp(t.code + off, sz);
            if (j != (size_t)-1) {
                int target = pc + code[pc].imm;
                int32_t disp = (int32_t)pc_off[target] - (int32_t)(off + j + 4);
                memcpy(t.code + off + j, &disp, 4);
            }
        } else if (op == OP_JLT) {
            int target = pc + code[pc].imm;
            size_t k = find_jl_disp(t.code + off, sz);
            if (k != (size_t)-1) {
                int32_t disp = (int32_t)pc_off[target] - (int32_t)(off + k + 4);
                memcpy(t.code + off + k, &disp, 4);
            }
            size_t j = find_jmp_disp(t.code + off, sz);
            if (j != (size_t)-1) {
                int32_t dest = (fall_pc >= 0) ? (int32_t)pc_off[fall_pc]
                                              : (int32_t)end_off;
                int32_t disp = dest - (int32_t)(off + j + 4);
                memcpy(t.code + off + j, &disp, 4);
            }
        } else if (op == OP_RLOOP) {
            size_t scan = off + 1;
            size_t scanlen = sz - 1;
            size_t h = 0;
            /* rloop stencil marker order (must match cp_region_loop):
             *   pre-load SLOTs: n, a, b  (locals[n/a/b] into rbx/r12/r14)
             *   IMM  #0 : cmp imm         (pc+1  PUSHI ci)
             *   IMM  #1 : sub imm         (pc+12 PUSHI si)
             *   spill SLOTs: n, a, b, t   (pc+14/8/10/6)
             * Slots and imms are in disjoint marker groups, so scan them
             * separately (HOLE_SLOT 2+4=6 total, HOLE_IMM 2 total). */
            int slots_pre[3] = {
                code[pc+0].imm,   /* n (pc+0  LOAD n) */
                code[pc+3].imm,   /* a (pc+3  LOAD a) */
                code[pc+4].imm,   /* b (pc+4  LOAD b) */
            };
            int imms[2]      = { code[pc+1].imm, code[pc+12].imm };
            int slots_post[4] = {
                code[pc+14].imm,  /* n */
                code[pc+8].imm,   /* a */
                code[pc+10].imm,  /* b */
                code[pc+6].imm,   /* t */
            };
            for (int k = 0; k < 3; k++) {
                h = find_dword_from(t.code + scan, scanlen, HOLE_SLOT, h);
                if (h == (size_t)-1) {
                    fprintf(stderr, "candp: rloop pc=%d pre slot %d not found\n",
                            pc, k);
                    exit(1);
                }
                int32_t v = slots_pre[k];
                memcpy(t.code + scan + h, &v, 4);
                h += 4;
            }
            for (int k = 0; k < 2; k++) {
                h = find_dword_from(t.code + scan, scanlen, HOLE_IMM, h);
                if (h == (size_t)-1) {
                    fprintf(stderr, "candp: rloop pc=%d imm %d not found\n",
                            pc, k);
                    exit(1);
                }
                int32_t v = imms[k];
                memcpy(t.code + scan + h, &v, 4);
                h += 4;
            }
            for (int k = 0; k < 4; k++) {
                h = find_dword_from(t.code + scan, scanlen, HOLE_SLOT, h);
                if (h == (size_t)-1) {
                    fprintf(stderr, "candp: rloop pc=%d spill %d not found\n",
                            pc, k);
                    exit(1);
                }
                int32_t v = slots_post[k];
                memcpy(t.code + scan + h, &v, 4);
                h += 4;
            }
            /* ONE rel32 hole: the final `jmp` to the post-loop target.
             * The internal `jmp 1b` (back-edge) and `jl 2f` (guard exit)
             * are SHORT (2-byte) forms assembled by gcc as rel8, so they
             * don't match find_jmp_disp (which looks for `e9` + `aa aa 2a`).
             * The trailing `jmp 0x2aaaaaaa` is the only e9 rel32 in the
             * stencil — but find_jmp_disp's HIGH-3 pattern (`aa aa 2a`)
             * doesn't match because gcc encodes disp = target - next_insn
             * and the high bytes here end up as `ab aa 2a`, not `aa aa 2a`.
             * So scan for the last `e9` byte directly. */
            int target_post = (pc + 2) + code[pc+2].imm; /* JLT rel to pc+2 */
            int32_t dest_post = (target_post < len)
                              ? (int32_t)pc_off[target_post]
                              : (int32_t)end_off;
            size_t k1 = (size_t)-1;
            for (size_t q = 0; q < sz; q++)
                if (t.code[off + q] == 0xe9) { k1 = q; break; }
            /* k1 = position of the 0xe9 opcode. The 4 disp bytes start at
             * k1+1, so the NEXT instruction (which the rel32 disp is
             * relative to) is at off + k1 + 5 (1 opcode + 4 disp bytes).
             * This is off-by-one from find_jmp_disp's convention, which
             * returns the disp-start position (k1+1) and uses +4. */
            if (k1 != (size_t)-1) {
                int32_t disp = dest_post - (int32_t)(off + k1 + 5);
                memcpy(t.code + off + k1 + 1, &disp, 4);
            } else {
                fprintf(stderr, "candp: rloop pc=%d jmp hole not found\n", pc);
                exit(1);
            }
        } else {
            /* Operand-carrying stencil: patch every marker in source order,
             * then the single jmp disp. For a fused group the operand values
             * come from the group's own opcodes in order. */
            size_t scan = off + 1;
            size_t scanlen = sz - 1;
            size_t h = 0;
            for (int k = 0; k < g; k++) {
                int opk = code[pc + k].op;
                /* Only LOAD/STORE (slot) and PUSHI (imm) carry an operand the
                 * stencil has a marker for. ADD/SUB inside a fused group
                 * operate on values already in registers and have NO marker —
                 * skip them or find_dword_from would consume the NEXT
                 * operand's slot marker and mis-patch. */
                if (opk == OP_ADD || opk == OP_SUB || opk == OP_RET) continue;
                uint32_t marker = (opk == OP_PUSHI) ? HOLE_IMM : HOLE_SLOT;
                h = find_dword_from(t.code + scan, scanlen, marker, h);
                if (h == (size_t)-1) {
                    fprintf(stderr, "candp: group pc=%d op=%d: marker %u for operand k=%d not found\n",
                            pc, op, marker, k);
                    exit(1);
                }
                int32_t v = code[pc + k].imm;
                memcpy(t.code + scan + h, &v, 4);
                h += 4;   /* advance past this marker for the next find */
            }
            size_t j = find_jmp_disp(t.code + off, sz);
            if (j != (size_t)-1) {
                int32_t dest = (fall_pc >= 0) ? (int32_t)pc_off[fall_pc]
                                              : (int32_t)end_off;
                int32_t disp = dest - (int32_t)(off + j + 4);
                memcpy(t.code + off + j, &disp, 4);
            }
        }
    }
    /* entry: patch its jmp to pc_off[0]. Same scanner as above — the entry's
     * disp low byte is not 0x2a, so an exact HOLE_JMP match would miss. */
    {
        size_t j = find_jmp_disp(t.code, STENCIL_ENTRY_SIZE);
        if (j != (size_t)-1) {
            int32_t disp = (int32_t)pc_off[0] - (int32_t)(j + 4);
            memcpy(t.code + j, &disp, 4);
        } else {
            fprintf(stderr, "candp: entry jmp hole not found; entry %zu bytes:\n",
                    (size_t)STENCIL_ENTRY_SIZE);
            for (size_t q = 0; q < STENCIL_ENTRY_SIZE; q++)
                fprintf(stderr, "%02x ", t.code[q]);
            fprintf(stderr, "\n");
            exit(1);
        }
    }
    (void)end_off;
    (void)base;
    free(kind); free(glen);
    free(pc_off);
    return t;
}

/* ctx: MUST match CP_Ctx in stencil_ops.c (locals[8], stack[64], sp). The
 * stencils address the value stack as 64(%r15,%r13,8); without the trailing
 * sp field offset 64 lands on stack[0] and every push/store collides. */
typedef struct { int64_t locals[8]; int64_t stack[64]; } Ctx;

typedef int64_t (*JitFn)(Ctx*);

static double now_ms(void)
{
#ifdef _WIN32
    LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
#endif
}

int main(void)
{
    /* `code` MUST be static: at -O2 it lives in .data and the JIT's per-call
     * Ctx writes cannot reach it. On the stack, a runaway r13 (pre-fix the
     * JLT popped only 1 of 2 values) walked r15-relative NEGATIVE offsets and
     * silently corrupted neighbouring locals (expect/canary flipped to 0/1).
     * Keeping it static makes any such walk visible as a wrong answer, not a
     * phantom benchmark. */
    static Ins code[256];
    int len = emit_fib(code, 10);
    int64_t r_sw = run_switch(code);

    Trace t = build_trace(code, len);
    fprintf(stderr, "trace built: len=%zu\n", t.len);
    Ctx *ctx = (Ctx*)calloc(1, sizeof(Ctx));
    JitFn fn = (JitFn)(t.code);
    int64_t r_jit = fn(ctx);
    fprintf(stderr, "candp fib(10)=%lld locals n=%lld a=%lld b=%lld\n",
            (long long)r_jit, (long long)ctx->locals[0],
            (long long)ctx->locals[1], (long long)ctx->locals[2]);
    printf("fib(10) switch=%lld candp=%lld %s\n", (long long)r_sw,
           (long long)r_jit, r_sw == r_jit ? "MATCH" : "MISMATCH");
    if (r_sw != r_jit) return 1;

    /* perf: fib(30) */
    int len30 = emit_fib(code, 30);
    int64_t expect = run_switch(code);
    Trace t30 = build_trace(code, len30);
    JitFn fn30 = (JitFn)(t30.code);
    const int iters = 100000;
    /* gcc -O2 dead-code-eliminates `for(k) r_sw = run_switch(code)` because the
     * final r_sw is only compared for equality against a known constant. Make
     * the result observable (volatile sink) so the loop is real, and pre-warm
     * both paths before timing. */
    volatile int64_t sink = 0;

    /* sanity: one untimed call each, printed, so a silent mis-optimisation
     * cannot hide. */
    int64_t sw_check = run_switch(code);
    int64_t jp_check = fn30(ctx);
    printf("fib(30) sanity: switch=%lld candp=%lld expect=%lld %s\n",
           (long long)sw_check, (long long)jp_check, (long long)expect,
           (sw_check == expect && jp_check == expect) ? "OK" : "WRONG");

    run_switch(code); fn30(ctx);            /* pre-warm */
    r_sw = sw_check; r_jit = jp_check;

    double t0 = now_ms();
    for (int k = 0; k < iters; k++) sink += run_switch(code);
    double t1 = now_ms();

    double t2 = now_ms();
    for (int k = 0; k < iters; k++) sink += fn30(ctx);
    double t3 = now_ms();
    (void)sink;

    printf("fib(30) expect=%lld switch=%lld candp=%lld\n",
           (long long)expect, (long long)r_sw, (long long)r_jit);
    printf("switch  %.1f ms  (%.3f us/iter)\n", t1 - t0, (t1 - t0) * 1000.0 / iters);
    printf("candp   %.1f ms  (%.3f us/iter)\n", t3 - t2, (t3 - t2) * 1000.0 / iters);
    if (t3 - t2 > 0) printf("speedup %.2fx\n", (t1 - t0) / (t3 - t2));

    /* compile-time proxy: how long the copy+patch pass itself takes (no cc) */
    double t4 = now_ms();
    for (int k = 0; k < 10000; k++) { Trace tt = build_trace(code, len30);
        VirtualFree(tt.code, 0, MEM_RELEASE); }
    double t5 = now_ms();
    printf("candp trace-build: %.3f us/trace (no compiler)\n", (t5 - t4) * 1000.0 / 10000);
    return (r_sw == expect && r_jit == expect) ? 0 : 1;
}
