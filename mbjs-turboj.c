/*
 * mbjs-turboj.c — MochiJIT Tier 0 + TurboJet Tier 1 (direct machine code).
 *
 * Pipeline:
 *
 *   JS source (pure integer subset)
 *      -> hand-written recursive-descent parser/compiler
 *      -> x86-64 template emitter (no assembler, no C compiler)
 *      -> VirtualAlloc/mmap RWX -> VirtualProtect/mprotect RX
 *      -> MBJSJitFn-compatible trampoline
 *
 * The generated function computes with 64-bit integers. The Tier 1 guard
 * (mbjs_turbo_invoke) only enters native code when every argument is an
 * int32-tagged MBJS value; overflow, division by zero, INT64_MIN / -1 and
 * any non-int argument fall back to the interpreter with the original
 * source, so observable semantics stay those of the engine.
 *
 * Supported subset (everything else is rejected at compile time and keeps
 * the existing CC-backend path):
 *
 *   function expression/declaration with <= 4 parameters
 *   var x = <expr>;            return <expr>;
 *   if/else, while, for (classic, no break/continue)
 *   + - * / %   < <= > >=   == === != !==
 *   && || ?:   unary + - !
 *   assignment = += -= *= /= %=   ++ -- (identifier lvalues)
 *   self recursion via the function name or arguments.callee(...)
 *
 * Deliberately not supported yet: strings, objects, arrays, calls to other
 * functions, bitwise/shift operators, doubles, property access. Those need
 * inline caches / type feedback and belong to TurboJet Tier 2+.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mbjs-turboj.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#define TJ_DEOPT_CONST INT64_MIN
/* JS integers are exact up to 2^53; keep every fast-path result inside that
 * range so bailing out to the double-based interpreter is always available
 * and INT64_MIN stays a collision-free deopt sentinel. */
#define TJ_SAFE_INT_MAX 9007199254740992LL

#define TJ_MAX_LOCALS 64
#define TJ_MAX_LABELS 1024
#define TJ_MAX_FIXUPS 4096
#define TJ_MAX_SELFCALLS 256
#define TJ_MAX_PARAMS 4

/* ------------------------------------------------------------------ */
/* Program                                                             */
/* ------------------------------------------------------------------ */

struct MBJSTurboProgram {
    void *mem;                 /* executable mapping (raw + trampoline)  */
    size_t mem_size;
    void *raw;                 /* native function                        */
    void *entry;               /* MBJSJitFn-compatible trampoline        */
    int nparams;
    char *source;
    char *name;

    unsigned long *calls_stat; /* optional counters owned by the JIT      */
    unsigned long *deopt_stat;
    unsigned long *interp_stat;
    unsigned long local_calls;
    unsigned long local_deopts;
    int disabled;              /* too many bailouts: stop entering raw   */

    MBJSContext *cached_ctx;   /* interpreter fallback function cache    */
    MBJSValue cached_fn;
    int has_cached;
    unsigned compile_us;
};

/* ------------------------------------------------------------------ */
/* Code buffer                                                         */
/* ------------------------------------------------------------------ */

typedef struct TJCode {
    unsigned char *p;
    size_t len;
    size_t cap;
    int oom;
} TJCode;

static void tj_code_need(TJCode *b, size_t n)
{
    if (b->oom)
        return;
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        unsigned char *np;
        while (cap < b->len + n)
            cap *= 2;
        np = (unsigned char *)realloc(b->p, cap);
        if (np == NULL) {
            b->oom = 1;
            return;
        }
        b->p = np;
        b->cap = cap;
    }
}

static size_t tj_emit8(TJCode *b, unsigned v)
{
    tj_code_need(b, 1);
    if (b->oom)
        return b->len;
    b->p[b->len] = (unsigned char)(v & 0xff);
    return b->len++;
}

static void tj_emit32(TJCode *b, uint32_t v)
{
    tj_emit8(b, v & 0xff);
    tj_emit8(b, (v >> 8) & 0xff);
    tj_emit8(b, (v >> 16) & 0xff);
    tj_emit8(b, (v >> 24) & 0xff);
}

static void tj_emit64(TJCode *b, uint64_t v)
{
    int i;
    for (i = 0; i < 8; i++)
        tj_emit8(b, (unsigned)((v >> (8 * i)) & 0xff));
}

static void tj_patch32(TJCode *b, size_t at, int32_t v)
{
    uint32_t u = (uint32_t)v;
    if (at + 4 > b->len)
        return;
    b->p[at + 0] = (unsigned char)(u & 0xff);
    b->p[at + 1] = (unsigned char)((u >> 8) & 0xff);
    b->p[at + 2] = (unsigned char)((u >> 16) & 0xff);
    b->p[at + 3] = (unsigned char)((u >> 24) & 0xff);
}

/* ------------------------------------------------------------------ */
/* Compiler state                                                      */
/* ------------------------------------------------------------------ */

typedef struct TJFixup {
    size_t at; /* position of the rel32 field */
    int label;
} TJFixup;

typedef struct TJComp {
    const char *src;
    const char *p;
    TJCode code;

    char err[256];
    int failed;

    int depth; /* number of 8-byte stack slots pushed by expressions */

    /* Relational/equality/logical operators produce JS booleans; inside the
     * integer fast path they are only allowed while evaluating a condition,
     * where the value is immediately tested and never observed as a value.
     * This keeps MBJSValue tag semantics exact without a full type system. */
    int cond_ctx;

    int nparams;
    int nlocals;
    char locals[TJ_MAX_LOCALS][40];

    char self_name[40];

    size_t labels[TJ_MAX_LABELS];
    int nlabels;
    TJFixup fixes[TJ_MAX_FIXUPS];
    int nfix;
    size_t selfcalls[TJ_MAX_SELFCALLS];
    int nselfcalls;

    size_t frame_patch;
    int frame_size;

    int lret;
    int ldeopt;
} TJComp;

static int tj_fail(TJComp *c, const char *msg)
{
    if (!c->failed) {
        snprintf(c->err, sizeof(c->err), "turboj: %s near '%.32s'", msg, c->p);
        c->failed = 1;
    }
    return 0;
}

static void tj_ws(TJComp *c)
{
    const char *p = c->p;
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            p++;
        if (p[0] == '/' && p[1] == '/') {
            p += 2;
            while (*p && *p != '\n')
                p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/'))
                p++;
            if (*p)
                p += 2;
            continue;
        }
        break;
    }
    c->p = p;
}

static int tj_isid0(char ch)
{
    unsigned char u = (unsigned char)ch;
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || u == '_' ||
           u == '$';
}

static int tj_isid(char ch)
{
    unsigned char u = (unsigned char)ch;
    return tj_isid0(ch) || (u >= '0' && u <= '9');
}

static int tj_tok(TJComp *c, const char *s)
{
    size_t n;
    tj_ws(c);
    n = strlen(s);
    if (strncmp(c->p, s, n) != 0)
        return 0;
    if (n > 0 && tj_isid(s[n - 1]) && tj_isid(c->p[n]))
        return 0;
    return 1;
}

static int tj_accept(TJComp *c, const char *s)
{
    if (!tj_tok(c, s))
        return 0;
    c->p += strlen(s);
    return 1;
}

static int tj_ident(TJComp *c, char *out, size_t out_size)
{
    size_t i = 0;
    tj_ws(c);
    if (!tj_isid0(*c->p))
        return 0;
    while (tj_isid(*c->p)) {
        if (i + 1 < out_size)
            out[i++] = *c->p;
        c->p++;
    }
    if (out_size > 0)
        out[i] = '\0';
    return 1;
}

static int tj_number(TJComp *c, int64_t *out)
{
    const char *p;
    uint64_t v = 0;
    int any = 0, base = 10;

    tj_ws(c);
    p = c->p;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        base = 16;
        p += 2;
        while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') ||
               (*p >= 'A' && *p <= 'F')) {
            int d = (*p <= '9') ? (*p - '0')
                                : ((*p | 0x20) - 'a' + 10);
            if (v > ((uint64_t)INT64_MAX - (uint64_t)d) / 16)
                return tj_fail(c, "number literal overflow");
            v = v * 16 + (uint64_t)d;
            p++;
            any = 1;
        }
    } else {
        while (*p >= '0' && *p <= '9') {
            int d = *p - '0';
            if (v > ((uint64_t)INT64_MAX - (uint64_t)d) / 10)
                return tj_fail(c, "number literal overflow");
            v = v * 10 + (uint64_t)d;
            p++;
            any = 1;
        }
    }
    (void)base;
    if (!any)
        return 0;
    if (tj_isid(*p))
        return tj_fail(c, "malformed number literal");
    c->p = p;
    *out = (int64_t)v;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Local slots                                                         */
/* ------------------------------------------------------------------ */

static int tj_local_find(TJComp *c, const char *name)
{
    int i;
    for (i = 0; i < c->nlocals; i++) {
        if (strcmp(c->locals[i], name) == 0)
            return i;
    }
    return -1;
}

static int tj_local_add(TJComp *c, const char *name)
{
    int slot = tj_local_find(c, name);
    if (slot >= 0)
        return slot;
    if (c->nlocals >= TJ_MAX_LOCALS) {
        tj_fail(c, "too many locals");
        return -1;
    }
    snprintf(c->locals[c->nlocals], sizeof(c->locals[0]), "%s", name);
    return c->nlocals++;
}

/* ------------------------------------------------------------------ */
/* Labels and fixups                                                   */
/* ------------------------------------------------------------------ */

static int tj_label_new(TJComp *c)
{
    int id;
    if (c->nlabels >= TJ_MAX_LABELS) {
        tj_fail(c, "too many labels");
        return -1;
    }
    id = c->nlabels++;
    c->labels[id] = (size_t)-1;
    return id;
}

static void tj_fixup_add(TJComp *c, size_t rel_pos, int label)
{
    if (c->nfix >= TJ_MAX_FIXUPS) {
        tj_fail(c, "too many jump fixups");
        return;
    }
    c->fixes[c->nfix].at = rel_pos;
    c->fixes[c->nfix].label = label;
    c->nfix++;
}

static void tj_label_define(TJComp *c, int id)
{
    int i;
    if (id < 0 || id >= c->nlabels)
        return;
    c->labels[id] = c->code.len;
    for (i = 0; i < c->nfix; i++) {
        if (c->fixes[i].label == id) {
            int32_t rel = (int32_t)((int64_t)c->code.len -
                                    ((int64_t)c->fixes[i].at + 4));
            tj_patch32(&c->code, c->fixes[i].at, rel);
            c->fixes[i].label = -1;
        }
    }
}

static void tj_emit_jmp_label(TJComp *c, int id)
{
    size_t pos;
    if (id < 0)
        return;
    tj_emit8(&c->code, 0xE9);
    pos = c->code.len;
    tj_emit32(&c->code, 0);
    if (c->labels[id] != (size_t)-1) {
        int32_t rel = (int32_t)((int64_t)c->labels[id] - ((int64_t)pos + 4));
        tj_patch32(&c->code, pos, rel);
    } else {
        tj_fixup_add(c, pos, id);
    }
}

static void tj_emit_jcc_label(TJComp *c, unsigned cc, int id)
{
    size_t pos;
    if (id < 0)
        return;
    tj_emit8(&c->code, 0x0F);
    tj_emit8(&c->code, cc);
    pos = c->code.len;
    tj_emit32(&c->code, 0);
    if (c->labels[id] != (size_t)-1) {
        int32_t rel = (int32_t)((int64_t)c->labels[id] - ((int64_t)pos + 4));
        tj_patch32(&c->code, pos, rel);
    } else {
        tj_fixup_add(c, pos, id);
    }
}

/* ------------------------------------------------------------------ */
/* x86-64 emitter helpers                                              */
/* ------------------------------------------------------------------ */

enum {
    TJ_RAX = 0,
    TJ_RCX = 1,
    TJ_RDX = 2,
    TJ_RSI = 6,
    TJ_RDI = 7,
    TJ_R8 = 8,
    TJ_R9 = 9
};

static void tj_mov_rax_imm64(TJComp *c, int64_t v)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0xB8);
    tj_emit64(&c->code, (uint64_t)v);
}

static void tj_push_rax(TJComp *c) { tj_emit8(&c->code, 0x50); }
static void tj_pop_rax(TJComp *c) { tj_emit8(&c->code, 0x58); }
static void tj_pop_rcx(TJComp *c) { tj_emit8(&c->code, 0x59); }

static void tj_pop_reg(TJComp *c, int reg)
{
    if (reg >= 8) {
        tj_emit8(&c->code, 0x41);
        tj_emit8(&c->code, 0x58 + (reg & 7));
    } else {
        tj_emit8(&c->code, 0x58 + reg);
    }
}

static void tj_mov_rax_rcx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x89);
    tj_emit8(&c->code, 0xC8);
}

static void tj_mov_rax_rdx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x89);
    tj_emit8(&c->code, 0xD0);
}

static void tj_mov_rcx_rax(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x89);
    tj_emit8(&c->code, 0xC1);
}

static void tj_mov_rdx_imm64(TJComp *c, int64_t v)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0xBA);
    tj_emit64(&c->code, (uint64_t)v);
}

static void tj_cmp_rax_rdx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x39);
    tj_emit8(&c->code, 0xD0);
}

static void tj_add_rax_rcx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x01);
    tj_emit8(&c->code, 0xC8);
}

static void tj_sub_rax_rcx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x29);
    tj_emit8(&c->code, 0xC8);
}

static void tj_imul_rax_rcx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x0F);
    tj_emit8(&c->code, 0xAF);
    tj_emit8(&c->code, 0xC1);
}

static void tj_neg_rax(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0xF7);
    tj_emit8(&c->code, 0xD8);
}

static void tj_cqo(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x99);
}

static void tj_idiv_rcx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0xF7);
    tj_emit8(&c->code, 0xF9);
}

static void tj_test_rax_rax(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x85);
    tj_emit8(&c->code, 0xC0);
}

static void tj_test_rcx_rcx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x85);
    tj_emit8(&c->code, 0xC9);
}

static void tj_test_rdx_rdx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x85);
    tj_emit8(&c->code, 0xD2);
}

static void tj_cmp_rax_rcx(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x39);
    tj_emit8(&c->code, 0xC8);
}

static void tj_cmp_rcx_imm8(TJComp *c, unsigned v)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x83);
    tj_emit8(&c->code, 0xF9);
    tj_emit8(&c->code, v);
}

static void tj_setcc_al(TJComp *c, unsigned cc)
{
    tj_emit8(&c->code, 0x0F);
    tj_emit8(&c->code, cc);
    tj_emit8(&c->code, 0xC0);
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x0F);
    tj_emit8(&c->code, 0xB6);
    tj_emit8(&c->code, 0xC0); /* movzx rax, al */
}

static void tj_add_rax_imm8(TJComp *c, unsigned v)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x83);
    tj_emit8(&c->code, 0xC0);
    tj_emit8(&c->code, v);
}

static void tj_sub_rax_imm8(TJComp *c, unsigned v)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x83);
    tj_emit8(&c->code, 0xE8);
    tj_emit8(&c->code, v);
}

static void tj_store_slot(TJComp *c, int slot)
{
    int32_t disp = -(int32_t)(8 * (slot + 1));
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x89);
    tj_emit8(&c->code, 0x85);
    tj_emit32(&c->code, (uint32_t)disp);
}

static void tj_load_slot(TJComp *c, int slot)
{
    int32_t disp = -(int32_t)(8 * (slot + 1));
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x8B);
    tj_emit8(&c->code, 0x85);
    tj_emit32(&c->code, (uint32_t)disp);
}

static void tj_store_param_reg(TJComp *c, int slot, int reg)
{
    int32_t disp = -(int32_t)(8 * (slot + 1));
    unsigned modrm = 0x85u | ((unsigned)(reg & 7) << 3);
    tj_emit8(&c->code, reg >= 8 ? 0x4C : 0x48);
    tj_emit8(&c->code, 0x89);
    tj_emit8(&c->code, modrm);
    tj_emit32(&c->code, (uint32_t)disp);
}

static void tj_sub_rsp8(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x83);
    tj_emit8(&c->code, 0xEC);
    tj_emit8(&c->code, 0x08);
}

static void tj_add_rsp8(TJComp *c)
{
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x83);
    tj_emit8(&c->code, 0xC4);
    tj_emit8(&c->code, 0x08);
}

/* ------------------------------------------------------------------ */
/* Higher-level emission                                               */
/* ------------------------------------------------------------------ */

static void tj_emit_overflow_check(TJComp *c)
{
    /* jo -> deopt (0F 80 rel32) */
    tj_emit_jcc_label(c, 0x80, c->ldeopt);
}

static void tj_emit_safe_range_check(TJComp *c)
{
    /* Bail out when |rax| > 2^53: the interpreter computes in doubles, so
     * this keeps observable numeric results identical to the engine. */
    tj_mov_rdx_imm64(c, TJ_SAFE_INT_MAX);
    tj_cmp_rax_rdx(c);
    tj_emit_jcc_label(c, 0x8F, c->ldeopt); /* jg */
    tj_mov_rdx_imm64(c, -TJ_SAFE_INT_MAX);
    tj_cmp_rax_rdx(c);
    tj_emit_jcc_label(c, 0x8C, c->ldeopt); /* jl */
}

static void tj_emit_div_guard(TJComp *c)
{
    int ok = tj_label_new(c);

    /* divisor in rcx; dividend in rax */
    tj_test_rcx_rcx(c);
    tj_emit_jcc_label(c, 0x84, c->ldeopt); /* jz deopt */
    tj_cmp_rcx_imm8(c, 0xFF);              /* cmp rcx, -1 */
    tj_emit_jcc_label(c, 0x85, ok);        /* jne ok */
    tj_mov_rdx_imm64(c, TJ_DEOPT_CONST);
    tj_cmp_rax_rdx(c);
    tj_emit_jcc_label(c, 0x84, c->ldeopt); /* INT64_MIN / -1 */
    tj_label_define(c, ok);
}

static void tj_binop(TJComp *c, char op)
{
    tj_pop_rcx(c); /* rhs */
    tj_pop_rax(c); /* lhs */
    c->depth -= 2;

    switch (op) {
    case '+':
        tj_add_rax_rcx(c);
        tj_emit_overflow_check(c);
        tj_emit_safe_range_check(c);
        break;
    case '-':
        tj_sub_rax_rcx(c);
        tj_emit_overflow_check(c);
        tj_emit_safe_range_check(c);
        break;
    case '*':
        tj_imul_rax_rcx(c);
        tj_emit_overflow_check(c);
        tj_emit_safe_range_check(c);
        break;
    case '/':
        tj_emit_div_guard(c);
        tj_cqo(c);
        tj_idiv_rcx(c);
        /* JS division has double semantics: a non-zero remainder would be a
         * fraction, so only exact integer divisions stay on the fast path. */
        tj_test_rdx_rdx(c);
        tj_emit_jcc_label(c, 0x85, c->ldeopt); /* jnz deopt */
        break;
    case '%':
        tj_emit_div_guard(c);
        tj_cqo(c);
        tj_idiv_rcx(c);
        tj_mov_rax_rdx(c);
        break;
    default:
        tj_fail(c, "internal: bad binary operator");
        return;
    }
    tj_push_rax(c);
    c->depth++;
}

static void tj_compare(TJComp *c, unsigned cc)
{
    tj_pop_rcx(c);
    tj_pop_rax(c);
    c->depth -= 2;
    tj_cmp_rax_rcx(c);
    tj_setcc_al(c, cc);
    tj_push_rax(c);
    c->depth++;
}

static void tj_emit_call_self(TJComp *c)
{
    int pad = (c->depth & 1) != 0;
    size_t pos;

    if (pad)
        tj_sub_rsp8(c);
    tj_emit8(&c->code, 0xE8);
    pos = c->code.len;
    tj_emit32(&c->code, 0);
    if (c->nselfcalls >= TJ_MAX_SELFCALLS) {
        tj_fail(c, "too many recursive calls");
        return;
    }
    c->selfcalls[c->nselfcalls++] = pos;
    if (pad)
        tj_add_rsp8(c);
}

/* Pop argument values (pushed left to right) into the ABI registers. */
static void tj_pop_call_args(TJComp *c, int nargs)
{
#ifdef _WIN32
    static const int regs[4] = { TJ_RCX, TJ_RDX, TJ_R8, TJ_R9 };
#else
    static const int regs[6] = { TJ_RDI, TJ_RSI, TJ_RDX, TJ_RCX, TJ_R8, TJ_R9 };
#endif
    int i;
    for (i = nargs - 1; i >= 0; i--)
        tj_pop_reg(c, regs[i]);
    c->depth -= nargs;
}

/* ------------------------------------------------------------------ */
/* Parser / compiler                                                   */
/* ------------------------------------------------------------------ */

static int tj_parse_assign(TJComp *c);
static int tj_stmt(TJComp *c);

/* Parse an expression that is used as a condition: boolean operators are
 * allowed here because the value is tested immediately. */
static int tj_cond_expr(TJComp *c)
{
    int ok;
    c->cond_ctx++;
    ok = tj_parse_assign(c);
    c->cond_ctx--;
    return ok;
}

static int tj_parse_call(TJComp *c)
{
    int nargs = 0;

    if (!tj_accept(c, "("))
        return tj_fail(c, "expected '(' after callee");
    if (!tj_accept(c, ")")) {
        for (;;) {
            int saved = c->cond_ctx;
            c->cond_ctx = 0;
            if (!tj_parse_assign(c)) {
                c->cond_ctx = saved;
                return 0;
            }
            c->cond_ctx = saved;
            nargs++;
            if (tj_accept(c, ","))
                continue;
            break;
        }
        if (!tj_accept(c, ")"))
            return tj_fail(c, "expected ')' after arguments");
    }
    if (nargs != c->nparams)
        return tj_fail(c, "recursive call argument count must match parameters");
    if (nargs > TJ_MAX_PARAMS)
        return tj_fail(c, "too many call arguments");

    tj_pop_call_args(c, nargs);
    tj_emit_call_self(c);
    if (c->failed)
        return 0;
    /* A deopt inside a recursive call must bail out of the whole expression
     * tree instead of turning the sentinel into an integer. */
    tj_mov_rdx_imm64(c, TJ_DEOPT_CONST);
    tj_cmp_rax_rdx(c);
    tj_emit_jcc_label(c, 0x84, c->ldeopt); /* je deopt */
    tj_push_rax(c);
    c->depth++;
    return 1;
}

/* primary: leaves one value on the machine stack. Returns lvalue slot in
 * *lv_slot when the primary is a plain local identifier, else -1. */
static int tj_parse_primary(TJComp *c, int *lv_slot)
{
    int64_t num;
    char name[40];

    *lv_slot = -1;
    tj_ws(c);

    if (tj_number(c, &num)) {
        if (num > TJ_SAFE_INT_MAX)
            return tj_fail(c, "number literal outside the safe integer range");
        tj_mov_rax_imm64(c, num);
        tj_push_rax(c);
        c->depth++;
        return 1;
    }
    if (c->failed)
        return 0;
    if (tj_accept(c, "(")) {
        if (!tj_parse_assign(c))
            return 0;
        if (!tj_accept(c, ")"))
            return tj_fail(c, "expected ')'");
        return 1;
    }
    if (tj_ident(c, name, sizeof(name))) {
        int slot;
        if (strcmp(name, "arguments") == 0) {
            char prop[40];
            if (!tj_accept(c, "."))
                return tj_fail(c, "unsupported use of 'arguments'");
            if (!tj_ident(c, prop, sizeof(prop)) ||
                strcmp(prop, "callee") != 0)
                return tj_fail(c, "unsupported use of 'arguments'");
            return tj_parse_call(c);
        }
        if (tj_tok(c, "(")) {
            if (c->self_name[0] == '\0' || strcmp(name, c->self_name) != 0)
                return tj_fail(c, "calls to other functions are not supported");
            return tj_parse_call(c);
        }
        slot = tj_local_find(c, name);
        if (slot < 0)
            return tj_fail(c, "unknown identifier");
        tj_load_slot(c, slot);
        tj_push_rax(c);
        c->depth++;
        *lv_slot = slot;
        return 1;
    }
    return tj_fail(c, "expected expression");
}

static int tj_parse_postfix(TJComp *c)
{
    int slot;
    if (!tj_parse_primary(c, &slot))
        return 0;
    for (;;) {
        int inc;
        tj_ws(c);
        if (c->p[0] == '+' && c->p[1] == '+')
            inc = 1;
        else if (c->p[0] == '-' && c->p[1] == '-')
            inc = 0;
        else
            break;
        if (slot < 0)
            return tj_fail(c, "++/-- needs an identifier");
        c->p += 2;
        tj_pop_rax(c);
        c->depth--;
        tj_mov_rcx_rax(c); /* old value */
        if (inc)
            tj_add_rax_imm8(c, 1);
        else
            tj_sub_rax_imm8(c, 1);
        tj_emit_overflow_check(c);
        tj_emit_safe_range_check(c);
        tj_store_slot(c, slot);
        tj_mov_rax_rcx(c);
        tj_push_rax(c);
        c->depth++;
    }
    return 1;
}

static int tj_parse_unary(TJComp *c)
{
    char name[40];
    int slot;

    if (tj_accept(c, "++") || tj_accept(c, "--")) {
        int inc = c->p[-1] == '+';
        if (!tj_ident(c, name, sizeof(name)))
            return tj_fail(c, "++/-- needs an identifier");
        slot = tj_local_find(c, name);
        if (slot < 0)
            return tj_fail(c, "unknown identifier");
        tj_load_slot(c, slot);
        if (inc)
            tj_add_rax_imm8(c, 1);
        else
            tj_sub_rax_imm8(c, 1);
        tj_emit_overflow_check(c);
        tj_emit_safe_range_check(c);
        tj_store_slot(c, slot);
        tj_push_rax(c);
        c->depth++;
        return 1;
    }
    if (tj_accept(c, "-")) {
        if (!tj_parse_unary(c))
            return 0;
        tj_pop_rax(c);
        c->depth--;
        tj_neg_rax(c);
        tj_emit_overflow_check(c);
        tj_emit_safe_range_check(c);
        tj_push_rax(c);
        c->depth++;
        return 1;
    }
    if (tj_accept(c, "+"))
        return tj_parse_unary(c);
    if (tj_accept(c, "!")) {
        if (!c->cond_ctx)
            return tj_fail(c, "'!' is only supported in a condition");
        if (!tj_parse_unary(c))
            return 0;
        tj_pop_rax(c);
        c->depth--;
        tj_test_rax_rax(c);
        tj_setcc_al(c, 0x94); /* sete */
        tj_push_rax(c);
        c->depth++;
        return 1;
    }
    return tj_parse_postfix(c);
}

static int tj_parse_mul(TJComp *c)
{
    if (!tj_parse_unary(c))
        return 0;
    for (;;) {
        char op;
        tj_ws(c);
        if (*c->p == '*') {
            op = '*';
            c->p++;
        } else if (*c->p == '/') {
            op = '/';
            c->p++;
        } else if (*c->p == '%') {
            op = '%';
            c->p++;
        } else {
            break;
        }
        if (!tj_parse_unary(c))
            return 0;
        tj_binop(c, op);
        if (c->failed)
            return 0;
    }
    return 1;
}

static int tj_parse_add(TJComp *c)
{
    if (!tj_parse_mul(c))
        return 0;
    for (;;) {
        char op;
        tj_ws(c);
        if (c->p[0] == '+' && c->p[1] == '+') {
            /* leave prefix increment to the next unary position */
            break;
        }
        if (c->p[0] == '-' && c->p[1] == '-')
            break;
        if (*c->p == '+') {
            op = '+';
            c->p++;
        } else if (*c->p == '-') {
            op = '-';
            c->p++;
        } else {
            break;
        }
        if (!tj_parse_mul(c))
            return 0;
        tj_binop(c, op);
        if (c->failed)
            return 0;
    }
    return 1;
}

static int tj_parse_rel(TJComp *c)
{
    if (!tj_parse_add(c))
        return 0;
    for (;;) {
        unsigned cc;
        tj_ws(c);
        if (tj_accept(c, "<="))
            cc = 0x9E; /* setle */
        else if (tj_accept(c, ">="))
            cc = 0x9D; /* setge */
        else if (tj_accept(c, "<"))
            cc = 0x9C; /* setl */
        else if (tj_accept(c, ">"))
            cc = 0x9F; /* setg */
        else
            break;
        if (!c->cond_ctx)
            return tj_fail(c, "comparisons are only supported in a condition");
        if (!tj_parse_add(c))
            return 0;
        tj_compare(c, cc);
    }
    return 1;
}

static int tj_parse_eq(TJComp *c)
{
    if (!tj_parse_rel(c))
        return 0;
    for (;;) {
        unsigned cc;
        tj_ws(c);
        if (tj_accept(c, "===") || tj_accept(c, "=="))
            cc = 0x94; /* sete */
        else if (tj_accept(c, "!==") || tj_accept(c, "!="))
            cc = 0x95; /* setne */
        else
            break;
        if (!c->cond_ctx)
            return tj_fail(c, "comparisons are only supported in a condition");
        if (!tj_parse_rel(c))
            return 0;
        tj_compare(c, cc);
    }
    return 1;
}

static int tj_parse_and(TJComp *c)
{
    if (!tj_parse_eq(c))
        return 0;
    while (tj_tok(c, "&&")) {
        int lfalse, lend;
        if (!c->cond_ctx)
            return tj_fail(c, "'&&' is only supported in a condition");
        tj_accept(c, "&&");
        /* stack: lhs */
        tj_pop_rax(c);
        c->depth--;
        tj_test_rax_rax(c);
        lfalse = tj_label_new(c);
        lend = tj_label_new(c);
        if (lfalse < 0 || lend < 0)
            return 0;
        tj_emit_jcc_label(c, 0x84, lfalse);
        if (!tj_parse_eq(c))
            return 0;
        tj_pop_rax(c);
        c->depth--;
        tj_emit_jmp_label(c, lend);
        tj_label_define(c, lfalse);
        tj_mov_rax_imm64(c, 0);
        tj_label_define(c, lend);
        tj_push_rax(c);
        c->depth++;
    }
    return 1;
}

static int tj_parse_or(TJComp *c)
{
    if (!tj_parse_and(c))
        return 0;
    while (tj_tok(c, "||")) {
        int ltrue, lend;
        if (!c->cond_ctx)
            return tj_fail(c, "'||' is only supported in a condition");
        tj_accept(c, "||");
        tj_pop_rax(c);
        c->depth--;
        tj_test_rax_rax(c);
        ltrue = tj_label_new(c);
        lend = tj_label_new(c);
        if (ltrue < 0 || lend < 0)
            return 0;
        tj_emit_jcc_label(c, 0x85, ltrue);
        if (!tj_parse_and(c))
            return 0;
        tj_pop_rax(c);
        c->depth--;
        tj_emit_jmp_label(c, lend);
        tj_label_define(c, ltrue);
        /* rax already holds the non-zero lhs */
        tj_label_define(c, lend);
        tj_push_rax(c);
        c->depth++;
    }
    return 1;
}

/* Condition of ?: has to stop at the logical-or level so the '?' itself is
 * not consumed by an assignment/ternary recursion. */
static int tj_cond_or(TJComp *c)
{
    int ok;
    c->cond_ctx++;
    ok = tj_parse_or(c);
    c->cond_ctx--;
    return ok;
}

/* True when a ternary '?' occurs at nesting depth 0 in the expression that
 * starts at c->p. Boolean operators are only legal inside that condition;
 * without this lookahead every value expression would be parsed in condition
 * context and could leak a raw int where JS expects a boolean. */
static int tj_ternary_ahead(TJComp *c)
{
    const char *p = c->p;
    int depth = 0;

    while (*p) {
        if (p[0] == '/' && p[1] == '/') {
            p += 2;
            while (*p && *p != '\n')
                p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/'))
                p++;
            if (*p)
                p += 2;
            continue;
        }
        if (*p == '(') {
            depth++;
        } else if (*p == ')') {
            if (depth == 0)
                break;
            depth--;
        } else if (depth == 0 &&
                   (*p == ';' || *p == ',' || *p == '}' || *p == ':')) {
            break;
        } else if (depth == 0 && *p == '?') {
            return 1;
        }
        p++;
    }
    return 0;
}

static int tj_parse_ternary(TJComp *c)
{
    if (tj_ternary_ahead(c)) {
        int base, lfalse, lend;

        if (!tj_cond_or(c))
            return 0;
        if (!tj_accept(c, "?"))
            return tj_fail(c, "expected '?' in conditional expression");
        base = c->depth - 1; /* condition leaves one value */

        tj_pop_rax(c);
        c->depth = base;
        tj_test_rax_rax(c);
        lfalse = tj_label_new(c);
        lend = tj_label_new(c);
        if (lfalse < 0 || lend < 0)
            return 0;
        tj_emit_jcc_label(c, 0x84, lfalse);

        if (!tj_parse_assign(c))
            return 0;
        if (c->depth != base + 1)
            return tj_fail(c, "inconsistent ternary branch");
        tj_pop_rax(c);
        c->depth = base;
        tj_emit_jmp_label(c, lend);

        if (!tj_accept(c, ":"))
            return tj_fail(c, "expected ':' in conditional expression");
        tj_label_define(c, lfalse);
        if (!tj_parse_assign(c))
            return 0;
        if (c->depth != base + 1)
            return tj_fail(c, "inconsistent ternary branch");
        tj_pop_rax(c);
        c->depth = base;

        tj_label_define(c, lend);
        tj_push_rax(c);
        c->depth++;
        return 1;
    }
    return tj_parse_or(c);
}

/* Match an assignment operator. Returns 1 and stores the op char or '=' for
 * plain assignment. Never consumes '==' / '==='. */
static int tj_assign_op(TJComp *c, char *out)
{
    tj_ws(c);
    if (c->p[0] == '+' && c->p[1] == '=') { c->p += 2; *out = '+'; return 1; }
    if (c->p[0] == '-' && c->p[1] == '=') { c->p += 2; *out = '-'; return 1; }
    if (c->p[0] == '*' && c->p[1] == '=') { c->p += 2; *out = '*'; return 1; }
    if (c->p[0] == '/' && c->p[1] == '=') { c->p += 2; *out = '/'; return 1; }
    if (c->p[0] == '%' && c->p[1] == '=') { c->p += 2; *out = '%'; return 1; }
    if (c->p[0] == '=' && c->p[1] != '=') { c->p += 1; *out = '='; return 1; }
    return 0;
}

static int tj_parse_assign(TJComp *c)
{
    const char *save = c->p;
    char name[40];
    char op;

    tj_ws(c);
    if (tj_ident(c, name, sizeof(name))) {
        int slot = tj_local_find(c, name);
        if (slot >= 0 && tj_assign_op(c, &op)) {
            if (op == '=') {
                int saved = c->cond_ctx;
                c->cond_ctx = 0;
                if (!tj_parse_assign(c)) {
                    c->cond_ctx = saved;
                    return 0;
                }
                c->cond_ctx = saved;
                if (c->depth < 1)
                    return tj_fail(c, "internal stack underflow");
                tj_pop_rax(c);
                c->depth--;
                tj_store_slot(c, slot);
                tj_push_rax(c);
                c->depth++;
                return 1;
            }
            tj_load_slot(c, slot);
            tj_push_rax(c);
            c->depth++;
            {
                int saved = c->cond_ctx;
                c->cond_ctx = 0;
                if (!tj_parse_assign(c)) {
                    c->cond_ctx = saved;
                    return 0;
                }
                c->cond_ctx = saved;
            }
            tj_binop(c, op);
            if (c->failed)
                return 0;
            tj_pop_rax(c);
            c->depth--;
            tj_store_slot(c, slot);
            tj_push_rax(c);
            c->depth++;
            return 1;
        }
    }
    c->p = save;
    return tj_parse_ternary(c);
}

static int tj_expr_discard(TJComp *c)
{
    if (!tj_parse_assign(c))
        return 0;
    if (c->depth < 1)
        return tj_fail(c, "internal stack underflow");
    tj_pop_rax(c);
    c->depth--;
    return 1;
}

static int tj_var_decl(TJComp *c, int need_semi)
{
    if (!tj_accept(c, "var"))
        return tj_fail(c, "expected 'var'");
    do {
        char name[40];
        int slot;
        if (!tj_ident(c, name, sizeof(name)))
            return tj_fail(c, "expected variable name");
        if (!tj_accept(c, "="))
            return tj_fail(c, "variable declaration needs an initializer");
        if (!tj_parse_assign(c))
            return 0;
        if (c->depth < 1)
            return tj_fail(c, "internal stack underflow");
        tj_pop_rax(c);
        c->depth--;
        slot = tj_local_add(c, name);
        if (slot < 0)
            return 0;
        tj_store_slot(c, slot);
    } while (tj_accept(c, ","));
    if (need_semi && !tj_accept(c, ";"))
        return tj_fail(c, "expected ';' after var declaration");
    return 1;
}

static int tj_stmt(TJComp *c)
{
    int base = c->depth;

    tj_ws(c);
    if (tj_accept(c, ";"))
        return 1;
    if (tj_accept(c, "{")) {
        while (!tj_accept(c, "}")) {
            if (!tj_stmt(c))
                return 0;
        }
        return 1;
    }
    if (tj_tok(c, "var"))
        return tj_var_decl(c, 1);
    if (tj_accept(c, "return")) {
        if (!tj_parse_assign(c))
            return 0;
        if (c->depth != base + 1)
            return tj_fail(c, "inconsistent return expression");
        tj_pop_rax(c);
        c->depth = base;
        tj_emit_jmp_label(c, c->lret);
        return 1;
    }
    if (tj_accept(c, "if")) {
        int lelse, lend;
        if (!tj_accept(c, "("))
            return tj_fail(c, "expected '(' after if");
        if (!tj_cond_expr(c))
            return 0;
        if (!tj_accept(c, ")"))
            return tj_fail(c, "expected ')' after if condition");
        if (c->depth != base + 1)
            return tj_fail(c, "inconsistent if condition");
        tj_pop_rax(c);
        c->depth = base;
        tj_test_rax_rax(c);
        lelse = tj_label_new(c);
        lend = tj_label_new(c);
        if (lelse < 0 || lend < 0)
            return 0;
        tj_emit_jcc_label(c, 0x84, lelse);
        if (!tj_stmt(c))
            return 0;
        if (tj_tok(c, "else")) {
            tj_emit_jmp_label(c, lend);
            tj_label_define(c, lelse);
            c->p += 4;
            if (!tj_stmt(c))
                return 0;
            tj_label_define(c, lend);
        } else {
            tj_label_define(c, lelse);
        }
        return 1;
    }
    if (tj_accept(c, "while")) {
        int lstart, lend;
        if (!tj_accept(c, "("))
            return tj_fail(c, "expected '(' after while");
        lstart = tj_label_new(c);
        lend = tj_label_new(c);
        if (lstart < 0 || lend < 0)
            return 0;
        tj_label_define(c, lstart);
        if (!tj_cond_expr(c))
            return 0;
        if (!tj_accept(c, ")"))
            return tj_fail(c, "expected ')' after while condition");
        if (c->depth != base + 1)
            return tj_fail(c, "inconsistent while condition");
        tj_pop_rax(c);
        c->depth = base;
        tj_test_rax_rax(c);
        tj_emit_jcc_label(c, 0x84, lend);
        if (!tj_stmt(c))
            return 0;
        tj_emit_jmp_label(c, lstart);
        tj_label_define(c, lend);
        return 1;
    }
    if (tj_accept(c, "for")) {
        int lstart, lend;
        const char *after_update = NULL;
        char *update_src = NULL;
        size_t update_len = 0;

        if (!tj_accept(c, "("))
            return tj_fail(c, "expected '(' after for");
        if (tj_accept(c, ";")) {
            /* empty init */
        } else if (tj_tok(c, "var")) {
            if (!tj_var_decl(c, 0))
                return 0;
            if (!tj_accept(c, ";"))
                return tj_fail(c, "expected ';' after for init");
        } else {
            if (!tj_expr_discard(c))
                return 0;
            if (!tj_accept(c, ";"))
                return tj_fail(c, "expected ';' after for init");
        }
        lstart = tj_label_new(c);
        lend = tj_label_new(c);
        if (lstart < 0 || lend < 0)
            return 0;
        tj_label_define(c, lstart);
        if (!tj_accept(c, ";")) {
            if (!tj_cond_expr(c))
                return 0;
            if (c->depth != base + 1)
                return tj_fail(c, "inconsistent for condition");
            tj_pop_rax(c);
            c->depth = base;
            tj_test_rax_rax(c);
            tj_emit_jcc_label(c, 0x84, lend);
            if (!tj_accept(c, ";"))
                return tj_fail(c, "expected ';' after for condition");
        }
        if (!tj_accept(c, ")")) {
            /* The update runs after the body, but its syntax comes first.
             * Capture the text now and compile it after tj_stmt(). */
            const char *start = c->p;
            const char *q = start;
            int depth = 0;
            while (*q) {
                if (*q == '(') {
                    depth++;
                } else if (*q == ')') {
                    if (depth == 0)
                        break;
                    depth--;
                } else if (*q == '"' || *q == '\'' || *q == '{' ||
                           *q == '}' || *q == ';') {
                    return tj_fail(c, "unsupported character in for update");
                }
                q++;
            }
            if (*q != ')' || depth != 0)
                return tj_fail(c, "expected ')' after for update");
            update_len = (size_t)(q - start);
            update_src = (char *)malloc(update_len + 1);
            if (update_src == NULL)
                return tj_fail(c, "out of memory");
            memcpy(update_src, start, update_len);
            update_src[update_len] = '\0';
            after_update = q + 1;
            c->p = after_update;
        }
        if (!tj_stmt(c)) {
            free(update_src);
            return 0;
        }
        if (update_src != NULL) {
            const char *resume = c->p;
            c->p = update_src;
            if (!tj_expr_discard(c)) {
                free(update_src);
                return 0;
            }
            c->p = resume;
            free(update_src);
        }
        tj_emit_jmp_label(c, lstart);
        tj_label_define(c, lend);
        return 1;
    }
    return tj_expr_discard(c);
}

/* ------------------------------------------------------------------ */
/* Executable memory                                                   */
/* ------------------------------------------------------------------ */

static void *tj_exec_alloc(size_t n)
{
#if defined(_WIN32)
    return VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE,
                        PAGE_EXECUTE_READWRITE);
#elif defined(__unix__) || defined(__APPLE__)
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
#else
    (void)n;
    return NULL;
#endif
}

static int tj_exec_protect(void *p, size_t n)
{
#if defined(_WIN32)
    DWORD old;
    if (VirtualProtect(p, n, PAGE_EXECUTE_READ, &old))
        return 1;
    return 0; /* RWX mapping still works */
#elif defined(__unix__) || defined(__APPLE__)
    return mprotect(p, n, PROT_READ | PROT_EXEC) == 0;
#else
    (void)p;
    (void)n;
    return 0;
#endif
}

static void tj_exec_free(void *p, size_t n)
{
#if defined(_WIN32)
    (void)n;
    if (p != NULL)
        VirtualFree(p, 0, MEM_RELEASE);
#elif defined(__unix__) || defined(__APPLE__)
    if (p != NULL)
        munmap(p, n);
#else
    (void)p;
    (void)n;
#endif
}

/* ------------------------------------------------------------------ */
/* Compilation                                                         */
/* ------------------------------------------------------------------ */

static size_t tj_align16(size_t n)
{
    return (n + 15) & ~(size_t)15;
}

static void tj_emit_prologue(TJComp *c)
{
    /* push rbp; mov rbp, rsp; sub rsp, <frame> */
    tj_emit8(&c->code, 0x55);
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x89);
    tj_emit8(&c->code, 0xE5);
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x81);
    tj_emit8(&c->code, 0xEC);
    c->frame_patch = c->code.len;
    tj_emit32(&c->code, 0);
}

static int tj_store_parameters(TJComp *c)
{
    int i;
#ifdef _WIN32
    static const int regs[TJ_MAX_PARAMS] = { TJ_RCX, TJ_RDX, TJ_R8, TJ_R9 };
#else
    static const int regs[TJ_MAX_PARAMS] = { TJ_RDI, TJ_RSI, TJ_RDX, TJ_RCX };
#endif
    for (i = 0; i < c->nparams; i++)
        tj_store_param_reg(c, i, regs[i]);
    return 1;
}

static int tj_parse_function_header(TJComp *c)
{
    int wrapped = 0;
    char params[4][40];
    int np = 0;

    tj_ws(c);
    if (tj_accept(c, "("))
        wrapped = 1;
    if (!tj_accept(c, "function"))
        return tj_fail(c, "source is not a function expression");

    tj_ws(c);
    if (tj_isid0(*c->p)) {
        if (!tj_ident(c, c->self_name, sizeof(c->self_name)))
            return 0;
    }
    if (!tj_accept(c, "("))
        return tj_fail(c, "expected '(' before parameters");
    if (!tj_accept(c, ")")) {
        for (;;) {
            if (np >= TJ_MAX_PARAMS)
                return tj_fail(c, "more than 4 parameters are not supported");
            if (!tj_ident(c, params[np], sizeof(params[np])))
                return tj_fail(c, "expected parameter name");
            np++;
            if (tj_accept(c, ","))
                continue;
            break;
        }
        if (!tj_accept(c, ")"))
            return tj_fail(c, "expected ')' after parameters");
    }
    c->nparams = np;

    {
        int i;
        for (i = 0; i < np; i++) {
            if (tj_local_add(c, params[i]) < 0)
                return 0;
        }
    }
    if (!tj_accept(c, "{"))
        return tj_fail(c, "expected '{' before function body");

    tj_emit_prologue(c);
    tj_store_parameters(c);

    while (!tj_accept(c, "}")) {
        if (!tj_stmt(c))
            return 0;
    }
    if (wrapped && !tj_accept(c, ")"))
        return tj_fail(c, "expected ')' after function expression");
    tj_ws(c);
    if (tj_accept(c, ";"))
        tj_ws(c);
    if (*c->p != '\0')
        return tj_fail(c, "trailing input after function");
    return 1;
}

/* Final layout: body was emitted after the prologue. */
static int tj_finalize(TJComp *c)
{
    int i;

    if (c->failed)
        return 0;

    /* All deopt jumps land here and leave the collision-free sentinel in
     * rax. Fall-through (JS returns undefined) takes the same path. */
    tj_label_define(c, c->ldeopt);
    tj_mov_rax_imm64(c, TJ_DEOPT_CONST);

    /* epilogue */
    tj_label_define(c, c->lret);
    tj_emit8(&c->code, 0x48);
    tj_emit8(&c->code, 0x89);
    tj_emit8(&c->code, 0xEC); /* mov rsp, rbp */
    tj_emit8(&c->code, 0x5D); /* pop rbp */
    tj_emit8(&c->code, 0xC3); /* ret */

    if (c->code.oom)
        return tj_fail(c, "out of memory emitting code");

    /* Patch the frame size. */
    c->frame_size = (int)tj_align16((size_t)c->nlocals * 8);
    tj_patch32(&c->code, c->frame_patch, c->frame_size);

    /* Resolve all forward jumps. */
    for (i = 0; i < c->nfix; i++) {
        if (c->fixes[i].label >= 0)
            return tj_fail(c, "unresolved jump label");
    }
    /* Resolve recursive self-calls to offset 0. */
    for (i = 0; i < c->nselfcalls; i++) {
        int32_t rel = (int32_t)(0 - ((int64_t)c->selfcalls[i] + 4));
        tj_patch32(&c->code, c->selfcalls[i], rel);
    }
    return 1;
}

static void tj_emit_trampoline(TJComp *c, unsigned char *dst,
                               MBJSTurboProgram *prog)
{
    void *helper = (void *)(uintptr_t)&mbjs_turbo_invoke;
    (void)c;
#if defined(_WIN32)
    /* Windows x64 ABI for the incoming MBJSJitFn call:
     *   rcx = hidden return buffer (MBJSValue is 16 bytes),
     *   rdx = ctx, r8 = &this_val, r9d = argc,
     *   [rsp+0x28] = argv.
     * The helper has the same first four slots plus prog as a sixth stack
     * argument.  Keep rcx/rdx/r8/r9 untouched, shift argv down one stack
     * slot and place prog in the next one. */
    size_t o = 0;
    /* sub rsp, 0x38 (16-byte aligned at the call, room for both slots) */
    dst[o++] = 0x48; dst[o++] = 0x81; dst[o++] = 0xEC;
    dst[o++] = 0x38; dst[o++] = 0x00; dst[o++] = 0x00; dst[o++] = 0x00;
    /* mov rax, [rsp+0x60]   ; original argv */
    dst[o++] = 0x48; dst[o++] = 0x8B; dst[o++] = 0x84; dst[o++] = 0x24;
    dst[o++] = 0x60; dst[o++] = 0x00; dst[o++] = 0x00; dst[o++] = 0x00;
    /* mov [rsp+0x20], rax */
    dst[o++] = 0x48; dst[o++] = 0x89; dst[o++] = 0x44; dst[o++] = 0x24;
    dst[o++] = 0x20;
    /* mov rax, prog */
    dst[o++] = 0x48; dst[o++] = 0xB8;
    memcpy(dst + o, &prog, sizeof(prog)); o += sizeof(prog);
    /* mov [rsp+0x28], rax */
    dst[o++] = 0x48; dst[o++] = 0x89; dst[o++] = 0x44; dst[o++] = 0x24;
    dst[o++] = 0x28;
    /* mov rax, helper; call rax */
    dst[o++] = 0x48; dst[o++] = 0xB8;
    memcpy(dst + o, &helper, sizeof(helper)); o += sizeof(helper);
    dst[o++] = 0xFF; dst[o++] = 0xD0;
    /* add rsp, 0x38; ret */
    dst[o++] = 0x48; dst[o++] = 0x81; dst[o++] = 0xC4;
    dst[o++] = 0x38; dst[o++] = 0x00; dst[o++] = 0x00; dst[o++] = 0x00;
    dst[o++] = 0xC3;
#else
    /* SysV: ctx=rdi, this_val=rsi+rdx (two eightbytes), argc=rcx, argv=r8,
     * so the fifth argument (prog) goes in r9. For the 8-byte NaN-boxing
     * builds the fourth slot shifts and prog belongs in r8. */
    /* sub rsp, 8 (keep rsp 16-byte aligned at the call) */
    dst[0] = 0x48; dst[1] = 0x83; dst[2] = 0xEC; dst[3] = 0x08;
    /* mov r9, prog  (or r8 for 8-byte MBJSValue) */
    dst[4] = 0x49;
    dst[5] = (sizeof(MBJSValue) == 16) ? 0xB9 : 0xB8;
    memcpy(dst + 6, &prog, sizeof(prog));
    /* mov rax, helper */
    dst[14] = 0x48; dst[15] = 0xB8;
    memcpy(dst + 16, &helper, sizeof(helper));
    /* call rax; add rsp,8; ret */
    dst[24] = 0xFF; dst[25] = 0xD0;
    dst[26] = 0x48; dst[27] = 0x83; dst[28] = 0xC4; dst[29] = 0x08;
    dst[30] = 0xC3;
#endif
}

MBJSTurboProgram *mbjs_turbo_compile(const char *source, const char *name,
                                      char *err, size_t err_size)
{
    TJComp *c;
    MBJSTurboProgram *prog;
    size_t raw_size, tramp_size, total;
    unsigned char *mem;

    if (err != NULL && err_size > 0)
        err[0] = '\0';
    if (!mbjs_turbo_available()) {
        if (err != NULL && err_size > 0)
            snprintf(err, err_size, "turboj: not available on this host");
        return NULL;
    }
    if (source == NULL || source[0] == '\0') {
        if (err != NULL && err_size > 0)
            snprintf(err, err_size, "turboj: empty source");
        return NULL;
    }

    c = (TJComp *)calloc(1, sizeof(*c));
    if (c == NULL) {
        if (err != NULL && err_size > 0)
            snprintf(err, err_size, "turboj: out of memory");
        return NULL;
    }
    c->src = source;
    c->p = source;
    c->depth = 0;
    c->lret = tj_label_new(c);
    c->ldeopt = tj_label_new(c);

    if (c->failed || !tj_parse_function_header(c) || !tj_finalize(c)) {
        if (err != NULL && err_size > 0)
            snprintf(err, err_size, "%s",
                     c->err[0] ? c->err : "turboj: unsupported source");
        free(c->code.p);
        free(c);
        return NULL;
    }

    if (getenv("MBJS_TURBOJ_DUMP") != NULL) {
        FILE *f = fopen(getenv("MBJS_TURBOJ_DUMP"), "wb");
        if (f != NULL) {
            fwrite(c->code.p, 1, c->code.len, f);
            fclose(f);
        }
    }

    raw_size = tj_align16(c->code.len);
    tramp_size = 64;
    total = raw_size + tramp_size;
    mem = (unsigned char *)tj_exec_alloc(total);
    if (mem == NULL) {
        if (err != NULL && err_size > 0)
            snprintf(err, err_size, "turboj: cannot allocate executable memory");
        free(c->code.p);
        free(c);
        return NULL;
    }

    prog = (MBJSTurboProgram *)calloc(1, sizeof(*prog));
    if (prog == NULL) {
        tj_exec_free(mem, total);
        free(c->code.p);
        free(c);
        if (err != NULL && err_size > 0)
            snprintf(err, err_size, "turboj: out of memory");
        return NULL;
    }

    memcpy(mem, c->code.p, c->code.len);
    prog->mem = mem;
    prog->mem_size = total;
    prog->raw = mem;
    prog->entry = mem + raw_size;
    prog->nparams = c->nparams;
    prog->source = strdup(source);
    prog->name = strdup(name != NULL ? name : "turbo");
    if (prog->source == NULL || prog->name == NULL) {
        mbjs_turbo_free(prog);
        free(c->code.p);
        free(c);
        if (err != NULL && err_size > 0)
            snprintf(err, err_size, "turboj: out of memory");
        return NULL;
    }
    tj_emit_trampoline(c, (unsigned char *)prog->entry, prog);

    if (!tj_exec_protect(prog->mem, prog->mem_size)) {
        /* On platforms where the initial mapping is already executable this
         * is harmless; keep the program usable. */
    }

    free(c->code.p);
    free(c);
    return prog;
}

int mbjs_turbo_available(void)
{
#if defined(_WIN32) || defined(__unix__) || defined(__APPLE__)
# if defined(__x86_64__) || defined(_M_X64)
    return 1;
# else
    return 0;
# endif
#else
    return 0;
#endif
}

int mbjs_turbo_nparams(const MBJSTurboProgram *prog)
{
    return prog != NULL ? prog->nparams : 0;
}

void *mbjs_turbo_entry(const MBJSTurboProgram *prog)
{
    return prog != NULL ? prog->entry : NULL;
}

void mbjs_turbo_set_counters(MBJSTurboProgram *prog, unsigned long *calls,
                             unsigned long *deopts,
                             unsigned long *interp_calls)
{
    if (prog == NULL)
        return;
    prog->calls_stat = calls;
    prog->deopt_stat = deopts;
    prog->interp_stat = interp_calls;
}

typedef int64_t (*TJFn0)(void);
typedef int64_t (*TJFn1)(int64_t);
typedef int64_t (*TJFn2)(int64_t, int64_t);
typedef int64_t (*TJFn3)(int64_t, int64_t, int64_t);
typedef int64_t (*TJFn4)(int64_t, int64_t, int64_t, int64_t);

static int64_t tj_run_raw(const MBJSTurboProgram *p, const int64_t *a)
{
    switch (p->nparams) {
    case 0:
        return ((TJFn0)p->raw)();
    case 1:
        return ((TJFn1)p->raw)(a[0]);
    case 2:
        return ((TJFn2)p->raw)(a[0], a[1]);
    case 3:
        return ((TJFn3)p->raw)(a[0], a[1], a[2]);
    case 4:
        return ((TJFn4)p->raw)(a[0], a[1], a[2], a[3]);
    default:
        return TJ_DEOPT_CONST;
    }
}

static MBJSValue tj_interpreter_fallback(MBJSContext *ctx, MBJSValue this_val,
                                         int argc, MBJSValue *argv,
                                         MBJSTurboProgram *prog)
{
    MBJSValue fn, ret;

    if (prog->interp_stat != NULL)
        (*prog->interp_stat)++;

    if (prog->has_cached && prog->cached_ctx != ctx) {
        MBJS_FreeValue(prog->cached_ctx, prog->cached_fn);
        prog->has_cached = 0;
        prog->cached_ctx = NULL;
    }
    if (!prog->has_cached) {
        fn = MBJS_Eval(ctx, prog->source, strlen(prog->source),
                       "<turboj-fallback>", MBJS_EVAL_TYPE_GLOBAL);
        if (MBJS_IsException(fn))
            return fn;
        prog->cached_fn = fn;
        prog->cached_ctx = ctx;
        prog->has_cached = 1;
    }
    ret = MBJS_Call(ctx, prog->cached_fn, this_val, argc, argv);
    return ret;
}

MBJSValue mbjs_turbo_invoke(MBJSContext *ctx, MBJSValue this_val, int argc,
                            MBJSValue *argv, MBJSTurboProgram *prog)
{
    int64_t args[TJ_MAX_PARAMS];
    int64_t r = TJ_DEOPT_CONST;
    int i, bail = 0;

    if (prog == NULL || ctx == NULL)
        return MBJS_UNDEFINED;

    if (prog->calls_stat != NULL)
        (*prog->calls_stat)++;
    prog->local_calls++;

    if (prog->disabled)
        return tj_interpreter_fallback(ctx, this_val, argc, argv, prog);

    if (argc < prog->nparams) {
        bail = 1;
    } else {
        for (i = 0; i < prog->nparams; i++) {
            MBJSValue v = argv[i];
            if (MBJS_VALUE_GET_TAG(v) != MBJS_TAG_INT) {
                bail = 1;
                break;
            }
            args[i] = (int64_t)MBJS_VALUE_GET_INT(v);
        }
    }

    if (!bail) {
        r = tj_run_raw(prog, args);
        if (r != TJ_DEOPT_CONST)
            return MBJS_NewInt64(ctx, r);
    }

    prog->local_deopts++;
    if (prog->deopt_stat != NULL)
        (*prog->deopt_stat)++;
    if (prog->local_deopts > 64)
        prog->disabled = 1;
    return tj_interpreter_fallback(ctx, this_val, argc, argv, prog);
}

void mbjs_turbo_cleanup(MBJSTurboProgram *prog, MBJSContext *ctx)
{
    if (prog == NULL || !prog->has_cached)
        return;
    if (ctx == NULL || ctx == prog->cached_ctx) {
        MBJS_FreeValue(prog->cached_ctx, prog->cached_fn);
        prog->has_cached = 0;
        prog->cached_ctx = NULL;
    }
}

void mbjs_turbo_free(MBJSTurboProgram *prog)
{
    if (prog == NULL)
        return;
    if (prog->has_cached) {
        /* The caller should have called mbjs_turbo_cleanup() before tearing
         * the runtime down; free conservatively here when we still can. */
        MBJS_FreeValue(prog->cached_ctx, prog->cached_fn);
        prog->has_cached = 0;
    }
    if (prog->mem != NULL)
        tj_exec_free(prog->mem, prog->mem_size);
    free(prog->source);
    free(prog->name);
    free(prog);
}
