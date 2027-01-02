/*
 * mb-osr.h - MochiBerry on-stack replacement (OSR) loop tier-up.
 *
 * Included once by the monolith (mbjs.c) and once by the split runtime
 * (mbjs-runtime.c), immediately before MBJS_CallInternal in both. It is
 * not a standalone header: it uses the engine-internal types and helpers
 * that are in scope at that point in either translation unit.
 *
 * How it works
 * ------------
 * The stack interpreter calls mbjs_osr_backedge() whenever a backward
 * branch is taken with an empty operand stack. Backedges are counted per
 * (runtime, bytecode, loop head); once a loop is hot (>= 32 backedges)
 * the loop slice [head, backedge_end) is translated once into a small IR
 * and cached. Translation only accepts a checked subset:
 *
 *   - integer arithmetic/comparison/bitwise on locals, args, closure
 *     var_refs and globals (values held as exact int64, |v| <= 2^53)
 *   - field reads: base[idx].field and local.field (own data
 *     property, int32 value, shape+offset guard per instruction)
 *   - guarded field writes through an object stack (own writable
 *     int32 data property; old payloads logged per iteration so
 *     deopt/poll rollback restores the exact loop-head heap state)
 *   - guarded int element reads/writes on fast arrays (in-bounds
 *     own int32 element; holes, accessors, frozen/sealed-converted
 *     and append writes deopt; writes logged like field writes) and
 *     on integer typed arrays (in-bounds element, exact wrap/clamp
 *     conversion on write, immutable/detached/OOB deopt), with an
 *     optional constant index offset (a[i+1], a[i-1], a[1+i])
 *   - length reads (OP_get_length / .length) on arrays and typed
 *     arrays, shape-guarded against an own "length" shadow; this is
 *     what lets global/arg base loops (i < a.length) tier up at all
 *   - structured branches whose targets stay inside the slice, or exit
 *     it with an empty operand stack
 *
 * Anything else (calls, getters/setters, strings,
 * floats that are not integral, -0 production, overflow past 2^53,
 * TDZ, exotic objects, ...) either rejects the slice at translation
 * time or deoptimizes at run time.
 *
 * OSR entry snapshots every referenced cell (local/arg/var_ref/global)
 * into registers. The executor then runs the loop without touching the
 * frame. Iteration state is transactional: the first write to a cell
 * since the loop head records its old value, so a guard failure
 * mid-iteration rolls back to the exact loop-head state, commits it to
 * the frame, and resumes the stack interpreter at the loop head - the
 * observable state is identical to never having tiered up. On loop
 * exit the dirty cells are committed and execution resumes at the
 * branch target outside the slice. No JS code can run inside the
 * executor (the subset has no calls), so buffered global writes are
 * unobservable; the interrupt handler is polled every 8192 iterations
 * after committing, and a poll exception deopts to the loop head.
 *
 * This is what makes top-level loops (global cells) and array-of-object
 * field loops (read-only shape-guarded field reads) tier up even though
 * whole-call TurboJet / MochiLLI reject the enclosing function.
 *
 * On x86-64 POSIX the translated IR is additionally compiled to
 * native code (same guards, same transactional deopt; field reads
 * inline the shape guard and fall back to the C helper on a miss).
 * Two variants share the state layout: an int-specialized one with
 * no per-op float-flag checks (entered only when every numeric cell
 * is int; the first float-producing result transitions to the
 * general variant at the same ip), and the general one, where fused
 * float accumulates run inline with SSE2 movsd/addsd under the same
 * shape/class/bounds/tag guards. Non-fused float arithmetic,
 * comparisons and branches in the general variant also run inline
 * with SSE2 (fmod through libm, exactly as the helper); only
 * ToInt32 ops (bitwise/not) and exotic reads keep the C helper.
 * Pure numeric callees are emitted into the native loop body behind
 * an identity guard: an int variant for the int subset, and a
 * double variant for callees with float constants, division or
 * float arguments, with the C helper as the exact fallback.
 * Reference/stack-permute loops and other architectures stay on the
 * IR tier. MBJS_OSR=0 disables OSR, MBJS_OSR_NATIVE=0 keeps the IR
 * tier only, MBJS_OSR_TRACE=1 traces entry/exit/deopt.
 * --mochilli=off keeps the pure stack interpreter (no OSR).
 */

#ifndef MB_OSR_H
#define MB_OSR_H

#define MB_OSR_THRESHOLD   16
#define MB_OSR_MAX_INSTR   128
#define MB_OSR_MAX_CELLS   32
#define MB_OSR_MAX_STACK   64
#define MB_OSR_MAX_SLICE   2048
#define MB_OSR_CACHE_SIZE  16
#define MB_OSR_SAFE_MAX    9007199254740992LL /* 2^53 */

enum {
    MB_OSR_OP_PUSH = 1,   /* imm */
    MB_OSR_OP_GET,        /* a = cell */
    MB_OSR_OP_PUT,        /* a = cell, pop */
    MB_OSR_OP_SET,        /* a = cell, peek */
    MB_OSR_OP_INC_CELL,   /* a = cell */
    MB_OSR_OP_DEC_CELL,
    MB_OSR_OP_ADD_CELL,   /* a = cell, pop addend */
    MB_OSR_OP_ADD_CELL_CELL, /* a += b */
    MB_OSR_OP_ADD, MB_OSR_OP_SUB, MB_OSR_OP_MUL, MB_OSR_OP_MOD,
    MB_OSR_OP_NEG, MB_OSR_OP_INC, MB_OSR_OP_DEC,
    MB_OSR_OP_AND, MB_OSR_OP_OR, MB_OSR_OP_XOR,
    MB_OSR_OP_SHL, MB_OSR_OP_SAR, MB_OSR_OP_SHR, MB_OSR_OP_NOT,
    MB_OSR_OP_LNOT,
    MB_OSR_OP_CMP,        /* a = cmp kind, push 0/1 */
    MB_OSR_OP_CMP_IF_FALSE, /* a = cmp kind, target */
    MB_OSR_OP_IF_FALSE, MB_OSR_OP_IF_TRUE, MB_OSR_OP_GOTO,
    MB_OSR_OP_DROP, MB_OSR_OP_DUP, MB_OSR_OP_NOP,
    MB_OSR_OP_ARRAY_FIELD, /* a = base cell, b = index cell, atom */
    MB_OSR_OP_LOC_FIELD,   /* a = object cell, atom */
    /* Compound-assignment references: make_*_ref pushes a reference
     * (obj+atom in the interpreter, a cell here), get_ref_value reads
     * through it, put_ref_value writes through it. This is how
     * `s += i` on a global compiles, so top-level loops need it. */
    MB_OSR_OP_PUSH_REF,    /* a = cell */
    MB_OSR_OP_GET_REF,     /* ref -> ref value */
    MB_OSR_OP_PUT_REF,     /* ref value -> */
    MB_OSR_OP_PERM,        /* a = permute code (insert/perm/rot/nip/dupN/swap) */
    MB_OSR_OP_POST_INC, MB_OSR_OP_POST_DEC, /* a -> a a+-1 */
    /* Peephole fusions (see mb_osr_peephole) */
    MB_OSR_OP_SUB_CELL_CELL,   /* a -= b */
    MB_OSR_OP_ADD_CELL_IMM,    /* a += imm */
    MB_OSR_OP_ADD_FIELD2_CELL, /* c += a[b].atom + a2[b2].atom2 */
    MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE, /* if !(cell[a] cmp cell[b].atom) goto */
    /* Single-read fused accumulates also carry an optional scaled
     * form (s += a[i] / 2, s -= a[i].x * 1.5, s += a[i] % 7) or a
     * plain subtract (s -= a[i]): a2 is the kind (0 plain add,
     * 1 div-add, 2 mul-add, 3 div-sub, 4 mul-sub, 5 mod-add,
     * 6 mod-sub, 7 plain sub) and imm2 the double bits of the
     * constant for kinds 1..6. a2/imm2 are otherwise unused by
     * these three ops. The scale is one IEEE double div/mul/fmod
     * on the guarded read value, then one add/sub into the
     * accumulator, in JS order; NaN/-0/Infinity/div-by-zero and
     * mod-by-zero propagate exactly. A mod with an integral
     * constant and int accumulator/read runs as exact int64
     * remainder (a -0 remainder leaves an int accumulator
     * unchanged, exactly as JS +/- -0 does). */
    MB_OSR_OP_ADD_FIELD_CELL,  /* c += a[b].atom */
    MB_OSR_OP_ADD_LOCFIELD_CELL, /* c += cell[a].atom */
    /* Two-read fused accumulates (ADD_FIELD2_CELL,
     * ADD_LOCFIELD2_CELL, ADD_ELEM2_CELL) carry the combine form
     * in sk: bit0 outer subtract (c -= rhs), bit1 inner subtract
     * (x - y instead of x + y), bits2-3 mode (0 plain, 1 the sum
     * scaled by scale_const[ip][0]: (x +/- y) / k, 2 each read
     * scaled: x <op1> k1 +/- y <op2> k2 from scale_const[ip]),
     * bits4-5 / bits6-7 the
     * per-read scale ops (0 div, 1 mul, 2 mod, 3 identity).
     * Evaluation order is JS: rhs first, then c +/- rhs, never
     * reassociated. sk == 0 is the original plain c += x + y. */
    MB_OSR_OP_ADD_LOCFIELD2_CELL, /* c += cell[a].atom + cell[a2].atom2 */
    MB_OSR_OP_GET_OBJ,     /* a = cell, push object */
    MB_OSR_OP_ARRAY_ELEM,  /* a = base cell, b = index cell, push object */
    MB_OSR_OP_FIELD2_READ, /* obj -> obj int (atom) */
    MB_OSR_OP_FIELD_READ,  /* obj -> int (atom) */
    MB_OSR_OP_FIELD_WRITE, /* obj int -> (atom, guarded, logged) */
    MB_OSR_OP_ARRAY_ELEM_INT, /* a = base cell, b = index cell, push int */
    MB_OSR_OP_ADD_ELEM_CELL,  /* c += a[b] (int element) */
    MB_OSR_OP_PUSH_ELEM_REF,  /* a = base cell, b = index cell, push obj idx */
    MB_OSR_OP_ELEM_READ,      /* obj idx -> int (guarded) */
    MB_OSR_OP_ELEM_WRITE,     /* obj idx int -> (guarded, logged) */
    MB_OSR_OP_ELEM_ADD_IMM,   /* a[b+imm2] += imm (guarded, logged) */
    MB_OSR_OP_ADD_ELEM2_CELL, /* c += a[b+imm] + a2[b2+imm2] */
    MB_OSR_OP_SET_CELL_IMM,   /* a = imm (global reset through ref) */
    MB_OSR_OP_COPY_CELL,      /* a = b */
    MB_OSR_OP_PUSH_F,         /* imm = double bits */
    MB_OSR_OP_DIV,
    MB_OSR_OP_CALL_INLINE,    /* a = argc, b = callee cell, c = inline idx */
    MB_OSR_OP_RETURN,         /* inline callee return (pop result) */
    MB_OSR_OP_PUSH_UNDEF,     /* completion-value undefined (dummy slot:
                               * only DROP/DUP/PERM may consume it, so it
                               * is never observable; it keeps the stack
                               * depth honest inside a nested top-level
                               * loop, whose outer slice would otherwise
                               * reject on OP_undefined) */
    /* Mixed-kind two-read fused accumulate: the two reads have
     * different kinds, or both are plain cells (rk1/rk2:
     * 1 array-field a[b].atom, 2 local-field cell[a].atom,
     * 3 element a[b+imm], 4 plain numeric cell cell[a]; second
     * side a2/b2/atom2/imm2), e.g. s += a[i].x + o.y,
     * s += a[i].x + i or s += i + j. Same sk combine form and JS
     * evaluation order as the same-kind two-read ops; without
     * the fusion the ref/permute ops of a top-level accumulator
     * keep the whole loop on the IR tier. A kind-4 read is the
     * cell's current numeric value (object/undefined cells
     * deopt; entry guard rejects object cells for native). */
    MB_OSR_OP_ADD_MIX2_CELL,
    /* Three-read fused accumulate: c +/- ((x +/- y) +/- z) in
     * exact JS order, never reassociated. Reads 1/2 ride in the
     * instr like ADD_MIX2_CELL; read 3 + its scale op live in
     * the entry side table (MBOSRMix3, IR stride unchanged),
     * scale constants in scale_const[ip][0..2]. sk: bit0 outer
     * subtract, bit1 x-y, bit2 (..)-z, bit3 each-scaled,
     * bits4-5 / bits6-7 scale ops for x/y (0 div, 1 mul,
     * 2 mod, 3 identity); z's scale op is side-table op3. */
    MB_OSR_OP_ADD_MIX3_CELL,
    /* Element compound assign with a guarded-read rhs:
     * a[b+imm2] +/- rhs, rhs kind rk2 (1 array-field a2[b2+imm].atom2,
     * 2 local-field cell[a2].atom2, 3 element a2[b2+imm],
     * 4 plain numeric cell cell[a2]), optionally scaled by
     * scale_const[ip][0]. sk: bit0 subtract, bit1 scaled,
     * bits2-3 scale op (0 div, 1 mul, 2 mod). JS order: old
     * element read, rhs read, add/sub, write; every guard runs
     * before the logged write, so a getter/shape miss deopts
     * with nothing mutated. Without the fusion the ref/dup2
     * permute keeps the whole loop on the IR tier. */
    MB_OSR_OP_ELEM_OP_READ
};

/* Third read of an ADD_MIX3_CELL (side table per ip). */
typedef struct MBOSRMix3 {
    int32_t a3;         /* base/object/cell of read 3 */
    int32_t b3;         /* index cell (kinds 1/3), else 0 */
    uint32_t atom3;
    int64_t imm3;       /* index offset (kinds 1/3), else 0 */
    uint8_t rk3;        /* read kind 1..4 */
    uint8_t op3;        /* scale op for read 3 */
} MBOSRMix3;

enum {
    MB_OSR_CELL_LOC = 0,
    MB_OSR_CELL_ARG,
    MB_OSR_CELL_VARREF,
    MB_OSR_CELL_GLOBAL
};

typedef struct MBOSRInstr {
    uint8_t op;
    uint8_t sk;         /* two-read combine form (see opcode comment) */
    uint8_t rk1, rk2;   /* ADD_MIX2/3_CELL read kinds (padding bytes:
                         * IR stride unchanged) */
    int32_t a;
    int32_t b;
    int32_t c;
    int32_t a2;
    int32_t b2;
    uint32_t atom;
    uint32_t atom2;
    int64_t imm;        /* constant index offset for element ops */
    int64_t imm2;       /* second index offset (field2/elem2/add-imm) */
    int32_t t;          /* assignment-value temp cell, or -1 */
    int32_t target;     /* IR index, or -1 when target_exit is set */
    int32_t target_exit; /* bytecode offset to resume, or -1 */
} MBOSRInstr;

typedef struct MBOSRCellDef {
    uint8_t kind;
    uint8_t written;
    uint8_t undef_put;  /* cell receives the completion undefined
                         * (PUT of a type-4 slot); it may snapshot /
                         * commit as undefined and is never read in
                         * the slice (checked at translation) */
    int32_t idx;        /* loc/arg/var_ref index */
    uint32_t atom;      /* global atom */
} MBOSRCellDef;

#define MB_OSR_MAX_INLINES 4
#define MB_OSR_INLINE_MAX_IR 64
#define MB_OSR_INLINE_MAX_CELLS 16
typedef struct MBOSRInline {
    MBJSObject *obj;            /* guarded callee identity */
    MBJSFunctionBytecode *bc;   /* guarded callee bytecode */
    int state;                  /* 0 empty, 1 ready, 2 rejected */
    int n_ir;
    int n_cells;
    MBOSRInstr ir[MB_OSR_INLINE_MAX_IR];
    MBOSRCellDef cells[MB_OSR_INLINE_MAX_CELLS];
} MBOSRInline;

typedef struct MBOSREntry {
    const uint8_t *bc_buf;
    const void *cpool;
    int bc_len;
    int cpool_count;
    uint32_t hash;
    int head;
    int end;
    int state;          /* 0 empty, 1 ready, 2 rejected */
    int count;          /* backedges seen */
    int deopts;
    int rejects;        /* entry-guard rejections */
    int translated;     /* translation attempted (state 2 = rejected) */
    int n_ir;
    int n_cells;
    /* Static storage: malloc/free are forbidden in the engine TU, and
     * the cache is bounded, so the IR lives in the entry itself. */
    MBOSRInstr ir[MB_OSR_MAX_INSTR];
    int bc_off[MB_OSR_MAX_INSTR]; /* bytecode offset per IR instr */
    MBOSRCellDef cells[MB_OSR_MAX_CELLS];
    MBOSRInline inlines[MB_OSR_MAX_INLINES]; /* call-site callees */
    void *native_code;  /* x86-64 native tier, NULL when IR-only */
    size_t native_size;
    int native_state;   /* 0 unknown, 1 ready, 2 unsupported */
    /* Int-specialized native variant: same IR compiled without the
     * per-op float-flag checks. Entered only when every numeric cell
     * is int at OSR entry; the first float-producing helper result
     * transitions (return code 5) to the general variant at the same
     * ip with state intact, so semantics stay exact. */
    void *native_code_int;
    size_t native_size_int;
    int native_int_state;
    /* Two-read scale constants per ip (side table: keeping them
     * out of MBOSRInstr holds the IR stride down for the
     * executor's dispatch loop). */
    double scale_const[MB_OSR_MAX_INSTR][3];
    MBOSRMix3 mix3[MB_OSR_MAX_INSTR]; /* ADD_MIX3_CELL third reads */
} MBOSREntry;

/* Per-runtime cache (rt->osr_cache): entries hold translated IR with
 * runtime-specific atoms, and runtimes may run on different threads,
 * so nothing here is shared between runtimes. */
typedef struct MBOSRCtx {
    MBOSREntry entries[MB_OSR_CACHE_SIZE];
    MBOSREntry *last;
    const void *last_bc;
    const uint8_t *last_bc_buf;
    int last_bc_len;
    int last_head;
    int next_slot;
} MBOSRCtx;

static int mb_osr_enabled(void)
{
    static int enabled = -1;
    if (enabled < 0) {
        const char *s = getenv("MBJS_OSR");
        enabled = (s && s[0] == '0') ? 0 : 1;
    }
    return enabled;
}

static int mb_osr_trace(void)
{
    static int trace = -1;
    if (trace < 0) {
        const char *s = getenv("MBJS_OSR_TRACE");
        trace = (s && *s && *s != '0') ? 1 : 0;
    }
    return trace;
}

static uint32_t mb_osr_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int mb_osr_rd16(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

/* Fingerprint the bytecode plus the numeric constant pool: two functions
 * can share identical bytecode bytes while their push_const values
 * differ, and the translated IR bakes those constants in. */
static uint32_t mb_osr_hash(MBJSFunctionBytecode *b)
{
    uint32_t h = 2166136261u;
    int i;
    for (i = 0; i < b->byte_code_len; i++) {
        h ^= b->byte_code_buf[i];
        h *= 16777619u;
    }
    h ^= (uint32_t)b->cpool_count;
    h *= 16777619u;
    for (i = 0; i < b->cpool_count; i++) {
        MBJSValue v = b->cpool[i];
        int tag = MBJS_VALUE_GET_TAG(v);
        h ^= (uint32_t)tag + 0x9e3779b9u;
        h *= 16777619u;
        if (tag == MBJS_TAG_INT) {
            h ^= (uint32_t)MBJS_VALUE_GET_INT(v);
            h *= 16777619u;
        } else if (MBJS_TAG_IS_FLOAT64(tag)) {
            double d = MBJS_VALUE_GET_FLOAT64(v);
            uint64_t u;
            memcpy(&u, &d, sizeof(u));
            h ^= (uint32_t)u;
            h *= 16777619u;
            h ^= (uint32_t)(u >> 32);
            h *= 16777619u;
        }
    }
    return h;
}

static int mb_osr_cell_id(MBOSRCellDef *cells, int *n_cells,
                          int kind, int idx, uint32_t atom, int written)
{
    int i;
    for (i = 0; i < *n_cells; i++) {
        if (cells[i].kind == kind && cells[i].idx == idx &&
            cells[i].atom == atom) {
            if (written)
                cells[i].written = 1;
            return i;
        }
    }
    if (*n_cells >= MB_OSR_MAX_CELLS)
        return -1;
    i = (*n_cells)++;
    cells[i].kind = (uint8_t)kind;
    cells[i].written = (uint8_t)written;
    cells[i].idx = idx;
    cells[i].atom = atom;
    return i;
}

/* Stack provenance for call inlining: kind 0 numeric, 1 cell GET
 * (cell + IR index recorded), 2 object, 3 ref, 4 atom, 5 unknown.
 * Linear scan only; the executor re-guards callee identity, so a
 * branch merging a different object into the callee slot deopts. */
typedef struct MBOSRProv {
    int n;
    uint8_t kind[MB_OSR_MAX_STACK];
    int8_t cell[MB_OSR_MAX_STACK];
    int16_t ir_idx[MB_OSR_MAX_STACK];
} MBOSRProv;
static void mb_osr_prov_push(MBOSRProv *p, int kind, int cell, int ir_idx)
{
    if (p->n >= MB_OSR_MAX_STACK)
        return;
    p->kind[p->n] = (uint8_t)kind;
    p->cell[p->n] = (int8_t)cell;
    p->ir_idx[p->n] = (int16_t)ir_idx;
    p->n++;
}
static void mb_osr_prov_update(MBOSRProv *p, MBOSRInstr *in, int ir_idx)
{
    int pop = 0, k;
    int push_kind[3] = { 5, 5, 5 };
    int n_push = 0;
    switch (in->op) {
    case MB_OSR_OP_PUSH: case MB_OSR_OP_PUSH_F:
    case MB_OSR_OP_ARRAY_FIELD: case MB_OSR_OP_LOC_FIELD:
    case MB_OSR_OP_ARRAY_ELEM_INT:
        push_kind[n_push++] = 0; break;
    case MB_OSR_OP_GET:
        push_kind[n_push++] = 1; break;
    case MB_OSR_OP_GET_OBJ: case MB_OSR_OP_ARRAY_ELEM:
        push_kind[n_push++] = 2; break;
    case MB_OSR_OP_PUSH_UNDEF:
        push_kind[n_push++] = 5; break;
    case MB_OSR_OP_PUSH_ELEM_REF:
        push_kind[n_push++] = 2; push_kind[n_push++] = 0; break;
    case MB_OSR_OP_PUSH_REF:
        push_kind[n_push++] = 3; push_kind[n_push++] = 4; break;
    case MB_OSR_OP_GET_REF:
        pop = 2; push_kind[n_push++] = 3;
        push_kind[n_push++] = 4; push_kind[n_push++] = 0; break;
    case MB_OSR_OP_FIELD2_READ:
        pop = 1; push_kind[n_push++] = 2; push_kind[n_push++] = 0;
        break;
    case MB_OSR_OP_FIELD_READ:
        pop = 1; push_kind[n_push++] = 0; break;
    case MB_OSR_OP_ELEM_READ:
        pop = 2; push_kind[n_push++] = 0; break;
    case MB_OSR_OP_FIELD_WRITE: pop = 2; break;
    case MB_OSR_OP_ELEM_WRITE: case MB_OSR_OP_PUT_REF: pop = 3; break;
    case MB_OSR_OP_PUT: case MB_OSR_OP_ADD_CELL:
    case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
    case MB_OSR_OP_DROP:
        pop = 1; break;
    case MB_OSR_OP_SET:
        pop = 1; push_kind[n_push++] = 0; break;
    case MB_OSR_OP_DUP:
        if (p->n >= 1) {
            int top = p->n - 1;
            mb_osr_prov_push(p, p->kind[top], p->cell[top],
                             p->ir_idx[top]);
        }
        return;
    case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
    case MB_OSR_OP_MOD: case MB_OSR_OP_DIV:
    case MB_OSR_OP_AND: case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
    case MB_OSR_OP_SHL: case MB_OSR_OP_SAR: case MB_OSR_OP_SHR:
    case MB_OSR_OP_CMP:
        pop = 2; push_kind[n_push++] = 0; break;
    case MB_OSR_OP_CMP_IF_FALSE: pop = 2; break;
    case MB_OSR_OP_NEG: case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
    case MB_OSR_OP_NOT: case MB_OSR_OP_LNOT:
        pop = 1; push_kind[n_push++] = 0; break;
    case MB_OSR_OP_CALL_INLINE:
        pop = in->a + 1; push_kind[n_push++] = 0; break;
    case MB_OSR_OP_POST_INC: case MB_OSR_OP_POST_DEC:
        pop = 1; push_kind[n_push++] = 0; push_kind[n_push++] = 0;
        break;
    case MB_OSR_OP_PERM:
        p->n = 0; /* provenance lost; later calls reject the slice */
        return;
    default:
        break;
    }
    if (pop > p->n) {
        p->n = 0;
        return;
    }
    p->n -= pop;
    for (k = 0; k < n_push; k++)
        mb_osr_prov_push(p, push_kind[k],
                         in->op == MB_OSR_OP_GET ? in->a : -1, ir_idx);
}

/* Translate the slice [head, end). Returns 1 on success. */
static int mb_osr_peephole(MBOSRInstr *ir, int *offsets, int n,
                           double (*scale_const)[3],
                           MBOSRMix3 *mix3);
/* Decode a get_loc/arg/var_ref/global instruction at pc. Returns 1 and
 * fills kind/idx/atom/size when it is one and in bounds. */
static int mb_osr_decode_get(MBJSFunctionBytecode *b, int pc,
                             int *kind, int *idx, uint32_t *atom, int *size)
{
    const uint8_t *bc = b->byte_code_buf;
    int op;
    if (pc < 0 || pc >= b->byte_code_len)
        return 0;
    op = bc[pc];
    *atom = 0;
    switch (op) {
    case OP_get_loc: case OP_get_loc_check:
        *kind = MB_OSR_CELL_LOC; *idx = mb_osr_rd16(bc + pc + 1); *size = 3;
        return *idx < b->var_count;
    case OP_get_loc8:
        *kind = MB_OSR_CELL_LOC; *idx = bc[pc + 1]; *size = 2;
        return *idx < b->var_count;
    case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3:
        *kind = MB_OSR_CELL_LOC; *idx = op - OP_get_loc0; *size = 1;
        return *idx < b->var_count;
    case OP_get_arg:
        *kind = MB_OSR_CELL_ARG; *idx = mb_osr_rd16(bc + pc + 1); *size = 3;
        return *idx < b->arg_count;
    case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3:
        *kind = MB_OSR_CELL_ARG; *idx = op - OP_get_arg0; *size = 1;
        return *idx < b->arg_count;
    case OP_get_var_ref: case OP_get_var_ref_check:
        *kind = MB_OSR_CELL_VARREF; *idx = mb_osr_rd16(bc + pc + 1);
        *size = 3;
        return *idx < b->closure_var_count;
    case OP_get_var_ref0: case OP_get_var_ref1:
    case OP_get_var_ref2: case OP_get_var_ref3:
        *kind = MB_OSR_CELL_VARREF; *idx = op - OP_get_var_ref0; *size = 1;
        return *idx < b->closure_var_count;
    case OP_get_var:
        *kind = MB_OSR_CELL_GLOBAL; *idx = 0;
        *atom = mb_osr_rd32(bc + pc + 1); *size = 5;
        return 1;
    default:
        return 0;
    }
}

/* Decode a constant push (small int forms + integral const pool).
 * Used for the constant index offset in a[i+1] / a[1+i]. Offsets are
 * restricted to int32 range: anything larger is always out of bounds
 * and the slice simply stays with the interpreter. */
static int mb_osr_decode_push_imm(MBJSFunctionBytecode *b, int pc, int end,
                                  int64_t *imm, int *size)
{
    const uint8_t *bc = b->byte_code_buf;
    int op;
    if (pc < 0 || pc >= end)
        return 0;
    op = bc[pc];
    if (op >= OP_push_minus1 && op <= OP_push_7) {
        *imm = op - OP_push_0; *size = 1; return 1;
    }
    switch (op) {
    case OP_push_i8:
        if (pc + 2 > end) return 0;
        *imm = (int8_t)bc[pc + 1]; *size = 2; return 1;
    case OP_push_i16:
        if (pc + 3 > end) return 0;
        *imm = (int16_t)mb_osr_rd16(bc + pc + 1); *size = 3; return 1;
    case OP_push_i32:
        if (pc + 5 > end) return 0;
        *imm = (int32_t)mb_osr_rd32(bc + pc + 1); *size = 5; return 1;
    case OP_push_const: case OP_push_const8: {
        int idx = (op == OP_push_const)
                      ? (int)mb_osr_rd32(bc + pc + 1) : bc[pc + 1];
        MBJSValue v;
        *size = (op == OP_push_const) ? 5 : 2;
        if (pc + *size > end || idx < 0 || idx >= b->cpool_count)
            return 0;
        v = b->cpool[idx];
        if (MBJS_VALUE_GET_TAG(v) == MBJS_TAG_INT) {
            *imm = MBJS_VALUE_GET_INT(v);
            return 1;
        }
        if (MBJS_TAG_IS_FLOAT64(MBJS_VALUE_GET_TAG(v))) {
            double d = MBJS_VALUE_GET_FLOAT64(v);
            if (d != (double)(int64_t)d || d > 2147483647.0 ||
                d < -2147483648.0 || (d == 0 && signbit(d)))
                return 0;
            *imm = (int64_t)d;
            return 1;
        }
        return 0;
    }
    default:
        return 0;
    }
}

/* Decode one subset opcode for lookahead scans (element-write RHS and
 * object-vs-int element use). Returns the opcode, or -1 when the op is
 * outside the scannable subset. Only size/stack effect are reported;
 * translation proper re-decodes everything it consumes. */
static int mb_osr_scan_op(const uint8_t *bc, int pc, int end,
                          int *size, int *pop, int *push)
{
    int op;
    if (pc < 0 || pc >= end)
        return -1;
    op = bc[pc];
    *pop = 0; *push = 0; *size = 1;
    switch (op) {
    case OP_get_loc: case OP_get_loc_check: case OP_get_arg:
    case OP_get_var_ref: case OP_get_var_ref_check:
        *size = 3; *push = 1; break;
    case OP_get_loc8:
        *size = 2; *push = 1; break;
    case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3:
    case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3:
    case OP_get_var_ref0: case OP_get_var_ref1:
    case OP_get_var_ref2: case OP_get_var_ref3:
        *push = 1; break;
    case OP_get_loc0_loc1:
        *push = 2; break;
    case OP_get_var:
        *size = 5; *push = 1; break;
    case OP_push_i32: case OP_push_const:
        *size = 5; *push = 1; break;
    case OP_push_i16:
        *size = 3; *push = 1; break;
    case OP_push_i8: case OP_push_const8:
        *size = 2; *push = 1; break;
    case OP_push_minus1: case OP_push_0: case OP_push_1:
    case OP_push_2: case OP_push_3: case OP_push_4:
    case OP_push_5: case OP_push_6: case OP_push_7:
        *push = 1; break;
    case OP_add: case OP_sub: case OP_mul: case OP_mod:
    case OP_and: case OP_or: case OP_xor:
    case OP_shl: case OP_sar: case OP_shr:
    case OP_lt: case OP_lte: case OP_gt: case OP_gte:
    case OP_eq: case OP_neq: case OP_strict_eq: case OP_strict_neq:
        *pop = 2; *push = 1; break;
    case OP_neg: case OP_inc: case OP_dec: case OP_not: case OP_lnot:
    case OP_get_length: case OP_to_propkey:
        *pop = 1; *push = 1; break;
    case OP_get_array_el:
        *pop = 2; *push = 1; break;
    case OP_get_array_el2: case OP_to_propkey2:
        *pop = 2; *push = 2; break;
    case OP_get_field:
        *size = 5; *pop = 1; *push = 1; break;
    case OP_get_field2:
        *size = 5; *pop = 1; *push = 2; break;
    case OP_put_field:
        *size = 5; *pop = 2; break;
    case OP_put_array_el:
        *pop = 3; break;
    case OP_get_loc_field:
        *size = 7; *push = 1; break;
    case OP_get_loc_array_field:
        *size = 13; *push = 1; break;
    case OP_dup:
        *pop = 1; *push = 2; break;
    case OP_dup1: case OP_insert2:
        *pop = 2; *push = 3; break;
    case OP_dup2:
        *pop = 2; *push = 4; break;
    case OP_dup3:
        *pop = 3; *push = 6; break;
    case OP_swap:
        *pop = 2; *push = 2; break;
    case OP_insert3:
        *pop = 3; *push = 4; break;
    case OP_perm3: case OP_rot3l: case OP_rot3r:
        *pop = 3; *push = 3; break;
    case OP_inc_loc: case OP_dec_loc:
        *size = 2; break;
    case OP_add_loc:
        *size = 2; *pop = 1; break;
    case OP_add_loc_loc:
        *size = 3; break;
    default:
        return -1;
    }
    if (pc + *size > end)
        return -1;
    return op;
}

/* After get base, get idx: does a put_array_el terminate an element
 * assignment a[idx] = <rhs> within a short subset RHS? Depth starts
 * at 2 (obj, idx); the RHS must net exactly one value. */
static int mb_osr_scan_elem_write(const uint8_t *bc, int pc, int end)
{
    int depth = 2, n;
    for (n = 0; n < 32; n++) {
        int size, pop, push, op = mb_osr_scan_op(bc, pc, end,
                                                 &size, &pop, &push);
        if (op < 0)
            return 0;
        if (op == OP_put_array_el)
            return depth == 3;
        if (depth < pop)
            return 0;
        depth += push - pop;
        if (depth < 2 || depth > 16)
            return 0;
        pc += size;
    }
    return 0;
}

/* After get_array_el: is the element used as an object (field access,
 * nested element access, element assignment through it)? Otherwise it
 * is read as an int element and non-int elements deopt. */
static int mb_osr_scan_elem_object(const uint8_t *bc, int pc, int end)
{
    int depth = 1, n;
    for (n = 0; n < 16; n++) {
        int size, pop, push, op = mb_osr_scan_op(bc, pc, end,
                                                 &size, &pop, &push);
        if (op < 0)
            return 0;
        if ((op == OP_get_field || op == OP_get_field2 ||
             op == OP_get_length) && depth == 1)
            return 1;
        if (op == OP_put_field)
            return depth == 2;
        if (op == OP_put_array_el)
            return depth == 3;
        if ((op == OP_get_array_el || op == OP_get_array_el2 ||
             op == OP_to_propkey2) && depth == 2)
            return 1;
        if (depth < pop)
            return 0;
        depth += push - pop;
        if (depth < 1 || depth > 16)
            return 0;
        pc += size;
    }
    return 0;
}

static int mb_osr_reject_pc;
static int mb_osr_reject_op;
static int mb_osr_translate(MBJSFunctionBytecode *b, int head, int end,
                            MBOSRInstr *ir, int *bc_off, int *out_n_ir,
                            MBOSRCellDef *cells, int *out_n_cells,
                            double (*scale_const)[3], MBOSRMix3 *mix3)
{
    const uint8_t *bc = b->byte_code_buf;
    int offsets[MB_OSR_MAX_INSTR];
    int n = 0, n_cells = 0;
    int pc = head;
    int i;
    MBOSRProv prov;
    int n_call_sites = 0;
    memset(&prov, 0, sizeof(prov));

    if (end - head <= 0 || end - head > MB_OSR_MAX_SLICE)
        return 0;

    while (pc < end) {
        int op = bc[pc];
        MBOSRInstr *in;
        int size = 0;
        if (n >= MB_OSR_MAX_INSTR)
            return 0;
        in = &ir[n];
        memset(in, 0, sizeof(*in));
        in->c = -1; /* no assignment-value temp cell unless fused */
        in->t = -1;
        in->target = -1;
        in->target_exit = -1;
        offsets[n] = pc;

#define OSR_CELL(kind_, idx_, atom_, written_)                          \
        do {                                                            \
            int cid_ = mb_osr_cell_id(cells, &n_cells, (kind_), (idx_), \
                                      (atom_), (written_));             \
            if (cid_ < 0)                                               \
                return 0;                                               \
            in->a = cid_;                                               \
        } while (0)

        /* Object-stack patterns: get base, get idx, get_array_el and
         * get obj followed by a field access / single-rhs put_field. */
        {
            int k1, i1, sz1, k2, i2, sz2;
            uint32_t at1, at2;
            /* Element access with an optional constant index offset:
             * get base, get idx [, push k, add/sub | inc | dec] and
             * the reversed get base, push k, get idx, add (a[1+i]).
             * The offset rides in in->imm; every guard then checks
             * idx+imm exactly like a plain index. */
            int term_pc = -1;
            int64_t idx_off = 0;
            if (mb_osr_decode_get(b, pc, &k1, &i1, &at1, &sz1)) {
                int q = pc + sz1;
                if (mb_osr_decode_get(b, q, &k2, &i2, &at2, &sz2)) {
                    int r = q + sz2;
                    int64_t kimm; int ksz;
                    term_pc = r;
                    if (r < end && (bc[r] == OP_inc || bc[r] == OP_dec)) {
                        idx_off = bc[r] == OP_inc ? 1 : -1;
                        term_pc = r + 1;
                    } else if (mb_osr_decode_push_imm(b, r, end,
                                                      &kimm, &ksz) &&
                               r + ksz < end &&
                               (bc[r + ksz] == OP_add ||
                                bc[r + ksz] == OP_sub)) {
                        idx_off = bc[r + ksz] == OP_add ? kimm : -kimm;
                        term_pc = r + ksz + 1;
                    }
                } else {
                    int64_t kimm; int ksz;
                    if (mb_osr_decode_push_imm(b, q, end, &kimm, &ksz) &&
                        mb_osr_decode_get(b, q + ksz, &k2, &i2, &at2,
                                          &sz2) &&
                        q + ksz + sz2 < end &&
                        bc[q + ksz + sz2] == OP_add) {
                        idx_off = kimm;
                        term_pc = q + ksz + sz2 + 1;
                    }
                }
            }
            if (term_pc > 0 && term_pc < end &&
                (bc[term_pc] == OP_get_array_el ||
                 bc[term_pc] == OP_to_propkey2 ||
                 mb_osr_scan_elem_write(bc, term_pc, end))) {
                int base_cell = mb_osr_cell_id(cells, &n_cells, k1, i1,
                                               at1, 0);
                int idx_cell = mb_osr_cell_id(cells, &n_cells, k2, i2,
                                              at2, 0);
                if (base_cell < 0 || idx_cell < 0)
                    return 0;
                in->a = base_cell;
                in->b = idx_cell;
                in->imm = idx_off;
                if (bc[term_pc] == OP_get_array_el) {
                    /* a[i].field / a[i][j] keep the object element;
                     * every other use reads an int element (deopt
                     * when the element is not an own int32). */
                    in->op = mb_osr_scan_elem_object(
                                 bc, term_pc + 1, end)
                                 ? MB_OSR_OP_ARRAY_ELEM
                                 : MB_OSR_OP_ARRAY_ELEM_INT;
                    size = term_pc - pc + 1;
                } else if (bc[term_pc] == OP_to_propkey2) {
                    /* a[i] op= rhs: to_propkey2 on an int index is
                     * the identity; out-of-range/non-array deopts in
                     * the element guard before any observable use. */
                    in->op = MB_OSR_OP_PUSH_ELEM_REF;
                    size = term_pc - pc + 1;
                } else {
                    /* a[i] = rhs: push the (obj, idx) pair, the RHS
                     * translates normally, put_array_el writes. */
                    in->op = MB_OSR_OP_PUSH_ELEM_REF;
                    size = term_pc - pc;
                }
                if (pc + size > end)
                    return 0;
                mb_osr_prov_update(&prov, in, n);
                pc += size;
                n++;
                continue;
            }
            if (mb_osr_decode_get(b, pc, &k1, &i1, &at1, &sz1) &&
                pc + sz1 < end &&
                (bc[pc + sz1] == OP_get_field2 ||
                 bc[pc + sz1] == OP_put_field ||
                 bc[pc + sz1] == OP_get_field ||
                 bc[pc + sz1] == OP_get_length ||
                 (mb_osr_decode_get(b, pc + sz1, &k2, &i2, &at2, &sz2) &&
                  pc + sz1 + sz2 < end &&
                  bc[pc + sz1 + sz2] == OP_put_field) ||
                 ((bc[pc + sz1] >= OP_push_minus1 &&
                   bc[pc + sz1] <= OP_push_7) &&
                  pc + sz1 + 1 < end &&
                  bc[pc + sz1 + 1] == OP_put_field))) {
                int cid = mb_osr_cell_id(cells, &n_cells, k1, i1, at1, 0);
                if (cid < 0)
                    return 0;
                in->op = MB_OSR_OP_GET_OBJ;
                in->a = cid;
                size = sz1;
                mb_osr_prov_update(&prov, in, n);
                pc += size;
                n++;
                continue;
            }
        }
        switch (op) {
        case OP_get_array_el:
            /* Stack form (after dup2 in a[i] op= rhs): obj idx -> int.
             * Object-element uses reach here only when the fused
             * pattern above did not claim them; a non-int element
             * deopts to the interpreter, which stays exact. */
            in->op = MB_OSR_OP_ELEM_READ;
            size = 1;
            break;
        case OP_put_array_el:
            in->op = MB_OSR_OP_ELEM_WRITE;
            size = 1;
            break;
        case OP_get_field2:
            in->op = MB_OSR_OP_FIELD2_READ;
            in->atom = mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_get_field:
            in->op = MB_OSR_OP_FIELD_READ;
            in->atom = mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_get_length:
            /* obj -> int length; the field-read guard resolves the
             * own length property (arrays/objects) or the typed-array
             * element count, and deopts on getters/shadows it cannot
             * prove. This is the form i < a.length takes when the
             * base is a global or an argument. */
            in->op = MB_OSR_OP_FIELD_READ;
            in->atom = MBJS_ATOM_length;
            size = 1;
            break;
        case OP_put_field:
            in->op = MB_OSR_OP_FIELD_WRITE;
            in->atom = mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_push_i32:
            in->op = MB_OSR_OP_PUSH;
            in->imm = (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_push_i16:
            in->op = MB_OSR_OP_PUSH;
            in->imm = (int16_t)mb_osr_rd16(bc + pc + 1);
            size = 3;
            break;
        case OP_push_i8:
            in->op = MB_OSR_OP_PUSH;
            in->imm = (int8_t)bc[pc + 1];
            size = 2;
            break;
        case OP_push_minus1: case OP_push_0: case OP_push_1:
        case OP_push_2: case OP_push_3: case OP_push_4:
        case OP_push_5: case OP_push_6: case OP_push_7:
            in->op = MB_OSR_OP_PUSH;
            in->imm = op - OP_push_0;
            size = 1;
            break;
        case OP_push_const: case OP_push_const8: {
            int idx = (op == OP_push_const)
                          ? (int)mb_osr_rd32(bc + pc + 1)
                          : bc[pc + 1];
            MBJSValue v;
            if (idx < 0 || idx >= b->cpool_count)
                return 0;
            v = b->cpool[idx];
            in->op = MB_OSR_OP_PUSH;
            if (MBJS_VALUE_GET_TAG(v) == MBJS_TAG_INT) {
                in->imm = MBJS_VALUE_GET_INT(v);
            } else if (MBJS_TAG_IS_FLOAT64(MBJS_VALUE_GET_TAG(v))) {
                double d = MBJS_VALUE_GET_FLOAT64(v);
                if (d == (double)(int64_t)d &&
                    d <= (double)MB_OSR_SAFE_MAX &&
                    d >= -(double)MB_OSR_SAFE_MAX &&
                    !(d == 0 && signbit(d))) {
                    in->imm = (int64_t)d;
                } else {
                    in->op = MB_OSR_OP_PUSH_F;
                    memcpy(&in->imm, &d, sizeof(d));
                }
            } else {
                return 0;
            }
            size = (op == OP_push_const) ? 5 : 2;
            break;
        }
        case OP_get_loc: case OP_get_loc_check:
            if (mb_osr_rd16(bc + pc + 1) >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_LOC, mb_osr_rd16(bc + pc + 1), 0, 0);
            size = 3;
            break;
        case OP_put_loc: case OP_put_loc_check:
            if (mb_osr_rd16(bc + pc + 1) >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_PUT;
            OSR_CELL(MB_OSR_CELL_LOC, mb_osr_rd16(bc + pc + 1), 0, 1);
            size = 3;
            break;
        case OP_set_loc:
            if (mb_osr_rd16(bc + pc + 1) >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_SET;
            OSR_CELL(MB_OSR_CELL_LOC, mb_osr_rd16(bc + pc + 1), 0, 1);
            size = 3;
            break;
        case OP_get_loc8:
            if (bc[pc + 1] >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_LOC, bc[pc + 1], 0, 0);
            size = 2;
            break;
        case OP_put_loc8:
            if (bc[pc + 1] >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_PUT;
            OSR_CELL(MB_OSR_CELL_LOC, bc[pc + 1], 0, 1);
            size = 2;
            break;
        case OP_set_loc8:
            if (bc[pc + 1] >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_SET;
            OSR_CELL(MB_OSR_CELL_LOC, bc[pc + 1], 0, 1);
            size = 2;
            break;
        case OP_get_loc0_loc1:
            /* Superinstruction pushing loc0 then loc1 (the `s += i ...`
             * accumulator shape when s/i are locals 0/1): expand to the
             * two GETs it abbreviates. Both carry this pc as their
             * offset, so branch targets land on the first GET and a
             * stack-empty checkpoint resumes at the superinstruction;
             * the second GET never checkpoints (stack depth >= 1).
             * Without this the whole loop slice rejects and float /
             * bitwise accumulator loops stay in the interpreter. */
            if (b->var_count < 2 || n + 1 >= MB_OSR_MAX_INSTR)
                return 0;
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_LOC, 0, 0, 0);
            mb_osr_prov_update(&prov, in, n);
            n++;
            in = &ir[n];
            memset(in, 0, sizeof(*in));
            in->c = -1;
            in->t = -1;
            in->target = -1;
            in->target_exit = -1;
            offsets[n] = pc;
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_LOC, 1, 0, 0);
            mb_osr_prov_update(&prov, in, n);
            pc += 1;
            n++;
            continue;
        case OP_get_loc0: case OP_get_loc1:
        case OP_get_loc2: case OP_get_loc3:
            if (op - OP_get_loc0 >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_LOC, op - OP_get_loc0, 0, 0);
            size = 1;
            break;
        case OP_put_loc0: case OP_put_loc1:
        case OP_put_loc2: case OP_put_loc3:
            if (op - OP_put_loc0 >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_PUT;
            OSR_CELL(MB_OSR_CELL_LOC, op - OP_put_loc0, 0, 1);
            size = 1;
            break;
        case OP_set_loc0: case OP_set_loc1:
        case OP_set_loc2: case OP_set_loc3:
            if (op - OP_set_loc0 >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_SET;
            OSR_CELL(MB_OSR_CELL_LOC, op - OP_set_loc0, 0, 1);
            size = 1;
            break;
        case OP_get_arg:
            if (mb_osr_rd16(bc + pc + 1) >= b->arg_count)
                return 0;
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_ARG, mb_osr_rd16(bc + pc + 1), 0, 0);
            size = 3;
            break;
        case OP_put_arg:
            if (mb_osr_rd16(bc + pc + 1) >= b->arg_count)
                return 0;
            in->op = MB_OSR_OP_PUT;
            OSR_CELL(MB_OSR_CELL_ARG, mb_osr_rd16(bc + pc + 1), 0, 1);
            size = 3;
            break;
        case OP_set_arg:
            if (mb_osr_rd16(bc + pc + 1) >= b->arg_count)
                return 0;
            in->op = MB_OSR_OP_SET;
            OSR_CELL(MB_OSR_CELL_ARG, mb_osr_rd16(bc + pc + 1), 0, 1);
            size = 3;
            break;
        case OP_get_arg0: case OP_get_arg1:
        case OP_get_arg2: case OP_get_arg3:
            if (op - OP_get_arg0 >= b->arg_count)
                return 0;
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_ARG, op - OP_get_arg0, 0, 0);
            size = 1;
            break;
        case OP_put_arg0: case OP_put_arg1:
        case OP_put_arg2: case OP_put_arg3:
            if (op - OP_put_arg0 >= b->arg_count)
                return 0;
            in->op = MB_OSR_OP_PUT;
            OSR_CELL(MB_OSR_CELL_ARG, op - OP_put_arg0, 0, 1);
            size = 1;
            break;
        case OP_set_arg0: case OP_set_arg1:
        case OP_set_arg2: case OP_set_arg3:
            if (op - OP_set_arg0 >= b->arg_count)
                return 0;
            in->op = MB_OSR_OP_SET;
            OSR_CELL(MB_OSR_CELL_ARG, op - OP_set_arg0, 0, 1);
            size = 1;
            break;
        case OP_get_var_ref: case OP_get_var_ref_check:
            if (mb_osr_rd16(bc + pc + 1) >= b->closure_var_count)
                return 0;
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_VARREF, mb_osr_rd16(bc + pc + 1), 0, 0);
            size = 3;
            break;
        case OP_put_var_ref: case OP_put_var_ref_check:
            if (mb_osr_rd16(bc + pc + 1) >= b->closure_var_count)
                return 0;
            in->op = MB_OSR_OP_PUT;
            OSR_CELL(MB_OSR_CELL_VARREF, mb_osr_rd16(bc + pc + 1), 0, 1);
            size = 3;
            break;
        case OP_set_var_ref:
            if (mb_osr_rd16(bc + pc + 1) >= b->closure_var_count)
                return 0;
            in->op = MB_OSR_OP_SET;
            OSR_CELL(MB_OSR_CELL_VARREF, mb_osr_rd16(bc + pc + 1), 0, 1);
            size = 3;
            break;
        case OP_get_var_ref0: case OP_get_var_ref1:
        case OP_get_var_ref2: case OP_get_var_ref3:
            if (op - OP_get_var_ref0 >= b->closure_var_count)
                return 0;
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_VARREF, op - OP_get_var_ref0, 0, 0);
            size = 1;
            break;
        case OP_put_var_ref0: case OP_put_var_ref1:
        case OP_put_var_ref2: case OP_put_var_ref3:
            if (op - OP_put_var_ref0 >= b->closure_var_count)
                return 0;
            in->op = MB_OSR_OP_PUT;
            OSR_CELL(MB_OSR_CELL_VARREF, op - OP_put_var_ref0, 0, 1);
            size = 1;
            break;
        case OP_set_var_ref0: case OP_set_var_ref1:
        case OP_set_var_ref2: case OP_set_var_ref3:
            if (op - OP_set_var_ref0 >= b->closure_var_count)
                return 0;
            in->op = MB_OSR_OP_SET;
            OSR_CELL(MB_OSR_CELL_VARREF, op - OP_set_var_ref0, 0, 1);
            size = 1;
            break;
        case OP_get_var:
            in->op = MB_OSR_OP_GET;
            OSR_CELL(MB_OSR_CELL_GLOBAL, 0, mb_osr_rd32(bc + pc + 1), 0);
            size = 5;
            break;
        case OP_put_var:
            in->op = MB_OSR_OP_PUT;
            OSR_CELL(MB_OSR_CELL_GLOBAL, 0, mb_osr_rd32(bc + pc + 1), 1);
            size = 5;
            break;
        case OP_inc_loc:
            if (bc[pc + 1] >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_INC_CELL;
            OSR_CELL(MB_OSR_CELL_LOC, bc[pc + 1], 0, 1);
            size = 2;
            break;
        case OP_dec_loc:
            if (bc[pc + 1] >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_DEC_CELL;
            OSR_CELL(MB_OSR_CELL_LOC, bc[pc + 1], 0, 1);
            size = 2;
            break;
        case OP_add_loc:
            if (bc[pc + 1] >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_ADD_CELL;
            OSR_CELL(MB_OSR_CELL_LOC, bc[pc + 1], 0, 1);
            size = 2;
            break;
        case OP_add_loc_loc:
            if (bc[pc + 1] >= b->var_count || bc[pc + 2] >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_ADD_CELL_CELL;
            OSR_CELL(MB_OSR_CELL_LOC, bc[pc + 1], 0, 1);
            {
                int cid = mb_osr_cell_id(cells, &n_cells, MB_OSR_CELL_LOC,
                                         bc[pc + 2], 0, 0);
                if (cid < 0)
                    return 0;
                in->b = cid;
            }
            size = 3;
            break;
        case OP_add: in->op = MB_OSR_OP_ADD; size = 1; break;
        case OP_sub: in->op = MB_OSR_OP_SUB; size = 1; break;
        case OP_mul: in->op = MB_OSR_OP_MUL; size = 1; break;
        case OP_mod: in->op = MB_OSR_OP_MOD; size = 1; break;
        case OP_div: in->op = MB_OSR_OP_DIV; size = 1; break;
        case OP_neg: in->op = MB_OSR_OP_NEG; size = 1; break;
        case OP_inc: in->op = MB_OSR_OP_INC; size = 1; break;
        case OP_dec: in->op = MB_OSR_OP_DEC; size = 1; break;
        case OP_and: in->op = MB_OSR_OP_AND; size = 1; break;
        case OP_or:  in->op = MB_OSR_OP_OR;  size = 1; break;
        case OP_xor: in->op = MB_OSR_OP_XOR; size = 1; break;
        case OP_shl: in->op = MB_OSR_OP_SHL; size = 1; break;
        case OP_sar: in->op = MB_OSR_OP_SAR; size = 1; break;
        case OP_shr: in->op = MB_OSR_OP_SHR; size = 1; break;
        case OP_not: in->op = MB_OSR_OP_NOT; size = 1; break;
        case OP_lnot: in->op = MB_OSR_OP_LNOT; size = 1; break;
        case OP_lt:  in->op = MB_OSR_OP_CMP; in->a = 0; size = 1; break;
        case OP_lte: in->op = MB_OSR_OP_CMP; in->a = 1; size = 1; break;
        case OP_gt:  in->op = MB_OSR_OP_CMP; in->a = 2; size = 1; break;
        case OP_gte: in->op = MB_OSR_OP_CMP; in->a = 3; size = 1; break;
        case OP_eq:  in->op = MB_OSR_OP_CMP; in->a = 4; size = 1; break;
        case OP_neq: in->op = MB_OSR_OP_CMP; in->a = 5; size = 1; break;
        case OP_strict_eq:  in->op = MB_OSR_OP_CMP; in->a = 6; size = 1; break;
        case OP_strict_neq: in->op = MB_OSR_OP_CMP; in->a = 7; size = 1; break;
        case OP_drop: in->op = MB_OSR_OP_DROP; size = 1; break;
        case OP_undefined: in->op = MB_OSR_OP_PUSH_UNDEF; size = 1; break;
        case OP_dup:  in->op = MB_OSR_OP_DUP;  size = 1; break;
        case OP_nop:  in->op = MB_OSR_OP_NOP;  size = 1; break;
        case OP_goto:
            in->op = MB_OSR_OP_GOTO;
            in->target_exit = pc + 1 + (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_goto16:
            in->op = MB_OSR_OP_GOTO;
            in->target_exit = pc + 1 + (int16_t)mb_osr_rd16(bc + pc + 1);
            size = 3;
            break;
        case OP_goto8:
            in->op = MB_OSR_OP_GOTO;
            in->target_exit = pc + 1 + (int8_t)bc[pc + 1];
            size = 2;
            break;
        case OP_if_false:
            in->op = MB_OSR_OP_IF_FALSE;
            in->target_exit = pc + 1 + (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_if_true:
            in->op = MB_OSR_OP_IF_TRUE;
            in->target_exit = pc + 1 + (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_if_false8:
            in->op = MB_OSR_OP_IF_FALSE;
            in->target_exit = pc + 1 + (int8_t)bc[pc + 1];
            size = 2;
            break;
        case OP_if_true8:
            in->op = MB_OSR_OP_IF_TRUE;
            in->target_exit = pc + 1 + (int8_t)bc[pc + 1];
            size = 2;
            break;
        case OP_cmp_if_false:
            in->op = MB_OSR_OP_CMP_IF_FALSE;
            in->a = mb_osr_rd16(bc + pc + 5);
            if (in->a > 7)
                return 0;
            in->target_exit = pc + 1 + (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 7;
            break;
        case OP_get_loc_field: {
            int idx = mb_osr_rd16(bc + pc + 5) & 0x7fff;
            if (idx >= b->var_count)
                return 0;
            in->op = MB_OSR_OP_LOC_FIELD;
            in->atom = mb_osr_rd32(bc + pc + 1);
            OSR_CELL(MB_OSR_CELL_LOC, idx, 0, 0);
            size = 7;
            break;
        }
        case OP_get_loc_array_field: {
            int a_op = mb_osr_rd16(bc + pc + 5);
            int i_op = mb_osr_rd16(bc + pc + 7);
            int a_kind = (a_op >> 13) & 3;
            int i_kind = (i_op >> 13) & 3;
            int base_cell, idx_cell;
            if (i_kind == 3)
                return 0; /* global index is never emitted */
            in->op = MB_OSR_OP_ARRAY_FIELD;
            in->atom = mb_osr_rd32(bc + pc + 1);
            if (a_kind == 3) {
                base_cell = mb_osr_cell_id(cells, &n_cells,
                                           MB_OSR_CELL_GLOBAL, 0,
                                           mb_osr_rd32(bc + pc + 9), 0);
            } else {
                int lim = a_kind == 0 ? b->var_count
                          : a_kind == 1 ? b->arg_count
                                        : b->closure_var_count;
                if ((a_op & 0x1fff) >= lim)
                    return 0;
                base_cell = mb_osr_cell_id(cells, &n_cells, a_kind,
                                           a_op & 0x1fff, 0, 0);
            }
            {
                int lim = i_kind == 0 ? b->var_count
                          : i_kind == 1 ? b->arg_count
                                        : b->closure_var_count;
                if ((i_op & 0x1fff) >= lim)
                    return 0;
                idx_cell = mb_osr_cell_id(cells, &n_cells, i_kind,
                                          i_op & 0x1fff, 0, 0);
            }
            if (base_cell < 0 || idx_cell < 0)
                return 0;
            in->a = base_cell;
            in->b = idx_cell;
            size = 13;
            break;
        }
        case OP_make_var_ref:
            in->op = MB_OSR_OP_PUSH_REF;
            OSR_CELL(MB_OSR_CELL_GLOBAL, 0, mb_osr_rd32(bc + pc + 1), 1);
            size = 5;
            break;
        case OP_make_loc_ref:
        case OP_make_arg_ref:
        case OP_make_var_ref_ref: {
            int kind = op == OP_make_loc_ref ? MB_OSR_CELL_LOC
                       : op == OP_make_arg_ref ? MB_OSR_CELL_ARG
                                               : MB_OSR_CELL_VARREF;
            int lim = kind == MB_OSR_CELL_LOC ? b->var_count
                      : kind == MB_OSR_CELL_ARG ? b->arg_count
                                                : b->closure_var_count;
            int idx = mb_osr_rd16(bc + pc + 5);
            if (idx >= lim)
                return 0;
            in->op = MB_OSR_OP_PUSH_REF;
            OSR_CELL(kind, idx, 0, 1);
            size = 7;
            break;
        }
        case OP_insert2: case OP_insert3: case OP_insert4:
        case OP_perm3: case OP_perm4: case OP_perm5:
        case OP_swap: case OP_swap2:
        case OP_rot3l: case OP_rot3r: case OP_rot4l: case OP_rot5l:
        case OP_nip: case OP_nip1:
        case OP_dup1: case OP_dup2: case OP_dup3:
            in->op = MB_OSR_OP_PERM;
            in->a = op;
            size = 1;
            break;
        case OP_post_inc:
            in->op = MB_OSR_OP_POST_INC;
            size = 1;
            break;
        case OP_post_dec:
            in->op = MB_OSR_OP_POST_DEC;
            size = 1;
            break;
        case OP_get_ref_value:
            in->op = MB_OSR_OP_GET_REF;
            size = 1;
            break;
        case OP_put_ref_value:
            in->op = MB_OSR_OP_PUT_REF;
            size = 1;
            break;
        case OP_call: case OP_call0: case OP_call1:
        case OP_call2: case OP_call3: {
            /* Safe call inlining: callee must be a plain cell GET
             * (rewritten to GET_OBJ) with numeric args on top. The
             * callee body is specialized at OSR entry; anything
             * outside the pure numeric subset rejects the entry. */
            int argc = op == OP_call ? mb_osr_rd16(bc + pc + 1)
                                     : op - OP_call0;
            int callee_slot, k;
            if (argc > 8 || n_call_sites >= MB_OSR_MAX_INLINES ||
                prov.n < argc + 1)
                return 0;
            callee_slot = prov.n - argc - 1;
            if (prov.kind[callee_slot] != 1)
                return 0;
            for (k = 0; k < argc; k++)
                /* numeric producer or plain cell GET (add(i, 1));
                 * a GET of an object cell deopts / rejects at entry,
                 * and slot types are validated at every merge */
                if (prov.kind[callee_slot + 1 + k] > 1)
                    return 0;
            ir[prov.ir_idx[callee_slot]].op = MB_OSR_OP_GET_OBJ;
            in->op = MB_OSR_OP_CALL_INLINE;
            in->a = argc;
            in->b = prov.cell[callee_slot];
            in->c = n_call_sites++;
            size = op == OP_call ? 3 : 1;
            break;
        }
        default:
            mb_osr_reject_pc = pc;
            mb_osr_reject_op = op;
            return 0;
        }
#undef OSR_CELL
        if (pc + size > end)
            return 0;
        mb_osr_prov_update(&prov, in, n);
        pc += size;
        n++;
    }
    if (pc != end || n == 0)
        return 0;

    /* Resolve branch targets: inside the slice -> IR index (must land
     * on an instruction boundary); outside -> exit resume offset. */
    for (i = 0; i < n; i++) {
        MBOSRInstr *in = &ir[i];
        int t;
        if (in->op != MB_OSR_OP_GOTO && in->op != MB_OSR_OP_IF_FALSE &&
            in->op != MB_OSR_OP_IF_TRUE && in->op != MB_OSR_OP_CMP_IF_FALSE)
            continue;
        t = in->target_exit;
        if (t < 0 || t > b->byte_code_len)
            return 0;
        if (t >= head && t < end) {
            int j;
            in->target = -1;
            for (j = 0; j < n; j++) {
                if (offsets[j] == t) {
                    in->target = j;
                    break;
                }
            }
            if (in->target < 0)
                return 0;
            in->target_exit = -1;
        }
    }

    n = mb_osr_peephole(ir, offsets, n, scale_const, mix3);

    /* Operand-stack depth + type validation: depth 0 at the head,
     * consistent depth and slot types (0 int, 1 object, 2 ref,
     * 3 atom, 4 undefined dummy) at every merge, never negative,
     * and 0 on every exit/fallthrough (the interpreter resumes with empty stack). */
    {
        int depth[MB_OSR_MAX_INSTR];
        int8_t types[MB_OSR_MAX_INSTR][MB_OSR_MAX_STACK];
        int work[MB_OSR_MAX_INSTR];
        int nw = 0;
        for (i = 0; i < n; i++)
            depth[i] = -1;
        depth[0] = 0;
        work[nw++] = 0;
        while (nw > 0) {
            int idx = work[--nw];
            MBOSRInstr *in = &ir[idx];
            int d = depth[idx];
            int pop = 0, push = 0;
            int succ[2];
            int nsucc = 0;
            int8_t cur[MB_OSR_MAX_STACK];
            int8_t out_t[6];
            int n_out = 0, k;
            memcpy(cur, types[idx], sizeof(cur));
            switch (in->op) {
            case MB_OSR_OP_PUSH: case MB_OSR_OP_PUSH_F: case MB_OSR_OP_GET:
            case MB_OSR_OP_ARRAY_FIELD: case MB_OSR_OP_LOC_FIELD:
            case MB_OSR_OP_ARRAY_ELEM_INT:
                push = 1; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_GET_OBJ: case MB_OSR_OP_ARRAY_ELEM:
                push = 1; out_t[n_out++] = 1;
                break;
            case MB_OSR_OP_PUSH_UNDEF:
                push = 1; out_t[n_out++] = 4;
                break;
            case MB_OSR_OP_PUSH_ELEM_REF:
                push = 2; out_t[n_out++] = 1; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_ELEM_READ:
                if (d < 2 || cur[d - 2] != 1 || cur[d - 1] != 0)
                    return 0;
                pop = 2; push = 1; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_ELEM_WRITE:
                if (d < 3 || cur[d - 3] != 1 || cur[d - 2] != 0 ||
                    cur[d - 1] != 0)
                    return 0;
                pop = 3;
                break;
            case MB_OSR_OP_FIELD2_READ:
                if (d < 1 || cur[d - 1] != 1) return 0;
                pop = 1; push = 2; out_t[n_out++] = 1; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_FIELD_READ:
                if (d < 1 || cur[d - 1] != 1) return 0;
                pop = 1; push = 1; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_FIELD_WRITE:
                if (d < 2 || cur[d - 2] != 1 || cur[d - 1] != 0)
                    return 0;
                pop = 2;
                break;
            case MB_OSR_OP_PUSH_REF:
                push = 2; out_t[n_out++] = 2; out_t[n_out++] = 3;
                break;
            case MB_OSR_OP_GET_REF:
                if (d < 2 || cur[d - 2] != 2 || cur[d - 1] != 3) return 0;
                pop = 2; push = 3;
                out_t[n_out++] = 2; out_t[n_out++] = 3; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_PUT_REF:
                if (d < 3 || cur[d - 3] != 2 || cur[d - 2] != 3 ||
                    cur[d - 1] != 0)
                    return 0;
                pop = 3;
                break;
            case MB_OSR_OP_POST_INC: case MB_OSR_OP_POST_DEC:
                if (d < 1 || cur[d - 1] != 0) return 0;
                pop = 1; push = 2; out_t[n_out++] = 0; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_PERM: {
                int8_t tv[6];
                int base, cnt;
                switch (in->a) {
                case OP_insert2: pop = 2; push = 3; break;
                case OP_insert3: pop = 3; push = 4; break;
                case OP_insert4: pop = 4; push = 5; break;
                case OP_dup1: pop = 2; push = 3; break;
                case OP_dup2: pop = 2; push = 4; break;
                case OP_dup3: pop = 3; push = 6; break;
                case OP_nip: pop = 2; push = 1; break;
                case OP_nip1: pop = 3; push = 2; break;
                case OP_perm3: case OP_rot3l: case OP_rot3r:
                    pop = 3; push = 3; break;
                case OP_perm4: case OP_rot4l: case OP_swap2:
                    pop = 4; push = 4; break;
                case OP_perm5: case OP_rot5l:
                    pop = 5; push = 5; break;
                default: pop = 2; push = 2; break;
                }
                if (d < pop) return 0;
                base = d - pop; cnt = push;
                switch (in->a) {
                case OP_insert2:
                    tv[0]=cur[base+1]; tv[1]=cur[base]; tv[2]=cur[base+1];
                    break;
                case OP_insert3:
                    tv[0]=cur[base+2]; tv[1]=cur[base];
                    tv[2]=cur[base+1]; tv[3]=cur[base+2];
                    break;
                case OP_insert4:
                    tv[0]=cur[base+3]; tv[1]=cur[base]; tv[2]=cur[base+1];
                    tv[3]=cur[base+2]; tv[4]=cur[base+3];
                    break;
                case OP_perm3:
                    tv[0]=cur[base+1]; tv[1]=cur[base]; tv[2]=cur[base+2];
                    break;
                case OP_perm4:
                    tv[0]=cur[base+2]; tv[1]=cur[base];
                    tv[2]=cur[base+1]; tv[3]=cur[base+3];
                    break;
                case OP_perm5:
                    tv[0]=cur[base+3]; tv[1]=cur[base]; tv[2]=cur[base+1];
                    tv[3]=cur[base+2]; tv[4]=cur[base+4];
                    break;
                case OP_swap:
                    tv[0]=cur[base+1]; tv[1]=cur[base];
                    break;
                case OP_swap2:
                    tv[0]=cur[base+2]; tv[1]=cur[base+3];
                    tv[2]=cur[base]; tv[3]=cur[base+1];
                    break;
                case OP_rot3l:
                    tv[0]=cur[base+1]; tv[1]=cur[base+2]; tv[2]=cur[base];
                    break;
                case OP_rot3r:
                    tv[0]=cur[base+2]; tv[1]=cur[base]; tv[2]=cur[base+1];
                    break;
                case OP_rot4l:
                    tv[0]=cur[base+1]; tv[1]=cur[base+2];
                    tv[2]=cur[base+3]; tv[3]=cur[base];
                    break;
                case OP_rot5l:
                    tv[0]=cur[base+1]; tv[1]=cur[base+2]; tv[2]=cur[base+3];
                    tv[3]=cur[base+4]; tv[4]=cur[base];
                    break;
                case OP_nip:
                    tv[0]=cur[base+1];
                    break;
                case OP_nip1:
                    tv[0]=cur[base+1]; tv[1]=cur[base+2];
                    break;
                case OP_dup1:
                    tv[0]=cur[base]; tv[1]=cur[base]; tv[2]=cur[base+1];
                    break;
                case OP_dup2:
                    tv[0]=cur[base]; tv[1]=cur[base+1];
                    tv[2]=cur[base]; tv[3]=cur[base+1];
                    break;
                default:
                    tv[0]=cur[base]; tv[1]=cur[base+1]; tv[2]=cur[base+2];
                    tv[3]=cur[base]; tv[4]=cur[base+1]; tv[5]=cur[base+2];
                    break;
                }
                for (k = 0; k < cnt; k++)
                    out_t[n_out++] = tv[k];
                break;
            }
            case MB_OSR_OP_PUT:
                if (d < 1 || (cur[d - 1] != 0 && cur[d - 1] != 4))
                    return 0;
                if (cur[d - 1] == 4) {
                    /* completion undefined into a cell: mark the
                     * cell and the instr (a2) for the executors;
                     * the read scan below rejects any slice that
                     * reads such a cell back */
                    cells[in->a].undef_put = 1;
                    in->a2 = 1;
                }
                pop = 1;
                break;
            case MB_OSR_OP_ADD_CELL:
            case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
                if (d < 1 || cur[d - 1] != 0) return 0;
                pop = 1;
                break;
            case MB_OSR_OP_DROP:
                pop = 1;
                break;
            case MB_OSR_OP_SET:
                if (d < 1 || cur[d - 1] != 0) return 0;
                pop = 1; push = 1; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_DUP:
                if (d < 1) return 0;
                pop = 1; push = 2;
                out_t[n_out++] = cur[d - 1]; out_t[n_out++] = cur[d - 1];
                break;
            case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
            case MB_OSR_OP_MOD: case MB_OSR_OP_DIV:
            case MB_OSR_OP_AND: case MB_OSR_OP_OR:
            case MB_OSR_OP_XOR: case MB_OSR_OP_SHL: case MB_OSR_OP_SAR:
            case MB_OSR_OP_SHR: case MB_OSR_OP_CMP:
                if (d < 2 || cur[d - 2] != 0 || cur[d - 1] != 0)
                    return 0;
                pop = 2; push = 1; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_CMP_IF_FALSE:
                if (d < 2 || cur[d - 2] != 0 || cur[d - 1] != 0)
                    return 0;
                pop = 2;
                break;
            case MB_OSR_OP_NEG: case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
            case MB_OSR_OP_NOT: case MB_OSR_OP_LNOT:
                if (d < 1 || cur[d - 1] != 0) return 0;
                pop = 1; push = 1; out_t[n_out++] = 0;
                break;
            case MB_OSR_OP_CALL_INLINE: {
                int k;
                if (d < in->a + 1 || cur[d - in->a - 1] != 1)
                    return 0;
                for (k = 0; k < in->a; k++)
                    if (cur[d - in->a + k] != 0)
                        return 0;
                pop = in->a + 1; push = 1; out_t[n_out++] = 0;
                break;
            }
            default:
                break;
            }
            if (d < pop)
                return 0;
            d = d - pop;
            for (k = 0; k < n_out; k++) {
                if (d >= MB_OSR_MAX_STACK)
                    return 0;
                cur[d++] = out_t[k];
            }
            if (in->op == MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE) {
                if (in->target >= 0)
                    succ[nsucc++] = in->target;
                else if (d != 0)
                    return 0;
                if (idx + 1 < n)
                    succ[nsucc++] = idx + 1;
                else if (d != 0)
                    return 0;
            } else if (in->op == MB_OSR_OP_GOTO) {
                if (in->target >= 0)
                    succ[nsucc++] = in->target;
                else if (d != 0)
                    return 0;
            } else if (in->op == MB_OSR_OP_IF_FALSE ||
                       in->op == MB_OSR_OP_IF_TRUE ||
                       in->op == MB_OSR_OP_CMP_IF_FALSE) {
                if (in->target >= 0)
                    succ[nsucc++] = in->target;
                else if (d != 0)
                    return 0;
                if (idx + 1 < n)
                    succ[nsucc++] = idx + 1;
                else if (d != 0)
                    return 0;
            } else {
                if (idx + 1 < n)
                    succ[nsucc++] = idx + 1;
                else if (d != 0)
                    return 0;
            }
            for (i = 0; i < nsucc; i++) {
                int s = succ[i];
                if (depth[s] < 0) {
                    depth[s] = d;
                    memcpy(types[s], cur, sizeof(cur));
                    work[nw++] = s;
                } else if (depth[s] != d ||
                           memcmp(types[s], cur,
                                  sizeof(int8_t) * (size_t)d) != 0) {
                    return 0;
                }
            }
        }
        /* Unreachable instructions are fine (dead code in the slice);
         * they simply never execute. */
    }

    /* A completion-undefined cell must never be read in the slice:
     * its value is undefined between the PUT and the next numeric
     * write, which no numeric/object read may observe. Write-only
     * positions (PUT/SET target, assignment-value temp t/c mirror,
     * SET_CELL_IMM/COPY_CELL target) are fine. */
    for (i = 0; i < n; i++) {
        MBOSRInstr *in = &ir[i];
        int reads[8], nr = 0, k;
        switch (in->op) {
        case MB_OSR_OP_GET: case MB_OSR_OP_INC_CELL:
        case MB_OSR_OP_DEC_CELL: case MB_OSR_OP_ADD_CELL:
        case MB_OSR_OP_LOC_FIELD: case MB_OSR_OP_GET_OBJ:
        case MB_OSR_OP_PUSH_REF: case MB_OSR_OP_CALL_INLINE:
            reads[nr++] = in->op == MB_OSR_OP_CALL_INLINE ? in->b
                                                          : in->a;
            break;
        case MB_OSR_OP_ADD_CELL_CELL: case MB_OSR_OP_SUB_CELL_CELL:
        case MB_OSR_OP_ADD_CELL_IMM:
            reads[nr++] = in->a;
            if (in->op != MB_OSR_OP_ADD_CELL_IMM)
                reads[nr++] = in->b;
            break;
        case MB_OSR_OP_COPY_CELL:
            reads[nr++] = in->b;
            break;
        case MB_OSR_OP_ARRAY_FIELD: case MB_OSR_OP_ARRAY_ELEM:
        case MB_OSR_OP_ARRAY_ELEM_INT: case MB_OSR_OP_PUSH_ELEM_REF:
        case MB_OSR_OP_ELEM_ADD_IMM:
        case MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE:
            reads[nr++] = in->a; reads[nr++] = in->b;
            break;
        case MB_OSR_OP_ELEM_OP_READ:
            reads[nr++] = in->a; reads[nr++] = in->b;
            reads[nr++] = in->a2;
            if (in->rk2 == 1 || in->rk2 == 3)
                reads[nr++] = in->b2;
            break;
        case MB_OSR_OP_ADD_FIELD_CELL: case MB_OSR_OP_ADD_ELEM_CELL:
            reads[nr++] = in->a; reads[nr++] = in->b;
            reads[nr++] = in->c;
            break;
        case MB_OSR_OP_ADD_FIELD2_CELL: case MB_OSR_OP_ADD_ELEM2_CELL:
            reads[nr++] = in->a; reads[nr++] = in->b;
            reads[nr++] = in->a2; reads[nr++] = in->b2;
            reads[nr++] = in->c;
            break;
        case MB_OSR_OP_ADD_LOCFIELD_CELL:
            reads[nr++] = in->a; reads[nr++] = in->c;
            break;
        case MB_OSR_OP_ADD_LOCFIELD2_CELL:
            reads[nr++] = in->a; reads[nr++] = in->a2;
            reads[nr++] = in->c;
            break;
        case MB_OSR_OP_ADD_MIX2_CELL:
        case MB_OSR_OP_ADD_MIX3_CELL:
            reads[nr++] = in->a;
            if (in->rk1 == 1 || in->rk1 == 3)
                reads[nr++] = in->b;
            reads[nr++] = in->a2;
            if (in->rk2 == 1 || in->rk2 == 3)
                reads[nr++] = in->b2;
            if (in->op == MB_OSR_OP_ADD_MIX3_CELL) {
                reads[nr++] = mix3[i].a3;
                if (mix3[i].rk3 == 1 || mix3[i].rk3 == 3)
                    reads[nr++] = mix3[i].b3;
            }
            reads[nr++] = in->c;
            break;
        default:
            break;
        }
        for (k = 0; k < nr; k++)
            if (reads[k] >= 0 && reads[k] < n_cells &&
                cells[reads[k]].undef_put)
                return 0;
    }

    for (i = 0; i < n; i++)
        bc_off[i] = offsets[i];
    *out_n_ir = n;
    *out_n_cells = n_cells;
    return 1;
}


/* Scaled-accumulate constant at ir[q]: PUSH imm / PUSH_F bits
 * followed by DIV, MUL or MOD. Returns the add-form scale kind
 * (1 div, 2 mul, 5 mod; mb_osr_scale_sub maps it to the -= form)
 * and the constant's double bits, or 0 when the pattern is absent.
 * A PUSH imm converts with (double)imm, exactly the JS number the
 * interpreter pushes. */
static int mb_osr_scale_at(MBOSRInstr *ir, int n, int q, int64_t *bits)
{
    double k;
    if (q + 1 >= n)
        return 0;
    if (ir[q].op == MB_OSR_OP_PUSH)
        k = (double)ir[q].imm;
    else if (ir[q].op == MB_OSR_OP_PUSH_F)
        memcpy(&k, &ir[q].imm, sizeof(k));
    else
        return 0;
    if (ir[q + 1].op != MB_OSR_OP_DIV && ir[q + 1].op != MB_OSR_OP_MUL &&
        ir[q + 1].op != MB_OSR_OP_MOD)
        return 0;
    memcpy(bits, &k, sizeof(k));
    return ir[q + 1].op == MB_OSR_OP_DIV ? 1
           : ir[q + 1].op == MB_OSR_OP_MUL ? 2 : 5;
}
static int mb_osr_scale_sub(int kind)
{
    return kind == 5 ? 6 : kind + 2;
}

/* One guarded read at ir[j]: kind 1 array-field, 2 local-field,
 * 3 element, 4 plain numeric cell (GET). Returns its IR length,
 * or 0. */
static int mb_osr_parse_read(MBOSRInstr *ir, int n, int j, int *kind,
                             MBOSRInstr **g, uint32_t *gat)
{
    if (j >= n)
        return 0;
    if (ir[j].op == MB_OSR_OP_ARRAY_FIELD) {
        *kind = 1; *g = &ir[j]; *gat = ir[j].atom;
        return 1;
    }
    if (j + 1 < n && ir[j].op == MB_OSR_OP_ARRAY_ELEM &&
        ir[j + 1].op == MB_OSR_OP_FIELD_READ) {
        *kind = 1; *g = &ir[j]; *gat = ir[j + 1].atom;
        return 2;
    }
    if (ir[j].op == MB_OSR_OP_LOC_FIELD) {
        *kind = 2; *g = &ir[j]; *gat = ir[j].atom;
        return 1;
    }
    if (j + 1 < n && ir[j].op == MB_OSR_OP_GET_OBJ &&
        ir[j + 1].op == MB_OSR_OP_FIELD_READ) {
        *kind = 2; *g = &ir[j]; *gat = ir[j + 1].atom;
        return 2;
    }
    if (ir[j].op == MB_OSR_OP_ARRAY_ELEM_INT) {
        *kind = 3; *g = &ir[j]; *gat = 0;
        return 1;
    }
    if (ir[j].op == MB_OSR_OP_GET) {
        *kind = 4; *g = &ir[j]; *gat = 0;
        return 1;
    }
    return 0;
}
/* Two-read rhs in postfix form at ir[j]:
 *   read [scale] read [scale] (add|sub)          each-scaled/plain
 *   read read (add|sub) <const> (div|mul|mod)    sum-scaled
 * The reads may have different kinds (mixed two-read, e.g.
 * a[i].x + o.y): kind/kind2 carry each side's kind. On success
 * *len is the rhs IR length
 * (the outer accumulate add/sub is the caller's next instr) and
 * *sk carries mode/inner-sign/scale-ops without the outer bit.
 * The s = s + x + y shape (get s, read, add, read, add, put) does
 * not match: its second read follows an add, not the first read,
 * so no reassociation is ever fused. */
static int mb_osr_parse_two_rhs(MBOSRInstr *ir, int n, int j,
                                int *kind, int *kind2, int *len, int *sk,
                                int64_t *sbits, int64_t *sbits2,
                                MBOSRInstr **g1, uint32_t *gat1,
                                MBOSRInstr **g2, uint32_t *gat2)
{
    int k1, k2, l1, l2, q, s1 = 0, s2 = 0, inner_sub;
    int64_t b1 = 0, b2 = 0;
    l1 = mb_osr_parse_read(ir, n, j, &k1, g1, gat1);
    if (!l1)
        return 0;
    q = j + l1;
    s1 = mb_osr_scale_at(ir, n, q, &b1);
    if (s1)
        q += 2;
    l2 = mb_osr_parse_read(ir, n, q, &k2, g2, gat2);
    if (!l2)
        return 0;
    q += l2;
    s2 = mb_osr_scale_at(ir, n, q, &b2);
    if (s2)
        q += 2;
    if (q >= n || (ir[q].op != MB_OSR_OP_ADD &&
                   ir[q].op != MB_OSR_OP_SUB))
        return 0;
    inner_sub = ir[q].op == MB_OSR_OP_SUB;
    q++;
    *kind = k1;
    *kind2 = k2;
    *sbits = b1;
    *sbits2 = b2;
    if (!s1 && !s2) {
        int64_t bs = 0;
        int ss = mb_osr_scale_at(ir, n, q, &bs);
        if (ss) {
            /* (x +/- y) / k: mode 1, scale op in bits4-5 */
            *sk = (inner_sub ? 2 : 0) | (1 << 2) |
                  ((ss == 1 ? 0 : ss == 2 ? 1 : 2) << 4);
            *sbits = bs;
            *len = q + 2 - j;
            return 1;
        }
        *sk = inner_sub ? 2 : 0;
        *len = q - j;
        return 1;
    }
    /* each-scaled: missing scale is identity (op 3) */
    *sk = (inner_sub ? 2 : 0) | (2 << 2) |
          ((s1 ? (s1 == 1 ? 0 : s1 == 2 ? 1 : 2) : 3) << 4) |
          ((s2 ? (s2 == 1 ? 0 : s2 == 2 ? 1 : 2) : 3) << 6);
    *len = q - j;
    return 1;
}
/* Fill a fused two-read instr from a parsed rhs. */
static void mb_osr_fill_two(MBOSRInstr *f, int kind, int kind2, int sk,
                            MBOSRInstr *g1, uint32_t gat1,
                            MBOSRInstr *g2, uint32_t gat2)
{
    f->op = (uint8_t)(kind != kind2 || kind == 4
                          ? MB_OSR_OP_ADD_MIX2_CELL
                      : kind == 1 ? MB_OSR_OP_ADD_FIELD2_CELL
                      : kind == 2 ? MB_OSR_OP_ADD_LOCFIELD2_CELL
                                  : MB_OSR_OP_ADD_ELEM2_CELL);
    f->rk1 = (uint8_t)kind;
    f->rk2 = (uint8_t)kind2;
    f->a = g1->a; f->b = g1->b; f->atom = gat1; f->imm = g1->imm;
    f->a2 = g2->a; f->b2 = g2->b; f->atom2 = gat2; f->imm2 = g2->imm;
    if (kind == 2 || kind == 4) {
        f->b = 0; f->imm = 0;
    }
    if (kind2 == 2 || kind2 == 4) {
        f->b2 = 0; f->imm2 = 0;
    }
    f->sk = (uint8_t)sk;
}
/* Three-read rhs in postfix form at ir[j]:
 *   read [scale] read [scale] (add|sub) read [scale] (add|sub)
 *   [outer add|sub | add_loc]
 * i.e. ((x +/- y) +/- z) with optional each-read scale; the
 * x + (y + z) postfix (read read read add add) deliberately
 * does not match, so no reassociation is ever fused. sk carries
 * sub1/sub2/scaled/op1/op2 without the outer bit; op3 and the
 * third read go to the side table via mb_osr_fill_three. */
typedef struct MBOSRThree {
    int kind[3];
    MBOSRInstr *g[3];
    uint32_t gat[3];
    int len, sk;
    int64_t sbits[3];
    uint8_t op3;
} MBOSRThree;
static int mb_osr_parse_three_rhs(MBOSRInstr *ir, int n, int j,
                                  int outer_op, MBOSRThree *th)
{
    /* Postfix: read [scale] read [scale] (add|sub) read [scale]
     * (add|sub), then the outer accumulate op (ref/local) or
     * ADD_CELL (add_loc, outer_op == 0). len covers the rhs
     * including both inner ops, excluding the outer op. */
    int q = j, s[3] = { 0, 0, 0 }, sub1 = 0, sub2 = 0, k;
    for (k = 0; k < 3; k++) {
        int l = mb_osr_parse_read(ir, n, q, &th->kind[k], &th->g[k],
                                  &th->gat[k]);
        if (!l)
            return 0;
        q += l;
        th->sbits[k] = 0;
        s[k] = mb_osr_scale_at(ir, n, q, &th->sbits[k]);
        if (s[k])
            q += 2;
        if (k == 0)
            continue;
        if (q >= n || (ir[q].op != MB_OSR_OP_ADD &&
                       ir[q].op != MB_OSR_OP_SUB))
            return 0;
        if (k == 1)
            sub1 = ir[q].op == MB_OSR_OP_SUB;
        else
            sub2 = ir[q].op == MB_OSR_OP_SUB;
        q++;
    }
    if (outer_op && (q >= n || (ir[q].op != MB_OSR_OP_ADD &&
                                ir[q].op != MB_OSR_OP_SUB)))
        return 0;
    th->len = q - j;
    th->sk = (sub1 ? 2 : 0) | (sub2 ? 4 : 0);
    if (s[0] || s[1] || s[2]) {
        int op[3];
        for (k = 0; k < 3; k++)
            op[k] = s[k] ? (s[k] == 1 ? 0 : s[k] == 2 ? 1 : 2) : 3;
        th->sk |= 8 | (op[0] << 4) | (op[1] << 6);
        th->op3 = (uint8_t)op[2];
    } else {
        th->op3 = 3;
    }
    return 1;
}
static void mb_osr_fill_three(MBOSRInstr *f, MBOSRThree *th,
                              int outer_sub, MBOSRMix3 *side,
                              double *sc_row)
{
    int k;
    f->op = MB_OSR_OP_ADD_MIX3_CELL;
    f->rk1 = (uint8_t)th->kind[0];
    f->rk2 = (uint8_t)th->kind[1];
    f->a = th->g[0]->a; f->b = th->g[0]->b;
    f->atom = th->gat[0]; f->imm = th->g[0]->imm;
    f->a2 = th->g[1]->a; f->b2 = th->g[1]->b;
    f->atom2 = th->gat[1]; f->imm2 = th->g[1]->imm;
    if (th->kind[0] == 2 || th->kind[0] == 4) {
        f->b = 0; f->imm = 0;
    }
    if (th->kind[1] == 2 || th->kind[1] == 4) {
        f->b2 = 0; f->imm2 = 0;
    }
    f->sk = (uint8_t)(th->sk | (outer_sub ? 1 : 0));
    memset(side, 0, sizeof(*side));
    side->a3 = th->g[2]->a;
    side->b3 = th->g[2]->b;
    side->atom3 = th->gat[2];
    side->imm3 = th->g[2]->imm;
    if (th->kind[2] == 2 || th->kind[2] == 4) {
        side->b3 = 0; side->imm3 = 0;
    }
    side->rk3 = (uint8_t)th->kind[2];
    side->op3 = th->op3;
    for (k = 0; k < 3; k++)
        memcpy(&sc_row[k], &th->sbits[k], sizeof(double));
}

/* Peephole fusion over the translated IR. The patterns are the ones
 * the bytecode compiler emits for compound assignment through a
 * reference (s += i on a global), post-increment through a reference
 * (i++ on a global), the array-of-objects accumulation idiom
 * (s += a[i].x + a[i].y) and the loop condition against a field
 * (i < a.length). A pattern is only fused when no branch targets its
 * interior, so control flow and deopt state stay identical. */
static int mb_osr_peephole(MBOSRInstr *ir, int *offsets, int n,
                           double (*scale_const)[3], MBOSRMix3 *mix3)
{
    MBOSRInstr out[MB_OSR_MAX_INSTR];
    double out_sc[MB_OSR_MAX_INSTR][3];
    MBOSRMix3 out_mix3[MB_OSR_MAX_INSTR];
    int out_off[MB_OSR_MAX_INSTR];
    int map[MB_OSR_MAX_INSTR];
    int targeted[MB_OSR_MAX_INSTR];
    int i, m = 0;
    memset(out_sc, 0, sizeof(out_sc));
    memset(out_mix3, 0, sizeof(out_mix3));
    for (i = 0; i < n; i++)
        targeted[i] = 0;
    for (i = 0; i < n; i++) {
        if (ir[i].target >= 0)
            targeted[ir[i].target] = 1;
    }
    for (i = 0; i < n; ) {
        int fused = 0;
        MBOSRInstr f;
        memset(&f, 0, sizeof(f));
        f.c = -1;
        f.t = -1;
        f.target = -1;
        f.target_exit = -1;
        if (i + 5 < n && ir[i].op == MB_OSR_OP_PUSH_REF &&
            ir[i + 1].op == MB_OSR_OP_GET_REF &&
            ir[i + 2].op == MB_OSR_OP_PERM && ir[i + 2].a == OP_insert3 &&
            ir[i + 4].op == MB_OSR_OP_ADD &&
            ir[i + 5].op == MB_OSR_OP_PUT_REF &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            !targeted[i + 4] && !targeted[i + 5]) {
            if (ir[i + 3].op == MB_OSR_OP_GET) {
                f.op = MB_OSR_OP_ADD_CELL_CELL;
                f.a = ir[i].a;
                f.b = ir[i + 3].a;
                fused = 6;
            } else if (ir[i + 3].op == MB_OSR_OP_PUSH) {
                f.op = MB_OSR_OP_ADD_CELL_IMM;
                f.a = ir[i].a;
                f.imm = ir[i + 3].imm;
                fused = 6;
            }
        }
        if (!fused && i + 5 < n && ir[i].op == MB_OSR_OP_PUSH_REF &&
            ir[i + 1].op == MB_OSR_OP_GET_REF &&
            ir[i + 2].op == MB_OSR_OP_PERM && ir[i + 2].a == OP_insert3 &&
            ir[i + 3].op == MB_OSR_OP_GET &&
            ir[i + 4].op == MB_OSR_OP_SUB &&
            ir[i + 5].op == MB_OSR_OP_PUT_REF &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            !targeted[i + 4] && !targeted[i + 5]) {
            f.op = MB_OSR_OP_SUB_CELL_CELL;
            f.a = ir[i].a;
            f.b = ir[i + 3].a;
            fused = 6;
        }
        if (!fused && i + 4 < n && ir[i].op == MB_OSR_OP_PUSH_REF &&
            ir[i + 1].op == MB_OSR_OP_GET_REF &&
            (ir[i + 2].op == MB_OSR_OP_POST_INC ||
             ir[i + 2].op == MB_OSR_OP_POST_DEC) &&
            ir[i + 3].op == MB_OSR_OP_PUT_REF &&
            ir[i + 4].op == MB_OSR_OP_DROP &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            !targeted[i + 4]) {
            f.op = ir[i + 2].op == MB_OSR_OP_POST_INC
                       ? MB_OSR_OP_INC_CELL : MB_OSR_OP_DEC_CELL;
            f.a = ir[i].a;
            fused = 5;
        }

        /* Compiler's actual compound-assign shape through a reference:
         * make_ref, get_ref, <rhs>, add, insert3, put_ref, put_var
         * (the put_var stores the assignment-expression value). */
        if (!fused && i + 6 < n && ir[i].op == MB_OSR_OP_PUSH_REF &&
            ir[i + 1].op == MB_OSR_OP_GET_REF &&
            ir[i + 3].op == MB_OSR_OP_ADD &&
            ir[i + 4].op == MB_OSR_OP_PERM && ir[i + 4].a == OP_insert3 &&
            ir[i + 5].op == MB_OSR_OP_PUT_REF &&
            ir[i + 6].op == MB_OSR_OP_PUT &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            !targeted[i + 4] && !targeted[i + 5] && !targeted[i + 6]) {
            if (ir[i + 2].op == MB_OSR_OP_GET) {
                f.op = MB_OSR_OP_ADD_CELL_CELL;
                f.a = ir[i].a;
                f.b = ir[i + 2].a;
                f.c = ir[i + 6].a; /* assignment-value temp cell */
                fused = 7;
            } else if (ir[i + 2].op == MB_OSR_OP_PUSH) {
                f.op = MB_OSR_OP_ADD_CELL_IMM;
                f.a = ir[i].a;
                f.imm = ir[i + 2].imm;
                f.c = ir[i + 6].a;
                fused = 7;
            }
        }
        /* i++ through a reference: make_ref, get_ref, post_inc, perm4,
         * put_ref, drop. */
        if (!fused && i + 5 < n && ir[i].op == MB_OSR_OP_PUSH_REF &&
            ir[i + 1].op == MB_OSR_OP_GET_REF &&
            (ir[i + 2].op == MB_OSR_OP_POST_INC ||
             ir[i + 2].op == MB_OSR_OP_POST_DEC) &&
            ir[i + 3].op == MB_OSR_OP_PERM && ir[i + 3].a == OP_perm4 &&
            ir[i + 4].op == MB_OSR_OP_PUT_REF &&
            ir[i + 5].op == MB_OSR_OP_DROP &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            !targeted[i + 4] && !targeted[i + 5]) {
            f.op = ir[i + 2].op == MB_OSR_OP_POST_INC
                       ? MB_OSR_OP_INC_CELL : MB_OSR_OP_DEC_CELL;
            f.a = ir[i].a;
            fused = 6;
        }
        /* Global reset through a reference: make_ref i, push 0,
         * put_ref (the inner-loop counter reset in nested loops).
         * Without this the outer slice keeps a ref op and stays on
         * the IR tier, pre-empting the native inner loop. */
        if (!fused && i + 2 < n && ir[i].op == MB_OSR_OP_PUSH_REF &&
            ir[i + 2].op == MB_OSR_OP_PUT_REF &&
            !targeted[i + 1] && !targeted[i + 2]) {
            if (ir[i + 1].op == MB_OSR_OP_PUSH) {
                f.op = MB_OSR_OP_SET_CELL_IMM;
                f.a = ir[i].a;
                f.imm = ir[i + 1].imm;
                fused = 3;
            } else if (ir[i + 1].op == MB_OSR_OP_GET) {
                f.op = MB_OSR_OP_COPY_CELL;
                f.a = ir[i].a;
                f.b = ir[i + 1].a;
                fused = 3;
            }
        }
        /* Global compound assignment with a field/element rhs:
         * make_ref s, get_ref, <rhs>, add, insert3, put_ref,
         * put temp. This is s += a[i].x + a[i].y / s += a[i] at
         * top level; without the fusion the ref/permute ops keep
         * the whole loop on the IR tier. The assignment-value temp
         * rides in f.t. */
        if (!fused && i + 6 < n && ir[i].op == MB_OSR_OP_PUSH_REF &&
            ir[i + 1].op == MB_OSR_OP_GET_REF &&
            !targeted[i + 1]) {
            int j = i + 2, rl = 0, k;
            MBOSRInstr *g1 = NULL, *g2 = NULL;
            uint32_t gat1 = 0, gat2 = 0;
            int rhs_op = 0, ref_scale = 0;
            int64_t ref_sbits = 0;
            int two_kind = 0, two_kind2 = 0, two_sk = 0;
            int64_t two_sbits = 0, two_sbits2 = 0;
            MBOSRThree three;
            int three_ok = 0;
            /* three-read rhs first (s += a[i].x + a[i].y + a[i].z,
             * s -= x / 2 + y - z % 7 at top level), then two-read:
             * plain, inner-sub, each/sum scaled */
            if (mb_osr_parse_three_rhs(ir, n, j, 1, &three)) {
                three_ok = 1;
                rl = three.len;
                rhs_op = MB_OSR_OP_ADD_MIX3_CELL;
            } else if (mb_osr_parse_two_rhs(ir, n, j, &two_kind,
                                            &two_kind2, &rl, &two_sk,
                                            &two_sbits, &two_sbits2,
                                            &g1, &gat1, &g2, &gat2))
                rhs_op = two_kind != two_kind2 || two_kind == 4
                             ? MB_OSR_OP_ADD_MIX2_CELL
                         : two_kind == 1 ? MB_OSR_OP_ADD_FIELD2_CELL
                         : two_kind == 2
                             ? MB_OSR_OP_ADD_LOCFIELD2_CELL
                             : MB_OSR_OP_ADD_ELEM2_CELL;
            /* field / field2 rhs */
            if (!rhs_op) {
                int fl1 = 0, fl2 = 0;
                if (ir[j].op == MB_OSR_OP_ARRAY_FIELD) {
                    fl1 = 1; g1 = &ir[j]; gat1 = ir[j].atom;
                } else if (j + 1 < n &&
                           ir[j].op == MB_OSR_OP_ARRAY_ELEM &&
                           ir[j + 1].op == MB_OSR_OP_FIELD_READ) {
                    fl1 = 2; g1 = &ir[j]; gat1 = ir[j + 1].atom;
                }
                if (fl1) {
                    int q = j + fl1;
                    if (q < n && ir[q].op == MB_OSR_OP_ARRAY_FIELD) {
                        fl2 = 1; g2 = &ir[q]; gat2 = ir[q].atom;
                    } else if (q + 1 < n &&
                               ir[q].op == MB_OSR_OP_ARRAY_ELEM &&
                               ir[q + 1].op == MB_OSR_OP_FIELD_READ) {
                        fl2 = 2; g2 = &ir[q]; gat2 = ir[q + 1].atom;
                    }
                    if (fl2 && q + fl2 < n &&
                        ir[q + fl2].op == MB_OSR_OP_ADD) {
                        rhs_op = MB_OSR_OP_ADD_FIELD2_CELL;
                        rl = fl1 + fl2 + 1;
                    } else {
                        rhs_op = MB_OSR_OP_ADD_FIELD_CELL;
                        rl = fl1;
                    }
                }
            }
            if (!rhs_op && ir[j].op == MB_OSR_OP_ARRAY_ELEM_INT) {
                if (j + 2 < n &&
                    ir[j + 1].op == MB_OSR_OP_ARRAY_ELEM_INT &&
                    ir[j + 2].op == MB_OSR_OP_ADD) {
                    rhs_op = MB_OSR_OP_ADD_ELEM2_CELL;
                    g1 = &ir[j]; g2 = &ir[j + 1];
                    rl = 3;
                } else {
                    rhs_op = MB_OSR_OP_ADD_ELEM_CELL;
                    g1 = &ir[j];
                    rl = 1;
                }
            }
            if (!rhs_op && ir[j].op == MB_OSR_OP_LOC_FIELD) {
                rhs_op = MB_OSR_OP_ADD_LOCFIELD_CELL;
                g1 = &ir[j]; gat1 = ir[j].atom;
                rl = 1;
            }
            if (!rhs_op && j + 1 < n && ir[j].op == MB_OSR_OP_GET_OBJ &&
                ir[j + 1].op == MB_OSR_OP_FIELD_READ) {
                rhs_op = MB_OSR_OP_ADD_LOCFIELD_CELL;
                g1 = &ir[j]; gat1 = ir[j + 1].atom;
                rl = 2;
            }
            /* Scaled single-read rhs: <read> <const> div|mul|mod,
             * then the accumulate add/sub (s += a[i] / 2, s +=
             * a[i] % 7 at top level). A plain subtract of a
             * single read (s -= a[i]) fuses as kind 7; without it
             * the ref/permute ops keep the loop on the IR tier. */
            {
                int sk = (rhs_op == MB_OSR_OP_ADD_FIELD_CELL ||
                          rhs_op == MB_OSR_OP_ADD_ELEM_CELL ||
                          rhs_op == MB_OSR_OP_ADD_LOCFIELD_CELL)
                             ? mb_osr_scale_at(ir, n, j + rl,
                                               &ref_sbits)
                             : 0;
                if (sk && j + rl + 2 < n &&
                    (ir[j + rl + 2].op == MB_OSR_OP_ADD ||
                     ir[j + rl + 2].op == MB_OSR_OP_SUB)) {
                    ref_scale = ir[j + rl + 2].op == MB_OSR_OP_SUB
                                    ? mb_osr_scale_sub(sk) : sk;
                    rl += 2;
                }
            }
            if (rhs_op && j + rl + 1 < n &&
                (ir[j + rl].op == MB_OSR_OP_ADD ||
                 ((ref_scale || two_kind || three_ok ||
                   rhs_op == MB_OSR_OP_ADD_FIELD_CELL ||
                   rhs_op == MB_OSR_OP_ADD_ELEM_CELL ||
                   rhs_op == MB_OSR_OP_ADD_LOCFIELD_CELL) &&
                  ir[j + rl].op == MB_OSR_OP_SUB)) &&
                ((j + rl + 3 < n &&
                  ir[j + rl + 1].op == MB_OSR_OP_PERM &&
                  ir[j + rl + 1].a == OP_insert3 &&
                  ir[j + rl + 2].op == MB_OSR_OP_PUT_REF &&
                  (ir[j + rl + 3].op == MB_OSR_OP_PUT ||
                   ir[j + rl + 3].op == MB_OSR_OP_DROP)) ||
                 ir[j + rl + 1].op == MB_OSR_OP_PUT_REF)) {
                int with_perm = ir[j + rl + 1].op == MB_OSR_OP_PERM;
                int total = 2 + rl + (with_perm ? 4 : 2);
                int ok = 1;
                for (k = 2; k < total; k++)
                    if (targeted[i + k])
                        ok = 0;
                if (ok) {
                    f.c = ir[i].a;          /* accumulator cell */
                    f.t = with_perm &&
                          ir[j + rl + 3].op == MB_OSR_OP_PUT
                              ? ir[j + rl + 3].a : -1;
                    if (three_ok) {
                        mb_osr_fill_three(
                            &f, &three,
                            ir[j + rl].op == MB_OSR_OP_SUB,
                            &out_mix3[m], out_sc[m]);
                    } else if (two_kind) {
                        mb_osr_fill_two(&f, two_kind, two_kind2,
                                        two_sk |
                                            (ir[j + rl].op ==
                                                     MB_OSR_OP_SUB
                                                 ? 1 : 0),
                                        g1, gat1, g2, gat2);
                        memcpy(&out_sc[m][0], &two_sbits,
                               sizeof(double));
                        memcpy(&out_sc[m][1], &two_sbits2,
                               sizeof(double));
                    } else {
                        f.op = (uint8_t)rhs_op;
                        f.a = g1->a; f.b = g1->b; f.atom = gat1;
                        f.imm = g1->imm;
                        if (g2) {
                            f.a2 = g2->a; f.b2 = g2->b;
                            f.atom2 = gat2;
                            f.imm2 = g2->imm;
                        }
                        if (rhs_op == MB_OSR_OP_ADD_LOCFIELD_CELL)
                            f.b = 0;
                        if (ref_scale) {
                            f.a2 = ref_scale;
                            f.imm2 = ref_sbits;
                        } else if (ir[j + rl].op == MB_OSR_OP_SUB) {
                            f.a2 = 7; /* plain subtract, single read */
                        }
                    }
                    fused = total;
                }
            }
        }
        /* Local accumulator form: get c, <rhs>, add, [dup, put c,
         * drop | put c]. This is s += x / i += 1 / s += a[i].x +
         * a[i].y with a local (or plain global-cell) accumulator,
         * which the compiler emits without add_loc/ref ops. Fusing
         * it reaches the same guarded fused accumulate the ref form
         * uses; the accumulator is read by the fused op after the
         * rhs guards, which is unobservable because a guard miss
         * deopts transactionally to the loop head and the rhs reads
         * have no side effects unless they deopt (getter runs once,
         * in the interpreter). c == index cell is exact (index is
         * read before the write); c == base cell cannot snapshot as
         * both written-numeric and object, so it deopts. */
        if (!fused && ir[i].op == MB_OSR_OP_GET && i + 3 < n) {
            int c = ir[i].a, j = i + 1, total = 0, k, ok = 1;
            /* tail at ADD position p: put c, or dup/put c/drop */
            int p = -1;
            if ((ir[j].op == MB_OSR_OP_GET ||
                 ir[j].op == MB_OSR_OP_PUSH) &&
                (ir[j + 1].op == MB_OSR_OP_ADD ||
                 ir[j + 1].op == MB_OSR_OP_SUB))
                p = j + 1;
            if (p >= 0) {
                if (p + 1 < n && ir[p + 1].op == MB_OSR_OP_PUT &&
                    ir[p + 1].a == c)
                    total = p + 2 - i;
                else if (p + 3 < n && ir[p + 1].op == MB_OSR_OP_DUP &&
                         ir[p + 2].op == MB_OSR_OP_PUT &&
                         ir[p + 2].a == c &&
                         ir[p + 3].op == MB_OSR_OP_DROP)
                    total = p + 4 - i;
            }
            if (total) {
                for (k = 1; k < total; k++)
                    if (targeted[i + k])
                        ok = 0;
                if (ok && ir[j].op == MB_OSR_OP_GET) {
                    f.op = ir[p].op == MB_OSR_OP_ADD
                               ? MB_OSR_OP_ADD_CELL_CELL
                               : MB_OSR_OP_SUB_CELL_CELL;
                    f.a = c;
                    f.b = ir[j].a;
                    fused = total;
                } else if (ok && ir[p].op == MB_OSR_OP_ADD) {
                    f.op = MB_OSR_OP_ADD_CELL_IMM;
                    f.a = c;
                    f.imm = ir[j].imm;
                    fused = total;
                } else if (ok && ir[j].imm > -(1LL << 62) &&
                           ir[j].imm < (1LL << 62)) {
                    f.op = MB_OSR_OP_ADD_CELL_IMM;
                    f.a = c;
                    f.imm = -ir[j].imm;
                    fused = total;
                }
            }
            if (!fused) {
                /* three-read rhs first, then two-read: plain,
                 * inner-sub, each/sum scaled, outer add or sub
                 * (s += a[i].x + a[i].y + a[i].z,
                 * s -= a[i].x + a[i].y, s += a[i].x / 2 + i) */
                int two_kind = 0, two_kind2 = 0, two_len = 0,
                    two_sk = 0;
                int64_t two_sbits = 0, two_sbits2 = 0;
                MBOSRInstr *tg1 = NULL, *tg2 = NULL;
                uint32_t tgat1 = 0, tgat2 = 0;
                MBOSRThree three;
                int three_ok = mb_osr_parse_three_rhs(ir, n, j, 1,
                                                      &three);
                if (three_ok)
                    two_len = three.len;
                if ((three_ok ||
                     mb_osr_parse_two_rhs(ir, n, j, &two_kind,
                                          &two_kind2, &two_len,
                                          &two_sk,
                                          &two_sbits, &two_sbits2,
                                          &tg1, &tgat1, &tg2,
                                          &tgat2)) &&
                    j + two_len < n &&
                    (ir[j + two_len].op == MB_OSR_OP_ADD ||
                     ir[j + two_len].op == MB_OSR_OP_SUB)) {
                    int p2 = j + two_len, tot2 = 0;
                    if (p2 + 1 < n && ir[p2 + 1].op == MB_OSR_OP_PUT &&
                        ir[p2 + 1].a == c)
                        tot2 = p2 + 2 - i;
                    else if (p2 + 3 < n &&
                             ir[p2 + 1].op == MB_OSR_OP_DUP &&
                             ir[p2 + 2].op == MB_OSR_OP_PUT &&
                             ir[p2 + 2].a == c &&
                             ir[p2 + 3].op == MB_OSR_OP_DROP)
                        tot2 = p2 + 4 - i;
                    if (tot2) {
                        ok = 1;
                        for (k = 1; k < tot2; k++)
                            if (targeted[i + k])
                                ok = 0;
                        if (ok) {
                            if (three_ok) {
                                mb_osr_fill_three(
                                    &f, &three,
                                    ir[p2].op == MB_OSR_OP_SUB,
                                    &out_mix3[m], out_sc[m]);
                            } else {
                                mb_osr_fill_two(
                                    &f, two_kind, two_kind2,
                                    two_sk |
                                        (ir[p2].op == MB_OSR_OP_SUB
                                             ? 1 : 0),
                                    tg1, tgat1, tg2, tgat2);
                                memcpy(&out_sc[m][0], &two_sbits,
                                       sizeof(double));
                                memcpy(&out_sc[m][1], &two_sbits2,
                                       sizeof(double));
                            }
                            f.c = c;
                            fused = tot2;
                        }
                    }
                }
            }
            if (!fused) {
                /* field / loc-field / element rhs, one or two reads */
                int kind = 0, fl1 = 0, fl2 = 0, q;
                int loc_scale = 0;
                int64_t loc_sbits = 0;
                MBOSRInstr *g1 = NULL, *g2 = NULL;
                uint32_t gat1 = 0, gat2 = 0;
                if (ir[j].op == MB_OSR_OP_ARRAY_FIELD) {
                    kind = 1; fl1 = 1; g1 = &ir[j]; gat1 = ir[j].atom;
                } else if (j + 1 < n &&
                           ir[j].op == MB_OSR_OP_ARRAY_ELEM &&
                           ir[j + 1].op == MB_OSR_OP_FIELD_READ) {
                    kind = 1; fl1 = 2; g1 = &ir[j];
                    gat1 = ir[j + 1].atom;
                } else if (ir[j].op == MB_OSR_OP_LOC_FIELD) {
                    kind = 2; fl1 = 1; g1 = &ir[j]; gat1 = ir[j].atom;
                } else if (j + 1 < n && ir[j].op == MB_OSR_OP_GET_OBJ &&
                           ir[j + 1].op == MB_OSR_OP_FIELD_READ) {
                    kind = 2; fl1 = 2; g1 = &ir[j];
                    gat1 = ir[j + 1].atom;
                } else if (ir[j].op == MB_OSR_OP_ARRAY_ELEM_INT) {
                    kind = 3; fl1 = 1; g1 = &ir[j];
                }
                if (kind) {
                    q = j + fl1;
                    if (kind == 1 && q < n &&
                        ir[q].op == MB_OSR_OP_ARRAY_FIELD) {
                        fl2 = 1; g2 = &ir[q]; gat2 = ir[q].atom;
                    } else if (kind == 1 && q + 1 < n &&
                               ir[q].op == MB_OSR_OP_ARRAY_ELEM &&
                               ir[q + 1].op == MB_OSR_OP_FIELD_READ) {
                        fl2 = 2; g2 = &ir[q]; gat2 = ir[q + 1].atom;
                    } else if (kind == 2 && q < n &&
                               ir[q].op == MB_OSR_OP_LOC_FIELD) {
                        fl2 = 1; g2 = &ir[q]; gat2 = ir[q].atom;
                    } else if (kind == 2 && q + 1 < n &&
                               ir[q].op == MB_OSR_OP_GET_OBJ &&
                               ir[q + 1].op == MB_OSR_OP_FIELD_READ) {
                        fl2 = 2; g2 = &ir[q]; gat2 = ir[q + 1].atom;
                    } else if (kind == 3 && q < n &&
                               ir[q].op == MB_OSR_OP_ARRAY_ELEM_INT) {
                        fl2 = 1; g2 = &ir[q];
                    }
                    p = -1;
                    if (fl2 && q + fl2 + 1 < n &&
                        ir[q + fl2].op == MB_OSR_OP_ADD &&
                        ir[q + fl2 + 1].op == MB_OSR_OP_ADD)
                        p = q + fl2 + 1;
                    else if (q < n && ir[q].op == MB_OSR_OP_ADD) {
                        fl2 = 0;
                        p = q;
                    } else if (q < n && ir[q].op == MB_OSR_OP_SUB) {
                        /* plain subtract, single read: s -= a[i] */
                        fl2 = 0;
                        loc_scale = 7;
                        p = q;
                    } else {
                        /* scaled single read: <read> <const>
                         * div|mul|mod add|sub (s += a[i] / 2,
                         * s -= a[i] % 7); a second read at q is not
                         * a constant, so the two-read form above
                         * keeps priority */
                        int64_t sbits = 0;
                        int sk = mb_osr_scale_at(ir, n, q, &sbits);
                        if (sk && q + 2 < n &&
                            (ir[q + 2].op == MB_OSR_OP_ADD ||
                             ir[q + 2].op == MB_OSR_OP_SUB)) {
                            fl2 = 0;
                            loc_scale = ir[q + 2].op == MB_OSR_OP_SUB
                                            ? mb_osr_scale_sub(sk)
                                            : sk;
                            loc_sbits = sbits;
                            p = q + 2;
                        }
                    }
                    total = 0;
                    if (p >= 0) {
                        if (p + 1 < n && ir[p + 1].op == MB_OSR_OP_PUT &&
                            ir[p + 1].a == c)
                            total = p + 2 - i;
                        else if (p + 3 < n &&
                                 ir[p + 1].op == MB_OSR_OP_DUP &&
                                 ir[p + 2].op == MB_OSR_OP_PUT &&
                                 ir[p + 2].a == c &&
                                 ir[p + 3].op == MB_OSR_OP_DROP)
                            total = p + 4 - i;
                    }
                    if (total) {
                        ok = 1;
                        for (k = 1; k < total; k++)
                            if (targeted[i + k])
                                ok = 0;
                        if (ok) {
                            f.op = (uint8_t)(kind == 1
                                ? (fl2 ? MB_OSR_OP_ADD_FIELD2_CELL
                                       : MB_OSR_OP_ADD_FIELD_CELL)
                                : kind == 2
                                ? (fl2 ? MB_OSR_OP_ADD_LOCFIELD2_CELL
                                       : MB_OSR_OP_ADD_LOCFIELD_CELL)
                                : (fl2 ? MB_OSR_OP_ADD_ELEM2_CELL
                                       : MB_OSR_OP_ADD_ELEM_CELL));
                            f.c = c;
                            f.a = g1->a; f.b = g1->b; f.atom = gat1;
                            f.imm = g1->imm;
                            if (kind == 2)
                                f.b = 0;
                            if (fl2) {
                                f.a2 = g2->a; f.b2 = g2->b;
                                f.atom2 = gat2; f.imm2 = g2->imm;
                                if (kind == 2)
                                    f.b2 = 0;
                            }
                            if (loc_scale) {
                                f.a2 = loc_scale;
                                f.imm2 = loc_sbits;
                            }
                            fused = total;
                        }
                    }
                }
            }
        }
        /* add_loc two-read rhs: <rhs> add_loc c, where rhs is
         * plain, inner-sub, or each/sum scaled (s += a[i].x / 2 +
         * a[i].y / 2, s += (a[i] + a[i + 1]) / 2, s += a[i].x -
         * a[i].y). Outer is always add here; s -= ... compiles to
         * the local/ref forms above. */
        if (!fused) {
            int two_kind = 0, two_kind2 = 0, two_len = 0,
                two_sk = 0, k, ok = 1;
            int64_t two_sbits = 0, two_sbits2 = 0;
            MBOSRInstr *tg1 = NULL, *tg2 = NULL;
            uint32_t tgat1 = 0, tgat2 = 0;
            MBOSRThree three;
            int three_ok = mb_osr_parse_three_rhs(ir, n, i, 0,
                                                  &three);
            if (three_ok)
                two_len = three.len;
            if ((three_ok ||
                 mb_osr_parse_two_rhs(ir, n, i, &two_kind, &two_kind2,
                                      &two_len, &two_sk, &two_sbits,
                                      &two_sbits2,
                                      &tg1, &tgat1, &tg2, &tgat2)) &&
                i + two_len < n &&
                ir[i + two_len].op == MB_OSR_OP_ADD_CELL) {
                for (k = 1; k <= two_len; k++)
                    if (targeted[i + k])
                        ok = 0;
                if (ok) {
                    if (three_ok) {
                        mb_osr_fill_three(&f, &three, 0,
                                          &out_mix3[m], out_sc[m]);
                    } else {
                        mb_osr_fill_two(&f, two_kind, two_kind2,
                                        two_sk, tg1, tgat1, tg2,
                                        tgat2);
                        memcpy(&out_sc[m][0], &two_sbits,
                               sizeof(double));
                        memcpy(&out_sc[m][1], &two_sbits2,
                               sizeof(double));
                    }
                    f.c = ir[i + two_len].a;
                    fused = two_len + 1;
                }
            }
        }
        /* Field-read forms: ARRAY_FIELD (superinstruction, exact
         * index) or ARRAY_ELEM + FIELD_READ (offset index a[i+1].x,
         * or a[i].length through OP_get_length). Fuse one or two of
         * them into the accumulator cell. */
        if (!fused) {
            int fl1 = 0, fl2 = 0, j;
            MBOSRInstr *g1 = NULL, *g2 = NULL;
            uint32_t gat1 = 0, gat2 = 0;
            if (i < n && ir[i].op == MB_OSR_OP_ARRAY_FIELD) {
                fl1 = 1; g1 = &ir[i]; gat1 = ir[i].atom;
            } else if (i + 1 < n && ir[i].op == MB_OSR_OP_ARRAY_ELEM &&
                       ir[i + 1].op == MB_OSR_OP_FIELD_READ &&
                       !targeted[i + 1]) {
                fl1 = 2; g1 = &ir[i]; gat1 = ir[i + 1].atom;
            }
            if (fl1) {
                j = i + fl1;
                if (j < n && ir[j].op == MB_OSR_OP_ARRAY_FIELD &&
                    !targeted[j]) {
                    fl2 = 1; g2 = &ir[j]; gat2 = ir[j].atom;
                } else if (j + 1 < n &&
                           ir[j].op == MB_OSR_OP_ARRAY_ELEM &&
                           ir[j + 1].op == MB_OSR_OP_FIELD_READ &&
                           !targeted[j] && !targeted[j + 1]) {
                    fl2 = 2; g2 = &ir[j]; gat2 = ir[j + 1].atom;
                }
                if (fl2 && j + fl2 + 1 < n &&
                    ir[j + fl2].op == MB_OSR_OP_ADD &&
                    ir[j + fl2 + 1].op == MB_OSR_OP_ADD_CELL &&
                    !targeted[j + fl2] && !targeted[j + fl2 + 1]) {
                    f.op = MB_OSR_OP_ADD_FIELD2_CELL;
                    f.a = g1->a; f.b = g1->b; f.atom = gat1;
                    f.imm = g1->imm;
                    f.a2 = g2->a; f.b2 = g2->b; f.atom2 = gat2;
                    f.imm2 = g2->imm;
                    f.c = ir[j + fl2 + 1].a;
                    fused = fl1 + fl2 + 2;
                } else if (j < n && ir[j].op == MB_OSR_OP_ADD_CELL &&
                           !targeted[j]) {
                    f.op = MB_OSR_OP_ADD_FIELD_CELL;
                    f.a = g1->a; f.b = g1->b; f.atom = gat1;
                    f.imm = g1->imm;
                    f.c = ir[j].a;
                    fused = fl1 + 1;
                } else if (j + 2 < n &&
                           ir[j + 2].op == MB_OSR_OP_ADD_CELL &&
                           !targeted[j] && !targeted[j + 1] &&
                           !targeted[j + 2] &&
                           (f.a2 = mb_osr_scale_at(ir, n, j,
                                                   &f.imm2)) != 0) {
                    /* add_loc scaled: a[i].x / 2, add_loc s */
                    f.op = MB_OSR_OP_ADD_FIELD_CELL;
                    f.a = g1->a; f.b = g1->b; f.atom = gat1;
                    f.imm = g1->imm;
                    f.c = ir[j + 2].a;
                    fused = fl1 + 3;
                }
            }
        }
        if (!fused && i + 3 < n && ir[i].op == MB_OSR_OP_LOC_FIELD &&
            ir[i + 1].op == MB_OSR_OP_LOC_FIELD &&
            ir[i + 2].op == MB_OSR_OP_ADD &&
            ir[i + 3].op == MB_OSR_OP_ADD_CELL &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3]) {
            f.op = MB_OSR_OP_ADD_LOCFIELD2_CELL;
            f.a = ir[i].a; f.atom = ir[i].atom;
            f.a2 = ir[i + 1].a; f.atom2 = ir[i + 1].atom;
            f.c = ir[i + 3].a;
            fused = 4;
        }
        if (!fused && i + 2 < n && ir[i].op == MB_OSR_OP_LOC_FIELD &&
            ir[i + 1].op == MB_OSR_OP_ADD_CELL &&
            !targeted[i + 1]) {
            f.op = MB_OSR_OP_ADD_LOCFIELD_CELL;
            f.a = ir[i].a; f.atom = ir[i].atom;
            f.c = ir[i + 1].a;
            fused = 2;
        }
        if (!fused && i + 3 < n && ir[i].op == MB_OSR_OP_LOC_FIELD &&
            ir[i + 3].op == MB_OSR_OP_ADD_CELL &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            (f.a2 = mb_osr_scale_at(ir, n, i + 1, &f.imm2)) != 0) {
            f.op = MB_OSR_OP_ADD_LOCFIELD_CELL;
            f.a = ir[i].a; f.atom = ir[i].atom;
            f.c = ir[i + 3].a;
            fused = 4;
        }
        /* s += a[i] + a[i+1] stencil, statement and add_loc forms */
        if (!fused && i + 5 < n && ir[i].op == MB_OSR_OP_GET &&
            ir[i + 1].op == MB_OSR_OP_ARRAY_ELEM_INT &&
            ir[i + 2].op == MB_OSR_OP_ARRAY_ELEM_INT &&
            ir[i + 3].op == MB_OSR_OP_ADD &&
            ir[i + 4].op == MB_OSR_OP_ADD &&
            ir[i + 5].op == MB_OSR_OP_PUT && ir[i + 5].a == ir[i].a &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            !targeted[i + 4] && !targeted[i + 5]) {
            f.op = MB_OSR_OP_ADD_ELEM2_CELL;
            f.a = ir[i + 1].a; f.b = ir[i + 1].b; f.imm = ir[i + 1].imm;
            f.a2 = ir[i + 2].a; f.b2 = ir[i + 2].b; f.imm2 = ir[i + 2].imm;
            f.c = ir[i].a;
            fused = 6;
        }
        if (!fused && i + 3 < n &&
            ir[i].op == MB_OSR_OP_ARRAY_ELEM_INT &&
            ir[i + 1].op == MB_OSR_OP_ARRAY_ELEM_INT &&
            ir[i + 2].op == MB_OSR_OP_ADD &&
            ir[i + 3].op == MB_OSR_OP_ADD_CELL &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3]) {
            f.op = MB_OSR_OP_ADD_ELEM2_CELL;
            f.a = ir[i].a; f.b = ir[i].b; f.imm = ir[i].imm;
            f.a2 = ir[i + 1].a; f.b2 = ir[i + 1].b; f.imm2 = ir[i + 1].imm;
            f.c = ir[i + 3].a;
            fused = 4;
        }
        /* s += a[i] (statement form: get s, elem, add, put s) and
         * the add_loc form (elem, add_loc s). */
        if (!fused && i + 3 < n && ir[i].op == MB_OSR_OP_GET &&
            ir[i + 1].op == MB_OSR_OP_ARRAY_ELEM_INT &&
            ir[i + 2].op == MB_OSR_OP_ADD &&
            ir[i + 3].op == MB_OSR_OP_PUT && ir[i + 3].a == ir[i].a &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3]) {
            f.op = MB_OSR_OP_ADD_ELEM_CELL;
            f.a = ir[i + 1].a; f.b = ir[i + 1].b; f.imm = ir[i + 1].imm;
            f.c = ir[i].a;
            fused = 4;
        }
        if (!fused && i + 1 < n &&
            ir[i].op == MB_OSR_OP_ARRAY_ELEM_INT &&
            ir[i + 1].op == MB_OSR_OP_ADD_CELL && !targeted[i + 1]) {
            f.op = MB_OSR_OP_ADD_ELEM_CELL;
            f.a = ir[i].a; f.b = ir[i].b; f.imm = ir[i].imm;
            f.c = ir[i + 1].a;
            fused = 2;
        }
        if (!fused && i + 3 < n &&
            ir[i].op == MB_OSR_OP_ARRAY_ELEM_INT &&
            ir[i + 3].op == MB_OSR_OP_ADD_CELL &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            (f.a2 = mb_osr_scale_at(ir, n, i + 1, &f.imm2)) != 0) {
            f.op = MB_OSR_OP_ADD_ELEM_CELL;
            f.a = ir[i].a; f.b = ir[i].b; f.imm = ir[i].imm;
            f.c = ir[i + 3].a;
            fused = 4;
        }
        /* a[i] += imm / a[i]++ : push ref, dup2, read, push imm,
         * add, write (inc/dec forms fold to +-1). The index offset
         * from the ref rides in imm2. */
        if (!fused && i + 5 < n && ir[i].op == MB_OSR_OP_PUSH_ELEM_REF &&
            ir[i + 1].op == MB_OSR_OP_PERM && ir[i + 1].a == OP_dup2 &&
            ir[i + 2].op == MB_OSR_OP_ELEM_READ &&
            ir[i + 3].op == MB_OSR_OP_PUSH &&
            ir[i + 4].op == MB_OSR_OP_ADD &&
            ir[i + 5].op == MB_OSR_OP_ELEM_WRITE &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            !targeted[i + 4] && !targeted[i + 5]) {
            f.op = MB_OSR_OP_ELEM_ADD_IMM;
            f.a = ir[i].a; f.b = ir[i].b; f.imm = ir[i + 3].imm;
            f.imm2 = ir[i].imm;
            fused = 6;
        }
        if (!fused && i + 4 < n && ir[i].op == MB_OSR_OP_PUSH_ELEM_REF &&
            ir[i + 1].op == MB_OSR_OP_PERM && ir[i + 1].a == OP_dup2 &&
            ir[i + 2].op == MB_OSR_OP_ELEM_READ &&
            (ir[i + 3].op == MB_OSR_OP_INC ||
             ir[i + 3].op == MB_OSR_OP_DEC) &&
            ir[i + 4].op == MB_OSR_OP_ELEM_WRITE &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3] &&
            !targeted[i + 4]) {
            f.op = MB_OSR_OP_ELEM_ADD_IMM;
            f.a = ir[i].a; f.b = ir[i].b;
            f.imm = ir[i + 3].op == MB_OSR_OP_INC ? 1 : -1;
            f.imm2 = ir[i].imm;
            fused = 5;
        }
        /* a[i] += read [scale] / a[i] -= read [scale]: push ref,
         * dup2, read old, <rhs read>, add/sub, write. The rhs is
         * one guarded read (kind 1..4) with an optional const
         * scale, exactly the single-read accumulate rhs shape. */
        if (!fused && i + 5 < n && ir[i].op == MB_OSR_OP_PUSH_ELEM_REF &&
            ir[i + 1].op == MB_OSR_OP_PERM && ir[i + 1].a == OP_dup2 &&
            ir[i + 2].op == MB_OSR_OP_ELEM_READ &&
            !targeted[i + 1] && !targeted[i + 2]) {
            int j = i + 3, kind = 0, rl, q, sc = 0, k;
            MBOSRInstr *g = NULL;
            uint32_t gat = 0;
            int64_t sbits = 0;
            rl = mb_osr_parse_read(ir, n, j, &kind, &g, &gat);
            if (rl) {
                q = j + rl;
                sc = mb_osr_scale_at(ir, n, q, &sbits);
                if (sc)
                    q += 2;
                if (q + 1 < n &&
                    (ir[q].op == MB_OSR_OP_ADD ||
                     ir[q].op == MB_OSR_OP_SUB) &&
                    ir[q + 1].op == MB_OSR_OP_ELEM_WRITE) {
                    int ok = 1;
                    for (k = j; k <= q + 1; k++)
                        if (targeted[k])
                            ok = 0;
                    if (ok) {
                        f.op = MB_OSR_OP_ELEM_OP_READ;
                        f.a = ir[i].a; f.b = ir[i].b;
                        f.imm2 = ir[i].imm;
                        f.a2 = g->a; f.b2 = g->b;
                        f.atom2 = gat; f.imm = g->imm;
                        if (kind == 2 || kind == 4) {
                            f.b2 = 0; f.imm = 0;
                        }
                        f.rk2 = (uint8_t)kind;
                        f.sk = (uint8_t)((ir[q].op == MB_OSR_OP_SUB
                                              ? 1 : 0) |
                                         (sc ? 2 | ((sc == 1 ? 0
                                                     : sc == 2 ? 1
                                                               : 2)
                                                    << 2)
                                             : 0));
                        memcpy(&out_sc[m][0], &sbits,
                               sizeof(double));
                        fused = q + 2 - i;
                    }
                }
            }
        }
        if (!fused && i + 3 < n && ir[i].op == MB_OSR_OP_GET &&
            ir[i + 1].op == MB_OSR_OP_GET_OBJ &&
            ir[i + 2].op == MB_OSR_OP_FIELD_READ &&
            ir[i + 3].op == MB_OSR_OP_CMP_IF_FALSE &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3]) {
            /* i < a.length with a global/arg base */
            f.op = MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE;
            f.a = ir[i].a;
            f.b = ir[i + 1].a;
            f.atom = ir[i + 2].atom;
            f.c = ir[i + 3].a;
            f.target = ir[i + 3].target;
            f.target_exit = ir[i + 3].target_exit;
            fused = 4;
        }
        if (!fused && i + 2 < n && ir[i].op == MB_OSR_OP_GET &&
            ir[i + 1].op == MB_OSR_OP_LOC_FIELD &&
            ir[i + 2].op == MB_OSR_OP_CMP_IF_FALSE &&
            !targeted[i + 1] && !targeted[i + 2]) {
            f.op = MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE;
            f.a = ir[i].a;
            f.b = ir[i + 1].a;
            f.atom = ir[i + 1].atom;
            f.c = ir[i + 2].a;
            f.target = ir[i + 2].target;
            f.target_exit = ir[i + 2].target_exit;
            fused = 3;
        }
        /* i++ / i-- on a plain cell: get c, post_inc/dec, put c,
         * drop. The old value is dropped, so this is exactly
         * INC/DEC_CELL (float, -0, NaN and the 2^53 edge route
         * through that op's existing checks); without the fusion
         * the POST op keeps the whole loop off the native tier. */
        if (!fused && i + 3 < n && ir[i].op == MB_OSR_OP_GET &&
            (ir[i + 1].op == MB_OSR_OP_POST_INC ||
             ir[i + 1].op == MB_OSR_OP_POST_DEC) &&
            ir[i + 2].op == MB_OSR_OP_PUT && ir[i + 2].a == ir[i].a &&
            ir[i + 3].op == MB_OSR_OP_DROP &&
            !targeted[i + 1] && !targeted[i + 2] && !targeted[i + 3]) {
            f.op = ir[i + 1].op == MB_OSR_OP_POST_INC
                       ? MB_OSR_OP_INC_CELL : MB_OSR_OP_DEC_CELL;
            f.a = ir[i].a;
            fused = 4;
        }
        map[i] = m;
        out_off[m] = offsets[i];
        if (fused) {
            int k;
            for (k = 1; k < fused; k++)
                map[i + k] = m;
            out[m++] = f;
            i += fused;
        } else {
            out[m++] = ir[i];
            i++;
        }
    }
    for (i = 0; i < m; i++) {
        if (out[i].target >= 0)
            out[i].target = map[out[i].target];
    }
    memcpy(ir, out, sizeof(MBOSRInstr) * (size_t)m);
    memcpy(scale_const, out_sc, sizeof(double) * 3 * (size_t)m);
    memcpy(mix3, out_mix3, sizeof(MBOSRMix3) * (size_t)m);
    memcpy(offsets, out_off, sizeof(int) * (size_t)m);
    return m;
}

typedef struct MBOSRCellState {
    int64_t v;          /* exact int value when !is_float */
    double fv;          /* numeric value mirror (exact when is_float) */
    MBJSObject *obj;
    MBJSValue *slot;    /* frame/global slot for commit + alias check */
    uint8_t is_obj;
    uint8_t is_float;
    uint8_t is_undef;   /* completion cell currently undefined */
    uint8_t dirty;
} MBOSRCellState;

/* Fused-accumulate kind predicates (see the opcode comment). */
static int mb_osr_acc_is_sub(int a2)
{
    return a2 == 3 || a2 == 4 || a2 == 6 || a2 == 7;
}
static int mb_osr_acc_is_scaled(int a2)
{
    return a2 >= 1 && a2 <= 6;
}
/* Scaled fused accumulate value: acc +/- (fx / k), acc +/- (fx * k)
 * or acc +/- fmod(fx, k) for a2 kinds 1..6, acc - fx for kind 7.
 * Plain IEEE double ops in JS order, so NaN/-0/Infinity/div-by-zero
 * and mod-by-zero match the interpreter exactly; fx is the read
 * value's double mirror. */
static double mb_osr_acc_scaled(MBOSRInstr *in, double acc, double fx)
{
    double k, scaled;
    if (in->a2 == 7)
        return acc - fx;
    memcpy(&k, &in->imm2, sizeof(k));
    scaled = (in->a2 == 5 || in->a2 == 6) ? fmod(fx, k)
             : (in->a2 & 1) ? fx / k : fx * k;
    return mb_osr_acc_is_sub(in->a2) ? acc - scaled : acc + scaled;
}
/* One single-read fused accumulate on already-guarded values.
 * Returns 1 when the result is a float (*fr set), 0 when it is an
 * exact int (*r set). Div/mul scaled kinds are float ops even on
 * int inputs. A mod kind with int accumulator/read and an integral
 * nonzero constant is exact int64 remainder: fmod of two integers
 * within 2^53 is that remainder, and a -0 remainder (negative
 * dividend, exact multiple) leaves an int accumulator unchanged,
 * exactly as JS acc +/- -0 does. Plain add/sub stay int while the
 * result is exact and within 2^53. Nothing is written here, so a
 * float result in int mode transitions before any mutation. */
static int mb_osr_is_int_double(double d);
static int mb_osr_acc_apply(MBOSRInstr *in, int64_t acc_v, double acc_fv,
                            int acc_isf, int64_t x, double fx, int isfx,
                            int64_t *r, double *fr)
{
    if ((in->a2 == 5 || in->a2 == 6) && !acc_isf && !isfx) {
        double k;
        memcpy(&k, &in->imm2, sizeof(k));
        if (k != 0 && mb_osr_is_int_double(k)) {
            int64_t rem = x % (int64_t)k;
            int64_t delta = in->a2 == 6 ? -rem : rem;
            if (!__builtin_add_overflow(acc_v, delta, r) &&
                *r <= MB_OSR_SAFE_MAX && *r >= -MB_OSR_SAFE_MAX)
                return 0;
        }
    } else if (!mb_osr_acc_is_scaled(in->a2) && !acc_isf && !isfx) {
        int ovf = in->a2 == 7
                      ? __builtin_sub_overflow(acc_v, x, r)
                      : __builtin_add_overflow(acc_v, x, r);
        if (!ovf && *r <= MB_OSR_SAFE_MAX && *r >= -MB_OSR_SAFE_MAX)
            return 0;
    }
    *fr = in->a2 ? mb_osr_acc_scaled(in, acc_fv, fx) : acc_fv + fx;
    return 1;
}

/* Two-read fused accumulate combine form (sk, see the opcode
 * comment). Scale ops: 0 div, 1 mul, 2 mod, 3 identity. */
static int mb_osr_two_mode(int sk) { return (sk >> 2) & 3; }
static double mb_osr_scale_op_apply(int op, double v, double k)
{
    if (op == 3)
        return v;
    return op == 0 ? v / k : op == 1 ? v * k : fmod(v, k);
}
/* One ELEM_OP_READ on already-guarded values, in JS order:
 * rhs scaled first, then old +/- rhs. Returns 1 for a float
 * result (*fr), 0 for an exact int (*r). Unscaled int+int and
 * mod-by-integral-nonzero stay int (a -0 remainder leaves an
 * int element unchanged, exactly as JS old +/- -0); div/mul
 * scaled forms are float ops even on int inputs. Nothing is
 * written here, so a float result in int mode transitions
 * before any mutation. */
static int mb_osr_elem_op_apply(MBOSRInstr *in, double k,
                                int64_t old_v, double old_fv,
                                int old_isf, int64_t y, double fy,
                                int isfy, int64_t *r, double *fr)
{
    int sub = (in->sk & 1) != 0;
    if (!old_isf && !isfy) {
        if (!(in->sk & 2)) {
            *r = sub ? old_v - y : old_v + y;
            return 0;
        }
        if (((in->sk >> 2) & 3) == 2 && k != 0 &&
            mb_osr_is_int_double(k)) {
            int64_t rem = y % (int64_t)k;
            *r = sub ? old_v - rem : old_v + rem;
            return 0;
        }
    }
    {
        double rhs = (in->sk & 2)
                         ? mb_osr_scale_op_apply((in->sk >> 2) & 3,
                                                 fy, k)
                         : fy;
        *fr = sub ? old_fv - rhs : old_fv + rhs;
    }
    return 1;
}
/* One two-read fused accumulate on already-guarded values, in JS
 * order: rhs = (x +/- y) scaled, or x scaled +/- y scaled, then
 * acc +/- rhs -- never reassociated to (acc + x) + y, which rounds
 * differently. Returns 1 for a float result (*fr), 0 for an exact
 * int (*r). Plain and mod-only scaled forms stay int while every
 * input is int, the scale constants are integral nonzero, and the
 * result is within 2^53 (a -0 remainder contributes 0 to an int
 * accumulator, exactly as JS acc +/- -0); div/mul scaled forms are
 * float ops even on int inputs. Nothing is written here. */
/* no_inline: keep the IR executor's switch compact; this runs
 * once per fused two-read accumulate on the IR/helper tiers and
 * never on the native SSE hot path. */
static int no_inline mb_osr_acc_apply2(MBOSRInstr *in,
                             const double *sc, int64_t acc_v,
                             double acc_fv, int acc_isf,
                             int64_t x, double fx, int isfx,
                             int64_t y, double fy, int isfy,
                             int64_t *r, double *fr)
{
    int sk = in->sk, mode = mb_osr_two_mode(sk);
    int inner_sub = (sk & 2) != 0, outer_sub = (sk & 1) != 0;
    if (!acc_isf && !isfx && !isfy) {
        int64_t rhs;
        int int_ok = 1;
        if (mode == 0) {
            rhs = inner_sub ? x - y : x + y;
        } else if (mode == 1) {
            double k;
            k = sc[0];
            if ((sk >> 4 & 3) == 2 && k != 0 &&
                mb_osr_is_int_double(k))
                rhs = (inner_sub ? x - y : x + y) % (int64_t)k;
            else
                int_ok = 0;
        } else {
            int op1 = sk >> 4 & 3, op2 = sk >> 6 & 3;
            double k1, k2;
            int64_t t1 = x, t2 = y;
            k1 = sc[0];
            k2 = sc[1];
            if (op1 == 2 && k1 != 0 && mb_osr_is_int_double(k1))
                t1 = x % (int64_t)k1;
            else if (op1 != 3)
                int_ok = 0;
            if (op2 == 2 && k2 != 0 && mb_osr_is_int_double(k2))
                t2 = y % (int64_t)k2;
            else if (op2 != 3)
                int_ok = 0;
            rhs = inner_sub ? t1 - t2 : t1 + t2;
        }
        if (int_ok) {
            int ovf = outer_sub
                          ? __builtin_sub_overflow(acc_v, rhs, r)
                          : __builtin_add_overflow(acc_v, rhs, r);
            if (!ovf && *r <= MB_OSR_SAFE_MAX &&
                *r >= -MB_OSR_SAFE_MAX)
                return 0;
        }
    }
    {
        double rhs;
        if (mode == 1)
            rhs = mb_osr_scale_op_apply(sk >> 4 & 3,
                                        inner_sub ? fx - fy : fx + fy,
                                        sc[0]);
        else if (mode == 2) {
            double t1 = mb_osr_scale_op_apply(sk >> 4 & 3, fx,
                                              sc[0]);
            double t2 = mb_osr_scale_op_apply(sk >> 6 & 3, fy,
                                              sc[1]);
            rhs = inner_sub ? t1 - t2 : t1 + t2;
        } else
            rhs = inner_sub ? fx - fy : fx + fy;
        *fr = outer_sub ? acc_fv - rhs : acc_fv + rhs;
    }
    return 1;
}
/* Can this two-read accumulate run the native int path (int
 * accumulator, int-tagged reads)? Plain always; scaled only when
 * every scale is mod by an integral nonzero constant (exact idiv
 * remainder, as in mb_osr_acc_apply2) or identity. */
static int mb_osr_acc2_int_native(MBOSRInstr *in, const double *sc)
{
    int mode = mb_osr_two_mode(in->sk);
    double k;
    if (mode == 0)
        return 1;
    if (mode == 1) {
        if ((in->sk >> 4 & 3) != 2)
            return 0;
        k = sc[0];
        return k != 0 && mb_osr_is_int_double(k);
    }
    {
        int op1 = in->sk >> 4 & 3, op2 = in->sk >> 6 & 3;
        double k2;
        k = sc[0];
        k2 = sc[1];
        return (op1 == 3 || (op1 == 2 && k != 0 &&
                             mb_osr_is_int_double(k))) &&
               (op2 == 3 || (op2 == 2 && k2 != 0 &&
                             mb_osr_is_int_double(k2)));
    }
}

/* One three-read fused accumulate on already-guarded values, in
 * JS order: rhs = ((x +/- y) +/- z) with optional each-read
 * scale, then acc +/- rhs -- never reassociated. Plain and
 * mod/identity each-scaled forms stay int while every input is
 * int, scale constants integral nonzero, and the final result
 * is within 2^53 (intermediates are exact int64: each term is
 * bounded by 2^53, so ((x+/-y)+/-z) and acc+/-rhs cannot
 * overflow int64; a -0 remainder contributes 0 to an int
 * accumulator exactly as in the two-read form). Div/mul scaled
 * forms are float ops. Nothing is written here, so a float
 * result in int mode transitions before any mutation. */
static int no_inline mb_osr_acc_apply3(MBOSRInstr *in,
                             const MBOSRMix3 *side, const double *sc,
                             int64_t acc_v, double acc_fv, int acc_isf,
                             int64_t x, double fx, int isfx,
                             int64_t y, double fy, int isfy,
                             int64_t z, double fz, int isfz,
                             int64_t *r, double *fr)
{
    int sk = in->sk;
    int sub1 = (sk & 2) != 0, sub2 = (sk & 4) != 0;
    int outer_sub = (sk & 1) != 0;
    if (!acc_isf && !isfx && !isfy && !isfz) {
        int64_t t[3] = { x, y, z }, rhs;
        int int_ok = 1;
        if (sk & 8) {
            int op[3] = { sk >> 4 & 3, sk >> 6 & 3, side->op3 };
            int k;
            for (k = 0; k < 3; k++) {
                if (op[k] == 2 && sc[k] != 0 &&
                    mb_osr_is_int_double(sc[k]))
                    t[k] = t[k] % (int64_t)sc[k];
                else if (op[k] != 3)
                    int_ok = 0;
            }
        }
        if (int_ok) {
            int ovf;
            rhs = sub1 ? t[0] - t[1] : t[0] + t[1];
            rhs = sub2 ? rhs - t[2] : rhs + t[2];
            ovf = outer_sub
                      ? __builtin_sub_overflow(acc_v, rhs, r)
                      : __builtin_add_overflow(acc_v, rhs, r);
            if (!ovf && *r <= MB_OSR_SAFE_MAX &&
                *r >= -MB_OSR_SAFE_MAX)
                return 0;
        }
    }
    {
        double t1 = fx, t2 = fy, t3 = fz, rhs;
        if (sk & 8) {
            t1 = mb_osr_scale_op_apply(sk >> 4 & 3, fx, sc[0]);
            t2 = mb_osr_scale_op_apply(sk >> 6 & 3, fy, sc[1]);
            t3 = mb_osr_scale_op_apply(side->op3, fz, sc[2]);
        }
        rhs = sub1 ? t1 - t2 : t1 + t2;
        rhs = sub2 ? rhs - t3 : rhs + t3;
        *fr = outer_sub ? acc_fv - rhs : acc_fv + rhs;
    }
    return 1;
}
/* Can this three-read accumulate run the native int path?
 * Plain always; each-scaled only mod-by-integral-nonzero or
 * identity per read (exact idiv remainder). */
static int mb_osr_acc3_int_native(MBOSRInstr *in,
                                  const MBOSRMix3 *side,
                                  const double *sc)
{
    int op[3], k;
    if (!(in->sk & 8))
        return 1;
    op[0] = in->sk >> 4 & 3;
    op[1] = in->sk >> 6 & 3;
    op[2] = side->op3;
    for (k = 0; k < 3; k++)
        if (op[k] != 3 &&
            !(op[k] == 2 && sc[k] != 0 &&
              mb_osr_is_int_double(sc[k])))
            return 0;
    return 1;
}

/* Numeric slot helpers: a numeric value is int64 exact (|v|<=2^53)
 * or a double. fv always mirrors the JS number. */
static int mb_osr_is_int_double(double d)
{
    return d == (double)(int64_t)d &&
           d <= (double)MB_OSR_SAFE_MAX &&
           d >= -(double)MB_OSR_SAFE_MAX &&
           !(d == 0 && signbit(d));
}
static int32_t mb_osr_to_int32(double d)
{
    double m;
    if (!(d == d) || d == 1.0/0.0 || d == -1.0/0.0)
        return 0;
    m = fmod(trunc(d), 4294967296.0);
    if (m < 0) m += 4294967296.0;
    if (m >= 2147483648.0) m -= 4294967296.0;
    return (int32_t)m;
}
static int mb_osr_cmp_f(int kind, double a, double b)
{
    switch (kind) {
    case 0: return a < b;
    case 1: return a <= b;
    case 2: return a > b;
    case 3: return a >= b;
    case 4: case 6: return a == b;
    default: return a != b;
    }
}

/* Read one cell at OSR entry. Returns 0 when the current value is
 * outside the subset (entry guard failure). */
static int mb_osr_snapshot_cell(MBJSContext *ctx, MBOSRCellDef *def,
                                MBJSValue *arg_buf, MBJSValue *var_buf,
                                MBJSVarRef **var_refs,
                                MBOSRCellState *st)
{
    MBJSValue v;
    st->v = 0;
    st->fv = 0;
    st->is_float = 0;
    st->obj = NULL;
    st->slot = NULL;
    st->is_obj = 0;
    st->is_undef = 0;
    st->dirty = 0;
    switch (def->kind) {
    case MB_OSR_CELL_LOC:
        st->slot = &var_buf[def->idx];
        v = var_buf[def->idx];
        break;
    case MB_OSR_CELL_ARG:
        st->slot = &arg_buf[def->idx];
        v = arg_buf[def->idx];
        break;
    case MB_OSR_CELL_VARREF:
        if (!var_refs[def->idx] || !var_refs[def->idx]->pvalue)
            return 0;
        st->slot = var_refs[def->idx]->pvalue;
        v = *st->slot;
        break;
    default: { /* global: probe the binding directly, no getter runs */
        MBJSObject *p;
        MBJSShapeProperty *prs;
        MBJSProperty *pr;
        p = MBJS_VALUE_GET_OBJ(ctx->global_var_obj);
        prs = find_own_property_ic(ctx->rt, &pr, p, def->atom);
        if (!prs) {
            p = MBJS_VALUE_GET_OBJ(ctx->global_obj);
            prs = find_own_property_ic(ctx->rt, &pr, p, def->atom);
        }
        if (!prs)
            return 0; /* would throw / be created: interpreter owns it */
        if (prs->flags & MBJS_PROP_TMASK)
            return 0; /* getter/varref/autoinit */
        if (def->written && !(prs->flags & MBJS_PROP_WRITABLE))
            return 0; /* const / read-only: put_var must throw */
        st->slot = &pr->u.value;
        v = pr->u.value;
        break;
    }
    }
    if (MBJS_VALUE_GET_TAG(v) == MBJS_TAG_INT) {
        st->v = MBJS_VALUE_GET_INT(v);
        st->fv = (double)st->v;
        return 1;
    }
    if (MBJS_TAG_IS_FLOAT64(MBJS_VALUE_GET_TAG(v))) {
        double d = MBJS_VALUE_GET_FLOAT64(v);
        st->fv = d;
        if (mb_osr_is_int_double(d)) {
            st->v = (int64_t)d;
        } else {
            st->is_float = 1;
            st->v = 0;
        }
        return 1;
    }
    if (MBJS_VALUE_GET_TAG(v) == MBJS_TAG_UNDEFINED &&
        def->undef_put) {
        st->is_undef = 1;
        return 1;
    }
    if (MBJS_VALUE_GET_TAG(v) == MBJS_TAG_OBJECT && !def->written) {
        st->is_obj = 1;
        st->obj = MBJS_VALUE_GET_OBJ(v);
        return 1;
    }
    return 0;
}

static MBJSValue mb_osr_value_of(int64_t v)
{
    if (v >= INT32_MIN && v <= INT32_MAX)
        return mbjs_int32((int32_t)v);
    return __JS_NewFloat64((double)v);
}

/* Commit dirty int cells back to their slots. Global cells go through
 * MBJS_SetGlobalVar so lexical/global-object semantics stay exact;
 * writability was probed at entry and no JS ran since, so it cannot
 * fail in practice. Returns 0 on exception. */
static int mb_osr_commit(MBJSContext *ctx, MBOSREntry *e,
                         MBOSRCellState *cells)
{
    int i;
    for (i = 0; i < e->n_cells; i++) {
        if (!cells[i].dirty || cells[i].is_obj)
            continue;
        {
            MBJSValue nv = cells[i].is_undef
                               ? MBJS_UNDEFINED
                               : cells[i].is_float
                               ? __JS_NewFloat64(cells[i].fv)
                               : mb_osr_value_of(cells[i].v);
            if (e->cells[i].kind == MB_OSR_CELL_GLOBAL) {
                if (MBJS_SetGlobalVar(ctx, e->cells[i].atom, nv, 0) < 0)
                    return 0;
            } else {
                set_value(ctx, cells[i].slot, nv);
            }
        }
        cells[i].dirty = 0;
    }
    return 1;
}

static int mb_osr_cmp(int kind, int64_t a, int64_t b)
{
    switch (kind) {
    case 0: return a < b;
    case 1: return a <= b;
    case 2: return a > b;
    case 3: return a >= b;
    case 4: return a == b;
    case 5: return a != b;
    case 6: return a == b;
    default: return a != b;
    }
}

/* Integer typed arrays in the OSR subset (BigInt and float typed
 * arrays deopt: their values are not exact int64 element loads). */
static int mb_osr_is_typed_int(int class_id)
{
    return class_id >= MBJS_CLASS_UINT8C_ARRAY &&
           class_id <= MBJS_CLASS_UINT32_ARRAY;
}
static int mb_osr_is_typed_float(int class_id)
{
    return class_id == MBJS_CLASS_FLOAT16_ARRAY ||
           class_id == MBJS_CLASS_FLOAT32_ARRAY ||
           class_id == MBJS_CLASS_FLOAT64_ARRAY;
}
static int mb_osr_is_typed_array(int class_id)
{
    return class_id >= MBJS_CLASS_UINT8C_ARRAY &&
           class_id <= MBJS_CLASS_FLOAT64_ARRAY;
}
/* Immutable backing buffer: element writes must deopt so the
 * interpreter produces the exact sloppy no-op / strict throw. */
static int mb_osr_typed_immutable(MBJSObject *p)
{
    MBJSTypedArray *ta = p->u.typed_array;
    if (!ta || !ta->buffer)
        return 1;
    return ta->buffer->u.array_buffer->immutable;
}

/* Read-only own-data int field with a shape+offset guard. The guard is
 * resolved on first use in this OSR entry and checked by shape pointer
 * afterwards; no JS runs inside the executor, so a shape cannot change
 * under us, and a different element shape simply re-resolves (and
 * deopts when the field is not an own int32 data property). */
static int mb_osr_field_read(MBJSContext *ctx, MBJSObject *p,
                             uint32_t atom, MBJSShape **guard_shape,
                             int *guard_offset, int64_t *out)
{
    MBJSProperty *pr;
    MBJSShapeProperty *prs;
    MBJSValue v;
    if (*guard_shape == p->shape && *guard_offset == -2) {
        /* Typed-array length guard: resolved earlier for this shape
         * (no own "length" shadow); count is maintained across
         * resize/detach by the buffer update path, 0 when OOB. */
        if (!mb_osr_is_typed_array(p->class_id))
            return 0;
        *out = (int64_t)p->u.array.count;
        return 1;
    }
    /* Arrays are exotic (length/index semantics) but an own data
     * property read (length) is plain; typed arrays only expose
     * length here; other exotic classes (proxy, ...) deopt. */
    if (p->is_exotic && p->class_id != MBJS_CLASS_ARRAY &&
        !(atom == MBJS_ATOM_length &&
          mb_osr_is_typed_array(p->class_id)))
        return 0;
    if (*guard_shape == p->shape && *guard_offset >= 0) {
        v = p->prop[*guard_offset].u.value;
        if (MBJS_VALUE_GET_TAG(v) != MBJS_TAG_INT)
            return 0;
        *out = MBJS_VALUE_GET_INT(v);
        return 1;
    }
    prs = find_own_property_ic(ctx->rt, &pr, p, atom);
    if (!prs) {
        if (atom == MBJS_ATOM_length &&
            mb_osr_is_typed_array(p->class_id)) {
            /* No own shadow: the prototype length accessor returns
             * the element count. Cache shape + -2 sentinel. */
            *guard_shape = p->shape;
            *guard_offset = -2;
            *out = (int64_t)p->u.array.count;
            return 1;
        }
        return 0;
    }
    if (prs->flags & MBJS_PROP_TMASK)
        return 0;
    v = pr->u.value;
    if (MBJS_VALUE_GET_TAG(v) != MBJS_TAG_INT)
        return 0;
    *guard_shape = p->shape;
    *guard_offset = (int)(pr - p->prop);
    *out = MBJS_VALUE_GET_INT(v);
    return 1;
}


/* Numeric field read: int32 or float64 own data property. */
static int mb_osr_field_read_num(MBJSContext *ctx, MBJSObject *p,
                                 uint32_t atom, MBJSShape **guard_shape,
                                 int *guard_offset, int64_t *out,
                                 double *fout, int *is_float)
{
    MBJSProperty *pr;
    MBJSShapeProperty *prs;
    MBJSValue v;
    *is_float = 0;
    if (*guard_shape == p->shape && *guard_offset == -2) {
        if (!mb_osr_is_typed_array(p->class_id))
            return 0;
        *out = (int64_t)p->u.array.count;
        *fout = (double)*out;
        return 1;
    }
    if (p->is_exotic && p->class_id != MBJS_CLASS_ARRAY &&
        !(atom == MBJS_ATOM_length &&
          mb_osr_is_typed_array(p->class_id)))
        return 0;
    if (*guard_shape == p->shape && *guard_offset >= 0) {
        v = p->prop[*guard_offset].u.value;
    } else {
        prs = find_own_property_ic(ctx->rt, &pr, p, atom);
        if (!prs) {
            if (atom == MBJS_ATOM_length &&
                mb_osr_is_typed_array(p->class_id)) {
                *guard_shape = p->shape;
                *guard_offset = -2;
                *out = (int64_t)p->u.array.count;
                *fout = (double)*out;
                return 1;
            }
            return 0;
        }
        if (prs->flags & MBJS_PROP_TMASK)
            return 0;
        v = pr->u.value;
        *guard_shape = p->shape;
        *guard_offset = (int)(pr - p->prop);
    }
    if (MBJS_VALUE_GET_TAG(v) == MBJS_TAG_INT) {
        *out = MBJS_VALUE_GET_INT(v);
        *fout = (double)*out;
        return 1;
    }
    if (MBJS_TAG_IS_FLOAT64(MBJS_VALUE_GET_TAG(v))) {
        double d = MBJS_VALUE_GET_FLOAT64(v);
        *fout = d;
        if (mb_osr_is_int_double(d)) {
            *out = (int64_t)d;
        } else {
            *is_float = 1;
            *out = 0;
        }
        return 1;
    }
    return 0;
}

#define MB_OSR_MAX_WRITE_LOG 64
/* Guarded own-data int field write. The old payload is appended to the
 * write log before storing, so a deopt/poll rollback can restore the
 * exact loop-head heap state in reverse order. Only int32 values are
 * written (tag stays int); anything else deopts to the interpreter. */
static int mb_osr_field_write(MBJSContext *ctx, MBJSObject *p,
                              uint32_t atom, MBJSShape **guard_shape,
                              int *guard_offset, int64_t value,
                              MBJSValue **log_slot, int64_t *log_old,
                              uint8_t *log_size, int *log_n)
{
    MBJSProperty *pr;
    MBJSShapeProperty *prs;
    if (value < INT32_MIN || value > INT32_MAX)
        return 0;
    if (p->is_exotic && p->class_id != MBJS_CLASS_ARRAY)
        return 0;
    if (p->class_id == MBJS_CLASS_ARRAY && atom == MBJS_ATOM_length)
        return 0; /* length write truncates/extends: interpreter owns it */
    if (*guard_shape == p->shape && *guard_offset >= 0) {
        pr = &p->prop[*guard_offset];
        if (MBJS_VALUE_GET_TAG(pr->u.value) != MBJS_TAG_INT)
            return 0;
    } else {
        prs = find_own_property_ic(ctx->rt, &pr, p, atom);
        if (!prs || (prs->flags & MBJS_PROP_TMASK) ||
            !(prs->flags & MBJS_PROP_WRITABLE) ||
            MBJS_VALUE_GET_TAG(pr->u.value) != MBJS_TAG_INT)
            return 0;
        *guard_shape = p->shape;
        *guard_offset = (int)(pr - p->prop);
    }
    if (*log_n >= MB_OSR_MAX_WRITE_LOG)
        return 0;
    log_slot[*log_n] = &pr->u.value;
    log_old[*log_n] = MBJS_VALUE_GET_INT(pr->u.value);
    log_size[*log_n] = 0; /* dword MBJSValue payload */
    (*log_n)++;
    pr->u.value.u.uint64 = (uint32_t)(int32_t)value;
    return 1;
}

/* Restore logged heap writes in reverse. log_size 0/4 is a dword
 * payload (field / plain element / Int32 element); 1 and 2 are the
 * narrow typed-array element widths. */
/* log_size: 0 dword payload, 1/2 narrow typed, 4 float32 raw,
 * 8 full MBJSValue (log_old_val), 9 float64 raw (log_old_f). */
static void mb_osr_log_restore(MBJSValue **log_slot, int64_t *log_old,
                               uint8_t *log_size, int log_n,
                               double *log_old_f, MBJSValue *log_old_val)
{
    int i;
    for (i = log_n - 1; i >= 0; i--) {
        if (log_size[i] == 1)
            *(uint8_t *)log_slot[i] = (uint8_t)log_old[i];
        else if (log_size[i] == 2)
            *(uint16_t *)log_slot[i] = (uint16_t)log_old[i];
        else if (log_size[i] == 4) {
            float f = (float)log_old_f[i];
            memcpy(log_slot[i], &f, sizeof(f));
        } else if (log_size[i] == 8)
            *log_slot[i] = log_old_val[i];
        else if (log_size[i] == 9)
            memcpy(log_slot[i], &log_old_f[i], sizeof(double));
        else
            log_slot[i]->u.uint64 = (uint32_t)(int32_t)log_old[i];
    }
}

static int mb_osr_array_field_read(MBJSContext *ctx, MBOSRCellState *cells,
                                   int base_cell, int64_t idx,
                                   uint32_t atom, MBJSShape **guard_shape,
                                   int *guard_offset, int64_t *out)
{
    MBJSObject *base = cells[base_cell].obj;
    MBJSValue elem;
    MBJSObject *ep;
    if (!cells[base_cell].is_obj || !base ||
        base->class_id != MBJS_CLASS_ARRAY || idx < 0 ||
        idx >= (int64_t)base->u.array.count)
        return 0;
    elem = base->u.array.u.values[idx];
    if (MBJS_VALUE_GET_TAG(elem) != MBJS_TAG_OBJECT)
        return 0;
    ep = MBJS_VALUE_GET_OBJ(elem);
    if (likely(*guard_shape == ep->shape && *guard_offset >= 0)) {
        MBJSValue fv = ep->prop[*guard_offset].u.value;
        if (MBJS_VALUE_GET_TAG(fv) != MBJS_TAG_INT)
            return 0;
        *out = MBJS_VALUE_GET_INT(fv);
        return 1;
    }
    return mb_osr_field_read(ctx, ep, atom, guard_shape, guard_offset, out);
}



/* Guarded int element read on a fast array or an integer typed
 * array. Anything else (slow array after hole/accessor/freeze
 * conversion, out of bounds, non-int element, prototype element,
 * detached/OOB typed array whose count was zeroed) deopts: the
 * interpreter then runs the exact [[Get]] including getters and
 * prototype lookup. */
static int mb_osr_elem_read(MBJSObject *base, int64_t idx, int64_t *out)
{
    MBJSValue elem;
    if (!base || idx < 0 || idx >= (int64_t)base->u.array.count)
        return 0;
    switch (base->class_id) {
    case MBJS_CLASS_ARRAY:
        if (!base->fast_array)
            return 0;
        elem = base->u.array.u.values[idx];
        if (MBJS_VALUE_GET_TAG(elem) != MBJS_TAG_INT)
            return 0;
        *out = MBJS_VALUE_GET_INT(elem);
        return 1;
    case MBJS_CLASS_UINT8C_ARRAY:
    case MBJS_CLASS_UINT8_ARRAY:
        *out = base->u.array.u.uint8_ptr[idx];
        return 1;
    case MBJS_CLASS_INT8_ARRAY:
        *out = base->u.array.u.int8_ptr[idx];
        return 1;
    case MBJS_CLASS_UINT16_ARRAY:
        *out = base->u.array.u.uint16_ptr[idx];
        return 1;
    case MBJS_CLASS_INT16_ARRAY:
        *out = base->u.array.u.int16_ptr[idx];
        return 1;
    case MBJS_CLASS_INT32_ARRAY:
        *out = base->u.array.u.int32_ptr[idx];
        return 1;
    case MBJS_CLASS_UINT32_ARRAY:
        *out = (int64_t)base->u.array.u.uint32_ptr[idx];
        return 1;
    default:
        return 0;
    }
}

/* Guarded int element write. Plain arrays: in-bounds own int32
 * element of a fast array only (append, hole, accessor,
 * frozen/non-writable all either converted the array to slow form or
 * fail the tag/bounds guard and deopt to the exact [[Set]]).
 * Integer typed arrays: in-bounds element of a mutable buffer, with
 * the exact JS conversion applied here (modulo wrap, Uint8Clamped
 * clamp) so out-of-range values never need a deopt. Old payload
 * logged (with its byte width) like field writes so deopt/poll
 * rollback restores the loop-head heap state. */
static int mb_osr_elem_write(MBJSObject *base, int64_t idx, int64_t value,
                             MBJSValue **log_slot, int64_t *log_old,
                             uint8_t *log_size, int *log_n)
{
    MBJSValue *slot;
    int64_t old;
    uint8_t width;
    if (!base || idx < 0 || idx >= (int64_t)base->u.array.count ||
        *log_n >= MB_OSR_MAX_WRITE_LOG)
        return 0;
    switch (base->class_id) {
    case MBJS_CLASS_ARRAY:
        if (!base->fast_array || value < INT32_MIN || value > INT32_MAX)
            return 0;
        slot = &base->u.array.u.values[idx];
        if (MBJS_VALUE_GET_TAG(*slot) != MBJS_TAG_INT)
            return 0;
        old = MBJS_VALUE_GET_INT(*slot);
        width = 0;
        log_slot[*log_n] = slot;
        log_old[*log_n] = old;
        log_size[*log_n] = width;
        (*log_n)++;
        slot->u.uint64 = (uint32_t)(int32_t)value;
        return 1;
    case MBJS_CLASS_UINT8C_ARRAY:
    case MBJS_CLASS_UINT8_ARRAY:
    case MBJS_CLASS_INT8_ARRAY:
    case MBJS_CLASS_UINT16_ARRAY:
    case MBJS_CLASS_INT16_ARRAY:
    case MBJS_CLASS_INT32_ARRAY:
    case MBJS_CLASS_UINT32_ARRAY:
        if (mb_osr_typed_immutable(base))
            return 0;
        break;
    default:
        return 0;
    }
    /* Typed store: log the old element at its native width, then
     * store the converted value. Conversion of an exact int64 is
     * ToIntegerOrInfinity followed by the per-type modulo/clamp. */
    switch (base->class_id) {
    case MBJS_CLASS_UINT8C_ARRAY: {
        uint8_t *q = &base->u.array.u.uint8_ptr[idx];
        int64_t v = value < 0 ? 0 : value > 255 ? 255 : value;
        log_slot[*log_n] = (MBJSValue *)q;
        log_old[*log_n] = *q;
        log_size[*log_n] = 1;
        (*log_n)++;
        *q = (uint8_t)v;
        return 1;
    }
    case MBJS_CLASS_UINT8_ARRAY:
    case MBJS_CLASS_INT8_ARRAY: {
        uint8_t *q = &base->u.array.u.uint8_ptr[idx];
        log_slot[*log_n] = (MBJSValue *)q;
        log_old[*log_n] = *q;
        log_size[*log_n] = 1;
        (*log_n)++;
        *q = (uint8_t)value;
        return 1;
    }
    case MBJS_CLASS_UINT16_ARRAY:
    case MBJS_CLASS_INT16_ARRAY: {
        uint16_t *q = &base->u.array.u.uint16_ptr[idx];
        log_slot[*log_n] = (MBJSValue *)q;
        log_old[*log_n] = *q;
        log_size[*log_n] = 2;
        (*log_n)++;
        *q = (uint16_t)value;
        return 1;
    }
    default: { /* INT32 / UINT32 */
        uint32_t *q = &base->u.array.u.uint32_ptr[idx];
        log_slot[*log_n] = (MBJSValue *)q;
        log_old[*log_n] = (int32_t)*q;
        log_size[*log_n] = 0; /* dword restore */
        (*log_n)++;
        *q = (uint32_t)value;
        return 1;
    }
    }
}

/* Numeric element read: plain int/float element, integer typed
 * array, or Float16/32/64 typed array. */
static int mb_osr_elem_read_num(MBJSObject *base, int64_t idx,
                                int64_t *out, double *fout, int *is_float)
{
    *is_float = 0;
    if (!base || idx < 0 || idx >= (int64_t)base->u.array.count)
        return 0;
    if (base->class_id == MBJS_CLASS_ARRAY) {
        MBJSValue elem;
        if (!base->fast_array)
            return 0;
        elem = base->u.array.u.values[idx];
        if (MBJS_VALUE_GET_TAG(elem) == MBJS_TAG_INT) {
            *out = MBJS_VALUE_GET_INT(elem);
            *fout = (double)*out;
            return 1;
        }
        if (MBJS_TAG_IS_FLOAT64(MBJS_VALUE_GET_TAG(elem))) {
            double d = MBJS_VALUE_GET_FLOAT64(elem);
            *fout = d;
            if (mb_osr_is_int_double(d))
                *out = (int64_t)d;
            else { *is_float = 1; *out = 0; }
            return 1;
        }
        return 0;
    }
    if (base->class_id == MBJS_CLASS_FLOAT64_ARRAY) {
        double d = base->u.array.u.double_ptr[idx];
        *fout = d;
        if (mb_osr_is_int_double(d))
            *out = (int64_t)d;
        else { *is_float = 1; *out = 0; }
        return 1;
    }
    if (base->class_id == MBJS_CLASS_FLOAT32_ARRAY) {
        double d = (double)base->u.array.u.float_ptr[idx];
        *fout = d;
        if (mb_osr_is_int_double(d))
            *out = (int64_t)d;
        else { *is_float = 1; *out = 0; }
        return 1;
    }
    if (base->class_id == MBJS_CLASS_FLOAT16_ARRAY) {
        double d = fromfp16(base->u.array.u.fp16_ptr[idx]);
        *fout = d;
        if (mb_osr_is_int_double(d))
            *out = (int64_t)d;
        else { *is_float = 1; *out = 0; }
        return 1;
    }
    if (mb_osr_elem_read(base, idx, out)) {
        *fout = (double)*out;
        return 1;
    }
    return 0;
}

static int mb_osr_array_field_read_num(MBJSContext *ctx,
                                       MBOSRCellState *cells,
                                       int base_cell, int64_t idx,
                                       uint32_t atom,
                                       MBJSShape **guard_shape,
                                       int *guard_offset, int64_t *out,
                                       double *fout, int *is_float)
{
    MBJSObject *base = cells[base_cell].obj;
    MBJSValue elem;
    if (!cells[base_cell].is_obj || !base ||
        base->class_id != MBJS_CLASS_ARRAY || idx < 0 ||
        idx >= (int64_t)base->u.array.count)
        return 0;
    elem = base->u.array.u.values[idx];
    if (MBJS_VALUE_GET_TAG(elem) != MBJS_TAG_OBJECT)
        return 0;
    return mb_osr_field_read_num(ctx, MBJS_VALUE_GET_OBJ(elem), atom,
                                 guard_shape, guard_offset, out, fout,
                                 is_float);
}

/* One side of a mixed-kind fused accumulate (kind 1 array-field,
 * 2 local-field, 3 element, 4 plain cell), guarded exactly as
 * the same-kind ops guard that read. idx/idx_bad carry the index
 * cell's value and float/object state from whichever tier calls;
 * kinds 2/4 ignore them. Kind 4 here reads the IR cell state;
 * the native helper intercepts kind 4 before calling this,
 * because a numeric cell's current value lives in the native
 * state arrays, not the entry snapshot in cells[]. Returns 0 to
 * deopt; a getter-shaped miss deopts transactionally, so the
 * getter runs exactly once, in the interpreter. */
static int mb_osr_mix_read_num(MBJSContext *ctx, MBOSRCellState *cells,
                               int kind, int a, int64_t idx, int idx_bad,
                               int64_t imm, uint32_t atom,
                               MBJSShape **guard_shape, int *guard_offset,
                               int64_t *out, double *fout, int *is_float)
{
    if (kind == 1) {
        if (idx_bad)
            return 0;
        return mb_osr_array_field_read_num(ctx, cells, a, idx + imm,
                                           atom, guard_shape,
                                           guard_offset, out, fout,
                                           is_float);
    }
    if (kind == 2) {
        if (!cells[a].is_obj || !cells[a].obj)
            return 0;
        return mb_osr_field_read_num(ctx, cells[a].obj, atom,
                                     guard_shape, guard_offset, out,
                                     fout, is_float);
    }
    if (kind == 4) {
        if (cells[a].is_obj || cells[a].is_undef)
            return 0;
        *out = cells[a].v;
        *fout = cells[a].fv;
        *is_float = cells[a].is_float;
        return 1;
    }
    if (!cells[a].is_obj || idx_bad)
        return 0;
    return mb_osr_elem_read_num(cells[a].obj, idx + imm, out, fout,
                                is_float);
}

/* Numeric element write with transactional log. Plain array slot
 * must currently hold int/float; the stored value is int32 when the
 * result is an exact int32 (keeps the fast path), else float64.
 * Typed arrays apply exact JS conversion. */
static int mb_osr_elem_write_num(MBJSObject *base, int64_t idx,
                                 int64_t value, double fvalue,
                                 int is_float,
                                 MBJSValue **log_slot, int64_t *log_old,
                                 uint8_t *log_size, int *log_n,
                                 double *log_old_f,
                                 MBJSValue *log_old_val)
{
    if (!base || idx < 0 || idx >= (int64_t)base->u.array.count ||
        *log_n >= MB_OSR_MAX_WRITE_LOG)
        return 0;
    if (base->class_id == MBJS_CLASS_ARRAY) {
        MBJSValue *slot;
        if (!base->fast_array)
            return 0;
        slot = &base->u.array.u.values[idx];
        if (MBJS_VALUE_GET_TAG(*slot) != MBJS_TAG_INT &&
            !MBJS_TAG_IS_FLOAT64(MBJS_VALUE_GET_TAG(*slot)))
            return 0;
        log_slot[*log_n] = slot;
        log_old_val[*log_n] = *slot;
        log_size[*log_n] = 8;
        (*log_n)++;
        if (!is_float && value >= INT32_MIN && value <= INT32_MAX)
            *slot = mbjs_int32((int32_t)value);
        else
            *slot = __JS_NewFloat64(is_float ? fvalue
                                             : (double)value);
        return 1;
    }
    if (mb_osr_is_typed_float(base->class_id)) {
        /* An int value's double mirror is not maintained on every
         * tier (the native int variant's fstack is stale), so the
         * stored double derives from value when !is_float. */
        double wv = is_float ? fvalue : (double)value;
        if (mb_osr_typed_immutable(base))
            return 0;
        if (base->class_id == MBJS_CLASS_FLOAT64_ARRAY) {
            double *q = &base->u.array.u.double_ptr[idx];
            log_slot[*log_n] = (MBJSValue *)q;
            log_old_f[*log_n] = *q;
            log_size[*log_n] = 9;
            (*log_n)++;
            *q = wv;
            return 1;
        }
        if (base->class_id == MBJS_CLASS_FLOAT32_ARRAY) {
            float *q = &base->u.array.u.float_ptr[idx];
            log_slot[*log_n] = (MBJSValue *)q;
            log_old_f[*log_n] = (double)*q;
            log_size[*log_n] = 4;
            (*log_n)++;
            *q = (float)wv;
            return 1;
        }
        return 0; /* Float16 write: interpreter owns rounding */
    }
    if (mb_osr_is_typed_int(base->class_id)) {
        int64_t iv;
        if (!is_float) {
            iv = value;
        } else if (!(fvalue == fvalue) ||
                   fvalue == 1.0/0.0 || fvalue == -1.0/0.0) {
            iv = 0; /* ToIntegerOrInfinity then modulo: NaN/Inf -> 0 */
            if (base->class_id == MBJS_CLASS_UINT8C_ARRAY)
                iv = 0;
        } else if (base->class_id == MBJS_CLASS_UINT8C_ARRAY) {
            double d = fvalue;
            iv = d <= 0 ? 0 : d >= 255 ? 255 : (int64_t)rint(d);
        } else {
            /* exact modulo conversion for |d| < 2^63; larger values
             * are multiples of a large power of two, hence 0 mod
             * 2^8/2^16, and mod 2^32 via fmod for the rest */
            double m = fmod(trunc(fvalue), 4294967296.0);
            iv = (int64_t)m;
        }
        return mb_osr_elem_write(base, idx, iv, log_slot, log_old,
                                 log_size, log_n);
    }
    return 0;
}

/* Numeric field write: own writable int/float data property. */
static int mb_osr_field_write_num(MBJSContext *ctx, MBJSObject *p,
                                  uint32_t atom, MBJSShape **guard_shape,
                                  int *guard_offset, int64_t value,
                                  double fvalue, int is_float,
                                  MBJSValue **log_slot, int64_t *log_old,
                                  uint8_t *log_size, int *log_n,
                                  double *log_old_f,
                                  MBJSValue *log_old_val)
{
    MBJSProperty *pr;
    MBJSShapeProperty *prs;
    if (p->is_exotic && p->class_id != MBJS_CLASS_ARRAY)
        return 0;
    if (p->class_id == MBJS_CLASS_ARRAY && atom == MBJS_ATOM_length)
        return 0;
    if (*guard_shape == p->shape && *guard_offset >= 0) {
        pr = &p->prop[*guard_offset];
        if (MBJS_VALUE_GET_TAG(pr->u.value) != MBJS_TAG_INT &&
            !MBJS_TAG_IS_FLOAT64(MBJS_VALUE_GET_TAG(pr->u.value)))
            return 0;
    } else {
        prs = find_own_property_ic(ctx->rt, &pr, p, atom);
        if (!prs || (prs->flags & MBJS_PROP_TMASK) ||
            !(prs->flags & MBJS_PROP_WRITABLE) ||
            (MBJS_VALUE_GET_TAG(pr->u.value) != MBJS_TAG_INT &&
             !MBJS_TAG_IS_FLOAT64(MBJS_VALUE_GET_TAG(pr->u.value))))
            return 0;
        *guard_shape = p->shape;
        *guard_offset = (int)(pr - p->prop);
    }
    if (*log_n >= MB_OSR_MAX_WRITE_LOG)
        return 0;
    log_slot[*log_n] = &pr->u.value;
    log_old_val[*log_n] = pr->u.value;
    log_size[*log_n] = 8;
    (*log_n)++;
    if (!is_float && value >= INT32_MIN && value <= INT32_MAX)
        pr->u.value = mbjs_int32((int32_t)value);
    else
        pr->u.value = __JS_NewFloat64(is_float ? fvalue
                                                : (double)value);
    return 1;
}

/* ---- Native OSR tier (x86-64 POSIX) ----------------------------------
 * The IR executor above is the portable tier. On x86-64 POSIX the same
 * translated IR is additionally compiled once to native code: cells and
 * the operand stack live in a flat state block, arithmetic carries the
 * same overflow / 2^53 / -0 deopt guards, field reads call back into
 * the same shape-guarded C helpers, and exit/deopt/poll return codes
 * hand control back to mb_osr_execute, which owns snapshot, rollback
 * and commit exactly as for the IR tier. Loops using reference or
 * stack-permute ops stay on the IR tier. MBJS_OSR_NATIVE=0 disables. */
#if defined(__x86_64__) && (defined(__linux__) || defined(__APPLE__))
#define MB_OSR_NATIVE 1
#include <sys/mman.h>
#include <stddef.h>
#else
#define MB_OSR_NATIVE 0
#endif

/* ---- Safe call inlining ----
 * A CALL_INLINE site guards callee identity (object + bytecode) at
 * OSR entry and translates the callee body once per identity. Only
 * pure numeric bytecode callees qualify: args/locals, constants,
 * arithmetic/compare/branch, drop/dup and return. Closure vars,
 * this/arguments/eval/super/new.target, field access, nested calls,
 * getters and non-numeric returns all reject, leaving the
 * interpreter exact. Missing args read as uninitialized and deopt;
 * extra args are ignored only because `arguments` is rejected. */
static int mb_osr_inline_cell(MBOSRInline *il, int kind, int idx)
{
    int i;
    for (i = 0; i < il->n_cells; i++)
        if (il->cells[i].kind == kind && il->cells[i].idx == idx)
            return i;
    if (il->n_cells >= MB_OSR_INLINE_MAX_CELLS)
        return -1;
    i = il->n_cells++;
    il->cells[i].kind = (uint8_t)kind;
    il->cells[i].written = 0;
    il->cells[i].idx = idx;
    il->cells[i].atom = 0;
    return i;
}

static int mb_osr_translate_inline(MBJSFunctionBytecode *b,
                                   MBOSRInline *il)
{
    const uint8_t *bc = b->byte_code_buf;
    int offsets[MB_OSR_INLINE_MAX_IR];
    int pc = 0, n = 0, i;
    if (b->func_kind != MBJS_FUNC_NORMAL ||
        !b->has_simple_parameter_list || b->need_home_object ||
        b->byte_code_len <= 0 || b->byte_code_len > 1024)
        return 0;
    il->n_cells = 0;
    while (pc < b->byte_code_len) {
        int op = bc[pc];
        MBOSRInstr *in;
        int size = 0;
        if (n >= MB_OSR_INLINE_MAX_IR)
            return 0;
        in = &il->ir[n];
        memset(in, 0, sizeof(*in));
        in->c = -1;
        in->t = -1;
        in->target = -1;
        in->target_exit = -1;
        offsets[n] = pc;
#define IL_CELL(kind_, idx_)                                            \
        do {                                                            \
            int cid_ = mb_osr_inline_cell(il, (kind_), (idx_));         \
            if (cid_ < 0)                                               \
                return 0;                                               \
            in->a = cid_;                                               \
        } while (0)
        switch (op) {
        case OP_get_arg0: case OP_get_arg1:
        case OP_get_arg2: case OP_get_arg3:
            if (op - OP_get_arg0 >= b->arg_count) return 0;
            in->op = MB_OSR_OP_GET;
            IL_CELL(MB_OSR_CELL_ARG, op - OP_get_arg0);
            size = 1;
            break;
        case OP_put_arg0: case OP_put_arg1:
        case OP_put_arg2: case OP_put_arg3:
            if (op - OP_put_arg0 >= b->arg_count) return 0;
            in->op = MB_OSR_OP_PUT;
            IL_CELL(MB_OSR_CELL_ARG, op - OP_put_arg0);
            size = 1;
            break;
        case OP_set_arg0: case OP_set_arg1:
        case OP_set_arg2: case OP_set_arg3:
            if (op - OP_set_arg0 >= b->arg_count) return 0;
            in->op = MB_OSR_OP_SET;
            IL_CELL(MB_OSR_CELL_ARG, op - OP_set_arg0);
            size = 1;
            break;
        case OP_get_loc0_loc1:
            /* Expand to GET loc0, GET loc1 (see main translate). */
            if (b->var_count < 2 || n + 1 >= MB_OSR_INLINE_MAX_IR)
                return 0;
            in->op = MB_OSR_OP_GET;
            IL_CELL(MB_OSR_CELL_LOC, 0);
            n++;
            in = &il->ir[n];
            memset(in, 0, sizeof(*in));
            in->c = -1;
            in->t = -1;
            in->target = -1;
            in->target_exit = -1;
            offsets[n] = pc;
            in->op = MB_OSR_OP_GET;
            IL_CELL(MB_OSR_CELL_LOC, 1);
            pc += 1;
            n++;
            continue;
        case OP_get_loc0: case OP_get_loc1:
        case OP_get_loc2: case OP_get_loc3:
            if (op - OP_get_loc0 >= b->var_count) return 0;
            in->op = MB_OSR_OP_GET;
            IL_CELL(MB_OSR_CELL_LOC, op - OP_get_loc0);
            size = 1;
            break;
        case OP_put_loc0: case OP_put_loc1:
        case OP_put_loc2: case OP_put_loc3:
            if (op - OP_put_loc0 >= b->var_count) return 0;
            in->op = MB_OSR_OP_PUT;
            IL_CELL(MB_OSR_CELL_LOC, op - OP_put_loc0);
            size = 1;
            break;
        case OP_set_loc0: case OP_set_loc1:
        case OP_set_loc2: case OP_set_loc3:
            if (op - OP_set_loc0 >= b->var_count) return 0;
            in->op = MB_OSR_OP_SET;
            IL_CELL(MB_OSR_CELL_LOC, op - OP_set_loc0);
            size = 1;
            break;
        case OP_get_arg: case OP_put_arg: case OP_set_arg:
            if (mb_osr_rd16(bc + pc + 1) >= b->arg_count) return 0;
            in->op = op == OP_get_arg ? MB_OSR_OP_GET
                     : op == OP_put_arg ? MB_OSR_OP_PUT : MB_OSR_OP_SET;
            IL_CELL(MB_OSR_CELL_ARG, mb_osr_rd16(bc + pc + 1));
            size = 3;
            break;
        case OP_get_loc: case OP_put_loc: case OP_set_loc:
        case OP_get_loc_check: case OP_put_loc_check:
            if (mb_osr_rd16(bc + pc + 1) >= b->var_count) return 0;
            in->op = (op == OP_get_loc || op == OP_get_loc_check)
                         ? MB_OSR_OP_GET
                     : (op == OP_put_loc || op == OP_put_loc_check)
                         ? MB_OSR_OP_PUT : MB_OSR_OP_SET;
            IL_CELL(MB_OSR_CELL_LOC, mb_osr_rd16(bc + pc + 1));
            size = 3;
            break;
        case OP_get_loc8: case OP_put_loc8: case OP_set_loc8:
            if (bc[pc + 1] >= b->var_count) return 0;
            in->op = op == OP_get_loc8 ? MB_OSR_OP_GET
                     : op == OP_put_loc8 ? MB_OSR_OP_PUT : MB_OSR_OP_SET;
            IL_CELL(MB_OSR_CELL_LOC, bc[pc + 1]);
            size = 2;
            break;
        case OP_inc_loc: case OP_dec_loc: case OP_add_loc:
            if (bc[pc + 1] >= b->var_count) return 0;
            in->op = op == OP_inc_loc ? MB_OSR_OP_INC_CELL
                     : op == OP_dec_loc ? MB_OSR_OP_DEC_CELL
                                        : MB_OSR_OP_ADD_CELL;
            IL_CELL(MB_OSR_CELL_LOC, bc[pc + 1]);
            size = 2;
            break;
        case OP_push_i32:
            in->op = MB_OSR_OP_PUSH;
            in->imm = (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_push_i16:
            in->op = MB_OSR_OP_PUSH;
            in->imm = (int16_t)mb_osr_rd16(bc + pc + 1);
            size = 3;
            break;
        case OP_push_i8:
            in->op = MB_OSR_OP_PUSH;
            in->imm = (int8_t)bc[pc + 1];
            size = 2;
            break;
        case OP_push_minus1: case OP_push_0: case OP_push_1:
        case OP_push_2: case OP_push_3: case OP_push_4:
        case OP_push_5: case OP_push_6: case OP_push_7:
            in->op = MB_OSR_OP_PUSH;
            in->imm = op - OP_push_0;
            size = 1;
            break;
        case OP_push_const: case OP_push_const8: {
            int idx = op == OP_push_const
                          ? (int)mb_osr_rd32(bc + pc + 1) : bc[pc + 1];
            MBJSValue v;
            if (idx < 0 || idx >= b->cpool_count)
                return 0;
            v = b->cpool[idx];
            in->op = MB_OSR_OP_PUSH;
            if (MBJS_VALUE_GET_TAG(v) == MBJS_TAG_INT) {
                in->imm = MBJS_VALUE_GET_INT(v);
            } else if (MBJS_TAG_IS_FLOAT64(MBJS_VALUE_GET_TAG(v))) {
                double d = MBJS_VALUE_GET_FLOAT64(v);
                if (mb_osr_is_int_double(d)) {
                    in->imm = (int64_t)d;
                } else {
                    in->op = MB_OSR_OP_PUSH_F;
                    memcpy(&in->imm, &d, sizeof(d));
                }
            } else {
                return 0;
            }
            size = op == OP_push_const ? 5 : 2;
            break;
        }
        case OP_add: in->op = MB_OSR_OP_ADD; size = 1; break;
        case OP_sub: in->op = MB_OSR_OP_SUB; size = 1; break;
        case OP_mul: in->op = MB_OSR_OP_MUL; size = 1; break;
        case OP_div: in->op = MB_OSR_OP_DIV; size = 1; break;
        case OP_mod: in->op = MB_OSR_OP_MOD; size = 1; break;
        case OP_neg: in->op = MB_OSR_OP_NEG; size = 1; break;
        case OP_inc: in->op = MB_OSR_OP_INC; size = 1; break;
        case OP_dec: in->op = MB_OSR_OP_DEC; size = 1; break;
        case OP_and: in->op = MB_OSR_OP_AND; size = 1; break;
        case OP_or:  in->op = MB_OSR_OP_OR;  size = 1; break;
        case OP_xor: in->op = MB_OSR_OP_XOR; size = 1; break;
        case OP_shl: in->op = MB_OSR_OP_SHL; size = 1; break;
        case OP_sar: in->op = MB_OSR_OP_SAR; size = 1; break;
        case OP_shr: in->op = MB_OSR_OP_SHR; size = 1; break;
        case OP_not: in->op = MB_OSR_OP_NOT; size = 1; break;
        case OP_lnot: in->op = MB_OSR_OP_LNOT; size = 1; break;
        case OP_lt:  in->op = MB_OSR_OP_CMP; in->a = 0; size = 1; break;
        case OP_lte: in->op = MB_OSR_OP_CMP; in->a = 1; size = 1; break;
        case OP_gt:  in->op = MB_OSR_OP_CMP; in->a = 2; size = 1; break;
        case OP_gte: in->op = MB_OSR_OP_CMP; in->a = 3; size = 1; break;
        case OP_eq:  in->op = MB_OSR_OP_CMP; in->a = 4; size = 1; break;
        case OP_neq: in->op = MB_OSR_OP_CMP; in->a = 5; size = 1; break;
        case OP_strict_eq:
            in->op = MB_OSR_OP_CMP; in->a = 6; size = 1; break;
        case OP_strict_neq:
            in->op = MB_OSR_OP_CMP; in->a = 7; size = 1; break;
        case OP_drop: in->op = MB_OSR_OP_DROP; size = 1; break;
        case OP_dup:  in->op = MB_OSR_OP_DUP;  size = 1; break;
        case OP_nop:  in->op = MB_OSR_OP_NOP;  size = 1; break;
        case OP_goto:
            in->op = MB_OSR_OP_GOTO;
            in->target_exit = pc + 1 + (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_goto16:
            in->op = MB_OSR_OP_GOTO;
            in->target_exit = pc + 1 + (int16_t)mb_osr_rd16(bc + pc + 1);
            size = 3;
            break;
        case OP_goto8:
            in->op = MB_OSR_OP_GOTO;
            in->target_exit = pc + 1 + (int8_t)bc[pc + 1];
            size = 2;
            break;
        case OP_if_false:
            in->op = MB_OSR_OP_IF_FALSE;
            in->target_exit = pc + 1 + (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_if_true:
            in->op = MB_OSR_OP_IF_TRUE;
            in->target_exit = pc + 1 + (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 5;
            break;
        case OP_if_false8:
            in->op = MB_OSR_OP_IF_FALSE;
            in->target_exit = pc + 1 + (int8_t)bc[pc + 1];
            size = 2;
            break;
        case OP_if_true8:
            in->op = MB_OSR_OP_IF_TRUE;
            in->target_exit = pc + 1 + (int8_t)bc[pc + 1];
            size = 2;
            break;
        case OP_cmp_if_false:
            in->op = MB_OSR_OP_CMP_IF_FALSE;
            in->a = mb_osr_rd16(bc + pc + 5);
            if (in->a > 7)
                return 0;
            in->target_exit = pc + 1 + (int32_t)mb_osr_rd32(bc + pc + 1);
            size = 7;
            break;
        case OP_return:
            in->op = MB_OSR_OP_RETURN;
            size = 1;
            break;
        default:
            return 0;
        }
#undef IL_CELL
        if (pc + size > b->byte_code_len)
            return 0;
        pc += size;
        n++;
    }
    if (pc != b->byte_code_len || n == 0)
        return 0;
    for (i = 0; i < n; i++) {
        MBOSRInstr *in = &il->ir[i];
        int t, j;
        if (in->op != MB_OSR_OP_GOTO && in->op != MB_OSR_OP_IF_FALSE &&
            in->op != MB_OSR_OP_IF_TRUE &&
            in->op != MB_OSR_OP_CMP_IF_FALSE)
            continue;
        t = in->target_exit;
        in->target = -1;
        for (j = 0; j < n; j++)
            if (offsets[j] == t) {
                in->target = j;
                break;
            }
        if (in->target < 0)
            return 0;
        in->target_exit = -1;
    }
    /* Stack-depth validation (all slots numeric). */
    {
        int depth[MB_OSR_INLINE_MAX_IR];
        int work[MB_OSR_INLINE_MAX_IR];
        int nw = 0, has_return = 0;
        for (i = 0; i < n; i++)
            depth[i] = -1;
        depth[0] = 0;
        work[nw++] = 0;
        while (nw > 0) {
            int idx = work[--nw];
            MBOSRInstr *in = &il->ir[idx];
            int d = depth[idx], pop = 0, push = 0;
            int succ[2], nsucc = 0, k;
            switch (in->op) {
            case MB_OSR_OP_PUSH: case MB_OSR_OP_PUSH_F:
            case MB_OSR_OP_GET:
                push = 1; break;
            case MB_OSR_OP_PUT: case MB_OSR_OP_DROP:
            case MB_OSR_OP_ADD_CELL:
            case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
                pop = 1; break;
            case MB_OSR_OP_SET: pop = 1; push = 1; break;
            case MB_OSR_OP_DUP: pop = 1; push = 2; break;
            case MB_OSR_OP_ADD: case MB_OSR_OP_SUB:
            case MB_OSR_OP_MUL: case MB_OSR_OP_DIV:
            case MB_OSR_OP_MOD: case MB_OSR_OP_AND:
            case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
            case MB_OSR_OP_SHL: case MB_OSR_OP_SAR:
            case MB_OSR_OP_SHR: case MB_OSR_OP_CMP:
                pop = 2; push = 1; break;
            case MB_OSR_OP_CMP_IF_FALSE: pop = 2; break;
            case MB_OSR_OP_NEG: case MB_OSR_OP_INC:
            case MB_OSR_OP_DEC: case MB_OSR_OP_NOT:
            case MB_OSR_OP_LNOT:
                pop = 1; push = 1; break;
            case MB_OSR_OP_RETURN:
                pop = 1; has_return = 1; break;
            default:
                break;
            }
            if (d < pop)
                return 0;
            d = d - pop + push;
            if (d > MB_OSR_MAX_STACK)
                return 0;
            if (in->op == MB_OSR_OP_RETURN) {
                /* terminal */
            } else if (in->op == MB_OSR_OP_GOTO) {
                succ[nsucc++] = in->target;
            } else {
                if (in->op == MB_OSR_OP_IF_FALSE ||
                    in->op == MB_OSR_OP_IF_TRUE ||
                    in->op == MB_OSR_OP_CMP_IF_FALSE)
                    succ[nsucc++] = in->target;
                if (idx + 1 >= n)
                    return 0; /* fall off the end: no return */
                succ[nsucc++] = idx + 1;
            }
            for (k = 0; k < nsucc; k++) {
                int s = succ[k];
                if (depth[s] < 0) {
                    depth[s] = d;
                    work[nw++] = s;
                } else if (depth[s] != d) {
                    return 0;
                }
            }
        }
        if (!has_return)
            return 0;
    }
    il->n_ir = n;
    return 1;
}

/* Execute an inlined callee. Args are numeric stack slots
 * [arg_base, arg_base+argc); result lands in the out params.
 * Returns 0 to deopt (uninitialized read, iteration cap). */
static int mb_osr_exec_inline(MBOSRInline *il, int argc,
                              int64_t *stack, double *fstack,
                              uint8_t *stack_float, int arg_base,
                              int64_t *out_v, double *out_f,
                              int *out_is_float)
{
    int64_t vals[MB_OSR_INLINE_MAX_CELLS];
    double fvals[MB_OSR_INLINE_MAX_CELLS];
    uint8_t cfloat[MB_OSR_INLINE_MAX_CELLS];
    uint8_t init[MB_OSR_INLINE_MAX_CELLS];
    int64_t st[MB_OSR_MAX_STACK];
    double fst[MB_OSR_MAX_STACK];
    uint8_t fflag[MB_OSR_MAX_STACK];
    int sp = 0, ip = 0, i;
    long steps = 0;
    for (i = 0; i < il->n_cells; i++) {
        vals[i] = 0;
        fvals[i] = 0;
        cfloat[i] = 0;
        init[i] = 0;
        if (il->cells[i].kind == MB_OSR_CELL_ARG &&
            il->cells[i].idx < argc) {
            int slot = arg_base + il->cells[i].idx;
            vals[i] = stack[slot];
            fvals[i] = stack_float[slot] ? fstack[slot]
                                         : (double)stack[slot];
            cfloat[i] = stack_float[slot];
            init[i] = 1;
        }
    }
#define IL_SET_CELL(c_, v_, fv_, isf_)                                  \
        do {                                                            \
            double fv2_ = (fv_);                                        \
            if ((isf_) && mb_osr_is_int_double(fv2_)) {                 \
                vals[c_] = (int64_t)fv2_;                               \
                fvals[c_] = fv2_;                                       \
                cfloat[c_] = 0;                                         \
            } else {                                                    \
                vals[c_] = (isf_) ? 0 : (v_);                           \
                fvals[c_] = (isf_) ? fv2_ : (double)(v_);               \
                cfloat[c_] = (uint8_t)(isf_);                           \
            }                                                           \
            init[c_] = 1;                                               \
        } while (0)
#define IL_SET_STACK(d_, v_, fv_, isf_)                                 \
        do {                                                            \
            double fv2_ = (fv_);                                        \
            if ((isf_) && mb_osr_is_int_double(fv2_)) {                 \
                st[d_] = (int64_t)fv2_;                                 \
                fst[d_] = fv2_;                                         \
                fflag[d_] = 0;                                          \
            } else {                                                    \
                st[d_] = (isf_) ? 0 : (v_);                             \
                fst[d_] = (isf_) ? fv2_ : (double)(v_);                 \
                fflag[d_] = (uint8_t)(isf_);                            \
            }                                                           \
        } while (0)
    for (;;) {
        MBOSRInstr *in;
        if (ip < 0 || ip >= il->n_ir || ++steps > 1000000)
            return 0;
        in = &il->ir[ip];
        switch (in->op) {
        case MB_OSR_OP_NOP:
            ip++;
            break;
        case MB_OSR_OP_PUSH:
            IL_SET_STACK(sp, in->imm, (double)in->imm, 0);
            sp++; ip++;
            break;
        case MB_OSR_OP_PUSH_F: {
            double fv;
            memcpy(&fv, &in->imm, sizeof(fv));
            IL_SET_STACK(sp, 0, fv, 1);
            sp++; ip++;
            break;
        }
        case MB_OSR_OP_GET:
            if (!init[in->a])
                return 0;
            IL_SET_STACK(sp, vals[in->a], fvals[in->a], cfloat[in->a]);
            sp++; ip++;
            break;
        case MB_OSR_OP_PUT:
            sp--;
            IL_SET_CELL(in->a, st[sp], fst[sp], fflag[sp]);
            ip++;
            break;
        case MB_OSR_OP_SET:
            IL_SET_CELL(in->a, st[sp - 1], fst[sp - 1], fflag[sp - 1]);
            ip++;
            break;
        case MB_OSR_OP_INC_CELL:
        case MB_OSR_OP_DEC_CELL:
            if (!init[in->a])
                return 0;
            IL_SET_CELL(in->a, 0,
                        fvals[in->a] +
                            (in->op == MB_OSR_OP_INC_CELL ? 1 : -1), 1);
            ip++;
            break;
        case MB_OSR_OP_ADD_CELL:
            if (!init[in->a])
                return 0;
            sp--;
            IL_SET_CELL(in->a, 0, fvals[in->a] + fst[sp], 1);
            ip++;
            break;
        case MB_OSR_OP_ADD: case MB_OSR_OP_SUB:
        case MB_OSR_OP_MUL: case MB_OSR_OP_DIV: {
            double a = fst[sp - 2], b = fst[sp - 1];
            double r = in->op == MB_OSR_OP_ADD ? a + b
                       : in->op == MB_OSR_OP_SUB ? a - b
                       : in->op == MB_OSR_OP_MUL ? a * b : a / b;
            IL_SET_STACK(sp - 2, 0, r, 1);
            sp--; ip++;
            break;
        }
        case MB_OSR_OP_MOD: {
            double r = fmod(fst[sp - 2], fst[sp - 1]);
            IL_SET_STACK(sp - 2, 0, r, 1);
            sp--; ip++;
            break;
        }
        case MB_OSR_OP_NEG:
            IL_SET_STACK(sp - 1, 0, -fst[sp - 1], 1);
            ip++;
            break;
        case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
            IL_SET_STACK(sp - 1, 0,
                         fst[sp - 1] +
                             (in->op == MB_OSR_OP_INC ? 1 : -1), 1);
            ip++;
            break;
        case MB_OSR_OP_AND: case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
        case MB_OSR_OP_SHL: case MB_OSR_OP_SAR:
        case MB_OSR_OP_SHR: {
            int32_t a = mb_osr_to_int32(fst[sp - 2]);
            int32_t b = mb_osr_to_int32(fst[sp - 1]);
            uint32_t sh = (uint32_t)b & 31;
            int64_t r;
            switch (in->op) {
            case MB_OSR_OP_AND: r = a & b; break;
            case MB_OSR_OP_OR:  r = a | b; break;
            case MB_OSR_OP_XOR: r = a ^ b; break;
            case MB_OSR_OP_SHL: r = (int32_t)((uint32_t)a << sh); break;
            case MB_OSR_OP_SAR: r = a >> sh; break;
            default:            r = (int64_t)((uint32_t)a >> sh); break;
            }
            IL_SET_STACK(sp - 2, r, (double)r, 0);
            sp--; ip++;
            break;
        }
        case MB_OSR_OP_NOT: {
            int64_t r = ~mb_osr_to_int32(fst[sp - 1]);
            IL_SET_STACK(sp - 1, r, (double)r, 0);
            ip++;
            break;
        }
        case MB_OSR_OP_LNOT: {
            double a = fst[sp - 1];
            int64_t r = (a == 0 || !(a == a)) ? 1 : 0;
            IL_SET_STACK(sp - 1, r, (double)r, 0);
            ip++;
            break;
        }
        case MB_OSR_OP_CMP: {
            int64_t r = mb_osr_cmp_f(in->a, fst[sp - 2], fst[sp - 1]);
            IL_SET_STACK(sp - 2, r, (double)r, 0);
            sp--; ip++;
            break;
        }
        case MB_OSR_OP_DROP:
            sp--; ip++;
            break;
        case MB_OSR_OP_DUP:
            st[sp] = st[sp - 1];
            fst[sp] = fst[sp - 1];
            fflag[sp] = fflag[sp - 1];
            sp++; ip++;
            break;
        case MB_OSR_OP_GOTO:
            ip = in->target;
            break;
        case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE: {
            double a = fst[--sp];
            int truthy = (a != 0 && a == a);
            ip = (in->op == MB_OSR_OP_IF_FALSE ? !truthy : truthy)
                     ? in->target : ip + 1;
            break;
        }
        case MB_OSR_OP_CMP_IF_FALSE: {
            int take = !mb_osr_cmp_f(in->a, fst[sp - 2], fst[sp - 1]);
            sp -= 2;
            ip = take ? in->target : ip + 1;
            break;
        }
        case MB_OSR_OP_RETURN:
            *out_v = st[sp - 1];
            *out_f = fst[sp - 1];
            *out_is_float = fflag[sp - 1];
            return 1;
        default:
            return 0;
        }
    }
#undef IL_SET_CELL
#undef IL_SET_STACK
}

typedef struct MBOSRNativeState {
    int64_t vals[MB_OSR_MAX_CELLS];
    int64_t save[MB_OSR_MAX_CELLS];
    int64_t stack[MB_OSR_MAX_STACK];
    double fvals[MB_OSR_MAX_CELLS];
    double fsave[MB_OSR_MAX_CELLS];
    double fstack[MB_OSR_MAX_STACK];
    uint8_t cell_float[MB_OSR_MAX_CELLS];
    uint8_t save_float[MB_OSR_MAX_CELLS];
    uint8_t cell_undef[MB_OSR_MAX_CELLS];
    uint8_t save_undef[MB_OSR_MAX_CELLS];
    uint8_t stack_float[MB_OSR_MAX_STACK];
    MBJSObject *objs[MB_OSR_MAX_CELLS];
    uint8_t dirty[MB_OSR_MAX_CELLS];
    uint8_t logged[MB_OSR_MAX_CELLS];
    uint8_t dirty_head[MB_OSR_MAX_CELLS];
    int64_t iters;
    int64_t helper_out;
    int32_t resume;     /* exit offset, or ip to re-enter after poll */
    int32_t pad;
    MBJSContext *ctx;
    MBOSREntry *entry;
    MBOSRCellState *cells;
    MBJSShape **guard_shape;
    int *guard_offset;
    MBJSShape **guard2_shape;
    int *guard2_offset;
    MBJSShape **guard3_shape;
    int *guard3_offset;
    double mix_scratch[2]; /* SSE fmod preserve slots (three-read) */
    MBJSObject *objstack[MB_OSR_MAX_STACK];
    MBJSValue *log_slot[MB_OSR_MAX_WRITE_LOG];
    int64_t log_old[MB_OSR_MAX_WRITE_LOG];
    double log_old_f[MB_OSR_MAX_WRITE_LOG];
    MBJSValue log_old_val[MB_OSR_MAX_WRITE_LOG];
    uint8_t log_size[MB_OSR_MAX_WRITE_LOG];
    int64_t log_n;
    double helper_fout;
    int64_t helper_is_float;
    MBJSObject *helper_obj;
    int64_t helper_idx; /* element index for stack-form element ops */
    int64_t helper_idx_float;
    uint8_t dirty_changed; /* a dirty bit was newly set this run */
    uint8_t int_mode;   /* running the int-specialized variant */
    /* Scratch for native-inlined callees (pure numeric, no JS runs,
     * one call at a time): arg/local cells + operand stack. */
    int64_t inline_vals[MB_OSR_INLINE_MAX_CELLS];
    int64_t inline_stack[MB_OSR_MAX_STACK];
    double inline_fvals[MB_OSR_INLINE_MAX_CELLS];
    double inline_fstack[MB_OSR_MAX_STACK];
    uint8_t inline_init[MB_OSR_INLINE_MAX_CELLS];
    int64_t inline_steps;
    /* Scaled-accumulate constants per ip, materialized once at
     * native entry (single-read imm2 in [ip][0], two-read
     * scale_const[ip] in [ip][0..2]). Every xmm register is
     * caller-saved in the SysV ABI, so a constant preloaded into
     * an xmm would die at the first helper/fmod/poll call; the
     * state block survives all of them, and divsd/mulsd take the
     * pool slot as a memory operand directly. */
    double const_pool[MB_OSR_MAX_INSTR][3];
} MBOSRNativeState;

#if MB_OSR_NATIVE
static int mb_osr_native_enabled(void)
{
    static int enabled = -1;
    if (enabled < 0) {
        const char *s = getenv("MBJS_OSR_NATIVE");
        enabled = (s && s[0] == '0') ? 0 : 1;
    }
    return enabled;
}

/* Native-state cell write with transactional logging (numeric). */
static void mb_osr_nat_write_cell(MBOSRNativeState *st, int c,
                                  int64_t v, double fv, int is_float)
{
    if (!st->logged[c]) {
        st->logged[c] = 1;
        st->save[c] = st->vals[c];
        st->fsave[c] = st->cell_float[c] ? st->fvals[c]
                                         : (double)st->vals[c];
        st->save_float[c] = st->cell_float[c];
        st->save_undef[c] = st->cell_undef[c];
    }
    st->cell_undef[c] = 0;
    if (is_float && mb_osr_is_int_double(fv)) {
        v = (int64_t)fv;
        is_float = 0;
    }
    st->vals[c] = is_float ? 0 : v;
    st->fvals[c] = is_float ? fv : (double)v;
    st->cell_float[c] = (uint8_t)is_float;
    st->dirty[c] = 1;
    st->dirty_changed = 1;
}
static double mb_osr_nat_cell_f(MBOSRNativeState *st, int c)
{
    return st->cell_float[c] ? st->fvals[c] : (double)st->vals[c];
}
static double mb_osr_nat_stack_f(MBOSRNativeState *st, int d)
{
    return st->stack_float[d] ? st->fstack[d] : (double)st->stack[d];
}
static void mb_osr_nat_stack_set(MBOSRNativeState *st, int d,
                                 int64_t v, double fv, int is_float)
{
    if (is_float && mb_osr_is_int_double(fv)) {
        v = (int64_t)fv;
        is_float = 0;
    }
    st->stack[d] = is_float ? 0 : v;
    st->fstack[d] = is_float ? fv : (double)v;
    st->stack_float[d] = (uint8_t)is_float;
}
/* Fused accumulate c +/- x (+/- y, optionally scaled) numeric;
 * t mirrors when >= 0. Returns 1, or 2 in int mode when the result
 * needs float semantics (nothing written yet: caller transitions
 * to the general variant and re-executes this op there). Order is
 * JS: rhs first, then c +/- rhs, never reassociated. */
static int mb_osr_nat_add_cell(MBOSRNativeState *st, MBOSRInstr *in,
                               const double *sc,
                               int64_t x, double fx, int isfx,
                               int64_t y, double fy, int isfy)
{
    int64_t r;
    if (isfy < 0) {
        /* single-read accumulate (plain/scaled/mod/sub) */
        double fr;
        if (mb_osr_acc_apply(in, st->vals[in->c],
                             mb_osr_nat_cell_f(st, in->c),
                             st->cell_float[in->c], x, fx, isfx,
                             &r, &fr)) {
            if (st->int_mode)
                return 2; /* float result: general variant owns it */
            mb_osr_nat_write_cell(st, in->c, 0, fr, 1);
            if (in->t >= 0)
                mb_osr_nat_write_cell(st, in->t, 0, fr, 1);
        } else {
            mb_osr_nat_write_cell(st, in->c, r, (double)r, 0);
            if (in->t >= 0)
                mb_osr_nat_write_cell(st, in->t, r, (double)r, 0);
        }
        return 1;
    }
    {
        double fr;
        if (mb_osr_acc_apply2(in, sc, st->vals[in->c],
                              mb_osr_nat_cell_f(st, in->c),
                              st->cell_float[in->c], x, fx, isfx,
                              y, fy, isfy, &r, &fr)) {
            if (st->int_mode)
                return 2; /* float result: general variant owns it */
            mb_osr_nat_write_cell(st, in->c, 0, fr, 1);
            if (in->t >= 0)
                mb_osr_nat_write_cell(st, in->t, 0, fr, 1);
        } else {
            mb_osr_nat_write_cell(st, in->c, r, (double)r, 0);
            if (in->t >= 0)
                mb_osr_nat_write_cell(st, in->t, r, (double)r, 0);
        }
    }
    return 1;
}

/* Three-read fused accumulate numeric; t mirrors when >= 0.
 * Returns 1, or 2 in int mode when the result needs float
 * semantics (nothing written yet). */
static int mb_osr_nat_add_cell3(MBOSRNativeState *st, MBOSRInstr *in,
                                const MBOSRMix3 *side,
                                const double *sc,
                                int64_t x, double fx, int isfx,
                                int64_t y, double fy, int isfy,
                                int64_t z, double fz, int isfz)
{
    int64_t r;
    double fr;
    if (mb_osr_acc_apply3(in, side, sc, st->vals[in->c],
                          mb_osr_nat_cell_f(st, in->c),
                          st->cell_float[in->c], x, fx, isfx,
                          y, fy, isfy, z, fz, isfz, &r, &fr)) {
        if (st->int_mode)
            return 2;
        mb_osr_nat_write_cell(st, in->c, 0, fr, 1);
        if (in->t >= 0)
            mb_osr_nat_write_cell(st, in->t, 0, fr, 1);
    } else {
        mb_osr_nat_write_cell(st, in->c, r, (double)r, 0);
        if (in->t >= 0)
            mb_osr_nat_write_cell(st, in->t, r, (double)r, 0);
    }
    return 1;
}
/* One mixed read side from native state. Kind 4 reads the
 * current numeric cell from vals/fvals/cell_float (the entry
 * snapshot in cells[] is stale for written cells); object or
 * undefined cells deopt. Other kinds go through the guarded
 * heap reads with the index cell's current value/float flag. */
static int mb_osr_nat_mix_read(MBOSRNativeState *st, int kind, int a,
                               int b, int64_t imm, uint32_t atom,
                               MBJSShape **guard_shape,
                               int *guard_offset, int64_t *out,
                               double *fout, int *is_float)
{
    if (kind == 4) {
        if (st->cells[a].is_obj || st->cell_undef[a])
            return 0;
        *out = st->vals[a];
        *fout = mb_osr_nat_cell_f(st, a);
        *is_float = st->cell_float[a];
        return 1;
    }
    return mb_osr_mix_read_num(st->ctx, st->cells, kind, a,
                               st->vals[b],
                               st->cell_float[b] ||
                                   st->cells[b].is_obj,
                               imm, atom, guard_shape, guard_offset,
                               out, fout, is_float);
}

/* Field/elem helper called from native code. Returns 1 on success.
 * Numeric results land in helper_out/helper_fout/helper_is_float;
 * fused accumulates write cells directly. */
static int mb_osr_native_field_impl(MBOSRNativeState *st, int ip)
{
    MBOSREntry *e = st->entry;
    MBOSRInstr *in = &e->ir[ip];
    int64_t out;
    double fout;
    int isf;
    /* helper_is_float is an input for write ops, an output for reads */
    if (in->op != MB_OSR_OP_FIELD_WRITE &&
        in->op != MB_OSR_OP_ELEM_WRITE)
        st->helper_is_float = 0;
    if (in->op == MB_OSR_OP_ARRAY_FIELD) {
        if (st->cell_float[in->b] ||
            !mb_osr_array_field_read_num(st->ctx, st->cells, in->a,
                                         st->vals[in->b] + in->imm,
                                         in->atom, &st->guard_shape[ip],
                                         &st->guard_offset[ip], &out,
                                         &fout, &isf))
            return 0;
        st->helper_out = out; st->helper_fout = fout;
        st->helper_is_float = isf;
        return 1;
    }
    if (in->op == MB_OSR_OP_LOC_FIELD) {
        if (!st->cells[in->a].is_obj || !st->cells[in->a].obj ||
            !mb_osr_field_read_num(st->ctx, st->cells[in->a].obj,
                                   in->atom, &st->guard_shape[ip],
                                   &st->guard_offset[ip], &out, &fout,
                                   &isf))
            return 0;
        st->helper_out = out; st->helper_fout = fout;
        st->helper_is_float = isf;
        return 1;
    }
    if (in->op == MB_OSR_OP_ADD_MIX2_CELL) {
        int64_t y; double fy; int isfy;
        if (st->cells[in->c].is_obj ||
            !mb_osr_nat_mix_read(st, in->rk1, in->a, in->b, in->imm,
                                 in->atom, &st->guard_shape[ip],
                                 &st->guard_offset[ip], &out, &fout,
                                 &isf) ||
            !mb_osr_nat_mix_read(st, in->rk2, in->a2, in->b2,
                                 in->imm2, in->atom2,
                                 &st->guard2_shape[ip],
                                 &st->guard2_offset[ip], &y, &fy,
                                 &isfy))
            return 0;
        return mb_osr_nat_add_cell(st, in, st->entry->scale_const[ip],
                                   out, fout, isf, y, fy, isfy);
    }
    if (in->op == MB_OSR_OP_ADD_MIX3_CELL) {
        MBOSRMix3 *side = &st->entry->mix3[ip];
        int64_t y, z; double fy, fz; int isfy, isfz;
        if (st->cells[in->c].is_obj ||
            !mb_osr_nat_mix_read(st, in->rk1, in->a, in->b, in->imm,
                                 in->atom, &st->guard_shape[ip],
                                 &st->guard_offset[ip], &out, &fout,
                                 &isf) ||
            !mb_osr_nat_mix_read(st, in->rk2, in->a2, in->b2,
                                 in->imm2, in->atom2,
                                 &st->guard2_shape[ip],
                                 &st->guard2_offset[ip], &y, &fy,
                                 &isfy) ||
            !mb_osr_nat_mix_read(st, side->rk3, side->a3, side->b3,
                                 side->imm3, side->atom3,
                                 &st->guard3_shape[ip],
                                 &st->guard3_offset[ip], &z, &fz,
                                 &isfz))
            return 0;
        return mb_osr_nat_add_cell3(st, in, side,
                                    st->entry->scale_const[ip],
                                    out, fout, isf, y, fy, isfy,
                                    z, fz, isfz);
    }
    if (in->op == MB_OSR_OP_ADD_FIELD2_CELL) {
        int64_t y; double fy; int isfy;
        if (st->cell_float[in->b] || st->cell_float[in->b2] ||
            !mb_osr_array_field_read_num(st->ctx, st->cells, in->a,
                                         st->vals[in->b] + in->imm,
                                         in->atom, &st->guard_shape[ip],
                                         &st->guard_offset[ip], &out,
                                         &fout, &isf) ||
            !mb_osr_array_field_read_num(st->ctx, st->cells, in->a2,
                                         st->vals[in->b2] + in->imm2,
                                         in->atom2,
                                         &st->guard2_shape[ip],
                                         &st->guard2_offset[ip], &y,
                                         &fy, &isfy))
            return 0;
        return mb_osr_nat_add_cell(st, in, st->entry->scale_const[ip],
                                   out, fout, isf, y, fy, isfy);
    }
    if (in->op == MB_OSR_OP_ADD_FIELD_CELL ||
        in->op == MB_OSR_OP_ADD_LOCFIELD_CELL ||
        in->op == MB_OSR_OP_ADD_LOCFIELD2_CELL) {
        int64_t y = 0; double fy = 0; int isfy = -1; /* single */
        if (in->op == MB_OSR_OP_ADD_FIELD_CELL) {
            if (st->cell_float[in->b] ||
                !mb_osr_array_field_read_num(st->ctx, st->cells, in->a,
                                             st->vals[in->b] + in->imm,
                                             in->atom,
                                             &st->guard_shape[ip],
                                             &st->guard_offset[ip], &out,
                                             &fout, &isf))
                return 0;
        } else {
            if (!st->cells[in->a].is_obj || !st->cells[in->a].obj ||
                !mb_osr_field_read_num(st->ctx, st->cells[in->a].obj,
                                       in->atom, &st->guard_shape[ip],
                                       &st->guard_offset[ip], &out,
                                       &fout, &isf))
                return 0;
            if (in->op == MB_OSR_OP_ADD_LOCFIELD2_CELL &&
                (!st->cells[in->a2].is_obj || !st->cells[in->a2].obj ||
                 !mb_osr_field_read_num(st->ctx, st->cells[in->a2].obj,
                                        in->atom2,
                                        &st->guard2_shape[ip],
                                        &st->guard2_offset[ip], &y,
                                        &fy, &isfy)))
                return 0;
        }
        return mb_osr_nat_add_cell(st, in, st->entry->scale_const[ip],
                                   out, fout, isf, y, fy, isfy);
    }
    if (in->op == MB_OSR_OP_GET_OBJ) {
        if (!st->cells[in->a].is_obj || !st->cells[in->a].obj)
            return 0;
        st->helper_obj = st->cells[in->a].obj;
        return 1;
    }
    if (in->op == MB_OSR_OP_ARRAY_ELEM) {
        MBJSObject *base = st->cells[in->a].obj;
        int64_t idx = st->vals[in->b] + in->imm;
        MBJSValue elem;
        if (!st->cells[in->a].is_obj || !base || st->cell_float[in->b] ||
            base->class_id != MBJS_CLASS_ARRAY || idx < 0 ||
            idx >= (int64_t)base->u.array.count)
            return 0;
        elem = base->u.array.u.values[idx];
        if (MBJS_VALUE_GET_TAG(elem) != MBJS_TAG_OBJECT)
            return 0;
        st->helper_obj = MBJS_VALUE_GET_OBJ(elem);
        return 1;
    }
    if (in->op == MB_OSR_OP_FIELD2_READ ||
        in->op == MB_OSR_OP_FIELD_READ) {
        if (!st->helper_obj ||
            !mb_osr_field_read_num(st->ctx, st->helper_obj, in->atom,
                                   &st->guard_shape[ip],
                                   &st->guard_offset[ip], &out, &fout,
                                   &isf))
            return 0;
        st->helper_out = out; st->helper_fout = fout;
        st->helper_is_float = isf;
        return 1;
    }
    if (in->op == MB_OSR_OP_FIELD_WRITE) {
        int log_n = (int)st->log_n;
        if (st->int_mode && st->helper_is_float)
            return 2;
        if (!st->helper_obj ||
            !mb_osr_field_write_num(st->ctx, st->helper_obj, in->atom,
                                    &st->guard_shape[ip],
                                    &st->guard_offset[ip],
                                    st->helper_out, st->helper_fout,
                                    (int)st->helper_is_float,
                                    st->log_slot, st->log_old,
                                    st->log_size, &log_n,
                                    st->log_old_f, st->log_old_val))
            return 0;
        st->log_n = log_n;
        return 1;
    }
    if (in->op == MB_OSR_OP_ARRAY_ELEM_INT) {
        if (!st->cells[in->a].is_obj || st->cell_float[in->b] ||
            !mb_osr_elem_read_num(st->cells[in->a].obj,
                                  st->vals[in->b] + in->imm, &out,
                                  &fout, &isf))
            return 0;
        st->helper_out = out; st->helper_fout = fout;
        st->helper_is_float = isf;
        return 1;
    }
    if (in->op == MB_OSR_OP_ADD_ELEM2_CELL) {
        int64_t y; double fy; int isfy;
        if (!st->cells[in->a].is_obj || !st->cells[in->a2].is_obj ||
            st->cell_float[in->b] || st->cell_float[in->b2] ||
            !mb_osr_elem_read_num(st->cells[in->a].obj,
                                  st->vals[in->b] + in->imm, &out,
                                  &fout, &isf) ||
            !mb_osr_elem_read_num(st->cells[in->a2].obj,
                                  st->vals[in->b2] + in->imm2, &y,
                                  &fy, &isfy))
            return 0;
        return mb_osr_nat_add_cell(st, in, st->entry->scale_const[ip],
                                   out, fout, isf, y, fy, isfy);
    }
    if (in->op == MB_OSR_OP_ADD_ELEM_CELL) {
        if (!st->cells[in->a].is_obj || st->cell_float[in->b] ||
            !mb_osr_elem_read_num(st->cells[in->a].obj,
                                  st->vals[in->b] + in->imm, &out,
                                  &fout, &isf))
            return 0;
        return mb_osr_nat_add_cell(st, in, NULL, out, fout, isf, 0, 0, -1);
    }
    if (in->op == MB_OSR_OP_PUSH_ELEM_REF) {
        if (!st->cells[in->a].is_obj || !st->cells[in->a].obj ||
            st->cell_float[in->b])
            return 0;
        st->helper_obj = st->cells[in->a].obj;
        st->helper_out = st->vals[in->b] + in->imm;
        return 1;
    }
    if (in->op == MB_OSR_OP_ELEM_READ) {
        if (st->helper_idx_float ||
            !mb_osr_elem_read_num(st->helper_obj, st->helper_idx, &out,
                                  &fout, &isf))
            return 0;
        st->helper_out = out; st->helper_fout = fout;
        st->helper_is_float = isf;
        return 1;
    }
    if (in->op == MB_OSR_OP_ELEM_WRITE) {
        int log_n = (int)st->log_n;
        if (st->int_mode && st->helper_is_float)
            return 2;
        if (st->helper_idx_float ||
            !mb_osr_elem_write_num(st->helper_obj, st->helper_idx,
                                   st->helper_out, st->helper_fout,
                                   (int)st->helper_is_float,
                                   st->log_slot, st->log_old,
                                   st->log_size, &log_n,
                                   st->log_old_f, st->log_old_val))
            return 0;
        st->log_n = log_n;
        return 1;
    }
    if (in->op == MB_OSR_OP_ELEM_ADD_IMM) {
        int log_n = (int)st->log_n;
        if (!st->cells[in->a].is_obj || st->cell_float[in->b] ||
            !mb_osr_elem_read_num(st->cells[in->a].obj,
                                  st->vals[in->b] + in->imm2, &out,
                                  &fout, &isf))
            return 0;
        if (st->int_mode && isf)
            return 2;
        if (!mb_osr_elem_write_num(st->cells[in->a].obj,
                                   st->vals[in->b] + in->imm2,
                                   out + in->imm,
                                   fout + (double)in->imm, isf,
                                   st->log_slot, st->log_old,
                                   st->log_size, &log_n,
                                   st->log_old_f, st->log_old_val))
            return 0;
        st->log_n = log_n;
        return 1;
    }
    if (in->op == MB_OSR_OP_ELEM_OP_READ) {
        int log_n = (int)st->log_n;
        int64_t y, r; double fy, fr; int isfy, isfr;
        if (!st->cells[in->a].is_obj || st->cell_float[in->b] ||
            !mb_osr_elem_read_num(st->cells[in->a].obj,
                                  st->vals[in->b] + in->imm2, &out,
                                  &fout, &isf) ||
            !mb_osr_nat_mix_read(st, in->rk2, in->a2, in->b2,
                                 in->imm, in->atom2,
                                 &st->guard_shape[ip],
                                 &st->guard_offset[ip], &y, &fy,
                                 &isfy))
            return 0;
        isfr = mb_osr_elem_op_apply(in, st->entry->scale_const[ip][0],
                                    out, fout, isf, y, fy, isfy,
                                    &r, &fr);
        st->helper_is_float = isfr;
        if (st->int_mode && isfr)
            return 2;
        if (!mb_osr_elem_write_num(st->cells[in->a].obj,
                                   st->vals[in->b] + in->imm2,
                                   r, fr, isfr,
                                   st->log_slot, st->log_old,
                                   st->log_size, &log_n,
                                   st->log_old_f, st->log_old_val))
            return 0;
        st->log_n = log_n;
        return 1;
    }
    if (in->op == MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE) {
        if (!st->cells[in->b].is_obj || !st->cells[in->b].obj ||
            !mb_osr_field_read_num(st->ctx, st->cells[in->b].obj,
                                   in->atom, &st->guard_shape[ip],
                                   &st->guard_offset[ip], &out, &fout,
                                   &isf))
            return 0;
        if (st->int_mode && (st->cell_float[in->a] || isf))
            return 2;
        st->helper_out = !((st->cell_float[in->a] || isf)
                               ? mb_osr_cmp_f(in->c,
                                              mb_osr_nat_cell_f(st, in->a),
                                              fout)
                               : mb_osr_cmp(in->c, st->vals[in->a], out));
        return 1;
    }
    return 0;
}

/* Field/elem helper entry: in int mode a float read result means
 * transition to the general variant (2) and re-execute the op there;
 * the impl guarantees nothing was mutated on that path (fused
 * accumulates and writes guard before storing). */
static int mb_osr_native_field(MBOSRNativeState *st, int ip)
{
    int r = mb_osr_native_field_impl(st, ip);
    if (r == 1 && st->int_mode && st->helper_is_float)
        return 2;
    return r;
}

/* Float/general numeric op helper for the native tier: executes one
 * IR op on the flat state when a float flag routes it here (or for
 * PUSH_F/DIV/CALL_INLINE, which always route here). depth is the
 * operand-stack depth before the op. Returns 1 ok, 0 deopt. */
static int mb_osr_native_float_op(MBOSRNativeState *st, int ip, int d)
{
    MBOSREntry *e = st->entry;
    MBOSRInstr *in = &e->ir[ip];
    if (st->int_mode && in->op != MB_OSR_OP_CALL_INLINE)
        return 2; /* float-producing op: general variant owns it */
    switch (in->op) {
    case MB_OSR_OP_PUSH_F: {
        double fv;
        memcpy(&fv, &in->imm, sizeof(fv));
        mb_osr_nat_stack_set(st, d, 0, fv, 1);
        return 1;
    }
    case MB_OSR_OP_GET:
        if (st->cells[in->a].is_obj)
            return 0;
        mb_osr_nat_stack_set(st, d, st->vals[in->a],
                             mb_osr_nat_cell_f(st, in->a),
                             st->cell_float[in->a]);
        return 1;
    case MB_OSR_OP_PUT:
    case MB_OSR_OP_SET:
        if (st->cells[in->a].is_obj)
            return 0;
        mb_osr_nat_write_cell(st, in->a, st->stack[d - 1],
                              mb_osr_nat_stack_f(st, d - 1),
                              st->stack_float[d - 1]);
        return 1;
    case MB_OSR_OP_DUP:
        st->stack[d] = st->stack[d - 1];
        st->fstack[d] = st->fstack[d - 1];
        st->stack_float[d] = st->stack_float[d - 1];
        st->objstack[d] = st->objstack[d - 1];
        return 1;
    case MB_OSR_OP_INC_CELL:
    case MB_OSR_OP_DEC_CELL: {
        double delta = in->op == MB_OSR_OP_INC_CELL ? 1 : -1;
        if (st->cells[in->a].is_obj)
            return 0;
        mb_osr_nat_write_cell(st, in->a, 0,
                              mb_osr_nat_cell_f(st, in->a) + delta, 1);
        return 1;
    }
    case MB_OSR_OP_ADD_CELL:
        if (st->cells[in->a].is_obj)
            return 0;
        mb_osr_nat_write_cell(st, in->a, 0,
                              mb_osr_nat_cell_f(st, in->a) +
                                  mb_osr_nat_stack_f(st, d - 1), 1);
        return 1;
    case MB_OSR_OP_COPY_CELL:
        if (st->cells[in->a].is_obj || st->cells[in->b].is_obj)
            return 0;
        mb_osr_nat_write_cell(st, in->a, st->vals[in->b],
                              mb_osr_nat_cell_f(st, in->b),
                              st->cell_float[in->b]);
        return 1;
    case MB_OSR_OP_ADD_CELL_CELL:
    case MB_OSR_OP_SUB_CELL_CELL: {
        double fr;
        if (st->cells[in->a].is_obj || st->cells[in->b].is_obj)
            return 0;
        fr = in->op == MB_OSR_OP_ADD_CELL_CELL
                 ? mb_osr_nat_cell_f(st, in->a) +
                       mb_osr_nat_cell_f(st, in->b)
                 : mb_osr_nat_cell_f(st, in->a) -
                       mb_osr_nat_cell_f(st, in->b);
        mb_osr_nat_write_cell(st, in->a, 0, fr, 1);
        if (in->op == MB_OSR_OP_ADD_CELL_CELL && in->c >= 0)
            mb_osr_nat_write_cell(st, in->c, 0, fr, 1);
        return 1;
    }
    case MB_OSR_OP_ADD_CELL_IMM: {
        double fr;
        if (st->cells[in->a].is_obj)
            return 0;
        fr = mb_osr_nat_cell_f(st, in->a) + (double)in->imm;
        mb_osr_nat_write_cell(st, in->a, 0, fr, 1);
        if (in->c >= 0)
            mb_osr_nat_write_cell(st, in->c, 0, fr, 1);
        return 1;
    }
    case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
    case MB_OSR_OP_DIV: {
        double a = mb_osr_nat_stack_f(st, d - 2);
        double b = mb_osr_nat_stack_f(st, d - 1);
        double r = in->op == MB_OSR_OP_ADD ? a + b
                   : in->op == MB_OSR_OP_SUB ? a - b
                   : in->op == MB_OSR_OP_MUL ? a * b : a / b;
        mb_osr_nat_stack_set(st, d - 2, 0, r, 1);
        return 1;
    }
    case MB_OSR_OP_MOD: {
        double r = fmod(mb_osr_nat_stack_f(st, d - 2),
                        mb_osr_nat_stack_f(st, d - 1));
        mb_osr_nat_stack_set(st, d - 2, 0, r, 1);
        return 1;
    }
    case MB_OSR_OP_NEG:
        mb_osr_nat_stack_set(st, d - 1, 0,
                             -mb_osr_nat_stack_f(st, d - 1), 1);
        return 1;
    case MB_OSR_OP_INC:
    case MB_OSR_OP_DEC:
        mb_osr_nat_stack_set(st, d - 1, 0,
                             mb_osr_nat_stack_f(st, d - 1) +
                                 (in->op == MB_OSR_OP_INC ? 1 : -1), 1);
        return 1;
    case MB_OSR_OP_AND: case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
    case MB_OSR_OP_SHL: case MB_OSR_OP_SAR: case MB_OSR_OP_SHR: {
        int32_t a = mb_osr_to_int32(mb_osr_nat_stack_f(st, d - 2));
        int32_t b = mb_osr_to_int32(mb_osr_nat_stack_f(st, d - 1));
        uint32_t sh = (uint32_t)b & 31;
        int64_t r;
        switch (in->op) {
        case MB_OSR_OP_AND: r = a & b; break;
        case MB_OSR_OP_OR:  r = a | b; break;
        case MB_OSR_OP_XOR: r = a ^ b; break;
        case MB_OSR_OP_SHL: r = (int32_t)((uint32_t)a << sh); break;
        case MB_OSR_OP_SAR: r = a >> sh; break;
        default:            r = (int64_t)((uint32_t)a >> sh); break;
        }
        mb_osr_nat_stack_set(st, d - 2, r, (double)r, 0);
        return 1;
    }
    case MB_OSR_OP_NOT: {
        int64_t r = ~mb_osr_to_int32(mb_osr_nat_stack_f(st, d - 1));
        mb_osr_nat_stack_set(st, d - 1, r, (double)r, 0);
        return 1;
    }
    case MB_OSR_OP_LNOT: {
        double a = mb_osr_nat_stack_f(st, d - 1);
        int64_t r = (a == 0 || !(a == a)) ? 1 : 0;
        mb_osr_nat_stack_set(st, d - 1, r, (double)r, 0);
        return 1;
    }
    case MB_OSR_OP_CMP: {
        int64_t r = mb_osr_cmp_f(in->a, mb_osr_nat_stack_f(st, d - 2),
                                 mb_osr_nat_stack_f(st, d - 1));
        mb_osr_nat_stack_set(st, d - 2, r, (double)r, 0);
        return 1;
    }
    case MB_OSR_OP_CALL_INLINE: {
        MBOSRInline *il;
        int64_t out_v;
        double out_f;
        int out_isf;
        if (in->c < 0 || in->c >= MB_OSR_MAX_INLINES)
            return 0;
        il = &e->inlines[in->c];
        if (il->state != 1 ||
            st->objstack[d - in->a - 1] != st->cells[in->b].obj ||
            il->obj != st->cells[in->b].obj)
            return 0;
        if (!mb_osr_exec_inline(il, in->a, st->stack, st->fstack,
                                st->stack_float, d - in->a,
                                &out_v, &out_f, &out_isf))
            return 0;
        if (st->int_mode && out_isf)
            return 2; /* float result: redo in the general variant */
        mb_osr_nat_stack_set(st, d - in->a - 1, out_v, out_f,
                             out_isf);
        return 1;
    }
    default:
        return 0;
    }
}

#define OSR_NAT_MAX_CODE 65536
typedef struct MBOSREmit {
    int has_write;
    uint32_t undef_mask; /* cells that may hold completion undefined */
    int int_mode; /* int-specialized variant: no float-flag checks */
    uint8_t buf[OSR_NAT_MAX_CODE];
    int pos;
    /* ip, deopt, epi, stub, done, cmpfield, cmpfield-exit, ckpt,
     * sse/switch, then native-inlined callee bodies (int variant,
     * then double variant) per call site */
    int label_pos[MB_OSR_MAX_INSTR * 6 + 2 +
                  MB_OSR_MAX_INLINES * MB_OSR_INLINE_MAX_IR * 2];
    struct { int at; int label; } patches[2048];
    int n_patches;
    int failed;
    uint8_t ck_stub[MB_OSR_MAX_INSTR];
} MBOSREmit;

static void osr_e(MBOSREmit *em, uint8_t b)
{
    if (em->pos >= OSR_NAT_MAX_CODE) { em->failed = 1; return; }
    em->buf[em->pos++] = b;
}
static void osr_e32(MBOSREmit *em, uint32_t v)
{
    int i; for (i = 0; i < 4; i++) osr_e(em, (uint8_t)(v >> (8 * i)));
}
static void osr_e64(MBOSREmit *em, uint64_t v)
{
    int i; for (i = 0; i < 8; i++) osr_e(em, (uint8_t)(v >> (8 * i)));
}
/* jmp/jcc rel32 to label (label >= n_ir: deopt = n_ir, epilogue = n_ir+1) */
static void osr_jump(MBOSREmit *em, int cc, int label)
{
    if (cc < 0) osr_e(em, 0xE9);
    else { osr_e(em, 0x0F); osr_e(em, (uint8_t)(0x80 + cc)); }
    if (em->n_patches < 2048) {
        em->patches[em->n_patches].at = em->pos;
        em->patches[em->n_patches].label = label;
        em->n_patches++;
    } else em->failed = 1;
    osr_e32(em, 0);
}
enum { CC_O=0, CC_B=2, CC_AE=3, CC_E=4, CC_NE=5, CC_BE=6, CC_A=7,
       CC_L=12, CC_GE=13, CC_LE=14, CC_G=15 };
#define NAT_VALS(c) ((int)offsetof(MBOSRNativeState, vals) + (c) * 8)
#define NAT_SAVE(c) ((int)offsetof(MBOSRNativeState, save) + (c) * 8)
#define NAT_STK(d) ((int)offsetof(MBOSRNativeState, stack) + (d) * 8)
#define NAT_DIRTY(c) ((int)offsetof(MBOSRNativeState, dirty) + (c))
#define NAT_CELL_FLOAT(c) ((int)offsetof(MBOSRNativeState, cell_float) + (c))
#define NAT_SAVE_FLOAT(c) ((int)offsetof(MBOSRNativeState, save_float) + (c))
#define NAT_CELL_UNDEF(c) ((int)offsetof(MBOSRNativeState, cell_undef) + (c))
#define NAT_SAVE_UNDEF(c) ((int)offsetof(MBOSRNativeState, save_undef) + (c))
#define NAT_FVALS(c) ((int)offsetof(MBOSRNativeState, fvals) + (c) * 8)
#define NAT_FSAVE(c) ((int)offsetof(MBOSRNativeState, fsave) + (c) * 8)
#define NAT_FSTK(d) ((int)offsetof(MBOSRNativeState, fstack) + (d) * 8)
#define NAT_STK_FLOAT(d) ((int)offsetof(MBOSRNativeState, stack_float) + (d))
/* cmp byte [rbx+disp], 0; jne label (float flag routing) */
static void osr_jump_if_flag(MBOSREmit *em, int disp, int label)
{
    osr_e(em,0x80); osr_e(em,0xBB); osr_e32(em,(uint32_t)disp);
    osr_e(em,0);
    osr_jump(em, CC_NE, label);
}
static void osr_clear_flag(MBOSREmit *em, int disp)
{
    if (em->int_mode)
        return; /* invariant: every numeric slot is int, flag is 0 */
    osr_e(em,0xC6); osr_e(em,0x83); osr_e32(em,(uint32_t)disp);
    osr_e(em,0); /* mov byte [rbx+disp], 0 */
}
#define NAT_IVAL(c) ((int)offsetof(MBOSRNativeState, inline_vals) + (c) * 8)
#define NAT_ISTK(d) ((int)offsetof(MBOSRNativeState, inline_stack) + (d) * 8)
#define NAT_IINIT(c) ((int)offsetof(MBOSRNativeState, inline_init) + (c))
#define NAT_LOGGED(c) ((int)offsetof(MBOSRNativeState, logged) + (c))
#define NAT_DHEAD(c) ((int)offsetof(MBOSRNativeState, dirty_head) + (c))

/* mov rax, [rbx+disp] */
static void osr_ld_rax(MBOSREmit *em, int disp)
{ osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x83); osr_e32(em,(uint32_t)disp); }
/* mov [rbx+disp], rax */
static void osr_st_rax(MBOSREmit *em, int disp)
{ osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0x83); osr_e32(em,(uint32_t)disp); }
/* op rax, [rbx+disp]  (add 03, sub 2B, cmp 3B, and 23, or 0B, xor 33) */
static void osr_op_rax_mem(MBOSREmit *em, uint8_t op, int disp)
{ osr_e(em,0x48); osr_e(em,op); osr_e(em,0x83); osr_e32(em,(uint32_t)disp); }
/* mov rax, imm64 */
static void osr_mov_rax_imm(MBOSREmit *em, int64_t v)
{ osr_e(em,0x48); osr_e(em,0xB8); osr_e64(em,(uint64_t)v); }
/* deopt unless |rax| <= 2^53. r14 = 2^53 and r15 = 2^54 are loaded
 * once in the prologue (callee-saved, so helper calls preserve them):
 * |rax| <= 2^53  <=>  (uint64)(rax + r14) <= r15. */
static void osr_safe_rax(MBOSREmit *em, int deopt_label)
{
    osr_e(em,0x4A); osr_e(em,0x8D); osr_e(em,0x0C); osr_e(em,0x30);
    /* lea rcx, [rax+r14] */
    osr_e(em,0x4C); osr_e(em,0x39); osr_e(em,0xF9); /* cmp rcx, r15 */
    osr_jump(em, CC_A, deopt_label);
}
/* vals[c] = rax with transactional logging (rax preserved) */
static void osr_write_cell(MBOSREmit *em, int c)
{
    int skip;
    osr_e(em,0x80); osr_e(em,0xBB); osr_e32(em,(uint32_t)NAT_LOGGED(c));
    osr_e(em,0); /* cmp byte [rbx+logged], 0 */
    osr_e(em,0x75); skip = em->pos; osr_e(em,0); /* jne skip */
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)NAT_VALS(c)); /* mov rcx, vals[c] */
    osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)NAT_SAVE(c)); /* mov save[c], rcx */
    if (!em->int_mode) {
    osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)NAT_CELL_FLOAT(c));
    /* movzx ecx, byte cell_float[c] */
    osr_e(em,0x88); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)NAT_SAVE_FLOAT(c));
    /* mov save_float[c], cl */
    {
        int skip_fsave;
        osr_e(em,0x85); osr_e(em,0xC9); /* test ecx, ecx */
        osr_e(em,0x74); skip_fsave = em->pos; osr_e(em,0);
        /* je skip_fsave (int cell: fsave unused) */
        osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_FVALS(c)); /* mov rcx, fvals[c] */
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_FSAVE(c)); /* mov fsave[c], rcx */
        em->buf[skip_fsave] = (uint8_t)(em->pos - skip_fsave - 1);
    }
    } /* int mode: save_float/fsave stay 0 (cell is int by invariant) */
    if (em->undef_mask & (1u << c)) {
        osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_CELL_UNDEF(c));
        osr_e(em,0x88); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_SAVE_UNDEF(c));
        /* save_undef[c] = cell_undef[c] */
    }
    osr_e(em,0xC6); osr_e(em,0x83); osr_e32(em,(uint32_t)NAT_LOGGED(c));
    osr_e(em,1); /* mov byte logged, 1 */
    {
        int skip_dirty;
        osr_e(em,0x80); osr_e(em,0xBB);
        osr_e32(em,(uint32_t)NAT_DIRTY(c)); osr_e(em,0);
        /* cmp byte dirty, 0: steady-state writes store nothing
         * (dirty is never cleared inside native code, and a byte
         * store would stall the backedge dirty qword load) */
        osr_e(em,0x75); skip_dirty = em->pos; osr_e(em,0);
        osr_e(em,0xC6); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_DIRTY(c)); osr_e(em,1);
        osr_e(em,0xC6); osr_e(em,0x83);
        osr_e32(em,(uint32_t)offsetof(MBOSRNativeState,
                                      dirty_changed));
        osr_e(em,1);
        em->buf[skip_dirty] = (uint8_t)(em->pos - skip_dirty - 1);
    }
    em->buf[skip] = (uint8_t)(em->pos - skip - 1);
    osr_st_rax(em, NAT_VALS(c));
    if (em->undef_mask & (1u << c)) {
        int skip_undef;
        osr_e(em,0x80); osr_e(em,0xBB);
        osr_e32(em,(uint32_t)NAT_CELL_UNDEF(c)); osr_e(em,0);
        osr_e(em,0x74); skip_undef = em->pos; osr_e(em,0);
        /* je skip: steady numeric writes store nothing */
        osr_e(em,0xC6); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_CELL_UNDEF(c)); osr_e(em,0);
        em->buf[skip_undef] = (uint8_t)(em->pos - skip_undef - 1);
    }
    if (!em->int_mode) {
        int skip_clear;
        osr_e(em,0x80); osr_e(em,0xBB);
        osr_e32(em,(uint32_t)NAT_CELL_FLOAT(c)); osr_e(em,0);
        /* cmp byte cell_float[c], 0 */
        osr_e(em,0x74); skip_clear = em->pos; osr_e(em,0);
        /* je skip_clear: steady int writes store nothing */
        osr_clear_flag(em, NAT_CELL_FLOAT(c));
        em->buf[skip_clear] = (uint8_t)(em->pos - skip_clear - 1);
    }
}
/* fvals[c] = xmm0 with transactional logging; cell becomes float
 * (vals zeroed, flag set). The result is deliberately not normalized
 * back to int when it happens to be integral: the double is the exact
 * JS number either way (-0 included), later ops route on the flag,
 * and commit writes the float64. xmm0 preserved. */
static void osr_write_cell_f(MBOSREmit *em, int c)
{
    int skip;
    osr_e(em,0x80); osr_e(em,0xBB); osr_e32(em,(uint32_t)NAT_LOGGED(c));
    osr_e(em,0); /* cmp byte [rbx+logged], 0 */
    osr_e(em,0x75); skip = em->pos; osr_e(em,0); /* jne skip */
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)NAT_VALS(c));
    osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)NAT_SAVE(c)); /* save[c] = vals[c] */
    osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)NAT_CELL_FLOAT(c));
    osr_e(em,0x88); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)NAT_SAVE_FLOAT(c)); /* save_float = flag */
    {
        int skip_fsave;
        osr_e(em,0x85); osr_e(em,0xC9);
        osr_e(em,0x74); skip_fsave = em->pos; osr_e(em,0);
        osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_FVALS(c));
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_FSAVE(c)); /* fsave = fvals */
        em->buf[skip_fsave] = (uint8_t)(em->pos - skip_fsave - 1);
    }
    if (em->undef_mask & (1u << c)) {
        osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_CELL_UNDEF(c));
        osr_e(em,0x88); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_SAVE_UNDEF(c));
    }
    osr_e(em,0xC6); osr_e(em,0x83); osr_e32(em,(uint32_t)NAT_LOGGED(c));
    osr_e(em,1);
    {
        int skip_dirty;
        osr_e(em,0x80); osr_e(em,0xBB);
        osr_e32(em,(uint32_t)NAT_DIRTY(c)); osr_e(em,0);
        osr_e(em,0x75); skip_dirty = em->pos; osr_e(em,0);
        osr_e(em,0xC6); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_DIRTY(c)); osr_e(em,1);
        osr_e(em,0xC6); osr_e(em,0x83);
        osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, dirty_changed));
        osr_e(em,1);
        em->buf[skip_dirty] = (uint8_t)(em->pos - skip_dirty - 1);
    }
    em->buf[skip] = (uint8_t)(em->pos - skip - 1);
    if (em->undef_mask & (1u << c)) {
        osr_e(em,0xC6); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_CELL_UNDEF(c)); osr_e(em,0);
    }
    osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x11); osr_e(em,0x83);
    osr_e32(em,(uint32_t)NAT_FVALS(c)); /* movsd fvals[c], xmm0 */
    osr_e(em,0x48); osr_e(em,0xC7); osr_e(em,0x83);
    osr_e32(em,(uint32_t)NAT_VALS(c)); osr_e32(em,0);
    /* mov qword vals[c], 0 */
    osr_e(em,0xC6); osr_e(em,0x83);
    osr_e32(em,(uint32_t)NAT_CELL_FLOAT(c)); osr_e(em,1);
    /* mov byte cell_float[c], 1 */
}


/* Inline shape-guarded field read for the native tier. Any guard miss
 * jumps to the helper stub, which re-resolves through the C helper
 * (and deopts when the field is not an own int32 data property).
 * Only for the default struct value encoding { union u; int64 tag; }. */
#if !defined(MBJS_CHECK_JSVALUE) && !(defined(MBJS_NAN_BOXING) && MBJS_NAN_BOXING)
#define MB_OSR_NATIVE_FIELD_FAST 1
/* rdx = rdx * sizeof(MBJSProperty) (16 in the struct encoding) */
static void osr_emit_prop_scale(MBOSREmit *em)
{
    if (sizeof(MBJSProperty) == 16) {
        osr_e(em,0x48); osr_e(em,0xC1); osr_e(em,0xE2); osr_e(em,4);
        /* shl rdx, 4 */
    } else {
        osr_e(em,0x48); osr_e(em,0x69); osr_e(em,0xD2);
        osr_e32(em,(uint32_t)sizeof(MBJSProperty));
    }
}
static int osr_guard_shape_off(int slot)
{
    return (int)(slot == 2 ? offsetof(MBOSRNativeState, guard3_shape)
                 : slot ? offsetof(MBOSRNativeState, guard2_shape)
                        : offsetof(MBOSRNativeState, guard_shape));
}
static int osr_guard_offset_off(int slot)
{
    return (int)(slot == 2 ? offsetof(MBOSRNativeState, guard3_offset)
                 : slot ? offsetof(MBOSRNativeState, guard2_offset)
                        : offsetof(MBOSRNativeState, guard_offset));
}
static void osr_emit_guard_value(MBOSREmit *em, int ip, int guard2,
                                 int stub_label)
{
    /* rax = object; leaves rax = int field value or jumps to stub */
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x88);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, shape)); /* mov rcx,[rax+shape] */
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
    osr_e32(em,(uint32_t)osr_guard_shape_off(guard2));
    osr_e(em,0x48); osr_e(em,0x3B); osr_e(em,0x8A);
    osr_e32(em,(uint32_t)(ip * 8)); /* cmp rcx, [rdx+ip*8] */
    osr_jump(em, CC_NE, stub_label);
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
    osr_e32(em,(uint32_t)osr_guard_offset_off(guard2));
    osr_e(em,0x8B); osr_e(em,0x92); osr_e32(em,(uint32_t)(ip * 4));
    /* mov edx, [rdx+ip*4] */
    osr_e(em,0x85); osr_e(em,0xD2); /* test edx, edx */
    osr_jump(em, CC_L, stub_label); /* -2 typed-length sentinel */
    osr_emit_prop_scale(em);
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x88);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, prop)); /* mov rcx,[rax+prop] */
    /* MBJSValue is { union u; int64 tag; }: int tag == 0 at +8,
     * int32 payload in u at +0. */
    osr_e(em,0x48); osr_e(em,0x83); osr_e(em,0x7C); osr_e(em,0x11);
    osr_e(em,8); osr_e(em,0); /* cmp qword [rcx+rdx+8], 0 */
    osr_jump(em, CC_NE, stub_label);
    osr_e(em,0x48); osr_e(em,0x63); osr_e(em,0x04); osr_e(em,0x11);
    /* movsxd rax, dword [rcx+rdx] */
}
/* rcx = vals[idx_cell] + off (off is an int32-range constant) */
static void osr_emit_idx_rcx(MBOSREmit *em, int idx_cell, int64_t off)
{
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)NAT_VALS(idx_cell)); /* mov rcx, vals[idx] */
    if (off) {
        osr_e(em,0x48); osr_e(em,0x81); osr_e(em,0xC1);
        osr_e32(em,(uint32_t)(int32_t)off); /* add rcx, off */
    }
}
/* Local rel32 jump patching inside one emit helper. */
static int osr_emit_local_jcc(MBOSREmit *em, int cc)
{
    int at;
    osr_e(em,0x0F); osr_e(em,(uint8_t)(0x80 + cc));
    at = em->pos;
    osr_e32(em,0);
    return at;
}
static int osr_emit_local_jmp(MBOSREmit *em)
{
    int at;
    osr_e(em,0xE9);
    at = em->pos;
    osr_e32(em,0);
    return at;
}
static void osr_patch_local(MBOSREmit *em, int at)
{
    int32_t rel = em->pos - (at + 4);
    memcpy(em->buf + at, &rel, 4);
}
/* rax = object, rcx = index. Leaves rax = int element (when
 * load_value), r8 = element slot, r10d = class_id; jumps to the
 * helper stub on any guard miss. Plain fast arrays and integer
 * typed arrays are inline; write_mode restricts the inline typed
 * path to Int32Array (wrap store, immutable checked) and sends the
 * narrow/clamped conversions to the C helper, which logs the exact
 * element width. Unsigned bounds catch negative indices too; a
 * slow/detached/OOB array has count 0 and misses to the stub. */
static void osr_emit_elem_dispatch(MBOSREmit *em, int stub_label,
                                   int write_mode, int load_value)
{
    int to_plain, to_i32, to_u8 = -1, to_u8c = -1, to_i8 = -1;
    int to_u16 = -1, to_i16 = -1, to_u32 = -1;
    int done[8], n_done = 0, k;
    osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
    osr_jump(em, CC_E, stub_label); /* test rax, rax */
    osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0xC1); /* mov r9, rax */
    osr_e(em,0x44); osr_e(em,0x0F); osr_e(em,0xB7); osr_e(em,0x90);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, class_id));
    /* movzx r10d, word [rax+class_id] */
    osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
    osr_e32(em,(uint32_t)MBJS_CLASS_ARRAY); /* cmp r10d, ARRAY */
    to_plain = osr_emit_local_jcc(em, CC_E);
    osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
    osr_e32(em,(uint32_t)MBJS_CLASS_INT32_ARRAY);
    to_i32 = osr_emit_local_jcc(em, CC_E);
    if (!write_mode) {
        osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
        osr_e32(em,(uint32_t)MBJS_CLASS_UINT8_ARRAY);
        to_u8 = osr_emit_local_jcc(em, CC_E);
        osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
        osr_e32(em,(uint32_t)MBJS_CLASS_UINT8C_ARRAY);
        to_u8c = osr_emit_local_jcc(em, CC_E);
        osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
        osr_e32(em,(uint32_t)MBJS_CLASS_INT8_ARRAY);
        to_i8 = osr_emit_local_jcc(em, CC_E);
        osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
        osr_e32(em,(uint32_t)MBJS_CLASS_UINT16_ARRAY);
        to_u16 = osr_emit_local_jcc(em, CC_E);
        osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
        osr_e32(em,(uint32_t)MBJS_CLASS_INT16_ARRAY);
        to_i16 = osr_emit_local_jcc(em, CC_E);
        osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
        osr_e32(em,(uint32_t)MBJS_CLASS_UINT32_ARRAY);
        to_u32 = osr_emit_local_jcc(em, CC_E);
    }
    osr_jump(em, -1, stub_label);
#define OSR_BOUNDS_PTR()                                                \
    do {                                                                \
        osr_e(em,0x41); osr_e(em,0x8B); osr_e(em,0x91);                 \
        osr_e32(em,(uint32_t)offsetof(MBJSObject, u.array.count));      \
        /* mov edx, [r9+count] */                                       \
        osr_e(em,0x48); osr_e(em,0x39); osr_e(em,0xD1);                 \
        /* cmp rcx, rdx */                                              \
        osr_jump(em, CC_AE, stub_label);                                \
        osr_e(em,0x49); osr_e(em,0x8B); osr_e(em,0x91);                 \
        osr_e32(em,(uint32_t)offsetof(MBJSObject, u.array.u.ptr));      \
        /* mov rdx, [r9+ptr] */                                         \
    } while (0)
    /* plain fast array */
    osr_patch_local(em, to_plain);
    OSR_BOUNDS_PTR();
    osr_e(em,0x48); osr_e(em,0xC1); osr_e(em,0xE1); osr_e(em,4);
    /* shl rcx, 4 (sizeof(MBJSValue) == 16) */
    osr_e(em,0x4C); osr_e(em,0x8D); osr_e(em,0x04); osr_e(em,0x0A);
    /* lea r8, [rdx+rcx] slot */
    osr_e(em,0x49); osr_e(em,0x83); osr_e(em,0x78);
    osr_e(em,8); osr_e(em,0); /* cmp qword [r8+8], 0 (int tag) */
    osr_jump(em, CC_NE, stub_label);
    if (load_value) {
        osr_e(em,0x49); osr_e(em,0x63); osr_e(em,0x00);
        /* movsxd rax, dword [r8] */
    }
    done[n_done++] = osr_emit_local_jmp(em);
    /* Int32Array */
    osr_patch_local(em, to_i32);
    if (write_mode) {
        /* immutable buffer -> stub (exact sloppy/strict semantics) */
        osr_e(em,0x49); osr_e(em,0x8B); osr_e(em,0x91);
        osr_e32(em,(uint32_t)offsetof(MBJSObject, u.typed_array));
        osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xD2);
        osr_jump(em, CC_E, stub_label);
        osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x92);
        osr_e32(em,(uint32_t)offsetof(MBJSTypedArray, buffer));
        osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xD2);
        osr_jump(em, CC_E, stub_label);
        osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x92);
        osr_e32(em,(uint32_t)offsetof(MBJSObject, u.array_buffer));
        osr_e(em,0x80); osr_e(em,0xBA);
        osr_e32(em,(uint32_t)offsetof(MBJSArrayBuffer, immutable));
        osr_e(em,0); /* cmp byte [rdx+immutable], 0 */
        osr_jump(em, CC_NE, stub_label);
    }
    OSR_BOUNDS_PTR();
    osr_e(em,0x4C); osr_e(em,0x8D); osr_e(em,0x04); osr_e(em,0x8A);
    /* lea r8, [rdx+rcx*4] */
    if (load_value) {
        osr_e(em,0x49); osr_e(em,0x63); osr_e(em,0x00);
        /* movsxd rax, dword [r8] */
    }
    done[n_done++] = osr_emit_local_jmp(em);
    if (!write_mode) {
        /* Uint8 / Uint8Clamped */
        osr_patch_local(em, to_u8);
        osr_patch_local(em, to_u8c);
        OSR_BOUNDS_PTR();
        osr_e(em,0x4C); osr_e(em,0x8D); osr_e(em,0x04); osr_e(em,0x0A);
        osr_e(em,0x41); osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0x00);
        /* movzx eax, byte [r8] */
        done[n_done++] = osr_emit_local_jmp(em);
        /* Int8 */
        osr_patch_local(em, to_i8);
        OSR_BOUNDS_PTR();
        osr_e(em,0x4C); osr_e(em,0x8D); osr_e(em,0x04); osr_e(em,0x0A);
        osr_e(em,0x49); osr_e(em,0x0F); osr_e(em,0xBE); osr_e(em,0x00);
        /* movsx rax, byte [r8] (64-bit sign extension) */
        done[n_done++] = osr_emit_local_jmp(em);
        /* Uint16 */
        osr_patch_local(em, to_u16);
        OSR_BOUNDS_PTR();
        osr_e(em,0x4C); osr_e(em,0x8D); osr_e(em,0x04); osr_e(em,0x4A);
        /* lea r8, [rdx+rcx*2] */
        osr_e(em,0x41); osr_e(em,0x0F); osr_e(em,0xB7); osr_e(em,0x00);
        /* movzx eax, word [r8] */
        done[n_done++] = osr_emit_local_jmp(em);
        /* Int16 */
        osr_patch_local(em, to_i16);
        OSR_BOUNDS_PTR();
        osr_e(em,0x4C); osr_e(em,0x8D); osr_e(em,0x04); osr_e(em,0x4A);
        osr_e(em,0x49); osr_e(em,0x0F); osr_e(em,0xBF); osr_e(em,0x00);
        /* movsx rax, word [r8] (64-bit sign extension) */
        done[n_done++] = osr_emit_local_jmp(em);
        /* Uint32 */
        osr_patch_local(em, to_u32);
        OSR_BOUNDS_PTR();
        osr_e(em,0x4C); osr_e(em,0x8D); osr_e(em,0x04); osr_e(em,0x8A);
        osr_e(em,0x41); osr_e(em,0x8B); osr_e(em,0x00);
        /* mov eax, [r8] (zero-extended) */
        done[n_done++] = osr_emit_local_jmp(em);
    }
    for (k = 0; k < n_done; k++)
        osr_patch_local(em, done[k]);
#undef OSR_BOUNDS_PTR
}
/* Cell form: rax = objs[base], rcx = vals[idx]+off, then dispatch. */
static void osr_emit_elem_int_cell_fast(MBOSREmit *em, int base_cell,
                                        int idx_cell, int64_t off,
                                        int stub_label, int write_mode)
{
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x83);
    osr_e32(em,(uint32_t)((int)offsetof(MBOSRNativeState, objs) +
                          base_cell * 8)); /* mov rax, objs[base] */
    osr_emit_idx_rcx(em, idx_cell, off);
    osr_emit_elem_dispatch(em, stub_label, write_mode, 1);
}
static void osr_emit_array_elem_fast_tag(MBOSREmit *em, int base_cell,
                                         int idx_cell, int64_t off,
                                         int stub_label,
                                         int want_object)
{
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x83);
    osr_e32(em,(uint32_t)((int)offsetof(MBOSRNativeState, objs) +
                          base_cell * 8)); /* mov rax, objs[base] */
    osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
    osr_jump(em, CC_E, stub_label);
    osr_e(em,0x66); osr_e(em,0x81); osr_e(em,0xB8);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, class_id));
    osr_e(em,(uint8_t)MBJS_CLASS_ARRAY); osr_e(em,0);
    osr_jump(em, CC_NE, stub_label);
    osr_emit_idx_rcx(em, idx_cell, off);
    /* unsigned bounds below also catch negative idx (huge uint64) */
    osr_e(em,0x8B); osr_e(em,0x90);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, u.array.count));
    osr_e(em,0x48); osr_e(em,0x39); osr_e(em,0xD1); /* cmp rcx, rdx */
    osr_jump(em, CC_AE, stub_label);
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x90);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, u.array.u.values));
    osr_e(em,0x48); osr_e(em,0xC1); osr_e(em,0xE1); osr_e(em,4);
    /* shl rcx, 4 (sizeof(MBJSValue) == 16) */
    osr_e(em,0x48); osr_e(em,0x83); osr_e(em,0x7C); osr_e(em,0x0A);
    osr_e(em,8);
    osr_e(em, want_object ? 0xFF : 0);
    /* cmp qword [rdx+rcx+8], tag (-1 object / 0 int); on return
     * rdx = values and rcx = idx*16, so the slot is rdx+rcx */
    osr_jump(em, CC_NE, stub_label);
    if (want_object) {
        osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x04); osr_e(em,0x0A);
        /* mov rax, [rdx+rcx] (u.ptr) */
    } else {
        osr_e(em,0x48); osr_e(em,0x63); osr_e(em,0x04); osr_e(em,0x0A);
        /* movsxd rax, dword [rdx+rcx] (int payload) */
    }
}
static void osr_emit_array_elem_fast(MBOSREmit *em, int base_cell,
                                     int idx_cell, int64_t off,
                                     int stub_label)
{
    osr_emit_array_elem_fast_tag(em, base_cell, idx_cell, off,
                                 stub_label, 1);
}
/* Log old payload at slot r8 and store eax there (transactional
 * element write tail). Log-full jumps to stub, whose helper deopts
 * without having written. */
static void osr_emit_log_store_eax(MBOSREmit *em, int stub_label)
{
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, log_n));
    osr_e(em,0x48); osr_e(em,0x83); osr_e(em,0xF9);
    osr_e(em,MB_OSR_MAX_WRITE_LOG);
    osr_jump(em, CC_AE, stub_label);
    osr_e(em,0x48); osr_e(em,0x8D); osr_e(em,0x93);
    osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, log_slot));
    osr_e(em,0x4C); osr_e(em,0x89); osr_e(em,0x04);
    osr_e(em,0xCA); /* mov [rdx+rcx*8], r8 */
    osr_e(em,0x41); osr_e(em,0x8B); osr_e(em,0x10);
    /* mov edx, [r8] (old payload) */
    osr_e(em,0x4C); osr_e(em,0x8D); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, log_old));
    osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0x14);
    osr_e(em,0xC9); /* mov [r9+rcx*8], rdx */
    osr_e(em,0x48); osr_e(em,0x8D); osr_e(em,0x93);
    osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, log_size));
    osr_e(em,0xC6); osr_e(em,0x04); osr_e(em,0x0A); osr_e(em,0);
    /* mov byte [rdx+rcx], 0 (dword restore width) */
    osr_e(em,0x48); osr_e(em,0xFF); osr_e(em,0x83);
    osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, log_n));
    osr_e(em,0x41); osr_e(em,0x89); osr_e(em,0x00);
    /* mov [r8], eax */
}
/* rax must be int32-range or jump to stub (helper deopts). */
static void osr_emit_int32_rax(MBOSREmit *em, int stub_label)
{
    osr_e(em,0x48); osr_e(em,0x63); osr_e(em,0xC8);
    /* movsxd rcx, eax */
    osr_e(em,0x48); osr_e(em,0x39); osr_e(em,0xC8);
    osr_jump(em, CC_NE, stub_label);
}
/* rax = object, atom is "length": when the guard resolved to the
 * typed-array length sentinel (-2) for this shape, load the element
 * count inline; otherwise fall through to the shape-guarded field
 * read (own length property on arrays/objects, helper resolve). */
static void osr_emit_length_fast(MBOSREmit *em, int ip, int guard2,
                                 int stub_label)
{
    int to_guard, done;
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
    osr_e32(em,(uint32_t)osr_guard_offset_off(guard2));
    osr_e(em,0x83); osr_e(em,0xBA); osr_e32(em,(uint32_t)(ip * 4));
    osr_e(em,0xFE); /* cmp dword [rdx+ip*4], -2 */
    to_guard = osr_emit_local_jcc(em, CC_NE);
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x88);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, shape));
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
    osr_e32(em,(uint32_t)osr_guard_shape_off(guard2));
    osr_e(em,0x48); osr_e(em,0x3B); osr_e(em,0x8A);
    osr_e32(em,(uint32_t)(ip * 8)); /* cmp rcx, [rdx+ip*8] */
    osr_jump(em, CC_NE, stub_label);
    osr_e(em,0x0F); osr_e(em,0xB7); osr_e(em,0x88);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, class_id));
    /* movzx ecx, word [rax+class_id] */
    osr_e(em,0x81); osr_e(em,0xF9);
    osr_e32(em,(uint32_t)MBJS_CLASS_UINT8C_ARRAY);
    osr_jump(em, CC_B, stub_label);
    osr_e(em,0x81); osr_e(em,0xF9);
    osr_e32(em,(uint32_t)MBJS_CLASS_FLOAT64_ARRAY);
    osr_jump(em, CC_A, stub_label);
    osr_e(em,0x8B); osr_e(em,0x80);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, u.array.count));
    /* mov eax, [rax+count] */
    done = osr_emit_local_jmp(em);
    osr_patch_local(em, to_guard);
    osr_emit_guard_value(em, ip, guard2, stub_label);
    osr_patch_local(em, done);
}
static void osr_emit_array_field_fast(MBOSREmit *em, int base_cell,
                                      int idx_cell, int64_t off, int ip,
                                      int guard2, uint32_t atom,
                                      int stub_label)
{
    osr_emit_array_elem_fast(em, base_cell, idx_cell, off, stub_label);
    if (atom == MBJS_ATOM_length)
        osr_emit_length_fast(em, ip, guard2, stub_label);
    else
        osr_emit_guard_value(em, ip, guard2, stub_label);
}
/* rax = object; leaves r8 = field1, rax = field2, checking
 * both shape guards against one shape load. Miss -> stub. */
static void osr_emit_dual_field_fast(MBOSREmit *em, int ip, int slot,
                                     int stub_label)
{
    /* One shape compare covers both guards: they are only ever set
     * together, by the helper resolving both fields of this same
     * object (a failed second resolve deopts before any native
     * re-entry, and guard arrays start NULL each OSR entry), so
     * the two guard shapes are equal whenever either matches
     * (slot/slot+1 pair). Both offsets and both tags are still
     * checked per field. */
    int g;
    osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0xC4); /* mov r12, rax */
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x88);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, shape));
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
    osr_e32(em,(uint32_t)osr_guard_shape_off(slot));
    osr_e(em,0x48); osr_e(em,0x3B); osr_e(em,0x8A);
    osr_e32(em,(uint32_t)(ip * 8));
    osr_jump(em, CC_NE, stub_label);
    osr_e(em,0x4D); osr_e(em,0x8B); osr_e(em,0x9C); osr_e(em,0x24);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, prop));
    /* mov r11, [r12+prop] (shared by both fields) */
    for (g = 0; g < 2; g++) {
        osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
        osr_e32(em,(uint32_t)osr_guard_offset_off(slot + g));
        osr_e(em,0x8B); osr_e(em,0x92); osr_e32(em,(uint32_t)(ip * 4));
        osr_e(em,0x85); osr_e(em,0xD2); /* test edx, edx */
        osr_jump(em, CC_L, stub_label); /* length sentinel -> helper */
        osr_emit_prop_scale(em);
        osr_e(em,0x49); osr_e(em,0x83); osr_e(em,0x7C); osr_e(em,0x13);
        osr_e(em,8); osr_e(em,0); /* cmp qword [r11+rdx+8], 0 */
        osr_jump(em, CC_NE, stub_label);
        osr_e(em,0x49); osr_e(em,0x63); osr_e(em,0x04); osr_e(em,0x13);
        /* movsxd rax, dword [r11+rdx] */
        if (g == 0) {
            osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0xC0);
            /* mov r8, rax (field1; r12 still holds the object) */
        }
    }
}
static void osr_emit_loc_obj_fast(MBOSREmit *em, int obj_cell,
                                  int stub_label)
{
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x83);
    osr_e32(em,(uint32_t)((int)offsetof(MBOSRNativeState, objs) +
                          obj_cell * 8));
    osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
    osr_jump(em, CC_E, stub_label);
}
static void osr_emit_loc_field_fast(MBOSREmit *em, int obj_cell, int ip,
                                    int guard2, uint32_t atom,
                                    int stub_label)
{
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x83);
    osr_e32(em,(uint32_t)((int)offsetof(MBOSRNativeState, objs) +
                          obj_cell * 8));
    osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
    osr_jump(em, CC_E, stub_label);
    if (atom == MBJS_ATOM_length)
        osr_emit_length_fast(em, ip, guard2, stub_label);
    else
        osr_emit_guard_value(em, ip, guard2, stub_label);
}
/* One fused-accumulate read descriptor (kinds 1..4). */
typedef struct MBOSRReadDesc {
    int kind, a, b;
    int64_t imm;
    uint32_t atom;
} MBOSRReadDesc;
static void mb_osr_read_desc(MBOSREntry *e, MBOSRInstr *in, int ip,
                             int side, MBOSRReadDesc *d)
{
    if (side == 0) {
        d->kind = in->rk1; d->a = in->a; d->b = in->b;
        d->imm = in->imm; d->atom = in->atom;
    } else if (side == 1) {
        d->kind = in->rk2; d->a = in->a2; d->b = in->b2;
        d->imm = in->imm2; d->atom = in->atom2;
    } else {
        MBOSRMix3 *s3 = &e->mix3[ip];
        d->kind = s3->rk3; d->a = s3->a3; d->b = s3->b3;
        d->imm = s3->imm3; d->atom = s3->atom3;
    }
}
/* Two field reads provably on the same object: a[b+imm].x +
 * a[b+imm].y (kind 1, same base/index/offset) or o.x + o.y
 * (kind 2, same object cell). Only then may one shape
 * load/compare + one prop load serve both guards (per-field
 * offset/tag checks remain). */
static int mb_osr_same_obj_pair(const MBOSRReadDesc *x,
                                const MBOSRReadDesc *y)
{
    if (x->kind == 1 && y->kind == 1)
        return x->a == y->a && x->b == y->b && x->imm == y->imm;
    if (x->kind == 2 && y->kind == 2)
        return x->a == y->a;
    return 0;
}
/* rax = one read as guarded int, or miss_label. Kind 4 loads
 * the numeric cell directly: entry guard rejected object
 * cells, undef-put reads were rejected at translation, and
 * the float flag was routed before the int fast path (general
 * variant) or is invariantly clear (int variant). */
static void osr_emit_read_fast(MBOSREmit *em,
                               const MBOSRReadDesc *d, int ip,
                               int slot, int miss_label)
{
    if (d->kind == 1)
        osr_emit_array_field_fast(em, d->a, d->b, d->imm, ip, slot,
                                  d->atom, miss_label);
    else if (d->kind == 2)
        osr_emit_loc_field_fast(em, d->a, ip, slot, d->atom,
                                miss_label);
    else if (d->kind == 4)
        osr_ld_rax(em, NAT_VALS(d->a));
    else
        osr_emit_elem_int_cell_fast(em, d->a, d->b, d->imm,
                                    miss_label, 0);
}
/* r8 = first field, rax = second field of a same-object pair
 * under one shape compare (guard slots slot/slot+1). */
static void osr_emit_dual_pair_fast(MBOSREmit *em,
                                    const MBOSRReadDesc *d, int ip,
                                    int slot, int miss_label)
{
    if (d->kind == 1)
        osr_emit_array_elem_fast(em, d->a, d->b, d->imm,
                                 miss_label);
    else
        osr_emit_loc_obj_fast(em, d->a, miss_label);
    osr_emit_dual_field_fast(em, ip, slot, miss_label);
}

/* ---- SSE2 fused float accumulate (general variant) ----
 * When the accumulator cell is float, or the int fast path misses on
 * a float element/field tag, the fused accumulate runs inline with
 * movsd/addsd instead of the C helper per iteration. Every guard the
 * int path checks (shape+offset, class, bounds, tag) is rechecked
 * here; any miss jumps to the helper stub, which re-resolves or
 * deopts exactly as before. Order stays JS: rhs (x +/- y, scaled
 * per the combine form) first, then xmm0 = acc +/- rhs. addsd is
 * IEEE-754 double addition, so NaN, -0 and Infinity propagate
 * exactly as the interpreter's. */
static void osr_emit_cvtsi2sd_rax(MBOSREmit *em, int xmm)
{
    osr_e(em,0xF2); osr_e(em,0x48); osr_e(em,0x0F); osr_e(em,0x2A);
    osr_e(em,(uint8_t)(0xC0 | (xmm << 3))); /* cvtsi2sd xmm, rax */
}
/* rax = object; leaves xmm_k = field as double or jumps to stub.
 * Own data property only (shape guard), int32 or float64 tag;
 * length sentinel and every other tag go to the helper. */
static void osr_emit_guard_double(MBOSREmit *em, int ip, int guard2,
                                  int stub_label, int xmm)
{
    int to_int, done;
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x88);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, shape));
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
    osr_e32(em,(uint32_t)osr_guard_shape_off(guard2));
    osr_e(em,0x48); osr_e(em,0x3B); osr_e(em,0x8A);
    osr_e32(em,(uint32_t)(ip * 8)); /* cmp rcx, [rdx+ip*8] */
    osr_jump(em, CC_NE, stub_label);
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
    osr_e32(em,(uint32_t)osr_guard_offset_off(guard2));
    osr_e(em,0x8B); osr_e(em,0x92); osr_e32(em,(uint32_t)(ip * 4));
    osr_e(em,0x85); osr_e(em,0xD2);
    osr_jump(em, CC_L, stub_label); /* length sentinel -> helper */
    osr_emit_prop_scale(em);
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x88);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, prop));
    osr_e(em,0x48); osr_e(em,0x83); osr_e(em,0x7C); osr_e(em,0x11);
    osr_e(em,8); osr_e(em,0); /* cmp qword [rcx+rdx+8], 0 (int tag) */
    to_int = osr_emit_local_jcc(em, CC_E);
    osr_e(em,0x48); osr_e(em,0x83); osr_e(em,0x7C); osr_e(em,0x11);
    osr_e(em,8); osr_e(em,MBJS_TAG_FLOAT64);
    osr_jump(em, CC_NE, stub_label);
    osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
    osr_e(em,(uint8_t)(0x04 | (xmm << 3))); osr_e(em,0x11);
    /* movsd xmm, [rcx+rdx] */
    done = osr_emit_local_jmp(em);
    osr_patch_local(em, to_int);
    osr_e(em,0x48); osr_e(em,0x63); osr_e(em,0x04); osr_e(em,0x11);
    /* movsxd rax, dword [rcx+rdx] */
    osr_emit_cvtsi2sd_rax(em, xmm);
    osr_patch_local(em, done);
}
static void osr_emit_array_field_double(MBOSREmit *em, int base_cell,
                                        int idx_cell, int64_t off, int ip,
                                        int guard2, uint32_t atom,
                                        int stub_label, int xmm)
{
    if (atom == MBJS_ATOM_length) {
        osr_jump(em, -1, stub_label); /* helper owns length reads */
        return;
    }
    osr_emit_array_elem_fast(em, base_cell, idx_cell, off, stub_label);
    osr_emit_guard_double(em, ip, guard2, stub_label, xmm);
}
static void osr_emit_loc_field_double(MBOSREmit *em, int obj_cell, int ip,
                                      int guard2, uint32_t atom,
                                      int stub_label, int xmm)
{
    if (atom == MBJS_ATOM_length) {
        osr_jump(em, -1, stub_label);
        return;
    }
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x83);
    osr_e32(em,(uint32_t)((int)offsetof(MBOSRNativeState, objs) +
                          obj_cell * 8));
    osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
    osr_jump(em, CC_E, stub_label);
    osr_emit_guard_double(em, ip, guard2, stub_label, xmm);
}
/* rax = object; xmm1 = field1, xmm2 = field2 as doubles, both shape
 * guards checked against one shape load. Miss -> stub. */
static void osr_emit_dual_field_double(MBOSREmit *em, int ip, int slot,
                                       int stub_label)
{
    /* one shape compare for both guards, as in the int dual path */
    int g;
    osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0xC4); /* mov r12, rax */
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x88);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, shape));
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
    osr_e32(em,(uint32_t)osr_guard_shape_off(slot));
    osr_e(em,0x48); osr_e(em,0x3B); osr_e(em,0x8A);
    osr_e32(em,(uint32_t)(ip * 8));
    osr_jump(em, CC_NE, stub_label);
    osr_e(em,0x4D); osr_e(em,0x8B); osr_e(em,0x9C); osr_e(em,0x24);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, prop));
    /* mov r11, [r12+prop] */
    for (g = 0; g < 2; g++) {
        int to_int, done, xmm = g + 1;
        osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x93);
        osr_e32(em,(uint32_t)osr_guard_offset_off(slot + g));
        osr_e(em,0x8B); osr_e(em,0x92); osr_e32(em,(uint32_t)(ip * 4));
        osr_e(em,0x85); osr_e(em,0xD2);
        osr_jump(em, CC_L, stub_label);
        osr_emit_prop_scale(em);
        osr_e(em,0x49); osr_e(em,0x83); osr_e(em,0x7C); osr_e(em,0x13);
        osr_e(em,8); osr_e(em,0); /* cmp qword [r11+rdx+8], 0 */
        to_int = osr_emit_local_jcc(em, CC_E);
        osr_e(em,0x49); osr_e(em,0x83); osr_e(em,0x7C); osr_e(em,0x13);
        osr_e(em,8); osr_e(em,MBJS_TAG_FLOAT64);
        osr_jump(em, CC_NE, stub_label);
        osr_e(em,0xF2); osr_e(em,0x41); osr_e(em,0x0F); osr_e(em,0x10);
        osr_e(em,(uint8_t)(0x04 | (xmm << 3))); osr_e(em,0x13);
        /* movsd xmm, [r11+rdx] */
        done = osr_emit_local_jmp(em);
        osr_patch_local(em, to_int);
        osr_e(em,0x49); osr_e(em,0x63); osr_e(em,0x04); osr_e(em,0x13);
        /* movsxd rax, dword [r11+rdx] */
        osr_emit_cvtsi2sd_rax(em, xmm);
        osr_patch_local(em, done);
    }
}
/* xmm_k = base[idx+off] as double: plain fast array (int/float tag),
 * Float64Array (movsd), Float32Array (movss+cvtss2sd, exact widening
 * as the helper's (double)float), integer typed arrays via the int
 * dispatch + cvtsi2sd. Float16/BigInt/detached/OOB/hole/getter all
 * miss to the helper stub. Unsigned bounds catch negative indices;
 * a slow/detached array has count 0 and misses, as in the int path. */
static void osr_emit_elem_double(MBOSREmit *em, int base_cell,
                                 int idx_cell, int64_t off,
                                 int stub_label, int xmm)
{
    int to_plain, to_f64, to_f32, done[8], n_done = 0, k;
    osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x83);
    osr_e32(em,(uint32_t)((int)offsetof(MBOSRNativeState, objs) +
                          base_cell * 8)); /* mov rax, objs[base] */
    osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
    osr_jump(em, CC_E, stub_label);
    osr_emit_idx_rcx(em, idx_cell, off);
    osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0xC1); /* mov r9, rax */
    osr_e(em,0x44); osr_e(em,0x0F); osr_e(em,0xB7); osr_e(em,0x90);
    osr_e32(em,(uint32_t)offsetof(MBJSObject, class_id));
    osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
    osr_e32(em,(uint32_t)MBJS_CLASS_ARRAY);
    to_plain = osr_emit_local_jcc(em, CC_E);
    osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
    osr_e32(em,(uint32_t)MBJS_CLASS_FLOAT64_ARRAY);
    to_f64 = osr_emit_local_jcc(em, CC_E);
    osr_e(em,0x41); osr_e(em,0x81); osr_e(em,0xFA);
    osr_e32(em,(uint32_t)MBJS_CLASS_FLOAT32_ARRAY);
    to_f32 = osr_emit_local_jcc(em, CC_E);
    /* integer typed arrays (and stub for everything else) */
    osr_emit_elem_dispatch(em, stub_label, 0, 1);
    osr_emit_cvtsi2sd_rax(em, xmm);
    done[n_done++] = osr_emit_local_jmp(em);
#define OSR_ELEM_BOUNDS_PTR()                                           \
    do {                                                                \
        osr_e(em,0x41); osr_e(em,0x8B); osr_e(em,0x91);                 \
        osr_e32(em,(uint32_t)offsetof(MBJSObject, u.array.count));      \
        osr_e(em,0x48); osr_e(em,0x39); osr_e(em,0xD1);                 \
        osr_jump(em, CC_AE, stub_label);                                \
        osr_e(em,0x49); osr_e(em,0x8B); osr_e(em,0x91);                 \
        osr_e32(em,(uint32_t)offsetof(MBJSObject, u.array.u.ptr));      \
    } while (0)
    osr_patch_local(em, to_plain);
    OSR_ELEM_BOUNDS_PTR();
    osr_e(em,0x48); osr_e(em,0xC1); osr_e(em,0xE1); osr_e(em,4);
    osr_e(em,0x4C); osr_e(em,0x8D); osr_e(em,0x04); osr_e(em,0x0A);
    /* lea r8, [rdx+rcx] slot */
    osr_e(em,0x49); osr_e(em,0x83); osr_e(em,0x78);
    osr_e(em,8); osr_e(em,0); /* cmp qword [r8+8], 0 */
    {
        int to_int = osr_emit_local_jcc(em, CC_E);
        osr_e(em,0x49); osr_e(em,0x83); osr_e(em,0x78);
        osr_e(em,8); osr_e(em,MBJS_TAG_FLOAT64);
        osr_jump(em, CC_NE, stub_label);
        osr_e(em,0xF2); osr_e(em,0x41); osr_e(em,0x0F); osr_e(em,0x10);
        osr_e(em,(uint8_t)(xmm << 3));
        /* movsd xmm, [r8] */
        done[n_done++] = osr_emit_local_jmp(em);
        osr_patch_local(em, to_int);
        osr_e(em,0x49); osr_e(em,0x63); osr_e(em,0x00);
        /* movsxd rax, dword [r8] */
        osr_emit_cvtsi2sd_rax(em, xmm);
        done[n_done++] = osr_emit_local_jmp(em);
    }
    osr_patch_local(em, to_f64);
    OSR_ELEM_BOUNDS_PTR();
    osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
    osr_e(em,(uint8_t)(0x04 | (xmm << 3))); osr_e(em,0xCA);
    /* movsd xmm, [rdx+rcx*8] */
    done[n_done++] = osr_emit_local_jmp(em);
    osr_patch_local(em, to_f32);
    OSR_ELEM_BOUNDS_PTR();
    osr_e(em,0xF3); osr_e(em,0x0F); osr_e(em,0x10);
    osr_e(em,(uint8_t)(0x04 | (xmm << 3))); osr_e(em,0x8A);
    /* movss xmm, [rdx+rcx*4] */
    osr_e(em,0xF3); osr_e(em,0x0F); osr_e(em,0x5A);
    osr_e(em,(uint8_t)(0xC0 | (xmm << 3) | xmm));
    /* cvtss2sd xmm, xmm */
    done[n_done++] = osr_emit_local_jmp(em);
    for (k = 0; k < n_done; k++)
        osr_patch_local(em, done[k]);
#undef OSR_ELEM_BOUNDS_PTR
}
/* xmm = one read as guarded double. Kind 4 loads the cell's
 * current numeric value exactly: fvals when flagged float
 * (maintained by every float write), cvtsi2sd of vals when
 * int (vals is authoritative; fvals may be stale after int
 * writes). */
static void osr_emit_read_double(MBOSREmit *em,
                                 const MBOSRReadDesc *d, int ip,
                                 int slot, int stub_label, int xmm)
{
    if (d->kind == 1)
        osr_emit_array_field_double(em, d->a, d->b, d->imm, ip,
                                    slot, d->atom, stub_label, xmm);
    else if (d->kind == 2)
        osr_emit_loc_field_double(em, d->a, ip, slot, d->atom,
                                  stub_label, xmm);
    else if (d->kind == 4) {
        int to_int, done;
        osr_e(em,0x80); osr_e(em,0xBB);
        osr_e32(em,(uint32_t)NAT_CELL_FLOAT(d->a)); osr_e(em,0);
        /* cmp byte cell_float[a], 0 */
        to_int = osr_emit_local_jcc(em, CC_E);
        osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
        osr_e(em,(uint8_t)(0x83 | (xmm << 3)));
        osr_e32(em,(uint32_t)NAT_FVALS(d->a));
        /* movsd xmm, fvals[a] */
        done = osr_emit_local_jmp(em);
        osr_patch_local(em, to_int);
        osr_ld_rax(em, NAT_VALS(d->a));
        osr_emit_cvtsi2sd_rax(em, xmm);
        osr_patch_local(em, done);
    } else
        osr_emit_elem_double(em, d->a, d->b, d->imm, stub_label,
                             xmm);
}
/* xmm1/xmm2 = same-object field pair as doubles under one
 * shape compare (guard slots slot/slot+1). Length atoms miss
 * to the helper through the dual offset sentinel check. */
static void osr_emit_dual_pair_double(MBOSREmit *em,
                                      const MBOSRReadDesc *d, int ip,
                                      int slot, int stub_label)
{
    if (d->kind == 1)
        osr_emit_array_elem_fast(em, d->a, d->b, d->imm,
                                 stub_label);
    else
        osr_emit_loc_obj_fast(em, d->a, stub_label);
    osr_emit_dual_field_double(em, ip, slot, stub_label);
}
/* Scale xmm_src (1 or 2) by the const-pool slot [ip][slot]:
 * div/mul take the pool slot as a memory operand (the constant is
 * materialized once at native entry; no xmm register could hold
 * it across helper calls, all xmm are caller-saved in SysV);
 * mod calls libm fmod exactly as the helper, preserving the
 * other read register through a state scratch slot. op: 0 div,
 * 1 mul, 2 mod, 3 identity. */
#define NAT_POOL(ip, slot)                                              \
    ((int)offsetof(MBOSRNativeState, const_pool) + (ip) * 24 +          \
     (slot) * 8)
static void osr_emit_scale_xmm(MBOSREmit *em, int ip, int slot,
                               int op, int xmm_src, int preserve)
{
    if (op == 3)
        return;
    if (op == 2) {
        int scratch = (int)offsetof(MBOSRNativeState, helper_fout);
        if (preserve >= 0) {
            osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x11);
            osr_e(em,(uint8_t)(0x83 | (preserve << 3)));
            osr_e32(em,(uint32_t)scratch);
            /* movsd [rbx+scratch], xmm_preserve */
        }
        osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
        osr_e(em,(uint8_t)(0xC0 | xmm_src)); /* movsd xmm0, xmm_src */
        osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
        osr_e(em,0x8B); osr_e32(em,(uint32_t)NAT_POOL(ip, slot));
        /* movsd xmm1, [rbx+pool] */
        osr_mov_rax_imm(em, (int64_t)(intptr_t)fmod);
        osr_e(em,0xFF); osr_e(em,0xD0); /* call fmod */
        osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
        osr_e(em,(uint8_t)(0xC0 | (xmm_src << 3)));
        /* movsd xmm_src, xmm0 */
        if (preserve >= 0) {
            osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
            osr_e(em,(uint8_t)(0x83 | (preserve << 3)));
            osr_e32(em,(uint32_t)scratch);
            /* movsd xmm_preserve, [rbx+scratch] */
        }
        return;
    }
    osr_e(em,0xF2); osr_e(em,0x0F);
    osr_e(em,(uint8_t)(op == 0 ? 0x5E : 0x59));
    osr_e(em,(uint8_t)(0x83 | (xmm_src << 3)));
    osr_e32(em,(uint32_t)NAT_POOL(ip, slot));
    /* divsd/mulsd xmm_src, [rbx+pool] */
}
/* Scale one of three read registers, preserving the other two
 * across an fmod call through the mix_scratch state slots. */
static void osr_emit_scale_xmm3(MBOSREmit *em, int ip, int slot,
                                int op, int xmm_src, int pres1,
                                int pres2)
{
    int scratch = (int)offsetof(MBOSRNativeState, mix_scratch);
    int pres[2] = { pres1, pres2 }, k;
    if (op != 2) {
        osr_emit_scale_xmm(em, ip, slot, op, xmm_src, -1);
        return;
    }
    for (k = 0; k < 2; k++) {
        osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x11);
        osr_e(em,(uint8_t)(0x83 | (pres[k] << 3)));
        osr_e32(em,(uint32_t)(scratch + k * 8));
        /* movsd [rbx+mix_scratch+k], xmm_pres */
    }
    osr_emit_scale_xmm(em, ip, slot, op, xmm_src, -1);
    for (k = 0; k < 2; k++) {
        osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
        osr_e(em,(uint8_t)(0x83 | (pres[k] << 3)));
        osr_e32(em,(uint32_t)(scratch + k * 8));
        /* movsd xmm_pres, [rbx+mix_scratch+k] */
    }
}
/* Fused accumulate SSE block: xmm1 (+ xmm2) loaded under guard, then
 * xmm0 = acc, addsd in JS order, transactional float cell write. */
static void osr_emit_fused_sse(MBOSREmit *em, MBOSREntry *e,
                               MBOSRInstr *in, int ip,
                               int stub_label, int done_label)
{
    int two = 0, three = 0, three_b = 0, to_int_acc, acc_done;
    switch (in->op) {
    case MB_OSR_OP_ADD_ELEM_CELL:
        osr_emit_elem_double(em, in->a, in->b, in->imm, stub_label, 1);
        break;
    case MB_OSR_OP_ADD_ELEM2_CELL:
        osr_emit_elem_double(em, in->a, in->b, in->imm, stub_label, 1);
        osr_emit_elem_double(em, in->a2, in->b2, in->imm2, stub_label, 2);
        two = 1;
        break;
    case MB_OSR_OP_ADD_FIELD_CELL:
        osr_emit_array_field_double(em, in->a, in->b, in->imm, ip, 0,
                                    in->atom, stub_label, 1);
        break;
    case MB_OSR_OP_ADD_FIELD2_CELL:
        if (in->a == in->a2 && in->b == in->b2 && in->imm == in->imm2) {
            osr_emit_array_elem_fast(em, in->a, in->b, in->imm,
                                     stub_label);
            osr_emit_dual_field_double(em, ip, 0, stub_label);
        } else {
            osr_emit_array_field_double(em, in->a, in->b, in->imm, ip, 0,
                                        in->atom, stub_label, 1);
            osr_emit_array_field_double(em, in->a2, in->b2, in->imm2, ip,
                                        1, in->atom2, stub_label, 2);
        }
        two = 1;
        break;
    case MB_OSR_OP_ADD_LOCFIELD_CELL:
        osr_emit_loc_field_double(em, in->a, ip, 0, in->atom,
                                  stub_label, 1);
        break;
    case MB_OSR_OP_ADD_LOCFIELD2_CELL:
        if (in->a == in->a2) {
            osr_emit_loc_obj_fast(em, in->a, stub_label);
            osr_emit_dual_field_double(em, ip, 0, stub_label);
        } else {
            osr_emit_loc_field_double(em, in->a, ip, 0, in->atom,
                                      stub_label, 1);
            osr_emit_loc_field_double(em, in->a2, ip, 1, in->atom2,
                                      stub_label, 2);
        }
        two = 1;
        break;
    case MB_OSR_OP_ADD_MIX2_CELL: {
        MBOSRReadDesc d0, d1;
        mb_osr_read_desc(e, in, ip, 0, &d0);
        mb_osr_read_desc(e, in, ip, 1, &d1);
        if (mb_osr_same_obj_pair(&d0, &d1))
            osr_emit_dual_pair_double(em, &d0, ip, 0, stub_label);
        else {
            osr_emit_read_double(em, &d0, ip, 0, stub_label, 1);
            osr_emit_read_double(em, &d1, ip, 1, stub_label, 2);
        }
        two = 1;
        break;
    }
    case MB_OSR_OP_ADD_MIX3_CELL: {
        MBOSRReadDesc d[3];
        int k;
        for (k = 0; k < 3; k++)
            mb_osr_read_desc(e, in, ip, k, &d[k]);
        if (mb_osr_same_obj_pair(&d[0], &d[1])) {
            /* xmm1 = x, xmm2 = y under one shape compare */
            osr_emit_dual_pair_double(em, &d[0], ip, 0, stub_label);
            osr_emit_read_double(em, &d[2], ip, 2, stub_label, 3);
        } else if (mb_osr_same_obj_pair(&d[1], &d[2])) {
            /* xmm3 = x, xmm1 = y, xmm2 = z (dual pair) */
            osr_emit_read_double(em, &d[0], ip, 0, stub_label, 3);
            osr_emit_dual_pair_double(em, &d[1], ip, 1, stub_label);
            three_b = 1;
        } else {
            osr_emit_read_double(em, &d[0], ip, 0, stub_label, 1);
            osr_emit_read_double(em, &d[1], ip, 1, stub_label, 2);
            osr_emit_read_double(em, &d[2], ip, 2, stub_label, 3);
        }
        three = 1;
        break;
    }
    default:
        osr_jump(em, -1, stub_label);
        return;
    }
    if (three) {
        /* three-read rhs in xmm1, JS order ((x +/- y) +/- z)
         * with each-read scales first; accumulator after. */
        int xr = three_b ? 3 : 1, yr = three_b ? 1 : 2,
            zr = three_b ? 2 : 3;
        if (in->sk & 8) {
            osr_emit_scale_xmm3(em, ip, 0, in->sk >> 4 & 3, xr,
                                yr, zr);
            osr_emit_scale_xmm3(em, ip, 1, in->sk >> 6 & 3, yr,
                                xr, zr);
            osr_emit_scale_xmm3(em, ip, 2, e->mix3[ip].op3, zr,
                                xr, yr);
        }
        osr_e(em,0xF2); osr_e(em,0x0F);
        osr_e(em,(uint8_t)((in->sk & 2) ? 0x5C : 0x58));
        osr_e(em,(uint8_t)(0xC0 | (xr << 3) | yr));
        /* addsd/subsd xmm_x, xmm_y */
        osr_e(em,0xF2); osr_e(em,0x0F);
        osr_e(em,(uint8_t)((in->sk & 4) ? 0x5C : 0x58));
        osr_e(em,(uint8_t)(0xC0 | (xr << 3) | zr));
        /* addsd/subsd xmm_x, xmm_z */
        if (xr != 1) {
            osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
            osr_e(em,(uint8_t)(0xC0 | (1 << 3) | xr));
            /* movsd xmm1, xmm_x */
        }
    } else if (!two && mb_osr_acc_is_scaled(in->a2)) {
        /* scaled single read: xmm1 = xmm1 / k, xmm1 * k or
         * fmod(xmm1, k) on the guarded value, k from the const
         * pool (div-by-zero, mod-by-zero, NaN and -0 propagate
         * exactly as the interpreter's). The fmod call clobbers
         * caller-saved registers only; rbx (state) is
         * callee-saved, the guard registers are dead, and the
         * accumulator is loaded after the call. rsp is 16-byte
         * aligned at calls by the prologue, as for the generic
         * MOD SSE stub. */
        osr_emit_scale_xmm(em, ip, 0,
                           in->a2 == 5 || in->a2 == 6 ? 2
                           : (in->a2 & 1) ? 0 : 1,
                           1, -1);
    } else if (two) {
        /* two-read rhs in xmm1, JS order: each-scaled terms first
         * (x <op1> k1 +/- y <op2> k2), or the plain/sum-scaled
         * (x +/- y) then scaled; the accumulator combines after,
         * never (acc + x) + y. */
        int mode = mb_osr_two_mode(in->sk);
        if (mode == 2) {
            osr_emit_scale_xmm(em, ip, 0, in->sk >> 4 & 3, 1, 2);
            osr_emit_scale_xmm(em, ip, 1, in->sk >> 6 & 3, 2, 1);
        }
        osr_e(em,0xF2); osr_e(em,0x0F);
        osr_e(em,(uint8_t)((in->sk & 2) ? 0x5C : 0x58));
        osr_e(em,0xCA); /* addsd/subsd xmm1, xmm2 */
        if (mode == 1)
            osr_emit_scale_xmm(em, ip, 0, in->sk >> 4 & 3, 1, -1);
    }
    /* xmm0 = accumulator (float cell: fvals; int cell: exact cvtsi) */
    osr_e(em,0x80); osr_e(em,0xBB);
    osr_e32(em,(uint32_t)NAT_CELL_FLOAT(in->c)); osr_e(em,0);
    to_int_acc = osr_emit_local_jcc(em, CC_E);
    osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10); osr_e(em,0x83);
    osr_e32(em,(uint32_t)NAT_FVALS(in->c)); /* movsd xmm0, fvals[c] */
    acc_done = osr_emit_local_jmp(em);
    osr_patch_local(em, to_int_acc);
    osr_ld_rax(em, NAT_VALS(in->c));
    osr_e(em,0xF2); osr_e(em,0x48); osr_e(em,0x0F); osr_e(em,0x2A);
    osr_e(em,0xC0); /* cvtsi2sd xmm0, rax */
    osr_patch_local(em, acc_done);
    osr_e(em,0xF2); osr_e(em,0x0F);
    osr_e(em,(uint8_t)(((two || three) ? (in->sk & 1)
                             : mb_osr_acc_is_sub(in->a2)) ? 0x5C
                                                           : 0x58));
    osr_e(em,0xC1);
    /* addsd/subsd xmm0, xmm1 (sub for a -= accumulate) */
    osr_write_cell_f(em, in->c);
    if (in->t >= 0)
        osr_write_cell_f(em, in->t);
    osr_jump(em, -1, done_label);
}
/* Can this single-read accumulate run the native int path (int
 * accumulator routed here, int read tag guarded by the fast read)?
 * Plain add/sub always; mod only with an integral nonzero constant
 * (exact idiv remainder, as in mb_osr_acc_apply); div/mul scaled
 * kinds are float ops and take the SSE/helper path. */
static int mb_osr_acc_int_native(MBOSRInstr *in)
{
    double k;
    if (in->a2 == 0 || in->a2 == 7)
        return 1;
    if (in->a2 != 5 && in->a2 != 6)
        return 0;
    memcpy(&k, &in->imm2, sizeof(k));
    return k != 0 && mb_osr_is_int_double(k);
}
/* rax = guarded int read value; combine into accumulator cell c
 * (mod: idiv remainder, a -0 remainder adds 0 to the int
 * accumulator, exact as JS; sub: neg then add, the read is
 * int32/typed-array bounded so neg cannot overflow), safe-range
 * check, transactional write. Overflow/unsafe deopts before any
 * write, rolling back the iteration. */
static void osr_emit_acc_int_tail(MBOSREmit *em, MBOSRInstr *in,
                                  int deopt_label, int done_label)
{
    if (in->a2 == 5 || in->a2 == 6) {
        double k;
        memcpy(&k, &in->imm2, sizeof(k));
        osr_e(em,0x48); osr_e(em,0xB9);
        osr_e64(em,(uint64_t)(int64_t)k); /* mov rcx, k */
        osr_e(em,0x48); osr_e(em,0x99); /* cqo */
        osr_e(em,0x48); osr_e(em,0xF7); osr_e(em,0xF9); /* idiv rcx */
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xD0);
        /* mov rax, rdx (remainder, sign of dividend) */
    }
    if (mb_osr_acc_is_sub(in->a2)) {
        osr_e(em,0x48); osr_e(em,0xF7); osr_e(em,0xD8); /* neg rax */
    }
    osr_op_rax_mem(em, 0x03, NAT_VALS(in->c)); /* add rax, vals[c] */
    osr_jump(em, CC_O, deopt_label);
    osr_safe_rax(em, deopt_label);
    osr_write_cell(em, in->c);
    if (in->t >= 0)
        osr_write_cell(em, in->t);
    osr_jump(em, -1, done_label);
}
/* Two-read int tail: rax = second read y, first read x in r8
 * (dual-field fast path) or helper_out. Only plain and mod-scaled
 * combine forms reach here (mb_osr_acc2_int_native); div/mul
 * scaled forms take the SSE/helper path. rhs is formed first
 * (x +/- y, with idiv remainders for mod scales; a -0 remainder
 * is 0 here and leaves an int accumulator exact), then
 * acc +/- rhs with overflow/safe-range deopt before any write. */
static void osr_emit_acc2_int_tail(MBOSREmit *em, MBOSRInstr *in,
                                   const double *sc,
                                   int first_in_r8, int deopt_label,
                                   int done_label)
{
    int mode = mb_osr_two_mode(in->sk);
    if (!first_in_r8) {
        osr_e(em,0x4C); osr_e(em,0x8B); osr_e(em,0x83);
        osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, helper_out));
        /* mov r8, [rbx+helper_out] (x) */
    }
    if (mode == 2 && (in->sk >> 6 & 3) == 2) {
        double k;
        k = sc[1];
        osr_e(em,0x48); osr_e(em,0xB9);
        osr_e64(em,(uint64_t)(int64_t)k); /* mov rcx, k2 */
        osr_e(em,0x48); osr_e(em,0x99); /* cqo */
        osr_e(em,0x48); osr_e(em,0xF7); osr_e(em,0xF9); /* idiv rcx */
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xD0);
        /* mov rax, rdx (y % k2) */
    }
    if (mode == 2 && (in->sk >> 4 & 3) == 2) {
        double k;
        k = sc[0];
        osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0xC1);
        /* mov r9, rax (preserve y term) */
        osr_e(em,0x4C); osr_e(em,0x89); osr_e(em,0xC0);
        /* mov rax, r8 (x) */
        osr_e(em,0x48); osr_e(em,0xB9);
        osr_e64(em,(uint64_t)(int64_t)k); /* mov rcx, k1 */
        osr_e(em,0x48); osr_e(em,0x99); /* cqo */
        osr_e(em,0x48); osr_e(em,0xF7); osr_e(em,0xF9); /* idiv rcx */
        osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0xD0);
        /* mov r8, rdx (x % k1) */
        osr_e(em,0x4C); osr_e(em,0x89); osr_e(em,0xC8);
        /* mov rax, r9 */
    }
    if (in->sk & 2) {
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xC1);
        /* mov rcx, rax (y term) */
        osr_e(em,0x4C); osr_e(em,0x89); osr_e(em,0xC0);
        /* mov rax, r8 (x term) */
        osr_e(em,0x48); osr_e(em,0x29); osr_e(em,0xC8);
        /* sub rax, rcx (rhs = x - y) */
    } else {
        osr_e(em,0x4A); osr_e(em,0x8D); osr_e(em,0x04); osr_e(em,0x00);
        /* lea rax, [r8+rax] (rhs = x + y) */
    }
    if (mode == 1) {
        double k;
        k = sc[0];
        osr_e(em,0x48); osr_e(em,0xB9);
        osr_e64(em,(uint64_t)(int64_t)k); /* mov rcx, k */
        osr_e(em,0x48); osr_e(em,0x99); /* cqo */
        osr_e(em,0x48); osr_e(em,0xF7); osr_e(em,0xF9); /* idiv rcx */
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xD0);
        /* mov rax, rdx (rhs % k) */
    }
    if (in->sk & 1) {
        osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_VALS(in->c));
        /* mov rcx, vals[c] */
        osr_e(em,0x48); osr_e(em,0x29); osr_e(em,0xC1);
        /* sub rcx, rax */
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xC8);
        /* mov rax, rcx */
    } else {
        osr_op_rax_mem(em, 0x03, NAT_VALS(in->c));
        /* add rax, vals[c] */
    }
    osr_jump(em, CC_O, deopt_label);
    osr_safe_rax(em, deopt_label);
    osr_write_cell(em, in->c);
    if (in->t >= 0)
        osr_write_cell(em, in->t);
    osr_jump(em, -1, done_label);
}
/* rax = rax % k (exact idiv remainder, sign of dividend) */
static void osr_emit_mod_rax_k(MBOSREmit *em, double k)
{
    osr_e(em,0x48); osr_e(em,0xB9);
    osr_e64(em,(uint64_t)(int64_t)k); /* mov rcx, k */
    osr_e(em,0x48); osr_e(em,0x99); /* cqo */
    osr_e(em,0x48); osr_e(em,0xF7); osr_e(em,0xF9); /* idiv rcx */
    osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xD0);
    /* mov rax, rdx */
}
/* Three-read int tail: rax = z, x in helper_out, y in r8
 * (dual23 pair) or helper_idx. Only plain and mod/identity
 * each-scaled forms reach here (mb_osr_acc3_int_native).
 * rhs = ((x +/- y) +/- z) formed first (idiv remainders for
 * mod scales; a -0 remainder is 0 and leaves an int
 * accumulator exact), then acc +/- rhs with overflow/safe
 * deopt before any write. Terms are bounded by 2^53, so the
 * intermediates cannot overflow int64. */
static void osr_emit_acc3_int_tail(MBOSREmit *em, MBOSRInstr *in,
                                   const MBOSRMix3 *side,
                                   const double *sc, int y_in_r8,
                                   int deopt_label, int done_label)
{
    if ((in->sk & 8) && side->op3 == 2)
        osr_emit_mod_rax_k(em, sc[2]);
    osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0xC1);
    /* mov r9, rax (z term) */
    if (y_in_r8) {
        osr_e(em,0x4C); osr_e(em,0x89); osr_e(em,0xC0);
        /* mov rax, r8 (y) */
    } else {
        osr_ld_rax(em, (int)offsetof(MBOSRNativeState, helper_idx));
    }
    if ((in->sk & 8) && (in->sk >> 6 & 3) == 2)
        osr_emit_mod_rax_k(em, sc[1]);
    osr_e(em,0x49); osr_e(em,0x89); osr_e(em,0xC0);
    /* mov r8, rax (y term) */
    osr_ld_rax(em, (int)offsetof(MBOSRNativeState, helper_out));
    if ((in->sk & 8) && (in->sk >> 4 & 3) == 2)
        osr_emit_mod_rax_k(em, sc[0]);
    if (in->sk & 2) {
        osr_e(em,0x4C); osr_e(em,0x29); osr_e(em,0xC0);
        /* sub rax, r8 */
    } else {
        osr_e(em,0x4C); osr_e(em,0x01); osr_e(em,0xC0);
        /* add rax, r8 */
    }
    if (in->sk & 4) {
        osr_e(em,0x4C); osr_e(em,0x29); osr_e(em,0xC8);
        /* sub rax, r9 */
    } else {
        osr_e(em,0x4C); osr_e(em,0x01); osr_e(em,0xC8);
        /* add rax, r9 */
    }
    if (in->sk & 1) {
        osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x8B);
        osr_e32(em,(uint32_t)NAT_VALS(in->c));
        /* mov rcx, vals[c] */
        osr_e(em,0x48); osr_e(em,0x29); osr_e(em,0xC1);
        /* sub rcx, rax */
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xC8);
        /* mov rax, rcx */
    } else {
        osr_op_rax_mem(em, 0x03, NAT_VALS(in->c));
        /* add rax, vals[c] */
    }
    osr_jump(em, CC_O, deopt_label);
    osr_safe_rax(em, deopt_label);
    osr_write_cell(em, in->c);
    if (in->t >= 0)
        osr_write_cell(em, in->t);
    osr_jump(em, -1, done_label);
}
#else
#define MB_OSR_NATIVE_FIELD_FAST 0
#endif




/* ---- SSE2 non-fused float ops (general variant) ----
 * Generic numeric ops whose operand float flag is set used to call
 * mb_osr_native_float_op per iteration. They now run inline: load
 * operands as doubles (movsd when flagged float, cvtsi2sd from the
 * exact int64 otherwise), one SSE2 op, store back as a flagged
 * float slot/cell. addsd/subsd/mulsd/divsd are IEEE-754 double ops,
 * so NaN/-0/Infinity/div-by-zero match the interpreter exactly;
 * MOD calls libm fmod with the same arguments the helper used.
 * Results are not normalized back to int when integral: the double
 * is the exact JS number and later ops route on the flag, as with
 * the fused SSE accumulate. ToInt32 ops (bitwise, shifts, not) run
 * inline via cvttsd2si when trunc(operand) fits int32 exactly
 * (-2^31-1 < d < 2^31); NaN/Infinity/larger magnitudes fall back to
 * the helper's exact fmod-based ToInt32. Branch ops normalize their float operand(s) to an int
 * 0/1 (or an int pair with the same comparison outcome) in the
 * scratch stack slots and re-enter the ip, so the int branch code
 * owns backedge accounting, poll and exit exactly as before. */
#define NAT_IFVAL(c) ((int)offsetof(MBOSRNativeState, inline_fvals) + (c) * 8)
#define NAT_IFSTK(d) ((int)offsetof(MBOSRNativeState, inline_fstack) + (d) * 8)
static int osr_sse_jcc(MBOSREmit *em, int cc)
{
    int at;
    osr_e(em,0x0F); osr_e(em,(uint8_t)(0x80 + cc));
    at = em->pos;
    osr_e32(em,0);
    return at;
}
static int osr_sse_jmp(MBOSREmit *em)
{
    int at;
    osr_e(em,0xE9);
    at = em->pos;
    osr_e32(em,0);
    return at;
}
static void osr_sse_patch(MBOSREmit *em, int at)
{
    int32_t rel = em->pos - (at + 4);
    memcpy(em->buf + at, &rel, 4);
}
/* movsd xmm, [rbx+disp] / movsd [rbx+disp], xmm */
static void osr_emit_movsd_ld(MBOSREmit *em, int xmm, int disp)
{
    osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x10);
    osr_e(em,(uint8_t)(0x83 | (xmm << 3))); osr_e32(em,(uint32_t)disp);
}
static void osr_emit_movsd_st(MBOSREmit *em, int disp, int xmm)
{
    osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x11);
    osr_e(em,(uint8_t)(0x83 | (xmm << 3))); osr_e32(em,(uint32_t)disp);
}
/* xmm = numeric slot/cell as double, routing on its float flag */
static void osr_emit_load_double(MBOSREmit *em, int flag_disp,
                                 int f_disp, int i_disp, int xmm)
{
    int to_int, done;
    osr_e(em,0x80); osr_e(em,0xBB); osr_e32(em,(uint32_t)flag_disp);
    osr_e(em,0); /* cmp byte [rbx+flag], 0 */
    to_int = osr_sse_jcc(em, CC_E);
    osr_emit_movsd_ld(em, xmm, f_disp);
    done = osr_sse_jmp(em);
    osr_sse_patch(em, to_int);
    osr_ld_rax(em, i_disp);
    osr_e(em,0xF2); osr_e(em,0x48); osr_e(em,0x0F); osr_e(em,0x2A);
    osr_e(em,(uint8_t)(0xC0 | (xmm << 3))); /* cvtsi2sd xmm, rax */
    osr_sse_patch(em, done);
}
static void osr_emit_load_cell_double(MBOSREmit *em, int c, int xmm)
{
    osr_emit_load_double(em, NAT_CELL_FLOAT(c), NAT_FVALS(c),
                         NAT_VALS(c), xmm);
}
static void osr_emit_load_stack_double(MBOSREmit *em, int d, int xmm)
{
    osr_emit_load_double(em, NAT_STK_FLOAT(d), NAT_FSTK(d),
                         NAT_STK(d), xmm);
}
/* fstack[d] = xmm0, stack_float[d] = 1 */
static void osr_emit_store_stack_float(MBOSREmit *em, int d)
{
    osr_emit_movsd_st(em, NAT_FSTK(d), 0);
    osr_e(em,0xC6); osr_e(em,0x83);
    osr_e32(em,(uint32_t)NAT_STK_FLOAT(d)); osr_e(em,1);
}
/* xmm1 = constant double */
static void osr_emit_const_xmm1(MBOSREmit *em, double v)
{
    uint64_t bits;
    memcpy(&bits, &v, sizeof(bits));
    osr_mov_rax_imm(em, (int64_t)bits);
    osr_e(em,0x66); osr_e(em,0x48); osr_e(em,0x0F); osr_e(em,0x6E);
    osr_e(em,0xC8); /* movq xmm1, rax */
}
/* xmm0 = xmm0 <op> xmm1 (add 58, sub 5C, mul 59, div 5E) */
static void osr_emit_sse_op_xmm1(MBOSREmit *em, uint8_t op)
{
    osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,op); osr_e(em,0xC1);
}
/* rax = (xmm0 cmp xmm1) ? 1 : 0, exact for NaN (all comparisons
 * false except !=). ucomisd sets CF/ZF/PF on unordered, so the
 * ordered forms swap operands to use above/above-or-equal, and
 * equality masks with PF. */
static void osr_emit_cmp_result_rax(MBOSREmit *em, int kind)
{
    switch (kind & 7) {
    case 0: case 1: /* lt, le: compare b against a */
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xC8);
        osr_e(em,0x0F); osr_e(em,kind == 0 ? 0x97 : 0x93);
        osr_e(em,0xC0); /* seta/setae al */
        break;
    case 2: case 3: /* gt, ge */
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xC1);
        osr_e(em,0x0F); osr_e(em,kind == 2 ? 0x97 : 0x93);
        osr_e(em,0xC0);
        break;
    case 4: case 6: /* eq, strict eq */
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xC1);
        osr_e(em,0x0F); osr_e(em,0x94); osr_e(em,0xC0); /* sete al */
        osr_e(em,0x0F); osr_e(em,0x9B); osr_e(em,0xC1); /* setnp cl */
        osr_e(em,0x20); osr_e(em,0xC8); /* and al, cl */
        break;
    default: /* ne, strict ne */
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xC1);
        osr_e(em,0x0F); osr_e(em,0x95); osr_e(em,0xC0); /* setne al */
        osr_e(em,0x0F); osr_e(em,0x9A); osr_e(em,0xC1); /* setp cl */
        osr_e(em,0x08); osr_e(em,0xC8); /* or al, cl */
        break;
    }
    osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0xC0); /* movzx eax, al */
}
static int osr_sse_stub_supported(int op)
{
    switch (op) {
    case MB_OSR_OP_PUSH_F: case MB_OSR_OP_DIV:
    case MB_OSR_OP_GET: case MB_OSR_OP_PUT: case MB_OSR_OP_SET:
    case MB_OSR_OP_DUP: case MB_OSR_OP_INC_CELL:
    case MB_OSR_OP_DEC_CELL: case MB_OSR_OP_ADD_CELL:
    case MB_OSR_OP_COPY_CELL: case MB_OSR_OP_ADD_CELL_CELL:
    case MB_OSR_OP_SUB_CELL_CELL: case MB_OSR_OP_ADD_CELL_IMM:
    case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
    case MB_OSR_OP_MOD: case MB_OSR_OP_NEG: case MB_OSR_OP_INC:
    case MB_OSR_OP_DEC: case MB_OSR_OP_LNOT: case MB_OSR_OP_CMP:
    case MB_OSR_OP_AND: case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
    case MB_OSR_OP_SHL: case MB_OSR_OP_SAR: case MB_OSR_OP_SHR:
    case MB_OSR_OP_NOT:
    case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
    case MB_OSR_OP_CMP_IF_FALSE:
        return 1;
    default:
        return 0;
    }
}
/* Emit the SSE block for one routed generic op at its stub label.
 * ip is the IR index (branch normalization re-enters it). */
static void osr_emit_sse_stub(MBOSREmit *em, MBOSRInstr *in, int d,
                              int ip, int done_label)
{
    switch (in->op) {
    case MB_OSR_OP_PUSH_F:
        osr_mov_rax_imm(em, in->imm);
        osr_e(em,0x66); osr_e(em,0x48); osr_e(em,0x0F); osr_e(em,0x6E);
        osr_e(em,0xC0); /* movq xmm0, rax */
        osr_emit_store_stack_float(em, d);
        break;
    case MB_OSR_OP_ADD: case MB_OSR_OP_SUB:
    case MB_OSR_OP_MUL: case MB_OSR_OP_DIV:
        osr_emit_load_stack_double(em, d - 2, 0);
        osr_emit_load_stack_double(em, d - 1, 1);
        osr_emit_sse_op_xmm1(em, in->op == MB_OSR_OP_ADD ? 0x58
                                 : in->op == MB_OSR_OP_SUB ? 0x5C
                                 : in->op == MB_OSR_OP_MUL ? 0x59
                                                           : 0x5E);
        osr_emit_store_stack_float(em, d - 2);
        break;
    case MB_OSR_OP_MOD:
        osr_emit_load_stack_double(em, d - 2, 0);
        osr_emit_load_stack_double(em, d - 1, 1);
        osr_mov_rax_imm(em, (int64_t)(intptr_t)fmod);
        osr_e(em,0xFF); osr_e(em,0xD0); /* call fmod(xmm0, xmm1) */
        osr_emit_store_stack_float(em, d - 2);
        break;
    case MB_OSR_OP_GET:
        osr_emit_load_cell_double(em, in->a, 0);
        osr_emit_store_stack_float(em, d);
        break;
    case MB_OSR_OP_PUT: case MB_OSR_OP_SET:
        osr_emit_load_stack_double(em, d - 1, 0);
        osr_write_cell_f(em, in->a);
        break;
    case MB_OSR_OP_DUP:
        osr_ld_rax(em, NAT_STK(d - 1));
        osr_st_rax(em, NAT_STK(d));
        osr_ld_rax(em, NAT_FSTK(d - 1));
        osr_st_rax(em, NAT_FSTK(d));
        osr_ld_rax(em, (int)offsetof(MBOSRNativeState, objstack) +
                       (d - 1) * 8);
        osr_st_rax(em, (int)offsetof(MBOSRNativeState, objstack) +
                       d * 8);
        osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_STK_FLOAT(d - 1));
        osr_e(em,0x88); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_STK_FLOAT(d));
        break;
    case MB_OSR_OP_INC_CELL: case MB_OSR_OP_DEC_CELL:
        osr_emit_load_cell_double(em, in->a, 0);
        osr_emit_const_xmm1(em, 1.0);
        osr_emit_sse_op_xmm1(em,
                             in->op == MB_OSR_OP_INC_CELL ? 0x58 : 0x5C);
        osr_write_cell_f(em, in->a);
        break;
    case MB_OSR_OP_ADD_CELL:
        osr_emit_load_cell_double(em, in->a, 0);
        osr_emit_load_stack_double(em, d - 1, 1);
        osr_emit_sse_op_xmm1(em, 0x58);
        osr_write_cell_f(em, in->a);
        break;
    case MB_OSR_OP_COPY_CELL:
        osr_emit_load_cell_double(em, in->b, 0);
        osr_write_cell_f(em, in->a);
        break;
    case MB_OSR_OP_ADD_CELL_CELL: case MB_OSR_OP_SUB_CELL_CELL:
        osr_emit_load_cell_double(em, in->a, 0);
        osr_emit_load_cell_double(em, in->b, 1);
        osr_emit_sse_op_xmm1(em,
                             in->op == MB_OSR_OP_ADD_CELL_CELL ? 0x58
                                                               : 0x5C);
        osr_write_cell_f(em, in->a);
        if (in->op == MB_OSR_OP_ADD_CELL_CELL && in->c >= 0)
            osr_write_cell_f(em, in->c);
        break;
    case MB_OSR_OP_ADD_CELL_IMM:
        osr_emit_load_cell_double(em, in->a, 0);
        osr_emit_const_xmm1(em, (double)in->imm);
        osr_emit_sse_op_xmm1(em, 0x58);
        osr_write_cell_f(em, in->a);
        if (in->c >= 0)
            osr_write_cell_f(em, in->c);
        break;
    case MB_OSR_OP_NEG:
        osr_emit_load_stack_double(em, d - 1, 0);
        osr_mov_rax_imm(em, (int64_t)0x8000000000000000ULL);
        osr_e(em,0x66); osr_e(em,0x48); osr_e(em,0x0F); osr_e(em,0x6E);
        osr_e(em,0xC8); /* movq xmm1, rax (sign mask) */
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x57); osr_e(em,0xC1);
        /* xorpd xmm0, xmm1 */
        osr_emit_store_stack_float(em, d - 1);
        break;
    case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
        osr_emit_load_stack_double(em, d - 1, 0);
        osr_emit_const_xmm1(em, 1.0);
        osr_emit_sse_op_xmm1(em, in->op == MB_OSR_OP_INC ? 0x58 : 0x5C);
        osr_emit_store_stack_float(em, d - 1);
        break;
    case MB_OSR_OP_LNOT:
        osr_emit_load_stack_double(em, d - 1, 0);
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x57); osr_e(em,0xC9);
        /* xorpd xmm1, xmm1 */
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xC1);
        /* ucomisd xmm0, xmm1: ZF set for 0 and NaN alike */
        osr_e(em,0x0F); osr_e(em,0x94); osr_e(em,0xC0); /* sete al */
        osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0xC0);
        osr_st_rax(em, NAT_STK(d - 1));
        osr_clear_flag(em, NAT_STK_FLOAT(d - 1));
        break;
    case MB_OSR_OP_CMP:
        osr_emit_load_stack_double(em, d - 2, 0);
        osr_emit_load_stack_double(em, d - 1, 1);
        osr_emit_cmp_result_rax(em, in->a);
        osr_st_rax(em, NAT_STK(d - 2));
        osr_clear_flag(em, NAT_STK_FLOAT(d - 2));
        break;
    case MB_OSR_OP_AND: case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
    case MB_OSR_OP_SHL: case MB_OSR_OP_SAR: case MB_OSR_OP_SHR:
    case MB_OSR_OP_NOT: {
        /* ToInt32 inline: cvttsd2si truncates exactly while
         * -2147483649 < d < 2147483648. Outside that (incl. NaN,
         * caught by the low-bound jbe, and +-Infinity) the helper
         * computes the exact fmod-based ToInt32; it always succeeds
         * for these ops, so its return value needs no check. */
        int unary = in->op == MB_OSR_OP_NOT;
        int miss[4], nmiss = 0, k;
        uint64_t bits;
        double bound;
        osr_emit_load_stack_double(em, unary ? d - 1 : d - 2, 0);
        if (!unary)
            osr_emit_load_stack_double(em, d - 1, 1);
        bound = -2147483649.0;
        memcpy(&bits, &bound, sizeof(bits));
        osr_mov_rax_imm(em, (int64_t)bits);
        osr_e(em,0x66); osr_e(em,0x48); osr_e(em,0x0F); osr_e(em,0x6E);
        osr_e(em,0xD8); /* movq xmm3, rax (low bound) */
        bound = 2147483648.0;
        memcpy(&bits, &bound, sizeof(bits));
        osr_mov_rax_imm(em, (int64_t)bits);
        osr_e(em,0x66); osr_e(em,0x48); osr_e(em,0x0F); osr_e(em,0x6E);
        osr_e(em,0xD0); /* movq xmm2, rax (high bound) */
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xC3);
        miss[nmiss++] = osr_sse_jcc(em, CC_BE); /* xmm0 <= low / NaN */
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xC2);
        miss[nmiss++] = osr_sse_jcc(em, CC_AE); /* xmm0 >= high */
        if (!unary) {
            osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xCB);
            miss[nmiss++] = osr_sse_jcc(em, CC_BE); /* xmm1 <= low / NaN */
            osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xCA);
            miss[nmiss++] = osr_sse_jcc(em, CC_AE); /* xmm1 >= high */
        }
        osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x2C); osr_e(em,0xC0);
        /* cvttsd2si eax, xmm0 */
        if (unary) {
            osr_e(em,0xF7); osr_e(em,0xD0); /* not eax */
        } else {
            osr_e(em,0xF2); osr_e(em,0x0F); osr_e(em,0x2C); osr_e(em,0xC9);
            /* cvttsd2si ecx, xmm1 */
            switch (in->op) {
            case MB_OSR_OP_AND: osr_e(em,0x21); osr_e(em,0xC8); break;
            case MB_OSR_OP_OR:  osr_e(em,0x09); osr_e(em,0xC8); break;
            case MB_OSR_OP_XOR: osr_e(em,0x31); osr_e(em,0xC8); break;
            case MB_OSR_OP_SHL: osr_e(em,0xD3); osr_e(em,0xE0); break;
            case MB_OSR_OP_SAR: osr_e(em,0xD3); osr_e(em,0xF8); break;
            default:            osr_e(em,0xD3); osr_e(em,0xE8); break;
            } /* and/or/xor eax, ecx; shl/sar/shr eax, cl */
        }
        if (in->op != MB_OSR_OP_SHR) {
            osr_e(em,0x48); osr_e(em,0x63); osr_e(em,0xC0);
            /* movsxd rax, eax (SHR already zero-extends) */
        }
        osr_st_rax(em, NAT_STK(unary ? d - 1 : d - 2));
        osr_clear_flag(em, NAT_STK_FLOAT(unary ? d - 1 : d - 2));
        osr_jump(em, -1, done_label);
        for (k = 0; k < nmiss; k++)
            osr_sse_patch(em, miss[k]);
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xDF);
        /* mov rdi, rbx */
        osr_e(em,0xBE); osr_e32(em,(uint32_t)ip); /* mov esi, ip */
        osr_e(em,0xBA); osr_e32(em,(uint32_t)d);  /* mov edx, depth */
        osr_mov_rax_imm(em,
            (int64_t)(intptr_t)mb_osr_native_float_op);
        osr_e(em,0xFF); osr_e(em,0xD0); /* call rax */
        break;
    }
    case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
        osr_emit_load_stack_double(em, d - 1, 0);
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x57); osr_e(em,0xC9);
        osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E); osr_e(em,0xC1);
        /* truthy iff ZF clear (nonzero and not NaN) */
        osr_e(em,0x0F); osr_e(em,0x95); osr_e(em,0xC0); /* setne al */
        osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0xC0);
        osr_st_rax(em, NAT_STK(d - 1));
        osr_clear_flag(em, NAT_STK_FLOAT(d - 1));
        osr_jump(em, -1, ip); /* int branch code owns the rest */
        return;
    case MB_OSR_OP_CMP_IF_FALSE: {
        int kind = in->a & 7;
        osr_emit_load_stack_double(em, d - 2, 0);
        osr_emit_load_stack_double(em, d - 1, 1);
        osr_emit_cmp_result_rax(em, kind); /* rax = r */
        osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xC1);
        /* mov rcx, rax */
        osr_e(em,0x83); osr_e(em,0xF1); osr_e(em,1); /* xor ecx, 1 */
        /* int pair with the same outcome under this kind:
         * lt/le: (!r, r)  gt/ge: (r, !r)  eq: (r, 1)  ne: (r, 0) */
        if (kind <= 1) {
            osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0x8B);
            osr_e32(em,(uint32_t)NAT_STK(d - 2)); /* mov [..], rcx */
            osr_st_rax(em, NAT_STK(d - 1));
        } else if (kind == 4 || kind == 6 || kind == 5 ||
                   kind == 7) {
            osr_st_rax(em, NAT_STK(d - 2));
            osr_e(em,0xB8);
            osr_e32(em, kind == 4 || kind == 6 ? 1 : 0);
            /* mov eax, eq ? 1 : 0 */
            osr_st_rax(em, NAT_STK(d - 1));
        } else {
            osr_st_rax(em, NAT_STK(d - 2));
            osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0x8B);
            osr_e32(em,(uint32_t)NAT_STK(d - 1));
        }
        osr_clear_flag(em, NAT_STK_FLOAT(d - 2));
        osr_clear_flag(em, NAT_STK_FLOAT(d - 1));
        osr_jump(em, -1, ip);
        return;
    }
    default:
        break;
    }
    osr_jump(em, -1, done_label);
}

/* ---- Native-inlined pure numeric callee ----
 * A CALL_INLINE site whose callee body is in the int subset (no
 * PUSH_F/DIV) is emitted directly into the native loop code over
 * scratch cells/stack in the state block, instead of calling the
 * float-op helper + IR interpreter per iteration. Guards: callee
 * identity against the object baked at compile time, int arg flags
 * (general variant), initialized-cell checks, overflow / 2^53 / -0 /
 * div-by-zero, and a step cap on callee backedges. Every miss jumps
 * to the existing helper stub, which re-guards identity and executes
 * the (possibly re-translated) callee exactly; the callee is pure,
 * so re-execution after partial scratch work is unobservable. */
static int mb_osr_inline_native_depth(MBOSRInline *il, int *depth)
{
    int work[MB_OSR_INLINE_MAX_IR], nw = 0, i;
    if (il->state != 1 || !il->obj || il->n_ir <= 0)
        return 0;
    for (i = 0; i < il->n_ir; i++) {
        depth[i] = -1;
        switch (il->ir[i].op) {
        case MB_OSR_OP_PUSH: case MB_OSR_OP_GET: case MB_OSR_OP_PUT:
        case MB_OSR_OP_SET: case MB_OSR_OP_INC_CELL:
        case MB_OSR_OP_DEC_CELL: case MB_OSR_OP_ADD_CELL:
        case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
        case MB_OSR_OP_MOD: case MB_OSR_OP_NEG: case MB_OSR_OP_INC:
        case MB_OSR_OP_DEC: case MB_OSR_OP_AND: case MB_OSR_OP_OR:
        case MB_OSR_OP_XOR: case MB_OSR_OP_SHL: case MB_OSR_OP_SAR:
        case MB_OSR_OP_SHR: case MB_OSR_OP_NOT: case MB_OSR_OP_LNOT:
        case MB_OSR_OP_CMP: case MB_OSR_OP_CMP_IF_FALSE:
        case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
        case MB_OSR_OP_GOTO: case MB_OSR_OP_DROP: case MB_OSR_OP_DUP:
        case MB_OSR_OP_NOP: case MB_OSR_OP_RETURN:
            break;
        default:
            return 0; /* PUSH_F / DIV / anything else: helper tier */
        }
    }
    depth[0] = 0; work[nw++] = 0;
    while (nw > 0) {
        int idx = work[--nw], d = depth[idx], pop = 0, push = 0, k;
        int succ[2], nsucc = 0;
        MBOSRInstr *in = &il->ir[idx];
        switch (in->op) {
        case MB_OSR_OP_PUSH: case MB_OSR_OP_GET: push = 1; break;
        case MB_OSR_OP_PUT: case MB_OSR_OP_ADD_CELL:
        case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
        case MB_OSR_OP_DROP: pop = 1; break;
        case MB_OSR_OP_SET: pop = 1; push = 1; break;
        case MB_OSR_OP_DUP: pop = 1; push = 2; break;
        case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
        case MB_OSR_OP_MOD: case MB_OSR_OP_AND: case MB_OSR_OP_OR:
        case MB_OSR_OP_XOR: case MB_OSR_OP_SHL: case MB_OSR_OP_SAR:
        case MB_OSR_OP_SHR: case MB_OSR_OP_CMP: pop = 2; push = 1; break;
        case MB_OSR_OP_CMP_IF_FALSE: pop = 2; break;
        case MB_OSR_OP_NEG: case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
        case MB_OSR_OP_NOT: case MB_OSR_OP_LNOT: pop = 1; push = 1; break;
        case MB_OSR_OP_RETURN: pop = 1; break;
        default: break;
        }
        if (d < pop)
            return 0;
        d = d - pop + push;
        if (d > MB_OSR_MAX_STACK)
            return 0;
        if (in->op == MB_OSR_OP_RETURN) {
            /* terminal */
        } else if (in->op == MB_OSR_OP_GOTO) {
            if (in->target < 0 || in->target >= il->n_ir)
                return 0;
            succ[nsucc++] = in->target;
        } else {
            if (in->op == MB_OSR_OP_IF_FALSE ||
                in->op == MB_OSR_OP_IF_TRUE ||
                in->op == MB_OSR_OP_CMP_IF_FALSE) {
                if (in->target < 0 || in->target >= il->n_ir)
                    return 0;
                succ[nsucc++] = in->target;
            }
            if (idx + 1 >= il->n_ir)
                return 0;
            succ[nsucc++] = idx + 1;
        }
        for (k = 0; k < nsucc; k++) {
            int t = succ[k];
            if (depth[t] < 0) {
                depth[t] = d; work[nw++] = t;
            } else if (depth[t] != d) {
                return 0;
            }
        }
    }
    return 1;
}
static void osr_emit_inline_branch(MBOSREmit *em, MBOSRInline *il,
                                   int cur, int target, int cc,
                                   int stub_label, int label_base)
{
    static const uint8_t inv[16] =
        {1,0,3,2,5,4,7,6,9,8,11,10,13,12,15,14};
    if (target > cur) {
        osr_jump(em, cc, label_base + target);
        return;
    }
    /* backedge: step cap, then jump (helper re-executes on cap) */
    if (cc >= 0)
        osr_jump(em, inv[cc],
                 cur + 1 < il->n_ir ? label_base + cur + 1 : stub_label);
    osr_e(em,0x48); osr_e(em,0xFF); osr_e(em,0x8B);
    osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, inline_steps));
    /* dec qword [rbx+inline_steps] */
    osr_jump(em, CC_E, stub_label);
    osr_jump(em, -1, label_base + target);
}
static void osr_emit_call_inline_native(MBOSREmit *em, MBOSREntry *e,
                                        MBOSRInstr *in, int d,
                                        int stub_label, int arith_label,
                                        int done_label, int label_base)
{
    MBOSRInline *il = &e->inlines[in->c];
    int depth[MB_OSR_INLINE_MAX_IR];
    int argc = in->a, arg_base = d - argc, result = d - argc - 1;
    int i, has_backedge = 0;
    (void)mb_osr_inline_native_depth(il, depth);
    /* callee identity: objstack[result] == baked callee object */
    osr_ld_rax(em, (int)offsetof(MBOSRNativeState, objstack) +
                   result * 8);
    osr_e(em,0x48); osr_e(em,0xB9);
    osr_e64(em,(uint64_t)(intptr_t)il->obj); /* mov rcx, callee */
    osr_e(em,0x48); osr_e(em,0x39); osr_e(em,0xC8); /* cmp rax, rcx */
    osr_jump(em, CC_NE, stub_label);
    if (!em->int_mode) {
        for (i = 0; i < argc; i++)
            osr_jump_if_flag(em, NAT_STK_FLOAT(arg_base + i),
                             arith_label);
    }
    for (i = 0; i < il->n_ir; i++) {
        MBOSRInstr *ci = &il->ir[i];
        if ((ci->op == MB_OSR_OP_GOTO || ci->op == MB_OSR_OP_IF_FALSE ||
             ci->op == MB_OSR_OP_IF_TRUE ||
             ci->op == MB_OSR_OP_CMP_IF_FALSE) && ci->target <= i)
            has_backedge = 1;
    }
    if (has_backedge) {
        osr_e(em,0x48); osr_e(em,0xC7); osr_e(em,0x83);
        osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, inline_steps));
        osr_e32(em,1000000); /* mov qword [rbx+inline_steps], cap */
    }
    /* init flags cleared, arg cells copied in */
    osr_e(em,0x48); osr_e(em,0xC7); osr_e(em,0x83);
    osr_e32(em,(uint32_t)NAT_IINIT(0)); osr_e32(em,0);
    if (il->n_cells > 8) {
        osr_e(em,0x48); osr_e(em,0xC7); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_IINIT(8)); osr_e32(em,0);
    }
    for (i = 0; i < il->n_cells; i++) {
        if (il->cells[i].kind != MB_OSR_CELL_ARG ||
            il->cells[i].idx >= argc)
            continue;
        osr_ld_rax(em, NAT_STK(arg_base + il->cells[i].idx));
        osr_st_rax(em, NAT_IVAL(i));
        osr_e(em,0xC6); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_IINIT(i)); osr_e(em,1);
    }
    for (i = 0; i < il->n_ir; i++) {
        MBOSRInstr *ci = &il->ir[i];
        int cd = depth[i];
        em->label_pos[label_base + i] = em->pos;
        if (cd < 0)
            continue; /* dead callee code */
        switch (ci->op) {
        case MB_OSR_OP_NOP: case MB_OSR_OP_DROP:
            break;
        case MB_OSR_OP_PUSH:
            osr_mov_rax_imm(em, ci->imm);
            osr_st_rax(em, NAT_ISTK(cd));
            break;
        case MB_OSR_OP_GET:
            osr_e(em,0x80); osr_e(em,0xBB);
            osr_e32(em,(uint32_t)NAT_IINIT(ci->a)); osr_e(em,0);
            osr_jump(em, CC_E, stub_label); /* uninitialized read */
            osr_ld_rax(em, NAT_IVAL(ci->a));
            osr_st_rax(em, NAT_ISTK(cd));
            break;
        case MB_OSR_OP_PUT: case MB_OSR_OP_SET:
            osr_ld_rax(em, NAT_ISTK(cd - 1));
            osr_st_rax(em, NAT_IVAL(ci->a));
            osr_e(em,0xC6); osr_e(em,0x83);
            osr_e32(em,(uint32_t)NAT_IINIT(ci->a)); osr_e(em,1);
            break;
        case MB_OSR_OP_INC_CELL: case MB_OSR_OP_DEC_CELL:
            osr_e(em,0x80); osr_e(em,0xBB);
            osr_e32(em,(uint32_t)NAT_IINIT(ci->a)); osr_e(em,0);
            osr_jump(em, CC_E, stub_label);
            osr_ld_rax(em, NAT_IVAL(ci->a));
            osr_e(em,0x48); osr_e(em,0x83);
            osr_e(em, ci->op == MB_OSR_OP_INC_CELL ? 0xC0 : 0xE8);
            osr_e(em,1);
            osr_safe_rax(em, arith_label);
            osr_st_rax(em, NAT_IVAL(ci->a));
            break;
        case MB_OSR_OP_ADD_CELL:
            osr_e(em,0x80); osr_e(em,0xBB);
            osr_e32(em,(uint32_t)NAT_IINIT(ci->a)); osr_e(em,0);
            osr_jump(em, CC_E, stub_label);
            osr_ld_rax(em, NAT_IVAL(ci->a));
            osr_op_rax_mem(em, 0x03, NAT_ISTK(cd - 1));
            osr_jump(em, CC_O, arith_label);
            osr_safe_rax(em, arith_label);
            osr_st_rax(em, NAT_IVAL(ci->a));
            break;
        case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
            osr_ld_rax(em, NAT_ISTK(cd - 2));
            if (ci->op == MB_OSR_OP_MUL) {
                osr_e(em,0x48); osr_e(em,0x0F); osr_e(em,0xAF);
                osr_e(em,0x83); osr_e32(em,(uint32_t)NAT_ISTK(cd - 1));
            } else {
                osr_op_rax_mem(em,
                               ci->op == MB_OSR_OP_ADD ? 0x03 : 0x2B,
                               NAT_ISTK(cd - 1));
            }
            osr_jump(em, CC_O, arith_label);
            osr_safe_rax(em, arith_label);
            if (ci->op == MB_OSR_OP_MUL) {
                osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
                osr_e(em,0x75); osr_e(em,22); /* jne ok */
                osr_ld_rax(em, NAT_ISTK(cd - 2));
                osr_e(em,0x48); osr_e(em,0x33); osr_e(em,0x83);
                osr_e32(em,(uint32_t)NAT_ISTK(cd - 1));
                osr_jump(em, CC_L, arith_label); /* -0: float variant */
                osr_e(em,0x31); osr_e(em,0xC0);
            }
            osr_st_rax(em, NAT_ISTK(cd - 2));
            break;
        case MB_OSR_OP_MOD:
            osr_e(em,0x48); osr_e(em,0x8B); osr_e(em,0x8B);
            osr_e32(em,(uint32_t)NAT_ISTK(cd - 1));
            osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC9);
            osr_jump(em, CC_E, arith_label); /* x % 0 is NaN */
            osr_ld_rax(em, NAT_ISTK(cd - 2));
            osr_e(em,0x48); osr_e(em,0x99);
            osr_e(em,0x48); osr_e(em,0xF7); osr_e(em,0xF9);
            osr_e(em,0x48); osr_e(em,0x89); osr_e(em,0xD0);
            osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
            osr_e(em,0x75); osr_e(em,14);
            osr_e(em,0x48); osr_e(em,0x83); osr_e(em,0xBB);
            osr_e32(em,(uint32_t)NAT_ISTK(cd - 2)); osr_e(em,0);
            osr_jump(em, CC_L, arith_label); /* -0: float variant */
            osr_st_rax(em, NAT_ISTK(cd - 2));
            break;
        case MB_OSR_OP_NEG:
            osr_ld_rax(em, NAT_ISTK(cd - 1));
            osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
            osr_jump(em, CC_E, arith_label); /* -0 result */
            osr_e(em,0x48); osr_e(em,0xF7); osr_e(em,0xD8);
            osr_st_rax(em, NAT_ISTK(cd - 1));
            break;
        case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
            osr_ld_rax(em, NAT_ISTK(cd - 1));
            osr_e(em,0x48); osr_e(em,0x83);
            osr_e(em, ci->op == MB_OSR_OP_INC ? 0xC0 : 0xE8);
            osr_e(em,1);
            osr_safe_rax(em, arith_label);
            osr_st_rax(em, NAT_ISTK(cd - 1));
            break;
        case MB_OSR_OP_AND: case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
            osr_e(em,0x8B); osr_e(em,0x83);
            osr_e32(em,(uint32_t)NAT_ISTK(cd - 2));
            osr_e(em, ci->op == MB_OSR_OP_AND ? 0x23
                      : ci->op == MB_OSR_OP_OR ? 0x0B : 0x33);
            osr_e(em,0x83); osr_e32(em,(uint32_t)NAT_ISTK(cd - 1));
            osr_e(em,0x48); osr_e(em,0x63); osr_e(em,0xC0);
            osr_st_rax(em, NAT_ISTK(cd - 2));
            break;
        case MB_OSR_OP_SHL: case MB_OSR_OP_SAR: case MB_OSR_OP_SHR:
            osr_e(em,0x8B); osr_e(em,0x83);
            osr_e32(em,(uint32_t)NAT_ISTK(cd - 2));
            osr_e(em,0x8B); osr_e(em,0x8B);
            osr_e32(em,(uint32_t)NAT_ISTK(cd - 1));
            osr_e(em,0xD3);
            osr_e(em, ci->op == MB_OSR_OP_SHL ? 0xE0
                      : ci->op == MB_OSR_OP_SAR ? 0xF8 : 0xE8);
            osr_e(em,0x48); osr_e(em,0x63); osr_e(em,0xC0);
            osr_st_rax(em, NAT_ISTK(cd - 2));
            break;
        case MB_OSR_OP_NOT:
            osr_e(em,0x8B); osr_e(em,0x83);
            osr_e32(em,(uint32_t)NAT_ISTK(cd - 1));
            osr_e(em,0xF7); osr_e(em,0xD0);
            osr_e(em,0x48); osr_e(em,0x63); osr_e(em,0xC0);
            osr_st_rax(em, NAT_ISTK(cd - 1));
            break;
        case MB_OSR_OP_LNOT:
            osr_e(em,0x48); osr_e(em,0x83); osr_e(em,0xBB);
            osr_e32(em,(uint32_t)NAT_ISTK(cd - 1)); osr_e(em,0);
            osr_e(em,0x0F); osr_e(em,0x94); osr_e(em,0xC0);
            osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0xC0);
            osr_st_rax(em, NAT_ISTK(cd - 1));
            break;
        case MB_OSR_OP_CMP: {
            static const uint8_t setcc[8] =
                { 0x9C, 0x9E, 0x9F, 0x9D, 0x94, 0x95, 0x94, 0x95 };
            osr_ld_rax(em, NAT_ISTK(cd - 2));
            osr_op_rax_mem(em, 0x3B, NAT_ISTK(cd - 1));
            osr_e(em,0x0F); osr_e(em,setcc[ci->a & 7]); osr_e(em,0xC0);
            osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0xC0);
            osr_st_rax(em, NAT_ISTK(cd - 2));
            break;
        }
        case MB_OSR_OP_DUP:
            osr_ld_rax(em, NAT_ISTK(cd - 1));
            osr_st_rax(em, NAT_ISTK(cd));
            break;
        case MB_OSR_OP_GOTO:
            osr_emit_inline_branch(em, il, i, ci->target, -1,
                                   stub_label, label_base);
            break;
        case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
            osr_e(em,0x48); osr_e(em,0x83); osr_e(em,0xBB);
            osr_e32(em,(uint32_t)NAT_ISTK(cd - 1)); osr_e(em,0);
            osr_emit_inline_branch(em, il, i, ci->target,
                                   ci->op == MB_OSR_OP_IF_FALSE
                                       ? CC_E : CC_NE,
                                   stub_label, label_base);
            break;
        case MB_OSR_OP_CMP_IF_FALSE: {
            static const uint8_t jcc_false[8] =
                { CC_GE, CC_G, CC_LE, CC_L, CC_NE, CC_E, CC_NE, CC_E };
            osr_ld_rax(em, NAT_ISTK(cd - 2));
            osr_op_rax_mem(em, 0x3B, NAT_ISTK(cd - 1));
            osr_emit_inline_branch(em, il, i, ci->target,
                                   jcc_false[ci->a & 7],
                                   stub_label, label_base);
            break;
        }
        case MB_OSR_OP_RETURN:
            osr_ld_rax(em, NAT_ISTK(cd - 1));
            osr_st_rax(em, NAT_STK(result));
            osr_clear_flag(em, NAT_STK_FLOAT(result));
            osr_jump(em, -1, done_label);
            break;
        default:
            osr_jump(em, -1, stub_label);
            break;
        }
    }
    osr_jump(em, -1, stub_label); /* fell off the callee: helper */
}

/* ---- Native-inlined callee, double variant ----
 * Callees with float constants or division, and int-subset callees
 * called with float arguments (or overflowing the int safe range),
 * run as pure double code over inline_fvals/inline_fstack: every
 * value is an IEEE-754 double, which is exactly the JS number, so
 * NaN/-0/Infinity/div-by-zero/fmod need no guards at all. Ops
 * outside the double subset (bitwise/not ToInt32) keep the helper.
 * Identity, uninitialized-read and step-cap misses jump to the
 * helper stub, which re-guards and executes exactly (or deopts);
 * the callee is pure, so re-execution is unobservable. The result
 * lands as a flagged float slot; consumers route on the flag. */
static int mb_osr_inline_float_depth(MBOSRInline *il, int *depth)
{
    int i;
    if (!mb_osr_inline_native_depth(il, depth)) {
        /* int-depth rejects PUSH_F/DIV; recompute depths for the
         * double subset with the same stack validation */
        int work[MB_OSR_INLINE_MAX_IR], nw = 0;
        if (il->state != 1 || !il->obj || il->n_ir <= 0)
            return 0;
        for (i = 0; i < il->n_ir; i++)
            depth[i] = -1;
        depth[0] = 0; work[nw++] = 0;
        while (nw > 0) {
            int idx = work[--nw], d = depth[idx], pop = 0, push = 0, k;
            int succ[2], nsucc = 0;
            MBOSRInstr *in = &il->ir[idx];
            switch (in->op) {
            case MB_OSR_OP_PUSH: case MB_OSR_OP_PUSH_F:
            case MB_OSR_OP_GET: push = 1; break;
            case MB_OSR_OP_PUT: case MB_OSR_OP_ADD_CELL:
            case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
            case MB_OSR_OP_DROP: pop = 1; break;
            case MB_OSR_OP_SET: pop = 1; push = 1; break;
            case MB_OSR_OP_DUP: pop = 1; push = 2; break;
            case MB_OSR_OP_ADD: case MB_OSR_OP_SUB:
            case MB_OSR_OP_MUL: case MB_OSR_OP_DIV:
            case MB_OSR_OP_MOD: case MB_OSR_OP_CMP:
                pop = 2; push = 1; break;
            case MB_OSR_OP_CMP_IF_FALSE: pop = 2; break;
            case MB_OSR_OP_NEG: case MB_OSR_OP_INC:
            case MB_OSR_OP_DEC: case MB_OSR_OP_LNOT:
                pop = 1; push = 1; break;
            case MB_OSR_OP_RETURN: pop = 1; break;
            case MB_OSR_OP_INC_CELL: case MB_OSR_OP_DEC_CELL:
            case MB_OSR_OP_GOTO: case MB_OSR_OP_NOP:
                break;
            default:
                return 0; /* bitwise/not: helper tier */
            }
            if (d < pop)
                return 0;
            d = d - pop + push;
            if (d > MB_OSR_MAX_STACK)
                return 0;
            if (in->op == MB_OSR_OP_RETURN) {
                /* terminal */
            } else if (in->op == MB_OSR_OP_GOTO) {
                if (in->target < 0 || in->target >= il->n_ir)
                    return 0;
                succ[nsucc++] = in->target;
            } else {
                if (in->op == MB_OSR_OP_IF_FALSE ||
                    in->op == MB_OSR_OP_IF_TRUE ||
                    in->op == MB_OSR_OP_CMP_IF_FALSE) {
                    if (in->target < 0 || in->target >= il->n_ir)
                        return 0;
                    succ[nsucc++] = in->target;
                }
                if (idx + 1 >= il->n_ir)
                    return 0;
                succ[nsucc++] = idx + 1;
            }
            for (k = 0; k < nsucc; k++) {
                int t = succ[k];
                if (depth[t] < 0) {
                    depth[t] = d; work[nw++] = t;
                } else if (depth[t] != d) {
                    return 0;
                }
            }
        }
        return 1;
    }
    /* int subset: double variant only when every op is also in the
     * double subset (no bitwise/not) */
    for (i = 0; i < il->n_ir; i++) {
        switch (il->ir[i].op) {
        case MB_OSR_OP_AND: case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
        case MB_OSR_OP_SHL: case MB_OSR_OP_SAR: case MB_OSR_OP_SHR:
        case MB_OSR_OP_NOT:
            return 0;
        default:
            break;
        }
    }
    return 1;
}
static void osr_emit_call_inline_float_native(MBOSREmit *em,
                                              MBOSREntry *e,
                                              MBOSRInstr *in, int d,
                                              int stub_label,
                                              int done_label,
                                              int label_base)
{
    MBOSRInline *il = &e->inlines[in->c];
    int depth[MB_OSR_INLINE_MAX_IR];
    int argc = in->a, arg_base = d - argc, result = d - argc - 1;
    int i, has_backedge = 0;
    (void)mb_osr_inline_float_depth(il, depth);
    /* callee identity: objstack[result] == baked callee object */
    osr_ld_rax(em, (int)offsetof(MBOSRNativeState, objstack) +
                   result * 8);
    osr_e(em,0x48); osr_e(em,0xB9);
    osr_e64(em,(uint64_t)(intptr_t)il->obj); /* mov rcx, callee */
    osr_e(em,0x48); osr_e(em,0x39); osr_e(em,0xC8); /* cmp rax, rcx */
    osr_jump(em, CC_NE, stub_label);
    for (i = 0; i < il->n_ir; i++) {
        MBOSRInstr *ci = &il->ir[i];
        if ((ci->op == MB_OSR_OP_GOTO || ci->op == MB_OSR_OP_IF_FALSE ||
             ci->op == MB_OSR_OP_IF_TRUE ||
             ci->op == MB_OSR_OP_CMP_IF_FALSE) && ci->target <= i)
            has_backedge = 1;
    }
    if (has_backedge) {
        osr_e(em,0x48); osr_e(em,0xC7); osr_e(em,0x83);
        osr_e32(em,(uint32_t)offsetof(MBOSRNativeState, inline_steps));
        osr_e32(em,1000000); /* mov qword [rbx+inline_steps], cap */
    }
    osr_e(em,0x48); osr_e(em,0xC7); osr_e(em,0x83);
    osr_e32(em,(uint32_t)NAT_IINIT(0)); osr_e32(em,0);
    if (il->n_cells > 8) {
        osr_e(em,0x48); osr_e(em,0xC7); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_IINIT(8)); osr_e32(em,0);
    }
    for (i = 0; i < il->n_cells; i++) {
        if (il->cells[i].kind != MB_OSR_CELL_ARG ||
            il->cells[i].idx >= argc)
            continue;
        osr_emit_load_stack_double(em, arg_base + il->cells[i].idx, 0);
        osr_emit_movsd_st(em, NAT_IFVAL(i), 0);
        osr_e(em,0xC6); osr_e(em,0x83);
        osr_e32(em,(uint32_t)NAT_IINIT(i)); osr_e(em,1);
    }
    for (i = 0; i < il->n_ir; i++) {
        MBOSRInstr *ci = &il->ir[i];
        int cd = depth[i];
        em->label_pos[label_base + i] = em->pos;
        if (cd < 0)
            continue; /* dead callee code */
        switch (ci->op) {
        case MB_OSR_OP_NOP: case MB_OSR_OP_DROP:
            break;
        case MB_OSR_OP_PUSH:
            osr_mov_rax_imm(em, ci->imm);
            osr_e(em,0xF2); osr_e(em,0x48); osr_e(em,0x0F);
            osr_e(em,0x2A); osr_e(em,0xC0); /* cvtsi2sd xmm0, rax */
            osr_emit_movsd_st(em, NAT_IFSTK(cd), 0);
            break;
        case MB_OSR_OP_PUSH_F:
            osr_mov_rax_imm(em, ci->imm);
            osr_e(em,0x66); osr_e(em,0x48); osr_e(em,0x0F);
            osr_e(em,0x6E); osr_e(em,0xC0); /* movq xmm0, rax */
            osr_emit_movsd_st(em, NAT_IFSTK(cd), 0);
            break;
        case MB_OSR_OP_GET:
            osr_e(em,0x80); osr_e(em,0xBB);
            osr_e32(em,(uint32_t)NAT_IINIT(ci->a)); osr_e(em,0);
            osr_jump(em, CC_E, stub_label); /* uninitialized read */
            osr_emit_movsd_ld(em, 0, NAT_IFVAL(ci->a));
            osr_emit_movsd_st(em, NAT_IFSTK(cd), 0);
            break;
        case MB_OSR_OP_PUT: case MB_OSR_OP_SET:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 1));
            osr_emit_movsd_st(em, NAT_IFVAL(ci->a), 0);
            osr_e(em,0xC6); osr_e(em,0x83);
            osr_e32(em,(uint32_t)NAT_IINIT(ci->a)); osr_e(em,1);
            break;
        case MB_OSR_OP_INC_CELL: case MB_OSR_OP_DEC_CELL:
            osr_e(em,0x80); osr_e(em,0xBB);
            osr_e32(em,(uint32_t)NAT_IINIT(ci->a)); osr_e(em,0);
            osr_jump(em, CC_E, stub_label);
            osr_emit_movsd_ld(em, 0, NAT_IFVAL(ci->a));
            osr_emit_const_xmm1(em, 1.0);
            osr_emit_sse_op_xmm1(em,
                                 ci->op == MB_OSR_OP_INC_CELL ? 0x58
                                                              : 0x5C);
            osr_emit_movsd_st(em, NAT_IFVAL(ci->a), 0);
            break;
        case MB_OSR_OP_ADD_CELL:
            osr_e(em,0x80); osr_e(em,0xBB);
            osr_e32(em,(uint32_t)NAT_IINIT(ci->a)); osr_e(em,0);
            osr_jump(em, CC_E, stub_label);
            osr_emit_movsd_ld(em, 0, NAT_IFVAL(ci->a));
            osr_emit_movsd_ld(em, 1, NAT_IFSTK(cd - 1));
            osr_emit_sse_op_xmm1(em, 0x58);
            osr_emit_movsd_st(em, NAT_IFVAL(ci->a), 0);
            break;
        case MB_OSR_OP_ADD: case MB_OSR_OP_SUB:
        case MB_OSR_OP_MUL: case MB_OSR_OP_DIV:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 2));
            osr_emit_movsd_ld(em, 1, NAT_IFSTK(cd - 1));
            osr_emit_sse_op_xmm1(em, ci->op == MB_OSR_OP_ADD ? 0x58
                                     : ci->op == MB_OSR_OP_SUB ? 0x5C
                                     : ci->op == MB_OSR_OP_MUL ? 0x59
                                                               : 0x5E);
            osr_emit_movsd_st(em, NAT_IFSTK(cd - 2), 0);
            break;
        case MB_OSR_OP_MOD:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 2));
            osr_emit_movsd_ld(em, 1, NAT_IFSTK(cd - 1));
            osr_mov_rax_imm(em, (int64_t)(intptr_t)fmod);
            osr_e(em,0xFF); osr_e(em,0xD0); /* call fmod */
            osr_emit_movsd_st(em, NAT_IFSTK(cd - 2), 0);
            break;
        case MB_OSR_OP_NEG:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 1));
            osr_mov_rax_imm(em, (int64_t)0x8000000000000000ULL);
            osr_e(em,0x66); osr_e(em,0x48); osr_e(em,0x0F);
            osr_e(em,0x6E); osr_e(em,0xC8); /* movq xmm1, rax */
            osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x57);
            osr_e(em,0xC1); /* xorpd xmm0, xmm1 */
            osr_emit_movsd_st(em, NAT_IFSTK(cd - 1), 0);
            break;
        case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 1));
            osr_emit_const_xmm1(em, 1.0);
            osr_emit_sse_op_xmm1(em,
                                 ci->op == MB_OSR_OP_INC ? 0x58 : 0x5C);
            osr_emit_movsd_st(em, NAT_IFSTK(cd - 1), 0);
            break;
        case MB_OSR_OP_LNOT:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 1));
            osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x57);
            osr_e(em,0xC9); /* xorpd xmm1, xmm1 */
            osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E);
            osr_e(em,0xC1); /* ucomisd xmm0, xmm1 */
            osr_e(em,0x0F); osr_e(em,0x94); osr_e(em,0xC0);
            osr_e(em,0x0F); osr_e(em,0xB6); osr_e(em,0xC0);
            osr_e(em,0xF2); osr_e(em,0x48); osr_e(em,0x0F);
            osr_e(em,0x2A); osr_e(em,0xC0); /* cvtsi2sd xmm0, rax */
            osr_emit_movsd_st(em, NAT_IFSTK(cd - 1), 0);
            break;
        case MB_OSR_OP_CMP:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 2));
            osr_emit_movsd_ld(em, 1, NAT_IFSTK(cd - 1));
            osr_emit_cmp_result_rax(em, ci->a);
            osr_e(em,0xF2); osr_e(em,0x48); osr_e(em,0x0F);
            osr_e(em,0x2A); osr_e(em,0xC0);
            osr_emit_movsd_st(em, NAT_IFSTK(cd - 2), 0);
            break;
        case MB_OSR_OP_DUP:
            osr_ld_rax(em, NAT_IFSTK(cd - 1));
            osr_st_rax(em, NAT_IFSTK(cd));
            break;
        case MB_OSR_OP_GOTO:
            osr_emit_inline_branch(em, il, i, ci->target, -1,
                                   stub_label, label_base);
            break;
        case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 1));
            osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x57);
            osr_e(em,0xC9);
            osr_e(em,0x66); osr_e(em,0x0F); osr_e(em,0x2E);
            osr_e(em,0xC1); /* ZF set iff 0/-0/NaN */
            osr_emit_inline_branch(em, il, i, ci->target,
                                   ci->op == MB_OSR_OP_IF_FALSE
                                       ? CC_E : CC_NE,
                                   stub_label, label_base);
            break;
        case MB_OSR_OP_CMP_IF_FALSE:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 2));
            osr_emit_movsd_ld(em, 1, NAT_IFSTK(cd - 1));
            osr_emit_cmp_result_rax(em, ci->a);
            osr_e(em,0x48); osr_e(em,0x85); osr_e(em,0xC0);
            /* test rax, rax */
            osr_emit_inline_branch(em, il, i, ci->target, CC_E,
                                   stub_label, label_base);
            break;
        case MB_OSR_OP_RETURN:
            osr_emit_movsd_ld(em, 0, NAT_IFSTK(cd - 1));
            osr_emit_store_stack_float(em, result);
            osr_jump(em, -1, done_label);
            break;
        default:
            osr_jump(em, -1, stub_label);
            break;
        }
    }
    osr_jump(em, -1, stub_label); /* fell off the callee: helper */
}

static int mb_osr_native_compile(MBOSREntry *e, int int_mode)
{
    static _Thread_local MBOSREmit em; /* per-thread compile scratch */
    int depth[MB_OSR_MAX_INSTR];
    int call_ok[MB_OSR_MAX_INSTR];
    int call_float_ok[MB_OSR_MAX_INSTR];
    int n = e->n_ir, i, deopt_label = n, epi_label = n + 1;
    void *code;
    size_t code_size;
    if (!mb_osr_native_enabled())
        { if (mb_osr_trace()) fprintf(stderr, "[osr] native unsupported (line %d)\n", __LINE__); return 0; }
    for (i = 0; i < n; i++) {
        depth[i] = -1;
        switch (e->ir[i].op) {
        case MB_OSR_OP_PUSH_REF: case MB_OSR_OP_GET_REF:
        case MB_OSR_OP_PUT_REF: case MB_OSR_OP_PERM:
        case MB_OSR_OP_POST_INC: case MB_OSR_OP_POST_DEC:
            { if (mb_osr_trace()) fprintf(stderr, "[osr] native unsupported (line %d)\n", __LINE__); return 0; } /* reference/permute loops stay on the IR tier */
        default: break;
        }
    }
    /* operand depth per ip (validated consistent at translation) */
    {
        int work[MB_OSR_MAX_INSTR], nw = 0;
        depth[0] = 0; work[nw++] = 0;
        while (nw > 0) {
            int idx = work[--nw], d = depth[idx], pop = 0, push = 0, s;
            MBOSRInstr *in = &e->ir[idx];
            switch (in->op) {
            case MB_OSR_OP_PUSH: case MB_OSR_OP_PUSH_F:
            case MB_OSR_OP_GET: case MB_OSR_OP_PUSH_UNDEF:
            case MB_OSR_OP_ARRAY_FIELD: case MB_OSR_OP_LOC_FIELD:
            case MB_OSR_OP_GET_OBJ: case MB_OSR_OP_ARRAY_ELEM:
            case MB_OSR_OP_ARRAY_ELEM_INT:
                push = 1; break;
            case MB_OSR_OP_FIELD2_READ: case MB_OSR_OP_PUSH_ELEM_REF:
                pop = in->op == MB_OSR_OP_FIELD2_READ ? 1 : 0;
                push = 2; break;
            case MB_OSR_OP_FIELD_READ: case MB_OSR_OP_ELEM_READ:
                pop = in->op == MB_OSR_OP_ELEM_READ ? 2 : 1;
                push = 1; break;
            case MB_OSR_OP_FIELD_WRITE:
                pop = 2; break;
            case MB_OSR_OP_ELEM_WRITE:
                pop = 3; break;
            case MB_OSR_OP_PUT: case MB_OSR_OP_DROP:
            case MB_OSR_OP_ADD_CELL:
            case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
                pop = 1; break;
            case MB_OSR_OP_SET: pop = 1; push = 1; break;
            case MB_OSR_OP_DUP: pop = 1; push = 2; break;
            case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
            case MB_OSR_OP_DIV:
            case MB_OSR_OP_MOD: case MB_OSR_OP_AND: case MB_OSR_OP_OR:
            case MB_OSR_OP_XOR: case MB_OSR_OP_SHL: case MB_OSR_OP_SAR:
            case MB_OSR_OP_SHR: case MB_OSR_OP_CMP:
                pop = 2; push = 1; break;
            case MB_OSR_OP_CMP_IF_FALSE: pop = 2; break;
            case MB_OSR_OP_NEG: case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
            case MB_OSR_OP_NOT: case MB_OSR_OP_LNOT:
                pop = 1; push = 1; break;
            case MB_OSR_OP_CALL_INLINE:
                pop = in->a + 1; push = 1; break;
            default: break;
            }
            d = d - pop + push;
            if (d < 0 || d > MB_OSR_MAX_STACK)
                { if (mb_osr_trace()) fprintf(stderr, "[osr] native unsupported (line %d)\n", __LINE__); return 0; }
            if (in->op == MB_OSR_OP_GOTO) {
                if (in->target >= 0 && depth[in->target] < 0) {
                    depth[in->target] = d; work[nw++] = in->target;
                }
            } else {
                if ((in->op == MB_OSR_OP_IF_FALSE ||
                     in->op == MB_OSR_OP_IF_TRUE ||
                     in->op == MB_OSR_OP_CMP_IF_FALSE ||
                     in->op == MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE) &&
                    in->target >= 0 && depth[in->target] < 0) {
                    depth[in->target] = d; work[nw++] = in->target;
                }
                s = idx + 1;
                if (s < n && depth[s] < 0) {
                    depth[s] = d; work[nw++] = s;
                }
            }
        }
    }
    memset(&em, 0, sizeof(em));
    em.int_mode = int_mode;
    for (i = 0; i < e->n_cells; i++)
        if (e->cells[i].undef_put)
            em.undef_mask |= 1u << i;
    for (i = 0; i < (int)(sizeof(em.label_pos) / sizeof(em.label_pos[0]));
         i++)
        em.label_pos[i] = -1;
    for (i = 0; i < n; i++) {
        call_ok[i] = 0;
        call_float_ok[i] = 0;
        if (e->ir[i].op == MB_OSR_OP_CALL_INLINE &&
            e->ir[i].c >= 0 && e->ir[i].c < MB_OSR_MAX_INLINES) {
            int idepth[MB_OSR_INLINE_MAX_IR];
            call_ok[i] = mb_osr_inline_native_depth(
                &e->inlines[e->ir[i].c], idepth);
            if (!int_mode)
                call_float_ok[i] = mb_osr_inline_float_depth(
                    &e->inlines[e->ir[i].c], idepth);
        }
    }
    {
        int has_write = 0;
        for (i = 0; i < n; i++)
            if (e->ir[i].op == MB_OSR_OP_FIELD_WRITE ||
                e->ir[i].op == MB_OSR_OP_ELEM_WRITE ||
                e->ir[i].op == MB_OSR_OP_ELEM_ADD_IMM ||
                e->ir[i].op == MB_OSR_OP_ELEM_OP_READ)
                has_write = 1;
        em.has_write = has_write;
    }
    /* prologue: push rbx, r12, r13, r14, r15 (odd pushes keep rsp
     * 16-byte aligned at helper calls); mov rbx, rdi; r14/r15 hold
     * the 2^53 safe-range constants; dispatch on esi (ip) */
    osr_e(&em,0x53); osr_e(&em,0x41); osr_e(&em,0x54);
    osr_e(&em,0x41); osr_e(&em,0x55);
    osr_e(&em,0x41); osr_e(&em,0x56);
    osr_e(&em,0x41); osr_e(&em,0x57);
    osr_e(&em,0x48); osr_e(&em,0x89); osr_e(&em,0xFB);
    osr_e(&em,0x49); osr_e(&em,0xBE);
    osr_e64(&em,(uint64_t)MB_OSR_SAFE_MAX); /* mov r14, 2^53 */
    osr_e(&em,0x49); osr_e(&em,0xBF);
    osr_e64(&em,(uint64_t)MB_OSR_SAFE_MAX * 2); /* mov r15, 2^54 */
    osr_e(&em,0x4C); osr_e(&em,0x8B); osr_e(&em,0xAB);
    osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, iters));
    /* mov r13, [rbx+iters] */
    for (i = 1; i < n; i++) {
        if (depth[i] < 0) continue;
        osr_e(&em,0x81); osr_e(&em,0xFE); osr_e32(&em,(uint32_t)i);
        osr_jump(&em, CC_E, i);
    }
    for (i = 0; i < n; i++) {
        MBOSRInstr *in = &e->ir[i];
        int d = depth[i];
        em.label_pos[i] = em.pos;
        if (d < 0)
            continue; /* dead code: label lands on next instr */
        if (em.has_write && d == 0 && i > 0) {
            /* Heap-write log near full at a stack-empty point:
             * checkpoint (code 4) so the C side can advance the
             * transactional state instead of deopting mid-loop. */
            int ck_label = n + 2 + MB_OSR_MAX_INSTR * 4 + i;
            osr_e(&em,0x48); osr_e(&em,0x83); osr_e(&em,0xBB);
            osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, log_n));
            osr_e(&em,MB_OSR_MAX_WRITE_LOG - 8);
            osr_jump(&em, CC_AE, ck_label);
            /* checkpoint stub is emitted after the main body via
             * the label patch below (see ck_stubs) */
            em.ck_stub[i] = 1;
        }
        {
            /* Float-flag routing: generic numeric ops check their
             * operand flags and route to the per-ip stub emitted
             * after the switch (inline SSE2 in the general variant,
             * mb_osr_native_float_op for the ops SSE does not own).
             * Field/elem ops route through their existing stub
             * instead (checks inside their case below). */
            int f_stub = n + 2 + i;
            int f_done = n + 2 + MB_OSR_MAX_INSTR + i;
            int routed = 1;
            if (em.int_mode) {
                /* Int variant: no flag checks at all. Only the
                 * float-producing ops route to the stub, whose helper
                 * transitions to the general variant (code 5). */
                if (in->op == MB_OSR_OP_PUSH_F ||
                    in->op == MB_OSR_OP_DIV ||
                    (in->op == MB_OSR_OP_CALL_INLINE && !call_ok[i]))
                    osr_jump(&em, -1, f_stub);
                routed = 0;
            } else switch (in->op) {
            case MB_OSR_OP_PUSH_F: case MB_OSR_OP_DIV:
                osr_jump(&em, -1, f_stub);
                break;
            case MB_OSR_OP_CALL_INLINE:
                if (!call_ok[i] && !call_float_ok[i])
                    osr_jump(&em, -1, f_stub);
                break;
            case MB_OSR_OP_GET:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->a), f_stub);
                break;
            case MB_OSR_OP_PUT: case MB_OSR_OP_SET:
            case MB_OSR_OP_DUP:
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 1), f_stub);
                break;
            case MB_OSR_OP_INC_CELL: case MB_OSR_OP_DEC_CELL:
            case MB_OSR_OP_ADD_CELL_IMM:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->a), f_stub);
                break;
            case MB_OSR_OP_ADD_CELL:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->a), f_stub);
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 1), f_stub);
                break;
            case MB_OSR_OP_COPY_CELL:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b), f_stub);
                break;
            case MB_OSR_OP_ADD_CELL_CELL:
            case MB_OSR_OP_SUB_CELL_CELL:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->a), f_stub);
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b), f_stub);
                break;
            case MB_OSR_OP_ADD: case MB_OSR_OP_SUB:
            case MB_OSR_OP_MUL: case MB_OSR_OP_MOD:
            case MB_OSR_OP_AND: case MB_OSR_OP_OR:
            case MB_OSR_OP_XOR: case MB_OSR_OP_SHL:
            case MB_OSR_OP_SAR: case MB_OSR_OP_SHR:
            case MB_OSR_OP_CMP:
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 2), f_stub);
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 1), f_stub);
                break;
            case MB_OSR_OP_NEG: case MB_OSR_OP_INC:
            case MB_OSR_OP_DEC: case MB_OSR_OP_NOT:
            case MB_OSR_OP_LNOT:
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 1), f_stub);
                break;
            case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
                /* float truthiness: SSE stub normalizes the
                 * operand to int 0/1 and re-enters this ip */
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 1), f_stub);
                break;
            case MB_OSR_OP_CMP_IF_FALSE:
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 2), f_stub);
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 1), f_stub);
                break;
            default:
                routed = 0;
                break;
            }
            if (routed) {
                /* int fast path falls into the switch; remember to
                 * emit jmp done + stub after it via ck_stub-like
                 * marker in label_pos sign is fragile, so store in
                 * a file-scope-free way: reuse em.ck_stub only for
                 * checkpoint; instead emit stub inline after switch
                 * by checking op again there. */
                (void)f_done;
            }
        }
        switch (in->op) {
        case MB_OSR_OP_NOP: case MB_OSR_OP_DROP:
            break;
        case MB_OSR_OP_PUSH:
            osr_mov_rax_imm(&em, in->imm);
            osr_st_rax(&em, NAT_STK(d));
            osr_clear_flag(&em, NAT_STK_FLOAT(d));
            break;
        case MB_OSR_OP_PUSH_UNDEF:
            /* dummy completion slot: never read (translation
             * validation only lets DROP/DUP/PERM consume it) */
            osr_e(&em,0x31); osr_e(&em,0xC0); /* xor eax, eax */
            osr_st_rax(&em, NAT_STK(d));
            osr_clear_flag(&em, NAT_STK_FLOAT(d));
            break;
        case MB_OSR_OP_PUSH_F: case MB_OSR_OP_DIV:
            break; /* routed to float-op stub above */
        case MB_OSR_OP_CALL_INLINE: {
            int stub_label = n + 2 + i;
            int done_label = n + 2 + MB_OSR_MAX_INSTR + i;
            int float_label = n + 2 + MB_OSR_MAX_INSTR * 6 +
                              MB_OSR_MAX_INLINES *
                                  MB_OSR_INLINE_MAX_IR +
                              in->c * MB_OSR_INLINE_MAX_IR;
            /* entry label distinct from the callee ip label base */
            int float_entry = n + 2 + MB_OSR_MAX_INSTR * 5 + i;
            if (call_ok[i])
                osr_emit_call_inline_native(
                    &em, e, in, d, stub_label,
                    call_float_ok[i] ? float_entry : stub_label,
                    done_label,
                    n + 2 + MB_OSR_MAX_INSTR * 6 +
                        in->c * MB_OSR_INLINE_MAX_IR);
            if (call_float_ok[i]) {
                /* double variant: entered on float args / int
                 * arithmetic miss, or directly when the callee is
                 * outside the int subset */
                em.label_pos[float_entry] = em.pos;
                osr_emit_call_inline_float_native(
                    &em, e, in, d, stub_label, done_label,
                    float_label);
            }
            break;
        }
        case MB_OSR_OP_GET:
            osr_ld_rax(&em, NAT_VALS(in->a));
            osr_st_rax(&em, NAT_STK(d));
            osr_clear_flag(&em, NAT_STK_FLOAT(d));
            break;
        case MB_OSR_OP_PUT: case MB_OSR_OP_SET:
            if (in->op == MB_OSR_OP_PUT && in->a2 == 1) {
                /* completion undefined into the cell (never read
                 * in the slice): transactional write of a dummy
                 * 0, then the undef flag commit/rollback uses */
                osr_e(&em,0x31); osr_e(&em,0xC0); /* xor eax, eax */
                osr_write_cell(&em, in->a);
                osr_e(&em,0xC6); osr_e(&em,0x83);
                osr_e32(&em,(uint32_t)NAT_CELL_UNDEF(in->a));
                osr_e(&em,1);
            } else {
                osr_ld_rax(&em, NAT_STK(d - 1));
                osr_write_cell(&em, in->a);
            }
            break;
        case MB_OSR_OP_DUP:
            osr_ld_rax(&em, NAT_STK(d - 1));
            osr_st_rax(&em, NAT_STK(d));
            osr_ld_rax(&em, (int)offsetof(MBOSRNativeState, objstack) +
                            (d - 1) * 8);
            osr_st_rax(&em, (int)offsetof(MBOSRNativeState, objstack) +
                            d * 8);
            osr_clear_flag(&em, NAT_STK_FLOAT(d));
            break;
        case MB_OSR_OP_INC_CELL: case MB_OSR_OP_DEC_CELL:
            osr_ld_rax(&em, NAT_VALS(in->a));
            osr_e(&em,0x48); osr_e(&em,0x83);
            osr_e(&em, in->op == MB_OSR_OP_INC_CELL ? 0xC0 : 0xE8);
            osr_e(&em,1); /* add/sub rax, 1 */
            osr_safe_rax(&em, deopt_label);
            osr_write_cell(&em, in->a);
            break;
        case MB_OSR_OP_ADD_CELL:
            osr_ld_rax(&em, NAT_VALS(in->a));
            osr_op_rax_mem(&em, 0x03, NAT_STK(d - 1));
            osr_jump(&em, CC_O, deopt_label);
            osr_safe_rax(&em, deopt_label);
            osr_write_cell(&em, in->a);
            break;
        case MB_OSR_OP_SET_CELL_IMM:
            osr_mov_rax_imm(&em, in->imm);
            osr_write_cell(&em, in->a);
            break;
        case MB_OSR_OP_COPY_CELL:
            osr_ld_rax(&em, NAT_VALS(in->b));
            osr_write_cell(&em, in->a);
            break;
        case MB_OSR_OP_ADD_CELL_CELL: case MB_OSR_OP_SUB_CELL_CELL:
            osr_ld_rax(&em, NAT_VALS(in->a));
            osr_op_rax_mem(&em, in->op == MB_OSR_OP_ADD_CELL_CELL ? 0x03 : 0x2B,
                           NAT_VALS(in->b));
            osr_jump(&em, CC_O, deopt_label);
            osr_safe_rax(&em, deopt_label);
            osr_write_cell(&em, in->a);
            if (in->c >= 0)
                osr_write_cell(&em, in->c);
            break;
        case MB_OSR_OP_ADD_CELL_IMM:
            osr_ld_rax(&em, NAT_VALS(in->a));
            osr_e(&em,0x48); osr_e(&em,0xB9); osr_e64(&em,(uint64_t)in->imm);
            osr_e(&em,0x48); osr_e(&em,0x01); osr_e(&em,0xC8);
            osr_jump(&em, CC_O, deopt_label);
            osr_safe_rax(&em, deopt_label);
            osr_write_cell(&em, in->a);
            if (in->c >= 0)
                osr_write_cell(&em, in->c);
            break;
        case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
            osr_ld_rax(&em, NAT_STK(d - 2));
            if (in->op == MB_OSR_OP_MUL) {
                osr_e(&em,0x48); osr_e(&em,0x0F); osr_e(&em,0xAF);
                osr_e(&em,0x83); osr_e32(&em,(uint32_t)NAT_STK(d - 1));
            } else {
                osr_op_rax_mem(&em, in->op == MB_OSR_OP_ADD ? 0x03 : 0x2B,
                               NAT_STK(d - 1));
            }
            osr_jump(&em, CC_O, deopt_label);
            osr_safe_rax(&em, deopt_label);
            if (in->op == MB_OSR_OP_MUL) {
                /* -0: result 0 with opposite-sign operands */
                osr_e(&em,0x48); osr_e(&em,0x85); osr_e(&em,0xC0);
                osr_e(&em,0x75); osr_e(&em,22); /* jne ok (skip -0 check) */
                osr_ld_rax(&em, NAT_STK(d - 2));
                osr_e(&em,0x48); osr_e(&em,0x33); osr_e(&em,0x83);
                osr_e32(&em,(uint32_t)NAT_STK(d - 1)); /* xor rax, b */
                osr_jump(&em, CC_L, deopt_label);
                osr_e(&em,0x31); osr_e(&em,0xC0); /* xor eax, eax */
            }
            osr_st_rax(&em, NAT_STK(d - 2));
            osr_clear_flag(&em, NAT_STK_FLOAT(d - 2));
            break;
        case MB_OSR_OP_MOD:
            osr_e(&em,0x48); osr_e(&em,0x8B); osr_e(&em,0x8B);
            osr_e32(&em,(uint32_t)NAT_STK(d - 1)); /* mov rcx, b */
            osr_e(&em,0x48); osr_e(&em,0x85); osr_e(&em,0xC9);
            osr_jump(&em, CC_E, deopt_label);
            osr_ld_rax(&em, NAT_STK(d - 2));
            osr_e(&em,0x48); osr_e(&em,0x99); /* cqo */
            osr_e(&em,0x48); osr_e(&em,0xF7); osr_e(&em,0xF9); /* idiv rcx */
            osr_e(&em,0x48); osr_e(&em,0x89); osr_e(&em,0xD0); /* mov rax, rdx */
            osr_e(&em,0x48); osr_e(&em,0x85); osr_e(&em,0xC0);
            osr_e(&em,0x75); osr_e(&em,14); /* jne ok */
            osr_e(&em,0x48); osr_e(&em,0x83); osr_e(&em,0xBB);
            osr_e32(&em,(uint32_t)NAT_STK(d - 2)); osr_e(&em,0);
            osr_jump(&em, CC_L, deopt_label); /* -0 */
            osr_st_rax(&em, NAT_STK(d - 2));
            osr_clear_flag(&em, NAT_STK_FLOAT(d - 2));
            break;
        case MB_OSR_OP_NEG:
            osr_ld_rax(&em, NAT_STK(d - 1));
            osr_e(&em,0x48); osr_e(&em,0x85); osr_e(&em,0xC0);
            osr_jump(&em, CC_E, deopt_label);
            osr_e(&em,0x48); osr_e(&em,0xF7); osr_e(&em,0xD8);
            osr_st_rax(&em, NAT_STK(d - 1));
            break;
        case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
            osr_ld_rax(&em, NAT_STK(d - 1));
            osr_e(&em,0x48); osr_e(&em,0x83);
            osr_e(&em, in->op == MB_OSR_OP_INC ? 0xC0 : 0xE8);
            osr_e(&em,1);
            osr_safe_rax(&em, deopt_label);
            osr_st_rax(&em, NAT_STK(d - 1));
            break;
        case MB_OSR_OP_AND: case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
            osr_e(&em,0x8B); osr_e(&em,0x83);
            osr_e32(&em,(uint32_t)NAT_STK(d - 2)); /* mov eax, a */
            osr_e(&em, in->op == MB_OSR_OP_AND ? 0x23
                       : in->op == MB_OSR_OP_OR ? 0x0B : 0x33);
            osr_e(&em,0x83); osr_e32(&em,(uint32_t)NAT_STK(d - 1));
            osr_e(&em,0x48); osr_e(&em,0x63); osr_e(&em,0xC0);
            osr_st_rax(&em, NAT_STK(d - 2));
            break;
        case MB_OSR_OP_SHL: case MB_OSR_OP_SAR: case MB_OSR_OP_SHR:
            osr_e(&em,0x8B); osr_e(&em,0x83);
            osr_e32(&em,(uint32_t)NAT_STK(d - 2));
            osr_e(&em,0x8B); osr_e(&em,0x8B);
            osr_e32(&em,(uint32_t)NAT_STK(d - 1)); /* mov ecx, b */
            osr_e(&em,0xD3);
            osr_e(&em, in->op == MB_OSR_OP_SHL ? 0xE0
                       : in->op == MB_OSR_OP_SAR ? 0xF8 : 0xE8);
            osr_e(&em,0x48); osr_e(&em,0x63); osr_e(&em,0xC0);
            osr_st_rax(&em, NAT_STK(d - 2));
            break;
        case MB_OSR_OP_NOT:
            osr_e(&em,0x8B); osr_e(&em,0x83);
            osr_e32(&em,(uint32_t)NAT_STK(d - 1));
            osr_e(&em,0xF7); osr_e(&em,0xD0);
            osr_e(&em,0x48); osr_e(&em,0x63); osr_e(&em,0xC0);
            osr_st_rax(&em, NAT_STK(d - 1));
            break;
        case MB_OSR_OP_LNOT:
            osr_e(&em,0x48); osr_e(&em,0x83); osr_e(&em,0xBB);
            osr_e32(&em,(uint32_t)NAT_STK(d - 1)); osr_e(&em,0);
            osr_e(&em,0x0F); osr_e(&em,0x94); osr_e(&em,0xC0);
            osr_e(&em,0x0F); osr_e(&em,0xB6); osr_e(&em,0xC0);
            osr_st_rax(&em, NAT_STK(d - 1));
            break;
        case MB_OSR_OP_CMP: {
            static const uint8_t setcc[8] =
                { 0x9C, 0x9E, 0x9F, 0x9D, 0x94, 0x95, 0x94, 0x95 };
            osr_ld_rax(&em, NAT_STK(d - 2));
            osr_op_rax_mem(&em, 0x3B, NAT_STK(d - 1));
            osr_e(&em,0x0F); osr_e(&em,setcc[in->a & 7]); osr_e(&em,0xC0);
            osr_e(&em,0x0F); osr_e(&em,0xB6); osr_e(&em,0xC0);
            osr_st_rax(&em, NAT_STK(d - 2));
            break;
        }
        case MB_OSR_OP_ARRAY_FIELD: case MB_OSR_OP_LOC_FIELD:
        case MB_OSR_OP_ADD_FIELD2_CELL: case MB_OSR_OP_ADD_FIELD_CELL:
        case MB_OSR_OP_ADD_LOCFIELD_CELL:
        case MB_OSR_OP_ADD_LOCFIELD2_CELL:
        case MB_OSR_OP_GET_OBJ: case MB_OSR_OP_ARRAY_ELEM:
        case MB_OSR_OP_FIELD2_READ: case MB_OSR_OP_FIELD_READ:
        case MB_OSR_OP_FIELD_WRITE:
        case MB_OSR_OP_ARRAY_ELEM_INT: case MB_OSR_OP_ADD_ELEM_CELL:
        case MB_OSR_OP_ADD_ELEM2_CELL: case MB_OSR_OP_ADD_MIX2_CELL:
        case MB_OSR_OP_ADD_MIX3_CELL:
        case MB_OSR_OP_PUSH_ELEM_REF: case MB_OSR_OP_ELEM_READ:
        case MB_OSR_OP_ELEM_WRITE: case MB_OSR_OP_ELEM_ADD_IMM:
        case MB_OSR_OP_ELEM_OP_READ:
        case MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE: {
            int stub_label = n + 2 + i;
            int done_label = n + 2 + MB_OSR_MAX_INSTR + i;
            int sse_label = n + 2 + MB_OSR_MAX_INSTR * 5 + i;
            int fused = in->op == MB_OSR_OP_ADD_FIELD2_CELL ||
                        in->op == MB_OSR_OP_ADD_FIELD_CELL ||
                        in->op == MB_OSR_OP_ADD_LOCFIELD_CELL ||
                        in->op == MB_OSR_OP_ADD_LOCFIELD2_CELL ||
                        in->op == MB_OSR_OP_ADD_ELEM_CELL ||
                        in->op == MB_OSR_OP_ADD_ELEM2_CELL ||
                        in->op == MB_OSR_OP_ADD_MIX2_CELL ||
                        in->op == MB_OSR_OP_ADD_MIX3_CELL;
            int sse_read = in->op == MB_OSR_OP_ARRAY_FIELD ||
                           in->op == MB_OSR_OP_LOC_FIELD ||
                           in->op == MB_OSR_OP_ARRAY_ELEM_INT ||
                           in->op == MB_OSR_OP_FIELD_READ ||
                           in->op == MB_OSR_OP_FIELD2_READ ||
                           in->op == MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE;
#if MB_OSR_NATIVE_FIELD_FAST
            int sse_ok = (fused || sse_read) && !em.int_mode &&
                         !(getenv("MBJS_OSR_NATIVE_FIELD") &&
                           getenv("MBJS_OSR_NATIVE_FIELD")[0] == '0');
#else
            int sse_ok = 0;
#endif
            /* Int fast-path guard misses on a fused accumulate or a
             * numeric read go to the SSE block (float tag) which
             * rechecks every guard and misses to the helper stub;
             * other ops miss straight to the stub. */
            int miss_label = sse_ok ? sse_label : stub_label;
            (void)sse_read;
            /* Float routing: fused accumulate with a float cell goes
             * to SSE; float index cells and float stack
             * values/indexes cannot take int fast paths and go to
             * the helper stub. Int variant emits none of these. */
            if (!em.int_mode) switch (in->op) {
            case MB_OSR_OP_ADD_FIELD2_CELL:
            case MB_OSR_OP_ADD_ELEM2_CELL:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->c), miss_label);
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b), stub_label);
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b2), stub_label);
                break;
            case MB_OSR_OP_ADD_FIELD_CELL:
            case MB_OSR_OP_ADD_ELEM_CELL:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->c), miss_label);
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b), stub_label);
                break;
            case MB_OSR_OP_ADD_LOCFIELD_CELL:
            case MB_OSR_OP_ADD_LOCFIELD2_CELL:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->c), miss_label);
                break;
            case MB_OSR_OP_ADD_MIX2_CELL:
            case MB_OSR_OP_ADD_MIX3_CELL: {
                /* float accumulator or float plain-cell read goes
                 * to SSE (exact double load) or the helper;
                 * float index cells go to the helper stub */
                MBOSRMix3 *side = &e->mix3[i];
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->c),
                                 miss_label);
                if (in->rk1 == 4)
                    osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->a),
                                     miss_label);
                else if (in->rk1 == 1 || in->rk1 == 3)
                    osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b),
                                     stub_label);
                if (in->rk2 == 4)
                    osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->a2),
                                     miss_label);
                else if (in->rk2 == 1 || in->rk2 == 3)
                    osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b2),
                                     stub_label);
                if (in->op == MB_OSR_OP_ADD_MIX3_CELL) {
                    if (side->rk3 == 4)
                        osr_jump_if_flag(
                            &em, NAT_CELL_FLOAT(side->a3),
                            miss_label);
                    else if (side->rk3 == 1 || side->rk3 == 3)
                        osr_jump_if_flag(
                            &em, NAT_CELL_FLOAT(side->b3),
                            stub_label);
                }
                break;
            }
            case MB_OSR_OP_ARRAY_FIELD: case MB_OSR_OP_ARRAY_ELEM:
            case MB_OSR_OP_ARRAY_ELEM_INT:
            case MB_OSR_OP_PUSH_ELEM_REF:
            case MB_OSR_OP_ELEM_ADD_IMM:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b), stub_label);
                break;
            case MB_OSR_OP_ELEM_OP_READ:
                /* float dst/rhs index or float plain-cell rhs
                 * cannot take the int fast path: helper stub */
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b), stub_label);
                if (in->rk2 == 4)
                    osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->a2),
                                     stub_label);
                else if (in->rk2 == 1 || in->rk2 == 3)
                    osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->b2),
                                     stub_label);
                break;
            case MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE:
                osr_jump_if_flag(&em, NAT_CELL_FLOAT(in->a), miss_label);
                break;
            case MB_OSR_OP_FIELD_WRITE:
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 1), stub_label);
                break;
            case MB_OSR_OP_ELEM_WRITE:
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 1), stub_label);
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 2), stub_label);
                break;
            case MB_OSR_OP_ELEM_READ:
                osr_jump_if_flag(&em, NAT_STK_FLOAT(d - 1), stub_label);
                break;
            default:
                break;
            }
#if MB_OSR_NATIVE_FIELD_FAST
            if (getenv("MBJS_OSR_NATIVE_FIELD") &&
                getenv("MBJS_OSR_NATIVE_FIELD")[0] == '0') {
                /* helper-only path */
            } else if (in->op == MB_OSR_OP_ARRAY_FIELD) {
                osr_emit_array_field_fast(&em, in->a, in->b, in->imm, i,
                                          0, in->atom, miss_label);
                osr_st_rax(&em, NAT_STK(d));
                osr_clear_flag(&em, NAT_STK_FLOAT(d));
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_LOC_FIELD) {
                osr_emit_loc_field_fast(&em, in->a, i, 0, in->atom,
                                        miss_label);
                osr_st_rax(&em, NAT_STK(d));
                osr_clear_flag(&em, NAT_STK_FLOAT(d));
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_ADD_FIELD_CELL) {
                if (!mb_osr_acc_int_native(in)) {
                    /* div/mul scaled (or non-integral mod) is a
                     * float op: SSE block in the general variant,
                     * helper stub (int->general transition) in
                     * the int variant */
                    osr_jump(&em, -1, miss_label);
                } else {
                osr_emit_array_field_fast(&em, in->a, in->b, in->imm, i,
                                          0, in->atom, miss_label);
                osr_emit_acc_int_tail(&em, in, deopt_label, done_label);
                }
            } else if (in->op == MB_OSR_OP_ADD_LOCFIELD_CELL) {
                if (!mb_osr_acc_int_native(in)) {
                    /* div/mul scaled (or non-integral mod) is a
                     * float op: SSE block in the general variant,
                     * helper stub (int->general transition) in
                     * the int variant */
                    osr_jump(&em, -1, miss_label);
                } else {
                osr_emit_loc_field_fast(&em, in->a, i, 0, in->atom,
                                        miss_label);
                osr_emit_acc_int_tail(&em, in, deopt_label, done_label);
                }
            } else if (in->op == MB_OSR_OP_ADD_LOCFIELD2_CELL) {
                if (!mb_osr_acc2_int_native(in, e->scale_const[i])) {
                    /* div/mul scaled two-read is a float op: SSE
                     * block in the general variant, helper stub
                     * (int->general transition) in the int variant */
                    osr_jump(&em, -1, miss_label);
                } else if (in->a == in->a2) {
                    osr_emit_loc_obj_fast(&em, in->a, miss_label);
                    osr_emit_dual_field_fast(&em, i, 0, miss_label);
                    /* r8 = field1, rax = field2 */
                    osr_emit_acc2_int_tail(&em, in, e->scale_const[i],
                                           1, deopt_label,
                                           done_label);
                } else {
                    /* different objects: SSE/helper tier (guard2
                     * lives there); same-object case is the hot idiom */
                    osr_jump(&em, -1, miss_label);
                }
            } else if (in->op == MB_OSR_OP_ADD_FIELD2_CELL &&
                       !(getenv("MBJS_OSR_NATIVE_FIELD") &&
                         getenv("MBJS_OSR_NATIVE_FIELD")[0] == '1')) {
                if (!mb_osr_acc2_int_native(in, e->scale_const[i])) {
                    osr_jump(&em, -1, miss_label);
                } else if (in->a == in->a2 && in->b == in->b2 &&
                    in->imm == in->imm2) {
                    osr_emit_array_elem_fast(&em, in->a, in->b, in->imm,
                                             miss_label);
                    osr_emit_dual_field_fast(&em, i, 0, miss_label);
                    /* r8 = field1, rax = field2 */
                    osr_emit_acc2_int_tail(&em, in, e->scale_const[i],
                                           1, deopt_label,
                                           done_label);
                } else {
                    osr_emit_array_field_fast(&em, in->a, in->b, in->imm,
                                              i, 0, in->atom, miss_label);
                    osr_st_rax(&em,
                               (int)offsetof(MBOSRNativeState, helper_out));
                    osr_emit_array_field_fast(&em, in->a2, in->b2,
                                              in->imm2, i, 1, in->atom2,
                                              miss_label);
                    /* helper_out = field1, rax = field2 */
                    osr_emit_acc2_int_tail(&em, in, e->scale_const[i],
                                           0, deopt_label,
                                           done_label);
                }
            } else if (in->op == MB_OSR_OP_GET_OBJ) {
                osr_emit_loc_obj_fast(&em, in->a, stub_label);
                osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + d * 8);
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_ARRAY_ELEM) {
                osr_emit_array_elem_fast(&em, in->a, in->b, in->imm,
                                         stub_label);
                osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + d * 8);
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_FIELD2_READ ||
                       in->op == MB_OSR_OP_FIELD_READ) {
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + (d - 1) * 8);
                osr_e(&em,0x48); osr_e(&em,0x85); osr_e(&em,0xC0);
                osr_jump(&em, CC_E, stub_label);
                if (in->atom == MBJS_ATOM_length)
                    osr_emit_length_fast(&em, i, 0, miss_label);
                else
                    osr_emit_guard_value(&em, i, 0, miss_label);
                osr_st_rax(&em, NAT_STK(in->op == MB_OSR_OP_FIELD2_READ
                                       ? d : d - 1));
                osr_clear_flag(&em, NAT_STK_FLOAT(
                    in->op == MB_OSR_OP_FIELD2_READ ? d : d - 1));
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_FIELD_WRITE) {
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + (d - 2) * 8);
                osr_e(&em,0x48); osr_e(&em,0x85); osr_e(&em,0xC0);
                osr_jump(&em, CC_E, stub_label);
                osr_e(&em,0x48); osr_e(&em,0x8B); osr_e(&em,0x88);
                osr_e32(&em,(uint32_t)offsetof(MBJSObject, shape));
                osr_e(&em,0x48); osr_e(&em,0x8B); osr_e(&em,0x93);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState,
                                               guard_shape));
                osr_e(&em,0x48); osr_e(&em,0x3B); osr_e(&em,0x8A);
                osr_e32(&em,(uint32_t)(i * 8));
                osr_jump(&em, CC_NE, stub_label);
                osr_e(&em,0x48); osr_e(&em,0x8B); osr_e(&em,0x93);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState,
                                               guard_offset));
                osr_e(&em,0x8B); osr_e(&em,0x92);
                osr_e32(&em,(uint32_t)(i * 4));
                osr_e(&em,0x85); osr_e(&em,0xD2);
                osr_jump(&em, CC_L, stub_label);
                osr_emit_prop_scale(&em);
                osr_e(&em,0x48); osr_e(&em,0x8B); osr_e(&em,0x88);
                osr_e32(&em,(uint32_t)offsetof(MBJSObject, prop));
                osr_e(&em,0x48); osr_e(&em,0x83); osr_e(&em,0x7C);
                osr_e(&em,0x11); osr_e(&em,8); osr_e(&em,0);
                osr_jump(&em, CC_NE, stub_label);
                osr_e(&em,0x4C); osr_e(&em,0x8D); osr_e(&em,0x04);
                osr_e(&em,0x11); /* lea r8, [rcx+rdx] slot */
                osr_ld_rax(&em, NAT_STK(d - 1));
                osr_e(&em,0x48); osr_e(&em,0x63); osr_e(&em,0xC8);
                osr_e(&em,0x48); osr_e(&em,0x39); osr_e(&em,0xC8);
                osr_jump(&em, CC_NE, stub_label); /* not int32 */
                osr_e(&em,0x48); osr_e(&em,0x8B); osr_e(&em,0x8B);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, log_n));
                osr_e(&em,0x48); osr_e(&em,0x83); osr_e(&em,0xF9);
                osr_e(&em,MB_OSR_MAX_WRITE_LOG);
                osr_jump(&em, CC_AE, stub_label);
                osr_e(&em,0x48); osr_e(&em,0x8D); osr_e(&em,0x93);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState,
                                               log_slot));
                osr_e(&em,0x4C); osr_e(&em,0x89); osr_e(&em,0x04);
                osr_e(&em,0xCA); /* mov [rdx+rcx*8], r8 */
                osr_e(&em,0x41); osr_e(&em,0x8B); osr_e(&em,0x10);
                osr_e(&em,0x4C); osr_e(&em,0x8D); osr_e(&em,0x8B);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState,
                                               log_old));
                osr_e(&em,0x49); osr_e(&em,0x89); osr_e(&em,0x14);
                osr_e(&em,0xC9); /* mov [r9+rcx*8], rdx */
                osr_e(&em,0x48); osr_e(&em,0x8D); osr_e(&em,0x93);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState,
                                               log_size));
                osr_e(&em,0xC6); osr_e(&em,0x04); osr_e(&em,0x0A);
                osr_e(&em,0); /* mov byte [rdx+rcx], 0 */
                osr_e(&em,0x48); osr_e(&em,0xFF); osr_e(&em,0x83);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, log_n));
                osr_e(&em,0x41); osr_e(&em,0x89); osr_e(&em,0x00);
                /* mov [r8], eax */
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_ARRAY_ELEM_INT) {
                osr_emit_elem_int_cell_fast(&em, in->a, in->b, in->imm,
                                            miss_label, 0);
                osr_st_rax(&em, NAT_STK(d));
                osr_clear_flag(&em, NAT_STK_FLOAT(d));
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_ADD_ELEM2_CELL) {
                if (!mb_osr_acc2_int_native(in, e->scale_const[i])) {
                    osr_jump(&em, -1, miss_label);
                } else {
                osr_emit_elem_int_cell_fast(&em, in->a, in->b, in->imm,
                                            miss_label, 0);
                osr_st_rax(&em,
                           (int)offsetof(MBOSRNativeState, helper_out));
                osr_emit_elem_int_cell_fast(&em, in->a2, in->b2, in->imm2,
                                            miss_label, 0);
                /* helper_out = elem1, rax = elem2 */
                osr_emit_acc2_int_tail(&em, in, e->scale_const[i],
                                           0, deopt_label,
                                       done_label);
                }
            } else if (in->op == MB_OSR_OP_ADD_MIX2_CELL &&
                       !(getenv("MBJS_OSR_NATIVE_FIELD") &&
                         getenv("MBJS_OSR_NATIVE_FIELD")[0] == '1')) {
                if (!mb_osr_acc2_int_native(in, e->scale_const[i])) {
                    osr_jump(&em, -1, miss_label);
                } else {
                    MBOSRReadDesc d0, d1;
                    mb_osr_read_desc(e, in, i, 0, &d0);
                    mb_osr_read_desc(e, in, i, 1, &d1);
                    if (mb_osr_same_obj_pair(&d0, &d1)) {
                        osr_emit_dual_pair_fast(&em, &d0, i, 0,
                                                miss_label);
                        /* r8 = read1, rax = read2 */
                        osr_emit_acc2_int_tail(
                            &em, in, e->scale_const[i], 1,
                            deopt_label, done_label);
                    } else {
                        osr_emit_read_fast(&em, &d0, i, 0,
                                           miss_label);
                        osr_st_rax(&em,
                                   (int)offsetof(MBOSRNativeState,
                                                 helper_out));
                        osr_emit_read_fast(&em, &d1, i, 1,
                                           miss_label);
                        /* helper_out = read1, rax = read2 */
                        osr_emit_acc2_int_tail(
                            &em, in, e->scale_const[i], 0,
                            deopt_label, done_label);
                    }
                }
            } else if (in->op == MB_OSR_OP_ADD_MIX3_CELL &&
                       !(getenv("MBJS_OSR_NATIVE_FIELD") &&
                         getenv("MBJS_OSR_NATIVE_FIELD")[0] == '1')) {
                if (!mb_osr_acc3_int_native(in, &e->mix3[i],
                                            e->scale_const[i])) {
                    osr_jump(&em, -1, miss_label);
                } else {
                    MBOSRReadDesc d[3];
                    int k, y_in_r8 = 0;
                    for (k = 0; k < 3; k++)
                        mb_osr_read_desc(e, in, i, k, &d[k]);
                    if (mb_osr_same_obj_pair(&d[0], &d[1])) {
                        osr_emit_dual_pair_fast(&em, &d[0], i, 0,
                                                miss_label);
                        /* r8 = x, rax = y: park both in state
                         * scratch before the third read, which
                         * may clobber r8 */
                        osr_e(&em,0x4C); osr_e(&em,0x89);
                        osr_e(&em,0x83);
                        osr_e32(&em,(uint32_t)offsetof(
                            MBOSRNativeState, helper_out));
                        /* mov [rbx+helper_out], r8 */
                        osr_st_rax(&em,
                                   (int)offsetof(MBOSRNativeState,
                                                 helper_idx));
                        osr_emit_read_fast(&em, &d[2], i, 2,
                                           miss_label);
                    } else if (mb_osr_same_obj_pair(&d[1],
                                                    &d[2])) {
                        osr_emit_read_fast(&em, &d[0], i, 0,
                                           miss_label);
                        osr_st_rax(&em,
                                   (int)offsetof(MBOSRNativeState,
                                                 helper_out));
                        osr_emit_dual_pair_fast(&em, &d[1], i, 1,
                                                miss_label);
                        /* r8 = y, rax = z */
                        y_in_r8 = 1;
                    } else {
                        osr_emit_read_fast(&em, &d[0], i, 0,
                                           miss_label);
                        osr_st_rax(&em,
                                   (int)offsetof(MBOSRNativeState,
                                                 helper_out));
                        osr_emit_read_fast(&em, &d[1], i, 1,
                                           miss_label);
                        osr_st_rax(&em,
                                   (int)offsetof(MBOSRNativeState,
                                                 helper_idx));
                        osr_emit_read_fast(&em, &d[2], i, 2,
                                           miss_label);
                    }
                    osr_emit_acc3_int_tail(&em, in, &e->mix3[i],
                                           e->scale_const[i],
                                           y_in_r8, deopt_label,
                                           done_label);
                }
            } else if (in->op == MB_OSR_OP_ADD_ELEM_CELL) {
                if (!mb_osr_acc_int_native(in)) {
                    /* div/mul scaled (or non-integral mod) is a
                     * float op: SSE block in the general variant,
                     * helper stub (int->general transition) in
                     * the int variant */
                    osr_jump(&em, -1, miss_label);
                } else {
                osr_emit_elem_int_cell_fast(&em, in->a, in->b, in->imm,
                                            miss_label, 0);
                osr_emit_acc_int_tail(&em, in, deopt_label, done_label);
                }
            } else if (in->op == MB_OSR_OP_PUSH_ELEM_REF) {
                osr_emit_loc_obj_fast(&em, in->a, stub_label);
                osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + d * 8);
                osr_ld_rax(&em, NAT_VALS(in->b));
                if (in->imm) {
                    osr_e(&em,0x48); osr_e(&em,0x81); osr_e(&em,0xC0);
                    osr_e32(&em,(uint32_t)(int32_t)in->imm);
                    /* add rax, imm (index offset) */
                }
                osr_st_rax(&em, NAT_STK(d + 1));
                osr_clear_flag(&em, NAT_STK_FLOAT(d + 1));
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_ELEM_READ) {
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + (d - 2) * 8);
                osr_e(&em,0x48); osr_e(&em,0x8B); osr_e(&em,0x8B);
                osr_e32(&em,(uint32_t)NAT_STK(d - 1));
                /* mov rcx, stack[idx] */
                osr_emit_elem_dispatch(&em, stub_label, 0, 1);
                osr_st_rax(&em, NAT_STK(d - 2));
                osr_clear_flag(&em, NAT_STK_FLOAT(d - 2));
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_ELEM_WRITE) {
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + (d - 3) * 8);
                osr_e(&em,0x48); osr_e(&em,0x8B); osr_e(&em,0x8B);
                osr_e32(&em,(uint32_t)NAT_STK(d - 2));
                osr_emit_elem_dispatch(&em, stub_label, 1, 0);
                /* r8 = slot, r10d = class (plain or Int32 inline) */
                osr_ld_rax(&em, NAT_STK(d - 1));
                osr_e(&em,0x41); osr_e(&em,0x81); osr_e(&em,0xFA);
                osr_e32(&em,(uint32_t)MBJS_CLASS_ARRAY);
                osr_e(&em,0x75); osr_e(&em,12);
                /* jne store: Int32Array wraps, no range check */
                osr_emit_int32_rax(&em, stub_label);
                osr_emit_log_store_eax(&em, stub_label);
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_ELEM_ADD_IMM) {
                osr_emit_elem_int_cell_fast(&em, in->a, in->b, in->imm2,
                                            stub_label, 1);
                /* rax = old element, r8 = slot, r10d = class */
                if (in->imm >= INT32_MIN && in->imm <= INT32_MAX) {
                    osr_e(&em,0x48); osr_e(&em,0x81); osr_e(&em,0xC0);
                    osr_e32(&em,(uint32_t)(int32_t)in->imm);
                    /* add rax, imm32 */
                } else {
                    osr_e(&em,0x48); osr_e(&em,0xB9);
                    osr_e64(&em,(uint64_t)in->imm);
                    osr_e(&em,0x48); osr_e(&em,0x01); osr_e(&em,0xC8);
                    /* add rax, rcx */
                }
                osr_e(&em,0x41); osr_e(&em,0x81); osr_e(&em,0xFA);
                osr_e32(&em,(uint32_t)MBJS_CLASS_ARRAY);
                osr_e(&em,0x75); osr_e(&em,12);
                /* jne store: Int32Array wraps, no range check */
                osr_emit_int32_rax(&em, stub_label);
                osr_emit_log_store_eax(&em, stub_label);
                osr_jump(&em, -1, done_label);
            } else if (in->op == MB_OSR_OP_ELEM_OP_READ) {
                if (in->sk & 2) {
                    /* scaled rhs is a float/mod op: helper stub
                     * (int variant transitions on a float result) */
                    osr_jump(&em, -1, stub_label);
                } else {
                    MBOSRReadDesc d;
                    d.kind = in->rk2; d.a = in->a2; d.b = in->b2;
                    d.imm = in->imm; d.atom = in->atom2;
                    /* rhs first into helper_out scratch (pure
                     * guarded read; a miss deopts in the helper
                     * with nothing mutated), then the dst slot */
                    osr_emit_read_fast(&em, &d, i, 0, stub_label);
                    osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                                  helper_out));
                    osr_emit_elem_int_cell_fast(&em, in->a, in->b,
                                                in->imm2, stub_label,
                                                1);
                    /* rax = old element, r8 = slot, r10d = class */
                    osr_op_rax_mem(&em, (in->sk & 1) ? 0x2B : 0x03,
                                   (int)offsetof(MBOSRNativeState,
                                                 helper_out));
                    osr_e(&em,0x41); osr_e(&em,0x81); osr_e(&em,0xFA);
                    osr_e32(&em,(uint32_t)MBJS_CLASS_ARRAY);
                    osr_e(&em,0x75); osr_e(&em,12);
                    /* jne store: Int32Array wraps, no range check */
                    osr_emit_int32_rax(&em, stub_label);
                    osr_emit_log_store_eax(&em, stub_label);
                    osr_jump(&em, -1, done_label);
                }
            } else if (in->op == MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE) {
                static const uint8_t setcc_false[8] =
                    { 0x9D, 0x9F, 0x9E, 0x9C, 0x95, 0x94, 0x95, 0x94 };
                static const uint8_t jcc_false[8] =
                    { CC_GE, CC_G, CC_LE, CC_L, CC_NE, CC_E, CC_NE, CC_E };
                osr_emit_loc_field_fast(&em, in->b, i, 0, in->atom,
                                        miss_label);
                osr_e(&em,0x48); osr_e(&em,0x8B); osr_e(&em,0x8B);
                osr_e32(&em,(uint32_t)NAT_VALS(in->a));
                osr_e(&em,0x48); osr_e(&em,0x39); osr_e(&em,0xC1);
                if (in->target < 0) {
                    osr_jump(&em, jcc_false[in->c & 7],
                             n + 2 + MB_OSR_MAX_INSTR * 3 + i);
                    osr_jump(&em, -1, done_label);
                } else if (in->target > i) {
                    osr_jump(&em, jcc_false[in->c & 7], in->target);
                    osr_jump(&em, -1, done_label);
                } else {
                    osr_e(&em,0x0F); osr_e(&em,setcc_false[in->c & 7]);
                    osr_e(&em,0xC0);
                    osr_e(&em,0x0F); osr_e(&em,0xB6); osr_e(&em,0xC0);
                    osr_st_rax(&em,
                               (int)offsetof(MBOSRNativeState, helper_out));
                    osr_jump(&em, -1, n + 2 + MB_OSR_MAX_INSTR * 2 + i);
                }
            }
#if MB_OSR_NATIVE_FIELD_FAST
            if (sse_ok) {
                em.label_pos[sse_label] = em.pos;
                if (fused) {
                    osr_emit_fused_sse(&em, e, in, i, stub_label,
                                       done_label);
                } else if (in->op == MB_OSR_OP_ARRAY_FIELD) {
                    osr_emit_array_field_double(&em, in->a, in->b,
                                                in->imm, i, 0,
                                                in->atom, stub_label,
                                                0);
                    osr_emit_store_stack_float(&em, d);
                    osr_jump(&em, -1, done_label);
                } else if (in->op == MB_OSR_OP_LOC_FIELD) {
                    osr_emit_loc_field_double(&em, in->a, i, 0,
                                              in->atom, stub_label, 0);
                    osr_emit_store_stack_float(&em, d);
                    osr_jump(&em, -1, done_label);
                } else if (in->op == MB_OSR_OP_ARRAY_ELEM_INT) {
                    osr_emit_elem_double(&em, in->a, in->b, in->imm,
                                         stub_label, 0);
                    osr_emit_store_stack_float(&em, d);
                    osr_jump(&em, -1, done_label);
                } else if (in->op == MB_OSR_OP_FIELD_READ ||
                           in->op == MB_OSR_OP_FIELD2_READ) {
                    osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                                  objstack) +
                                    (d - 1) * 8);
                    osr_e(&em,0x48); osr_e(&em,0x85); osr_e(&em,0xC0);
                    osr_jump(&em, CC_E, stub_label);
                    if (in->atom == MBJS_ATOM_length)
                        osr_jump(&em, -1, stub_label);
                    else
                        osr_emit_guard_double(&em, i, 0, stub_label,
                                              0);
                    osr_emit_store_stack_float(
                        &em, in->op == MB_OSR_OP_FIELD2_READ ? d
                                                             : d - 1);
                    osr_jump(&em, -1, done_label);
                } else { /* CMP_CELL_FIELD_IF_FALSE, float operand */
                    osr_emit_load_cell_double(&em, in->a, 0);
                    osr_emit_loc_field_double(&em, in->b, i, 0,
                                              in->atom, stub_label, 1);
                    osr_emit_cmp_result_rax(&em, in->c);
                    osr_e(&em,0x83); osr_e(&em,0xF0); osr_e(&em,1);
                    /* xor eax, 1: helper_out = !cmp */
                    osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                                  helper_out));
                    osr_jump(&em, -1,
                             n + 2 + MB_OSR_MAX_INSTR * 2 + i);
                }
            } else if (em.int_mode) {
                /* transition stub: helper returned 2 (float result);
                 * resume this op in the general variant (code 5) */
                em.label_pos[sse_label] = em.pos;
                osr_e(&em,0xC7); osr_e(&em,0x83);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, resume));
                osr_e32(&em,(uint32_t)i);
                osr_e(&em,0xB8); osr_e32(&em,5);
                osr_jump(&em, -1, epi_label);
            }
            em.label_pos[stub_label] = em.pos;
#endif
#endif
            if (in->op == MB_OSR_OP_FIELD2_READ ||
                in->op == MB_OSR_OP_FIELD_READ ||
                in->op == MB_OSR_OP_FIELD_WRITE ||
                in->op == MB_OSR_OP_ELEM_READ ||
                in->op == MB_OSR_OP_ELEM_WRITE) {
                int obj_slot = in->op == MB_OSR_OP_FIELD_WRITE
                                   ? d - 2
                               : in->op == MB_OSR_OP_ELEM_WRITE
                                   ? d - 3
                               : in->op == MB_OSR_OP_ELEM_READ
                                   ? d - 2 : d - 1;
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + obj_slot * 8);
                osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                              helper_obj));
                if (in->op == MB_OSR_OP_FIELD_WRITE ||
                    in->op == MB_OSR_OP_ELEM_WRITE) {
                    osr_ld_rax(&em, NAT_STK(d - 1));
                    osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                                  helper_out));
                    osr_ld_rax(&em, NAT_FSTK(d - 1));
                    osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                                  helper_fout));
                    osr_e(&em,0x0F); osr_e(&em,0xB6); osr_e(&em,0x83);
                    osr_e32(&em,(uint32_t)NAT_STK_FLOAT(d - 1));
                    /* movzx eax, byte stack_float[d-1] */
                    osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                                  helper_is_float));
                }
                if (in->op == MB_OSR_OP_ELEM_READ ||
                    in->op == MB_OSR_OP_ELEM_WRITE) {
                    osr_ld_rax(&em, NAT_STK(obj_slot + 1));
                    osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                                  helper_idx));
                    osr_e(&em,0x0F); osr_e(&em,0xB6); osr_e(&em,0x83);
                    osr_e32(&em,(uint32_t)NAT_STK_FLOAT(obj_slot + 1));
                    osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                                  helper_idx_float));
                }
            }
            osr_e(&em,0x48); osr_e(&em,0x89); osr_e(&em,0xDF);
            osr_e(&em,0xBE); osr_e32(&em,(uint32_t)i);
            osr_mov_rax_imm(&em, (int64_t)(intptr_t)mb_osr_native_field);
            osr_e(&em,0xFF); osr_e(&em,0xD0); /* call rax */
            osr_e(&em,0x85); osr_e(&em,0xC0);
            osr_jump(&em, CC_E, deopt_label);
            if (em.int_mode) {
                osr_e(&em,0x83); osr_e(&em,0xF8); osr_e(&em,2);
                osr_jump(&em, CC_E, sse_label); /* cmp eax, 2 */
            }
            if (in->op == MB_OSR_OP_ARRAY_FIELD ||
                in->op == MB_OSR_OP_LOC_FIELD ||
                in->op == MB_OSR_OP_ARRAY_ELEM_INT ||
                in->op == MB_OSR_OP_ELEM_READ ||
                in->op == MB_OSR_OP_FIELD2_READ ||
                in->op == MB_OSR_OP_FIELD_READ) {
                int slot = in->op == MB_OSR_OP_ELEM_READ ? d - 2
                           : in->op == MB_OSR_OP_FIELD_READ ? d - 1 : d;
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState, helper_out));
                osr_st_rax(&em, NAT_STK(slot));
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              helper_fout));
                osr_st_rax(&em, NAT_FSTK(slot));
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              helper_is_float));
                osr_e(&em,0x88); osr_e(&em,0x83);
                osr_e32(&em,(uint32_t)NAT_STK_FLOAT(slot));
                /* mov stack_float[slot], al */
            }
            if (in->op == MB_OSR_OP_PUSH_ELEM_REF) {
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              helper_obj));
                osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + d * 8);
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              helper_out));
                osr_st_rax(&em, NAT_STK(d + 1));
                osr_clear_flag(&em, NAT_STK_FLOAT(d + 1));
            }
            if (in->op == MB_OSR_OP_GET_OBJ ||
                in->op == MB_OSR_OP_ARRAY_ELEM) {
                osr_ld_rax(&em, (int)offsetof(MBOSRNativeState,
                                              helper_obj));
                osr_st_rax(&em, (int)offsetof(MBOSRNativeState,
                                              objstack) + d * 8);
            }
            if (in->op == MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE) {
                int cc;
                em.label_pos[n + 2 + MB_OSR_MAX_INSTR * 2 + i] = em.pos;
                osr_e(&em,0x48); osr_e(&em,0x83); osr_e(&em,0xBB);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, helper_out));
                osr_e(&em,0); /* cmp helper_out, 0; jne = take branch */
                cc = CC_NE;
                if (in->target < 0) {
                    osr_jump(&em, CC_E, i + 1 < n ? i + 1 : epi_label);
                    osr_e(&em,0xC7); osr_e(&em,0x83);
                    osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, resume));
                    osr_e32(&em,(uint32_t)in->target_exit);
                    osr_e(&em,0xB8); osr_e32(&em,1);
                    osr_jump(&em, -1, epi_label);
                } else {
                    if (in->target <= i) {
                        /* backedge accounting + poll, then jump */
                        osr_jump(&em, CC_E, i + 1 < n ? i + 1 : epi_label);
                        goto native_backedge;
                    }
                    osr_jump(&em, cc, in->target);
                }
            }
            if (in->op == MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE &&
                in->target < 0) {
                em.label_pos[n + 2 + MB_OSR_MAX_INSTR * 3 + i] = em.pos;
                osr_e(&em,0xC7); osr_e(&em,0x83);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, resume));
                osr_e32(&em,(uint32_t)in->target_exit);
                osr_e(&em,0xB8); osr_e32(&em,1);
                osr_jump(&em, -1, epi_label);
            }
            em.label_pos[done_label] = em.pos;
            break;
        }
        case MB_OSR_OP_GOTO: case MB_OSR_OP_IF_FALSE:
        case MB_OSR_OP_IF_TRUE: case MB_OSR_OP_CMP_IF_FALSE: {
            int cc = -1;
            if (in->op == MB_OSR_OP_CMP_IF_FALSE) {
                static const uint8_t jcc_false[8] =
                    { CC_GE, CC_G, CC_LE, CC_L, CC_NE, CC_E, CC_NE, CC_E };
                osr_ld_rax(&em, NAT_STK(d - 2));
                osr_op_rax_mem(&em, 0x3B, NAT_STK(d - 1));
                cc = jcc_false[in->a & 7];
            } else if (in->op != MB_OSR_OP_GOTO) {
                osr_e(&em,0x48); osr_e(&em,0x83); osr_e(&em,0xBB);
                osr_e32(&em,(uint32_t)NAT_STK(d - 1)); osr_e(&em,0);
                cc = in->op == MB_OSR_OP_IF_FALSE ? CC_E : CC_NE;
            }
            if (in->target < 0) {
                if (cc >= 0) {
                    /* invert: skip exit stub when not taken */
                    static const uint8_t inv[16] =
                        {1,0,3,2,5,4,7,6,9,8,11,10,13,12,15,14};
                    osr_jump(&em, inv[cc], i + 1 < n ? i + 1 : epi_label);
                }
                osr_e(&em,0xC7); osr_e(&em,0x83);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, resume));
                osr_e32(&em,(uint32_t)in->target_exit);
                osr_e(&em,0xB8); osr_e32(&em,1);
                osr_jump(&em, -1, epi_label);
            } else if (in->target <= i) {
                if (cc >= 0) {
                    static const uint8_t inv[16] =
                        {1,0,3,2,5,4,7,6,9,8,11,10,13,12,15,14};
                    osr_jump(&em, inv[cc], i + 1 < n ? i + 1 : epi_label);
                }
            native_backedge:
                osr_e(&em,0x49); osr_e(&em,0xFF); osr_e(&em,0xC5);
                /* inc r13 */
                if (in->target == 0) {
                    int k, skip_copy;
                    if (em.has_write) {
                        osr_e(&em,0x48); osr_e(&em,0xC7);
                        osr_e(&em,0x83);
                        osr_e32(&em,(uint32_t)offsetof(
                            MBOSRNativeState, log_n));
                        osr_e32(&em,0); /* mov qword [rbx+log_n], 0 */
                    }
                    osr_e(&em,0x80); osr_e(&em,0xBB);
                    osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState,
                                                   dirty_changed));
                    osr_e(&em,0); /* cmp byte dirty_changed, 0 */
                    osr_e(&em,0x74); skip_copy = em.pos;
                    osr_e(&em,0); /* je skip_copy */
                    for (k = 0; k < (e->n_cells + 7) / 8; k++) {
                        osr_e(&em,0x48); osr_e(&em,0x8B);
                        osr_e(&em,0x83);
                        osr_e32(&em,(uint32_t)(NAT_DIRTY(0) + k * 8));
                        osr_st_rax(&em, NAT_DHEAD(0) + k * 8);
                    }
                    osr_e(&em,0xC6); osr_e(&em,0x83);
                    osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState,
                                                   dirty_changed));
                    osr_e(&em,0);
                    em.buf[skip_copy] =
                        (uint8_t)(em.pos - skip_copy - 1);
                    for (k = 0; k < (e->n_cells + 7) / 8; k++) {
                        osr_e(&em,0x48); osr_e(&em,0xC7);
                        osr_e(&em,0x83);
                        osr_e32(&em,(uint32_t)(NAT_LOGGED(0) + k * 8));
                        osr_e32(&em,0);
                    }
                }
                osr_e(&em,0x49); osr_e(&em,0xF7); osr_e(&em,0xC5);
                osr_e32(&em,8191); /* test r13, 8191 */
                osr_jump(&em, CC_NE, in->target);
                osr_e(&em,0xC7); osr_e(&em,0x83);
                osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, resume));
                osr_e32(&em,(uint32_t)in->target);
                osr_e(&em,0xB8); osr_e32(&em,3); /* poll */
                osr_jump(&em, -1, epi_label);
            } else {
                osr_jump(&em, cc, in->target);
            }
            break;
        }
        default:
            { if (mb_osr_trace()) fprintf(stderr, "[osr] native unsupported (line %d)\n", __LINE__); return 0; }
        }
        {
            /* Float-op stub for routed generic ops (see pre-switch
             * flag checks). Field/elem ops already emitted their
             * own stub/done labels inside the switch. */
            int routed = 0;
            switch (in->op) {
            case MB_OSR_OP_PUSH_F: case MB_OSR_OP_DIV:
            case MB_OSR_OP_CALL_INLINE: case MB_OSR_OP_GET:
            case MB_OSR_OP_PUT: case MB_OSR_OP_SET:
            case MB_OSR_OP_DUP: case MB_OSR_OP_INC_CELL:
            case MB_OSR_OP_DEC_CELL: case MB_OSR_OP_ADD_CELL:
            case MB_OSR_OP_COPY_CELL: case MB_OSR_OP_ADD_CELL_CELL:
            case MB_OSR_OP_SUB_CELL_CELL: case MB_OSR_OP_ADD_CELL_IMM:
            case MB_OSR_OP_ADD: case MB_OSR_OP_SUB:
            case MB_OSR_OP_MUL: case MB_OSR_OP_MOD:
            case MB_OSR_OP_AND: case MB_OSR_OP_OR:
            case MB_OSR_OP_XOR: case MB_OSR_OP_SHL:
            case MB_OSR_OP_SAR: case MB_OSR_OP_SHR:
            case MB_OSR_OP_CMP: case MB_OSR_OP_NEG:
            case MB_OSR_OP_INC: case MB_OSR_OP_DEC:
            case MB_OSR_OP_NOT: case MB_OSR_OP_LNOT:
            case MB_OSR_OP_IF_FALSE: case MB_OSR_OP_IF_TRUE:
            case MB_OSR_OP_CMP_IF_FALSE:
                routed = 1;
                break;
            default:
                break;
            }
            if (routed) {
                int f_stub = n + 2 + i;
                int f_done = n + 2 + MB_OSR_MAX_INSTR + i;
                osr_jump(&em, -1, f_done);
                em.label_pos[f_stub] = em.pos;
                if (!em.int_mode && osr_sse_stub_supported(in->op)) {
                    /* inline SSE2; branch ops re-enter ip after
                     * normalizing, the rest jump to f_done */
                    osr_emit_sse_stub(&em, in, d, i, f_done);
                    em.label_pos[f_done] = em.pos;
                    continue;
                }
                osr_e(&em,0x48); osr_e(&em,0x89); osr_e(&em,0xDF);
                /* mov rdi, rbx */
                osr_e(&em,0xBE); osr_e32(&em,(uint32_t)i);
                /* mov esi, ip */
                osr_e(&em,0xBA); osr_e32(&em,(uint32_t)d);
                /* mov edx, depth */
                osr_mov_rax_imm(&em,
                    (int64_t)(intptr_t)mb_osr_native_float_op);
                osr_e(&em,0xFF); osr_e(&em,0xD0); /* call rax */
                osr_e(&em,0x85); osr_e(&em,0xC0);
                osr_jump(&em, CC_E, deopt_label);
                if (em.int_mode) {
                    int sw_label = n + 2 + MB_OSR_MAX_INSTR * 5 + i;
                    osr_e(&em,0x83); osr_e(&em,0xF8); osr_e(&em,2);
                    osr_jump(&em, CC_NE, f_done); /* cmp eax, 2 */
                    em.label_pos[sw_label] = em.pos;
                    osr_e(&em,0xC7); osr_e(&em,0x83);
                    osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState,
                                                   resume));
                    osr_e32(&em,(uint32_t)i);
                    osr_e(&em,0xB8); osr_e32(&em,5); /* switch variant */
                    osr_jump(&em, -1, epi_label);
                }
                em.label_pos[f_done] = em.pos;
            }
        }
    }
    for (i = 0; i < n; i++) {
        if (!em.ck_stub[i])
            continue;
        em.label_pos[n + 2 + MB_OSR_MAX_INSTR * 4 + i] =
            em.pos;
        osr_e(&em,0xC7); osr_e(&em,0x83);
        osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, resume));
        osr_e32(&em,(uint32_t)i);
        osr_e(&em,0xB8); osr_e32(&em,4); /* checkpoint */
        osr_jump(&em, -1, epi_label);
    }
    /* fallthrough exit: eax = 0 */
    osr_e(&em,0x31); osr_e(&em,0xC0);
    osr_jump(&em, -1, epi_label);
    em.label_pos[deopt_label] = em.pos;
    osr_e(&em,0xB8); osr_e32(&em,2);
    em.label_pos[epi_label] = em.pos;
    osr_e(&em,0x4C); osr_e(&em,0x89); osr_e(&em,0xAB);
    osr_e32(&em,(uint32_t)offsetof(MBOSRNativeState, iters));
    /* mov [rbx+iters], r13 */
    osr_e(&em,0x41); osr_e(&em,0x5F); /* pop r15 */
    osr_e(&em,0x41); osr_e(&em,0x5E); /* pop r14 */
    osr_e(&em,0x41); osr_e(&em,0x5D); /* pop r13 */
    osr_e(&em,0x41); osr_e(&em,0x5C); /* pop r12 */
    osr_e(&em,0x5B); /* pop rbx */
    osr_e(&em,0xC3);
    if (em.failed)
        { if (mb_osr_trace()) fprintf(stderr, "[osr] native unsupported (line %d)\n", __LINE__); return 0; }
    for (i = 0; i < em.n_patches; i++) {
        int at = em.patches[i].at, label = em.patches[i].label;
        int target = label < n ? em.label_pos[label]
                     : em.label_pos[label];
        int32_t rel;
        if (target < 0) {
            if (label >= n) { if (mb_osr_trace()) fprintf(stderr, "[osr] native unsupported (line %d)\n", __LINE__); return 0; }
            target = em.label_pos[epi_label]; /* dead-code target */
        }
        rel = target - (at + 4);
        memcpy(em.buf + at, &rel, 4);
    }
    code_size = ((size_t)em.pos + 4095) & ~(size_t)4095;
    code = mmap(NULL, code_size, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code == MAP_FAILED)
        { if (mb_osr_trace()) fprintf(stderr, "[osr] native unsupported (line %d)\n", __LINE__); return 0; }
    memcpy(code, em.buf, (size_t)em.pos);
    if (mprotect(code, code_size, PROT_READ | PROT_EXEC) != 0) {
        munmap(code, code_size);
        { if (mb_osr_trace()) fprintf(stderr, "[osr] native unsupported (line %d)\n", __LINE__); return 0; }
    }
    if (int_mode) {
        e->native_code_int = code;
        e->native_size_int = code_size;
    } else {
        e->native_code = code;
        e->native_size = code_size;
    }
    if (mb_osr_trace()) {
        int k;
        fprintf(stderr,
                "[osr] native compiled head=%d ir=%d bytes=%d int=%d\n",
                e->head, n, em.pos, int_mode);
        if (getenv("MBJS_OSR_DUMP")) {
            for (k = 0; k < em.pos; k++)
                fprintf(stderr, "%02x", em.buf[k]);
            fprintf(stderr, "\n");
        }
    }
    return 1;
}

static void mb_osr_native_free_entry(MBOSREntry *e)
{
    if (e->native_code) {
        munmap(e->native_code, e->native_size);
        e->native_code = NULL;
        e->native_size = 0;
    }
    if (e->native_code_int) {
        munmap(e->native_code_int, e->native_size_int);
        e->native_code_int = NULL;
        e->native_size_int = 0;
    }
}
#else
static void mb_osr_native_free_entry(MBOSREntry *e)
{ (void)e; }
#endif

void mb_osr_free_cache(void *cache)
{
    MBOSRCtx *oc = (MBOSRCtx *)cache;
    int i;
    if (!oc)
        return;
    for (i = 0; i < MB_OSR_CACHE_SIZE; i++)
        mb_osr_native_free_entry(&oc->entries[i]);
}


/* Execute a hot loop slice. Returns 1 with *resume_off set (loop exit,
 * deopt to head, or poll deopt to head), 2 on exception (interrupt),
 * 0 when the entry guard rejects the current state. */
static int mb_osr_execute(MBJSContext *ctx, MBOSREntry *e,
                          MBJSValue *arg_buf, MBJSValue *var_buf,
                          MBJSVarRef **var_refs, int *resume_off)
{
    MBOSRCellState cells[MB_OSR_MAX_CELLS];
    MBJSShape *guard_shape[MB_OSR_MAX_INSTR];
    int guard_offset[MB_OSR_MAX_INSTR];
    MBJSShape *guard2_shape[MB_OSR_MAX_INSTR];
    int guard2_offset[MB_OSR_MAX_INSTR];
    MBJSShape *guard3_shape[MB_OSR_MAX_INSTR];
    int guard3_offset[MB_OSR_MAX_INSTR];
    int64_t st[MB_OSR_MAX_STACK];
    double fst[MB_OSR_MAX_STACK];
    uint8_t fflag[MB_OSR_MAX_STACK]; /* numeric slot is float */
    int8_t ref_cell[MB_OSR_MAX_STACK]; /* -1 = numeric, else cell id (ref obj slot; atom slot is -2, object is -3) */
    int64_t save[MB_OSR_MAX_CELLS];
    double savef[MB_OSR_MAX_CELLS];
    uint8_t save_float[MB_OSR_MAX_CELLS];
    uint8_t save_undef[MB_OSR_MAX_CELLS];
    MBJSObject *objst[MB_OSR_MAX_STACK];
    MBJSValue *log_slot[MB_OSR_MAX_WRITE_LOG];
    int64_t log_old[MB_OSR_MAX_WRITE_LOG];
    double log_old_f[MB_OSR_MAX_WRITE_LOG];
    MBJSValue log_old_val[MB_OSR_MAX_WRITE_LOG];
    uint8_t log_size[MB_OSR_MAX_WRITE_LOG];
    int log_n = 0;
    uint8_t logged[MB_OSR_MAX_CELLS];
    uint8_t dirty_at_head[MB_OSR_MAX_CELLS];
    int i, j, sp = 0, ip = 0;
    int ck_resume = e->head; /* interpreter resume after checkpoint */
    long iterations = 0;

    for (i = 0; i < e->n_cells; i++) {
        if (!mb_osr_snapshot_cell(ctx, &e->cells[i], arg_buf, var_buf,
                                  var_refs, &cells[i]))
            return 0;
    }
    /* Aliasing: two cells on one slot (local + closure var_ref, global
     * lexical + global object) would let a write through one go unseen
     * by the other. Reject the entry; the interpreter stays exact. */
    for (i = 0; i < e->n_cells; i++) {
        for (j = i + 1; j < e->n_cells; j++) {
            if (cells[i].slot && cells[i].slot == cells[j].slot)
                return 0;
        }
    }
    /* Call-site specialization: guard callee identity and translate
     * pure numeric callees once per identity. A changed or
     * non-qualifying callee rejects the entry (interpreter exact). */
    for (i = 0; i < e->n_ir; i++) {
        MBOSRInstr *in = &e->ir[i];
        MBOSRInline *il;
        MBJSObject *callee;
        MBJSFunctionBytecode *bc;
        if (in->op != MB_OSR_OP_CALL_INLINE)
            continue;
        if (in->c < 0 || in->c >= MB_OSR_MAX_INLINES ||
            !cells[in->b].is_obj || !cells[in->b].obj)
            return 0;
        callee = cells[in->b].obj;
        if (callee->class_id != MBJS_CLASS_BYTECODE_FUNCTION)
            return 0;
        bc = callee->u.func.function_bytecode;
        il = &e->inlines[in->c];
        if (il->state == 1 && il->obj == callee && il->bc == bc)
            continue;
        il->obj = callee;
        il->bc = bc;
        il->state = mb_osr_translate_inline(bc, il) ? 1 : 2;
        if (il->state != 1)
            return 0;
        if (mb_osr_trace())
            fprintf(stderr, "[osr] inline site=%d ir=%d cells=%d\n",
                    in->c, il->n_ir, il->n_cells);
    }
    for (i = 0; i < e->n_ir; i++) {
        guard_shape[i] = NULL;
        guard_offset[i] = -1;
        guard2_shape[i] = NULL;
        guard2_offset[i] = -1;
        guard3_shape[i] = NULL;
        guard3_offset[i] = -1;
    }
    memset(logged, 0, sizeof(logged));
    memset(dirty_at_head, 0, sizeof(dirty_at_head));
    for (i = 0; i < MB_OSR_MAX_STACK; i++) {
        ref_cell[i] = -1;
        fflag[i] = 0;
        fst[i] = 0;
    }

    if (mb_osr_trace()) {
        fprintf(stderr, "[osr] enter head=%d end=%d ir=%d cells=%d vals=",
                e->head, e->end, e->n_ir, e->n_cells);
        for (i = 0; i < e->n_cells; i++)
            fprintf(stderr, "%lld ", (long long)cells[i].v);
        fprintf(stderr, "\n");
    }

#if MB_OSR_NATIVE
    {
        int want_int = 1;
        for (i = 0; i < e->n_cells; i++)
            if (cells[i].is_float || cells[i].is_undef)
                want_int = 0;
        if (want_int) {
            if (e->native_int_state == 0)
                e->native_int_state =
                    mb_osr_native_compile(e, 1) ? 1 : 2;
            if (e->native_int_state != 1)
                want_int = 0;
        }
        if (!want_int && e->native_state == 0)
            e->native_state = mb_osr_native_compile(e, 0) ? 1 : 2;
        if (want_int || e->native_state == 1) {
            int use_int = want_int;
        int bad = 0;
        for (i = 0; i < e->n_ir && !bad; i++) {
            MBOSRInstr *in = &e->ir[i];
            switch (in->op) {
            case MB_OSR_OP_GET: case MB_OSR_OP_PUT: case MB_OSR_OP_SET:
            case MB_OSR_OP_INC_CELL: case MB_OSR_OP_DEC_CELL:
            case MB_OSR_OP_ADD_CELL:
                bad = cells[in->a].is_obj; break;
            case MB_OSR_OP_ADD_CELL_CELL: case MB_OSR_OP_SUB_CELL_CELL:
                bad = cells[in->a].is_obj || cells[in->b].is_obj ||
                      (in->c >= 0 && cells[in->c].is_obj); break;
            case MB_OSR_OP_ADD_CELL_IMM:
                bad = cells[in->a].is_obj ||
                      (in->c >= 0 && cells[in->c].is_obj); break;
            case MB_OSR_OP_ARRAY_FIELD:
            case MB_OSR_OP_ARRAY_ELEM:
            case MB_OSR_OP_ARRAY_ELEM_INT:
            case MB_OSR_OP_PUSH_ELEM_REF:
            case MB_OSR_OP_ELEM_ADD_IMM:
                bad = cells[in->b].is_obj; break;
            case MB_OSR_OP_ELEM_OP_READ:
                bad = cells[in->b].is_obj ||
                      (in->rk2 == 4 && cells[in->a2].is_obj) ||
                      ((in->rk2 == 1 || in->rk2 == 3) &&
                       cells[in->b2].is_obj); break;
            case MB_OSR_OP_ADD_ELEM_CELL:
                bad = cells[in->c].is_obj || cells[in->b].is_obj; break;
            case MB_OSR_OP_ADD_ELEM2_CELL:
                bad = cells[in->c].is_obj || cells[in->b].is_obj ||
                      cells[in->b2].is_obj; break;
            case MB_OSR_OP_SET_CELL_IMM:
                bad = cells[in->a].is_obj; break;
            case MB_OSR_OP_COPY_CELL:
                bad = cells[in->a].is_obj || cells[in->b].is_obj; break;
            case MB_OSR_OP_ADD_FIELD2_CELL:
                bad = cells[in->c].is_obj || cells[in->b].is_obj ||
                      cells[in->b2].is_obj; break;
            case MB_OSR_OP_ADD_FIELD_CELL:
                bad = cells[in->c].is_obj || cells[in->b].is_obj; break;
            case MB_OSR_OP_ADD_LOCFIELD_CELL:
            case MB_OSR_OP_ADD_LOCFIELD2_CELL:
                bad = cells[in->c].is_obj; break;
            case MB_OSR_OP_ADD_MIX2_CELL:
                bad = cells[in->c].is_obj ||
                      (in->rk1 == 4 && cells[in->a].is_obj) ||
                      (in->rk2 == 4 && cells[in->a2].is_obj) ||
                      ((in->rk1 == 1 || in->rk1 == 3) &&
                       cells[in->b].is_obj) ||
                      ((in->rk2 == 1 || in->rk2 == 3) &&
                       cells[in->b2].is_obj); break;
            case MB_OSR_OP_ADD_MIX3_CELL: {
                MBOSRMix3 *side = &e->mix3[i];
                bad = cells[in->c].is_obj ||
                      (in->rk1 == 4 && cells[in->a].is_obj) ||
                      (in->rk2 == 4 && cells[in->a2].is_obj) ||
                      (side->rk3 == 4 && cells[side->a3].is_obj) ||
                      ((in->rk1 == 1 || in->rk1 == 3) &&
                       cells[in->b].is_obj) ||
                      ((in->rk2 == 1 || in->rk2 == 3) &&
                       cells[in->b2].is_obj) ||
                      ((side->rk3 == 1 || side->rk3 == 3) &&
                       cells[side->b3].is_obj);
                break;
            }
            case MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE:
                bad = cells[in->a].is_obj; break;
            case MB_OSR_OP_CALL_INLINE:
                bad = !cells[in->b].is_obj; break;
            default: break;
            }
            if (in->t >= 0 && cells[in->t].is_obj)
                bad = 1;
        }
        if (!bad) {
            MBOSRNativeState nst;
            int (*nat_fn)(MBOSRNativeState *, int) =
                (int (*)(MBOSRNativeState *, int))
                    (use_int ? e->native_code_int : e->native_code);
            int nat_ip = 0;
            memset(&nst, 0, sizeof(nst));
            nst.int_mode = (uint8_t)use_int;
            for (i = 0; i < e->n_cells; i++) {
                nst.vals[i] = cells[i].v;
                nst.fvals[i] = cells[i].fv;
                nst.cell_float[i] = cells[i].is_float;
                nst.cell_undef[i] = cells[i].is_undef;
                nst.objs[i] = cells[i].obj;
            }
            for (i = 0; i < e->n_ir; i++) {
                MBOSRInstr *in = &e->ir[i];
                if (mb_osr_acc_is_scaled(in->a2) &&
                    (in->op == MB_OSR_OP_ADD_FIELD_CELL ||
                     in->op == MB_OSR_OP_ADD_LOCFIELD_CELL ||
                     in->op == MB_OSR_OP_ADD_ELEM_CELL))
                    memcpy(&nst.const_pool[i][0], &in->imm2,
                           sizeof(double));
                if (mb_osr_two_mode(in->sk) &&
                    (in->op == MB_OSR_OP_ADD_FIELD2_CELL ||
                     in->op == MB_OSR_OP_ADD_LOCFIELD2_CELL ||
                     in->op == MB_OSR_OP_ADD_ELEM2_CELL ||
                     in->op == MB_OSR_OP_ADD_MIX2_CELL)) {
                    nst.const_pool[i][0] = e->scale_const[i][0];
                    nst.const_pool[i][1] = e->scale_const[i][1];
                }
                if (in->op == MB_OSR_OP_ADD_MIX3_CELL &&
                    (in->sk & 8)) {
                    nst.const_pool[i][0] = e->scale_const[i][0];
                    nst.const_pool[i][1] = e->scale_const[i][1];
                    nst.const_pool[i][2] = e->scale_const[i][2];
                }
            }
            nst.ctx = ctx; nst.entry = e; nst.cells = cells;
            nst.guard_shape = guard_shape;
            nst.guard_offset = guard_offset;
            nst.guard2_shape = guard2_shape;
            nst.guard2_offset = guard2_offset;
            nst.guard3_shape = guard3_shape;
            nst.guard3_offset = guard3_offset;
            for (;;) {
                int code = nat_fn(&nst, nat_ip);
                iterations = (long)nst.iters;
                if (code == 5) { /* int -> general variant transition:
                                   * state (cells, stack, logs, guards)
                                   * is intact; re-execute resume ip
                                   * with float checks + SSE. */
                    if (!nst.int_mode) {
                        code = 2; /* cannot happen; deopt safely */
                    } else {
                        if (e->native_state == 0)
                            e->native_state =
                                mb_osr_native_compile(e, 0) ? 1 : 2;
                        if (e->native_state == 1) {
                            nst.int_mode = 0;
                            nat_fn = (int (*)(MBOSRNativeState *, int))
                                         e->native_code;
                            nat_ip = nst.resume;
                            if (mb_osr_trace())
                                fprintf(stderr,
                                        "[osr] native int->general "
                                        "head=%d ip=%d\n",
                                        e->head, nat_ip);
                            continue;
                        }
                        code = 2; /* general unavailable: deopt */
                    }
                }
                if (code == 4) { /* checkpoint: advance transaction */
                    ck_resume = e->bc_off[nst.resume];
                    nst.log_n = 0;
                    nst.dirty_changed = 0;
                    for (i = 0; i < e->n_cells; i++) {
                        nst.save[i] = nst.vals[i];
                        nst.fsave[i] = nst.cell_float[i]
                                           ? nst.fvals[i]
                                           : (double)nst.vals[i];
                        nst.save_float[i] = nst.cell_float[i];
                        nst.save_undef[i] = nst.cell_undef[i];
                        nst.logged[i] = 0;
                        nst.dirty_head[i] = nst.dirty[i];
                    }
                    nat_ip = nst.resume;
                    continue;
                }
                if (code == 3) { /* poll chunk */
                    ctx->interrupt_counter -= 8192;
                    if (!ctx->rt->interrupt_handler) {
                        if (ctx->interrupt_counter <= 0)
                            ctx->interrupt_counter = 10000;
                        nat_ip = nst.resume;
                        continue;
                    }
                    if (ctx->interrupt_counter > 0) {
                        nat_ip = nst.resume;
                        continue;
                    }
                    /* expired with handler: rollback + poll + deopt */
                    mb_osr_log_restore(nst.log_slot, nst.log_old,
                                       nst.log_size, (int)nst.log_n,
                                       nst.log_old_f, nst.log_old_val);
                    for (i = 0; i < e->n_cells; i++) {
                        if (nst.logged[i]) {
                            cells[i].v = nst.save[i];
                            cells[i].fv = nst.save_float[i]
                                              ? nst.fsave[i]
                                              : (double)nst.save[i];
                            cells[i].is_float = nst.save_float[i];
                            cells[i].is_undef = nst.save_undef[i];
                        } else {
                            cells[i].v = nst.vals[i];
                            cells[i].fv = nst.cell_float[i]
                                              ? nst.fvals[i]
                                              : (double)nst.vals[i];
                            cells[i].is_float = nst.cell_float[i];
                            cells[i].is_undef = nst.cell_undef[i];
                        }
                        cells[i].dirty = nst.dirty_head[i];
                    }
                    if (!mb_osr_commit(ctx, e, cells))
                        return 2;
                    if (mbjs_poll_interrupts(ctx))
                        return 2;
                    *resume_off = ck_resume;
                    return 1;
                }
                /* sync back for exit / fallthrough / deopt */
                for (i = 0; i < e->n_cells; i++) {
                    cells[i].v = nst.vals[i];
                    cells[i].fv = nst.cell_float[i]
                                      ? nst.fvals[i]
                                      : (double)nst.vals[i];
                    cells[i].is_float = nst.cell_float[i];
                    cells[i].is_undef = nst.cell_undef[i];
                    cells[i].dirty = nst.dirty[i];
                    save[i] = nst.save[i];
                    savef[i] = nst.save_float[i]
                                   ? nst.fsave[i]
                                   : (double)nst.save[i];
                    save_float[i] = nst.save_float[i];
                    save_undef[i] = nst.save_undef[i];
                    logged[i] = nst.logged[i];
                    dirty_at_head[i] = nst.dirty_head[i];
                }
                if (code == 2) {
                    mb_osr_log_restore(nst.log_slot, nst.log_old,
                                       nst.log_size, (int)nst.log_n,
                                       nst.log_old_f, nst.log_old_val);
                    goto deopt;
                }
                if (!mb_osr_commit(ctx, e, cells))
                    return 2;
                if (mb_osr_trace())
                    fprintf(stderr,
                            "[osr] native exit head=%d code=%d iters=%ld\n",
                            e->head, code, iterations);
                *resume_off = code == 1 ? nst.resume : e->end;
                return 1;
            }
        }
        }
    }
#endif
ir_tier:;
#define OSR_LOG_CELL(cid)                                              \
        do {                                                           \
            if (!logged[cid]) {                                        \
                logged[cid] = 1;                                       \
                save[cid] = cells[cid].v;                              \
                savef[cid] = cells[cid].fv;                            \
                save_float[cid] = cells[cid].is_float;                 \
                save_undef[cid] = cells[cid].is_undef;                 \
            }                                                          \
        } while (0)
#define OSR_WRITE_CELL(cid_, val_)                                     \
        do {                                                           \
            int cid = (cid_);                                          \
            OSR_LOG_CELL(cid);                                         \
            cells[cid].v = (val_);                                     \
            cells[cid].fv = (double)cells[cid].v;                      \
            cells[cid].is_float = 0;                                   \
            cells[cid].is_undef = 0;                                   \
            cells[cid].dirty = 1;                                      \
        } while (0)
#define OSR_WRITE_CELL_F(cid_, fval_)                                  \
        do {                                                           \
            int cid = (cid_);                                          \
            double fv_ = (fval_);                                      \
            OSR_LOG_CELL(cid);                                         \
            cells[cid].fv = fv_;                                       \
            cells[cid].is_undef = 0;                                   \
            if (mb_osr_is_int_double(fv_)) {                           \
                cells[cid].v = (int64_t)fv_;                           \
                cells[cid].is_float = 0;                               \
            } else {                                                   \
                cells[cid].v = 0;                                      \
                cells[cid].is_float = 1;                               \
            }                                                          \
            cells[cid].dirty = 1;                                      \
        } while (0)
#define OSR_WRITE_CELL_NUM(cid_, val_, fval_, isf_)                    \
        do {                                                           \
            if (isf_) OSR_WRITE_CELL_F(cid_, fval_);                   \
            else OSR_WRITE_CELL(cid_, val_);                           \
        } while (0)

    for (;;) {
        MBOSRInstr *in = &e->ir[ip];
        if (sp == 0 && ip > 0 &&
            log_n >= MB_OSR_MAX_WRITE_LOG - 8) {
            /* Checkpoint: heap writes so far become committed state,
             * rollback target advances to this stack-empty point. */
            ck_resume = e->bc_off[ip];
            log_n = 0;
            memset(logged, 0, (size_t)e->n_cells);
            for (i = 0; i < e->n_cells; i++) {
                save[i] = cells[i].v;
                savef[i] = cells[i].fv;
                save_float[i] = cells[i].is_float;
                save_undef[i] = cells[i].is_undef;
                dirty_at_head[i] = cells[i].dirty;
            }
        }
        switch (in->op) {
        case MB_OSR_OP_NOP:
            ip++;
            break;
        case MB_OSR_OP_PUSH:
            st[sp] = in->imm;
            fst[sp] = (double)in->imm;
            fflag[sp] = 0;
            ref_cell[sp] = -1;
            sp++;
            ip++;
            break;
        case MB_OSR_OP_PUSH_UNDEF:
            st[sp] = 0;
            fst[sp] = 0;
            fflag[sp] = 0;
            ref_cell[sp] = -4; /* undefined dummy slot */
            objst[sp] = NULL;
            sp++;
            ip++;
            break;
        case MB_OSR_OP_PUSH_F: {
            double d;
            memcpy(&d, &in->imm, sizeof(d));
            st[sp] = 0;
            fst[sp] = d;
            fflag[sp] = 1;
            ref_cell[sp] = -1;
            sp++;
            ip++;
            break;
        }
        case MB_OSR_OP_GET:
            if (cells[in->a].is_obj)
                goto deopt;
            st[sp] = cells[in->a].v;
            fst[sp] = cells[in->a].fv;
            fflag[sp] = cells[in->a].is_float;
            ref_cell[sp] = -1;
            sp++;
            ip++;
            break;
        case MB_OSR_OP_PUT:
            if (cells[in->a].is_obj ||
                (ref_cell[sp - 1] != -1 && ref_cell[sp - 1] != -4))
                goto deopt;
            sp--;
            if (ref_cell[sp] == -4) {
                OSR_LOG_CELL(in->a);
                cells[in->a].v = 0;
                cells[in->a].fv = 0;
                cells[in->a].is_float = 0;
                cells[in->a].is_undef = 1;
                cells[in->a].dirty = 1;
            } else {
                OSR_WRITE_CELL_NUM(in->a, st[sp], fst[sp], fflag[sp]);
            }
            ip++;
            break;
        case MB_OSR_OP_SET:
            if (cells[in->a].is_obj || ref_cell[sp - 1] != -1)
                goto deopt;
            OSR_WRITE_CELL_NUM(in->a, st[sp - 1], fst[sp - 1],
                               fflag[sp - 1]);
            ip++;
            break;
        case MB_OSR_OP_INC_CELL:
        case MB_OSR_OP_DEC_CELL: {
            double delta = in->op == MB_OSR_OP_INC_CELL ? 1 : -1;
            int64_t v;
            if (cells[in->a].is_obj)
                goto deopt;
            if (cells[in->a].is_float) {
                OSR_WRITE_CELL_F(in->a, cells[in->a].fv + delta);
            } else {
                v = cells[in->a].v + (int64_t)delta;
                if (v > MB_OSR_SAFE_MAX || v < -MB_OSR_SAFE_MAX)
                    OSR_WRITE_CELL_F(in->a, cells[in->a].fv + delta);
                else
                    OSR_WRITE_CELL(in->a, v);
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_CELL: {
            int64_t r;
            if (cells[in->a].is_obj || ref_cell[sp - 1] != -1)
                goto deopt;
            sp--;
            if (cells[in->a].is_float || fflag[sp]) {
                OSR_WRITE_CELL_F(in->a, cells[in->a].fv + fst[sp]);
            } else if (__builtin_add_overflow(cells[in->a].v, st[sp], &r) ||
                       r > MB_OSR_SAFE_MAX || r < -MB_OSR_SAFE_MAX) {
                OSR_WRITE_CELL_F(in->a, cells[in->a].fv + fst[sp]);
            } else {
                OSR_WRITE_CELL(in->a, r);
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_CELL_CELL: {
            int64_t r;
            if (cells[in->a].is_obj || cells[in->b].is_obj)
                goto deopt;
            if (cells[in->a].is_float || cells[in->b].is_float ||
                __builtin_add_overflow(cells[in->a].v, cells[in->b].v, &r) ||
                r > MB_OSR_SAFE_MAX || r < -MB_OSR_SAFE_MAX) {
                double fr = cells[in->a].fv + cells[in->b].fv;
                OSR_WRITE_CELL_F(in->a, fr);
                if (in->c >= 0)
                    OSR_WRITE_CELL_F(in->c, fr);
            } else {
                OSR_WRITE_CELL(in->a, r);
                if (in->c >= 0)
                    OSR_WRITE_CELL(in->c, r);
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD: case MB_OSR_OP_SUB: case MB_OSR_OP_MUL:
        case MB_OSR_OP_DIV: {
            if (ref_cell[sp - 2] != -1 || ref_cell[sp - 1] != -1)
                goto deopt;
            if (fflag[sp - 2] || fflag[sp - 1] ||
                in->op == MB_OSR_OP_DIV) {
                double a = fst[sp - 2], b = fst[sp - 1], r;
                r = in->op == MB_OSR_OP_ADD ? a + b
                    : in->op == MB_OSR_OP_SUB ? a - b
                    : in->op == MB_OSR_OP_MUL ? a * b : a / b;
                fst[sp - 2] = r;
                if (mb_osr_is_int_double(r)) {
                    st[sp - 2] = (int64_t)r;
                    fflag[sp - 2] = 0;
                } else {
                    st[sp - 2] = 0;
                    fflag[sp - 2] = 1;
                }
            } else {
                int64_t a = st[sp - 2], b = st[sp - 1], r;
                int ovf = in->op == MB_OSR_OP_ADD
                              ? __builtin_add_overflow(a, b, &r)
                          : in->op == MB_OSR_OP_SUB
                              ? __builtin_sub_overflow(a, b, &r)
                              : __builtin_mul_overflow(a, b, &r);
                if (ovf || r > MB_OSR_SAFE_MAX || r < -MB_OSR_SAFE_MAX ||
                    (in->op == MB_OSR_OP_MUL && r == 0 &&
                     ((a == 0 && b < 0) || (b == 0 && a < 0)))) {
                    double fr = in->op == MB_OSR_OP_ADD
                                    ? fst[sp - 2] + fst[sp - 1]
                                : in->op == MB_OSR_OP_SUB
                                    ? fst[sp - 2] - fst[sp - 1]
                                    : fst[sp - 2] * fst[sp - 1];
                    fst[sp - 2] = fr;
                    st[sp - 2] = 0;
                    fflag[sp - 2] = 1;
                } else {
                    st[sp - 2] = r;
                    fst[sp - 2] = (double)r;
                    fflag[sp - 2] = 0;
                }
            }
            sp--;
            ip++;
            break;
        }
        case MB_OSR_OP_MOD: {
            if (ref_cell[sp - 2] != -1 || ref_cell[sp - 1] != -1)
                goto deopt;
            if (fflag[sp - 2] || fflag[sp - 1]) {
                double r = fmod(fst[sp - 2], fst[sp - 1]);
                fst[sp - 2] = r;
                if (mb_osr_is_int_double(r)) {
                    st[sp - 2] = (int64_t)r;
                    fflag[sp - 2] = 0;
                } else {
                    st[sp - 2] = 0;
                    fflag[sp - 2] = 1;
                }
            } else {
                int64_t a = st[sp - 2], b = st[sp - 1], r;
                if (b == 0) {
                    fst[sp - 2] = NAN;
                    st[sp - 2] = 0;
                    fflag[sp - 2] = 1;
                } else {
                    r = a % b;
                    if (r == 0 && a < 0) {
                        fst[sp - 2] = -0.0;
                        st[sp - 2] = 0;
                        fflag[sp - 2] = 1;
                    } else {
                        st[sp - 2] = r;
                        fst[sp - 2] = (double)r;
                        fflag[sp - 2] = 0;
                    }
                }
            }
            sp--;
            ip++;
            break;
        }
        case MB_OSR_OP_NEG:
            if (ref_cell[sp - 1] != -1)
                goto deopt;
            if (fflag[sp - 1] || st[sp - 1] == 0) {
                fst[sp - 1] = -fst[sp - 1];
                st[sp - 1] = 0;
                fflag[sp - 1] = 1;
            } else {
                st[sp - 1] = -st[sp - 1];
                fst[sp - 1] = (double)st[sp - 1];
            }
            ip++;
            break;
        case MB_OSR_OP_INC:
        case MB_OSR_OP_DEC: {
            double delta = in->op == MB_OSR_OP_INC ? 1 : -1;
            if (ref_cell[sp - 1] != -1)
                goto deopt;
            if (fflag[sp - 1]) {
                fst[sp - 1] += delta;
                if (mb_osr_is_int_double(fst[sp - 1])) {
                    st[sp - 1] = (int64_t)fst[sp - 1];
                    fflag[sp - 1] = 0;
                }
            } else {
                int64_t v = st[sp - 1] + (int64_t)delta;
                if (v > MB_OSR_SAFE_MAX || v < -MB_OSR_SAFE_MAX) {
                    fst[sp - 1] += delta;
                    st[sp - 1] = 0;
                    fflag[sp - 1] = 1;
                } else {
                    st[sp - 1] = v;
                    fst[sp - 1] = (double)v;
                }
            }
            ip++;
            break;
        }
        case MB_OSR_OP_AND: case MB_OSR_OP_OR: case MB_OSR_OP_XOR:
        case MB_OSR_OP_SHL: case MB_OSR_OP_SAR: case MB_OSR_OP_SHR: {
            int32_t a, b;
            uint32_t sh;
            int64_t r;
            if (ref_cell[sp - 2] != -1 || ref_cell[sp - 1] != -1)
                goto deopt;
            a = fflag[sp - 2] ? mb_osr_to_int32(fst[sp - 2])
                              : (int32_t)(uint32_t)st[sp - 2];
            b = fflag[sp - 1] ? mb_osr_to_int32(fst[sp - 1])
                              : (int32_t)(uint32_t)st[sp - 1];
            sh = (uint32_t)b & 31;
            switch (in->op) {
            case MB_OSR_OP_AND: r = a & b; break;
            case MB_OSR_OP_OR:  r = a | b; break;
            case MB_OSR_OP_XOR: r = a ^ b; break;
            case MB_OSR_OP_SHL: r = (int32_t)((uint32_t)a << sh); break;
            case MB_OSR_OP_SAR: r = a >> sh; break;
            default:            r = (int64_t)((uint32_t)a >> sh); break;
            }
            st[sp - 2] = r;
            fst[sp - 2] = (double)r;
            fflag[sp - 2] = 0;
            sp--;
            ip++;
            break;
        }
        case MB_OSR_OP_NOT:
            if (ref_cell[sp - 1] != -1)
                goto deopt;
            st[sp - 1] = ~(fflag[sp - 1]
                                ? mb_osr_to_int32(fst[sp - 1])
                                : (int32_t)(uint32_t)st[sp - 1]);
            fst[sp - 1] = (double)st[sp - 1];
            fflag[sp - 1] = 0;
            ip++;
            break;
        case MB_OSR_OP_LNOT:
            if (ref_cell[sp - 1] != -1)
                goto deopt;
            st[sp - 1] = fflag[sp - 1]
                             ? (fst[sp - 1] == 0 || !(fst[sp - 1] == fst[sp - 1]))
                             : st[sp - 1] == 0;
            fst[sp - 1] = (double)st[sp - 1];
            fflag[sp - 1] = 0;
            ip++;
            break;
        case MB_OSR_OP_CMP:
            if (ref_cell[sp - 2] != -1 || ref_cell[sp - 1] != -1)
                goto deopt;
            st[sp - 2] = (fflag[sp - 2] || fflag[sp - 1])
                             ? mb_osr_cmp_f(in->a, fst[sp - 2], fst[sp - 1])
                             : mb_osr_cmp(in->a, st[sp - 2], st[sp - 1]);
            fst[sp - 2] = (double)st[sp - 2];
            fflag[sp - 2] = 0;
            sp--;
            ip++;
            break;
        case MB_OSR_OP_DROP:
            sp--;
            ip++;
            break;
        case MB_OSR_OP_DUP:
            st[sp] = st[sp - 1];
            fst[sp] = fst[sp - 1];
            fflag[sp] = fflag[sp - 1];
            objst[sp] = objst[sp - 1];
            ref_cell[sp] = ref_cell[sp - 1];
            sp++;
            ip++;
            break;
        case MB_OSR_OP_ARRAY_FIELD: {
            int64_t out; double fout; int isf;
            if (cells[in->b].is_obj || cells[in->b].is_float ||
                !mb_osr_array_field_read_num(ctx, cells, in->a,
                                             cells[in->b].v + in->imm,
                                             in->atom, &guard_shape[ip],
                                             &guard_offset[ip], &out,
                                             &fout, &isf))
                goto deopt;
            st[sp] = out; fst[sp] = fout; fflag[sp] = (uint8_t)isf;
            ref_cell[sp] = -1; sp++; ip++;
            break;
        }
        case MB_OSR_OP_LOC_FIELD: {
            int64_t out; double fout; int isf;
            if (!cells[in->a].is_obj || !cells[in->a].obj ||
                !mb_osr_field_read_num(ctx, cells[in->a].obj, in->atom,
                                       &guard_shape[ip],
                                       &guard_offset[ip], &out, &fout,
                                       &isf))
                goto deopt;
            st[sp] = out; fst[sp] = fout; fflag[sp] = (uint8_t)isf;
            ref_cell[sp] = -1; sp++; ip++;
            break;
        }
        case MB_OSR_OP_GET_OBJ:
            if (!cells[in->a].is_obj || !cells[in->a].obj)
                goto deopt;
            objst[sp] = cells[in->a].obj;
            ref_cell[sp] = -3;
            st[sp] = 0;
            sp++;
            ip++;
            break;
        case MB_OSR_OP_ARRAY_ELEM: {
            MBJSObject *base = cells[in->a].obj;
            int64_t idx = cells[in->b].v + in->imm;
            MBJSValue elem;
            if (!cells[in->a].is_obj || cells[in->b].is_obj || !base ||
                base->class_id != MBJS_CLASS_ARRAY || idx < 0 ||
                idx >= (int64_t)base->u.array.count)
                goto deopt;
            elem = base->u.array.u.values[idx];
            if (MBJS_VALUE_GET_TAG(elem) != MBJS_TAG_OBJECT)
                goto deopt;
            objst[sp] = MBJS_VALUE_GET_OBJ(elem);
            ref_cell[sp] = -3;
            st[sp] = 0;
            sp++;
            ip++;
            break;
        }
        case MB_OSR_OP_ARRAY_ELEM_INT: {
            int64_t out; double fout; int isf;
            if (!cells[in->a].is_obj || cells[in->b].is_obj ||
                cells[in->b].is_float ||
                !mb_osr_elem_read_num(cells[in->a].obj,
                                      cells[in->b].v + in->imm, &out,
                                      &fout, &isf))
                goto deopt;
            st[sp] = out; fst[sp] = fout; fflag[sp] = (uint8_t)isf;
            ref_cell[sp] = -1; sp++; ip++;
            break;
        }
        case MB_OSR_OP_ADD_MIX2_CELL: {
            int64_t x, y, r; double fx, fy; int isfx, isfy;
            if (cells[in->c].is_obj ||
                !mb_osr_mix_read_num(ctx, cells, in->rk1, in->a,
                                     cells[in->b].v,
                                     cells[in->b].is_obj ||
                                         cells[in->b].is_float,
                                     in->imm, in->atom,
                                     &guard_shape[ip],
                                     &guard_offset[ip], &x, &fx,
                                     &isfx) ||
                !mb_osr_mix_read_num(ctx, cells, in->rk2, in->a2,
                                     cells[in->b2].v,
                                     cells[in->b2].is_obj ||
                                         cells[in->b2].is_float,
                                     in->imm2, in->atom2,
                                     &guard2_shape[ip],
                                     &guard2_offset[ip], &y, &fy,
                                     &isfy))
                goto deopt;
            {
                double fr;
                if (mb_osr_acc_apply2(in, e->scale_const[ip],
                                      cells[in->c].v,
                                      cells[in->c].fv,
                                      cells[in->c].is_float,
                                      x, fx, isfx, y, fy, isfy,
                                      &r, &fr)) {
                    OSR_WRITE_CELL_F(in->c, fr);
                    if (in->t >= 0) OSR_WRITE_CELL_F(in->t, fr);
                } else {
                    OSR_WRITE_CELL(in->c, r);
                    if (in->t >= 0) OSR_WRITE_CELL(in->t, r);
                }
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_MIX3_CELL: {
            MBOSRMix3 *side = &e->mix3[ip];
            int64_t x, y, z, r; double fx, fy, fz;
            int isfx, isfy, isfz;
            if (cells[in->c].is_obj ||
                !mb_osr_mix_read_num(ctx, cells, in->rk1, in->a,
                                     cells[in->b].v,
                                     cells[in->b].is_obj ||
                                         cells[in->b].is_float,
                                     in->imm, in->atom,
                                     &guard_shape[ip],
                                     &guard_offset[ip], &x, &fx,
                                     &isfx) ||
                !mb_osr_mix_read_num(ctx, cells, in->rk2, in->a2,
                                     cells[in->b2].v,
                                     cells[in->b2].is_obj ||
                                         cells[in->b2].is_float,
                                     in->imm2, in->atom2,
                                     &guard2_shape[ip],
                                     &guard2_offset[ip], &y, &fy,
                                     &isfy) ||
                !mb_osr_mix_read_num(ctx, cells, side->rk3,
                                     side->a3, cells[side->b3].v,
                                     cells[side->b3].is_obj ||
                                         cells[side->b3].is_float,
                                     side->imm3, side->atom3,
                                     &guard3_shape[ip],
                                     &guard3_offset[ip], &z, &fz,
                                     &isfz))
                goto deopt;
            {
                double fr;
                if (mb_osr_acc_apply3(in, side, e->scale_const[ip],
                                      cells[in->c].v,
                                      cells[in->c].fv,
                                      cells[in->c].is_float,
                                      x, fx, isfx, y, fy, isfy,
                                      z, fz, isfz, &r, &fr)) {
                    OSR_WRITE_CELL_F(in->c, fr);
                    if (in->t >= 0) OSR_WRITE_CELL_F(in->t, fr);
                } else {
                    OSR_WRITE_CELL(in->c, r);
                    if (in->t >= 0) OSR_WRITE_CELL(in->t, r);
                }
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_ELEM2_CELL: {
            int64_t x, y, r; double fx, fy; int isfx, isfy;
            if (cells[in->c].is_obj || !cells[in->a].is_obj ||
                !cells[in->a2].is_obj || cells[in->b].is_obj ||
                cells[in->b2].is_obj || cells[in->b].is_float ||
                cells[in->b2].is_float ||
                !mb_osr_elem_read_num(cells[in->a].obj,
                                      cells[in->b].v + in->imm, &x,
                                      &fx, &isfx) ||
                !mb_osr_elem_read_num(cells[in->a2].obj,
                                      cells[in->b2].v + in->imm2, &y,
                                      &fy, &isfy))
                goto deopt;
            {
                double fr;
                if (mb_osr_acc_apply2(in, e->scale_const[ip],
                                      cells[in->c].v,
                                      cells[in->c].fv,
                                      cells[in->c].is_float,
                                      x, fx, isfx, y, fy, isfy,
                                      &r, &fr)) {
                    OSR_WRITE_CELL_F(in->c, fr);
                    if (in->t >= 0) OSR_WRITE_CELL_F(in->t, fr);
                } else {
                    OSR_WRITE_CELL(in->c, r);
                    if (in->t >= 0) OSR_WRITE_CELL(in->t, r);
                }
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_ELEM_CELL: {
            int64_t out, r; double fout; int isf;
            if (cells[in->c].is_obj || !cells[in->a].is_obj ||
                cells[in->b].is_obj || cells[in->b].is_float ||
                !mb_osr_elem_read_num(cells[in->a].obj,
                                      cells[in->b].v + in->imm, &out,
                                      &fout, &isf))
                goto deopt;
            {
                double fr;
                if (mb_osr_acc_apply(in, cells[in->c].v,
                                     cells[in->c].fv,
                                     cells[in->c].is_float, out, fout,
                                     isf, &r, &fr)) {
                    OSR_WRITE_CELL_F(in->c, fr);
                    if (in->t >= 0) OSR_WRITE_CELL_F(in->t, fr);
                } else {
                    OSR_WRITE_CELL(in->c, r);
                    if (in->t >= 0) OSR_WRITE_CELL(in->t, r);
                }
            }
            ip++;
            break;
        }
        case MB_OSR_OP_PUSH_ELEM_REF:
            if (!cells[in->a].is_obj || !cells[in->a].obj ||
                cells[in->b].is_obj)
                goto deopt;
            objst[sp] = cells[in->a].obj;
            ref_cell[sp] = -3;
            st[sp] = 0;
            sp++;
            st[sp] = cells[in->b].v + in->imm;
            ref_cell[sp] = -1;
            sp++;
            ip++;
            break;
        case MB_OSR_OP_ELEM_READ: {
            int64_t out; double fout; int isf;
            if (ref_cell[sp - 2] != -3 || ref_cell[sp - 1] != -1 ||
                fflag[sp - 1] ||
                !mb_osr_elem_read_num(objst[sp - 2], st[sp - 1], &out,
                                      &fout, &isf))
                goto deopt;
            st[sp - 2] = out; fst[sp - 2] = fout;
            fflag[sp - 2] = (uint8_t)isf;
            ref_cell[sp - 2] = -1;
            sp--; ip++;
            break;
        }
        case MB_OSR_OP_ELEM_WRITE:
            if (ref_cell[sp - 3] != -3 || ref_cell[sp - 2] != -1 ||
                ref_cell[sp - 1] != -1 || fflag[sp - 2] ||
                !mb_osr_elem_write_num(objst[sp - 3], st[sp - 2],
                                       st[sp - 1], fst[sp - 1],
                                       fflag[sp - 1], log_slot, log_old,
                                       log_size, &log_n, log_old_f,
                                       log_old_val))
                goto deopt;
            ref_cell[sp - 3] = -1;
            sp -= 3; ip++;
            break;
        case MB_OSR_OP_ELEM_ADD_IMM: {
            int64_t out; double fout; int isf;
            if (!cells[in->a].is_obj || cells[in->b].is_obj ||
                cells[in->b].is_float ||
                !mb_osr_elem_read_num(cells[in->a].obj,
                                      cells[in->b].v + in->imm2, &out,
                                      &fout, &isf) ||
                !mb_osr_elem_write_num(cells[in->a].obj,
                                       cells[in->b].v + in->imm2,
                                       out + in->imm,
                                       fout + (double)in->imm, isf,
                                       log_slot, log_old, log_size,
                                       &log_n, log_old_f, log_old_val))
                goto deopt;
            ip++;
            break;
        }
        case MB_OSR_OP_ELEM_OP_READ: {
            int64_t out, y, r; double fout, fy, fr;
            int isf, isfy, isfr;
            if (!cells[in->a].is_obj || cells[in->b].is_obj ||
                cells[in->b].is_float ||
                !mb_osr_elem_read_num(cells[in->a].obj,
                                      cells[in->b].v + in->imm2,
                                      &out, &fout, &isf) ||
                !mb_osr_mix_read_num(ctx, cells, in->rk2, in->a2,
                                     cells[in->b2].v,
                                     cells[in->b2].is_obj ||
                                         cells[in->b2].is_float,
                                     in->imm, in->atom2,
                                     &guard_shape[ip],
                                     &guard_offset[ip], &y, &fy,
                                     &isfy))
                goto deopt;
            isfr = mb_osr_elem_op_apply(in, e->scale_const[ip][0],
                                        out, fout, isf, y, fy,
                                        isfy, &r, &fr);
            if (!mb_osr_elem_write_num(cells[in->a].obj,
                                       cells[in->b].v + in->imm2,
                                       r, fr, isfr,
                                       log_slot, log_old, log_size,
                                       &log_n, log_old_f,
                                       log_old_val))
                goto deopt;
            ip++;
            break;
        }
        case MB_OSR_OP_FIELD2_READ: {
            int64_t out; double fout; int isf;
            if (ref_cell[sp - 1] != -3 || !objst[sp - 1] ||
                !mb_osr_field_read_num(ctx, objst[sp - 1], in->atom,
                                       &guard_shape[ip],
                                       &guard_offset[ip], &out, &fout,
                                       &isf))
                goto deopt;
            st[sp] = out; fst[sp] = fout; fflag[sp] = (uint8_t)isf;
            ref_cell[sp] = -1; sp++; ip++;
            break;
        }
        case MB_OSR_OP_FIELD_READ: {
            int64_t out; double fout; int isf;
            if (ref_cell[sp - 1] != -3 || !objst[sp - 1] ||
                !mb_osr_field_read_num(ctx, objst[sp - 1], in->atom,
                                       &guard_shape[ip],
                                       &guard_offset[ip], &out, &fout,
                                       &isf))
                goto deopt;
            st[sp - 1] = out; fst[sp - 1] = fout;
            fflag[sp - 1] = (uint8_t)isf;
            ref_cell[sp - 1] = -1; ip++;
            break;
        }
        case MB_OSR_OP_FIELD_WRITE:
            if (ref_cell[sp - 2] != -3 || ref_cell[sp - 1] != -1 ||
                !objst[sp - 2] ||
                !mb_osr_field_write_num(ctx, objst[sp - 2], in->atom,
                                        &guard_shape[ip],
                                        &guard_offset[ip], st[sp - 1],
                                        fst[sp - 1], fflag[sp - 1],
                                        log_slot, log_old, log_size,
                                        &log_n, log_old_f, log_old_val))
                goto deopt;
            ref_cell[sp - 2] = -1;
            ref_cell[sp - 1] = -1;
            sp -= 2; ip++;
            break;
        case MB_OSR_OP_PUSH_REF:
            st[sp] = 0;
            ref_cell[sp] = (int8_t)in->a;
            sp++;
            st[sp] = 0;
            ref_cell[sp] = -2;
            sp++;
            ip++;
            break;
        case MB_OSR_OP_GET_REF:
            if (ref_cell[sp - 2] < 0 || cells[ref_cell[sp - 2]].is_obj)
                goto deopt;
            st[sp] = cells[ref_cell[sp - 2]].v;
            fst[sp] = cells[ref_cell[sp - 2]].fv;
            fflag[sp] = cells[ref_cell[sp - 2]].is_float;
            ref_cell[sp] = -1;
            sp++;
            ip++;
            break;
        case MB_OSR_OP_PUT_REF:
            if (ref_cell[sp - 3] < 0 || cells[ref_cell[sp - 3]].is_obj ||
                ref_cell[sp - 1] != -1)
                goto deopt;
            OSR_WRITE_CELL_NUM(ref_cell[sp - 3], st[sp - 1],
                               fst[sp - 1], fflag[sp - 1]);
            ref_cell[sp - 3] = -1;
            ref_cell[sp - 2] = -1;
            sp -= 3;
            ip++;
            break;
        case MB_OSR_OP_POST_INC:
        case MB_OSR_OP_POST_DEC: {
            double delta = in->op == MB_OSR_OP_POST_INC ? 1 : -1;
            if (ref_cell[sp - 1] != -1)
                goto deopt;
            if (fflag[sp - 1]) {
                fst[sp] = fst[sp - 1] + delta;
                if (mb_osr_is_int_double(fst[sp])) {
                    st[sp] = (int64_t)fst[sp];
                    fflag[sp] = 0;
                } else {
                    st[sp] = 0;
                    fflag[sp] = 1;
                }
            } else {
                int64_t v = st[sp - 1] + (int64_t)delta;
                if (v > MB_OSR_SAFE_MAX || v < -MB_OSR_SAFE_MAX) {
                    fst[sp] = fst[sp - 1] + delta;
                    st[sp] = 0;
                    fflag[sp] = 1;
                } else {
                    st[sp] = v;
                    fst[sp] = (double)v;
                    fflag[sp] = 0;
                }
            }
            ref_cell[sp] = -1;
            sp++;
            ip++;
            break;
        }
        case MB_OSR_OP_PERM: {
            /* Stack permutes move int and ref slots together. Patterns
             * are the interpreter's: insertN rotates the top to the
             * bottom of the window and dups it on top, permN moves the
             * second-from-top element down, rot/nip/dupN as named. */
            int64_t tv[6];
            double tf[6];
            uint8_t tfl[6];
            int8_t tr[6];
            MBJSObject *to[6];
            int base, cnt, k;
            switch (in->a) {
            case OP_insert2: base = sp - 2; cnt = 3;
                tv[0]=st[base+1]; tv[1]=st[base]; tv[2]=st[base+1];
                tr[0]=ref_cell[base+1]; tr[1]=ref_cell[base]; tr[2]=ref_cell[base+1];
                break;
            case OP_insert3: base = sp - 3; cnt = 4;
                tv[0]=st[base+2]; tv[1]=st[base]; tv[2]=st[base+1]; tv[3]=st[base+2];
                tr[0]=ref_cell[base+2]; tr[1]=ref_cell[base]; tr[2]=ref_cell[base+1]; tr[3]=ref_cell[base+2];
                break;
            case OP_insert4: base = sp - 4; cnt = 5;
                tv[0]=st[base+3]; tv[1]=st[base]; tv[2]=st[base+1]; tv[3]=st[base+2]; tv[4]=st[base+3];
                tr[0]=ref_cell[base+3]; tr[1]=ref_cell[base]; tr[2]=ref_cell[base+1]; tr[3]=ref_cell[base+2]; tr[4]=ref_cell[base+3];
                break;
            case OP_perm3: base = sp - 3; cnt = 3;
                tv[0]=st[base+1]; tv[1]=st[base]; tv[2]=st[base+2];
                tr[0]=ref_cell[base+1]; tr[1]=ref_cell[base]; tr[2]=ref_cell[base+2];
                break;
            case OP_perm4: base = sp - 4; cnt = 4;
                tv[0]=st[base+2]; tv[1]=st[base]; tv[2]=st[base+1]; tv[3]=st[base+3];
                tr[0]=ref_cell[base+2]; tr[1]=ref_cell[base]; tr[2]=ref_cell[base+1]; tr[3]=ref_cell[base+3];
                break;
            case OP_perm5: base = sp - 5; cnt = 5;
                tv[0]=st[base+3]; tv[1]=st[base]; tv[2]=st[base+1]; tv[3]=st[base+2]; tv[4]=st[base+4];
                tr[0]=ref_cell[base+3]; tr[1]=ref_cell[base]; tr[2]=ref_cell[base+1]; tr[3]=ref_cell[base+2]; tr[4]=ref_cell[base+4];
                break;
            case OP_swap: base = sp - 2; cnt = 2;
                tv[0]=st[base+1]; tv[1]=st[base];
                tr[0]=ref_cell[base+1]; tr[1]=ref_cell[base];
                break;
            case OP_swap2: base = sp - 4; cnt = 4;
                tv[0]=st[base+2]; tv[1]=st[base+3]; tv[2]=st[base]; tv[3]=st[base+1];
                tr[0]=ref_cell[base+2]; tr[1]=ref_cell[base+3]; tr[2]=ref_cell[base]; tr[3]=ref_cell[base+1];
                break;
            case OP_rot3l: base = sp - 3; cnt = 3;
                tv[0]=st[base+1]; tv[1]=st[base+2]; tv[2]=st[base];
                tr[0]=ref_cell[base+1]; tr[1]=ref_cell[base+2]; tr[2]=ref_cell[base];
                break;
            case OP_rot3r: base = sp - 3; cnt = 3;
                tv[0]=st[base+2]; tv[1]=st[base]; tv[2]=st[base+1];
                tr[0]=ref_cell[base+2]; tr[1]=ref_cell[base]; tr[2]=ref_cell[base+1];
                break;
            case OP_rot4l: base = sp - 4; cnt = 4;
                tv[0]=st[base+1]; tv[1]=st[base+2]; tv[2]=st[base+3]; tv[3]=st[base];
                tr[0]=ref_cell[base+1]; tr[1]=ref_cell[base+2]; tr[2]=ref_cell[base+3]; tr[3]=ref_cell[base];
                break;
            case OP_rot5l: base = sp - 5; cnt = 5;
                tv[0]=st[base+1]; tv[1]=st[base+2]; tv[2]=st[base+3]; tv[3]=st[base+4]; tv[4]=st[base];
                tr[0]=ref_cell[base+1]; tr[1]=ref_cell[base+2]; tr[2]=ref_cell[base+3]; tr[3]=ref_cell[base+4]; tr[4]=ref_cell[base];
                break;
            case OP_nip: base = sp - 2; cnt = 1;
                tv[0]=st[base+1]; tr[0]=ref_cell[base+1];
                break;
            case OP_nip1: base = sp - 3; cnt = 2;
                tv[0]=st[base+1]; tv[1]=st[base+2];
                tr[0]=ref_cell[base+1]; tr[1]=ref_cell[base+2];
                break;
            case OP_dup1: base = sp - 2; cnt = 3;
                tv[0]=st[base]; tv[1]=st[base]; tv[2]=st[base+1];
                tr[0]=ref_cell[base]; tr[1]=ref_cell[base]; tr[2]=ref_cell[base+1];
                break;
            case OP_dup2: base = sp - 2; cnt = 4;
                tv[0]=st[base]; tv[1]=st[base+1]; tv[2]=st[base]; tv[3]=st[base+1];
                tr[0]=ref_cell[base]; tr[1]=ref_cell[base+1]; tr[2]=ref_cell[base]; tr[3]=ref_cell[base+1];
                break;
            default: /* OP_dup3 */ base = sp - 3; cnt = 6;
                tv[0]=st[base]; tv[1]=st[base+1]; tv[2]=st[base+2];
                tv[3]=st[base]; tv[4]=st[base+1]; tv[5]=st[base+2];
                tr[0]=ref_cell[base]; tr[1]=ref_cell[base+1]; tr[2]=ref_cell[base+2];
                tr[3]=ref_cell[base]; tr[4]=ref_cell[base+1]; tr[5]=ref_cell[base+2];
                break;
            }
            /* objst follows the same permutation: rebuild from the
             * ref markers is ambiguous, so permute by re-deriving
             * indices from tv/tr construction is overkill; instead
             * snapshot objst window and apply identical index map
             * encoded in tr-independent form below. */
            {
                MBJSObject *win[6];
                int src[6];
                for (k = 0; k < 6; k++) {
                    win[k] = objst[base + k < sp ? base + k : base];
                    src[k] = k;
                }
                switch (in->a) {
                case OP_insert2: src[0]=1; src[1]=0; src[2]=1; break;
                case OP_insert3: src[0]=2; src[1]=0; src[2]=1; src[3]=2; break;
                case OP_insert4: src[0]=3; src[1]=0; src[2]=1; src[3]=2; src[4]=3; break;
                case OP_perm3: src[0]=1; src[1]=0; src[2]=2; break;
                case OP_perm4: src[0]=2; src[1]=0; src[2]=1; src[3]=3; break;
                case OP_perm5: src[0]=3; src[1]=0; src[2]=1; src[3]=2; src[4]=4; break;
                case OP_swap: src[0]=1; src[1]=0; break;
                case OP_swap2: src[0]=2; src[1]=3; src[2]=0; src[3]=1; break;
                case OP_rot3l: src[0]=1; src[1]=2; src[2]=0; break;
                case OP_rot3r: src[0]=2; src[1]=0; src[2]=1; break;
                case OP_rot4l: src[0]=1; src[1]=2; src[2]=3; src[3]=0; break;
                case OP_rot5l: src[0]=1; src[1]=2; src[2]=3; src[3]=4; src[4]=0; break;
                case OP_nip: src[0]=1; break;
                case OP_nip1: src[0]=1; src[1]=2; break;
                case OP_dup1: src[0]=0; src[1]=0; src[2]=1; break;
                case OP_dup2: src[0]=0; src[1]=1; src[2]=0; src[3]=1; break;
                default: src[0]=0; src[1]=1; src[2]=2; src[3]=0; src[4]=1; src[5]=2; break;
                }
                for (k = 0; k < cnt; k++) {
                    to[k] = win[src[k]];
                    tf[k] = fst[base + src[k]];
                    tfl[k] = fflag[base + src[k]];
                }
            }
            for (k = 0; k < cnt; k++) {
                st[base + k] = tv[k];
                fst[base + k] = tf[k];
                fflag[base + k] = tfl[k];
                ref_cell[base + k] = tr[k];
                objst[base + k] = to[k];
            }
            sp = base + cnt;
            ip++;
            break;
        }
        case MB_OSR_OP_SET_CELL_IMM:
            if (cells[in->a].is_obj)
                goto deopt;
            OSR_WRITE_CELL(in->a, in->imm);
            ip++;
            break;
        case MB_OSR_OP_COPY_CELL:
            if (cells[in->a].is_obj || cells[in->b].is_obj)
                goto deopt;
            OSR_WRITE_CELL_NUM(in->a, cells[in->b].v, cells[in->b].fv,
                               cells[in->b].is_float);
            ip++;
            break;
        case MB_OSR_OP_SUB_CELL_CELL: {
            int64_t r;
            if (cells[in->a].is_obj || cells[in->b].is_obj)
                goto deopt;
            if (cells[in->a].is_float || cells[in->b].is_float ||
                __builtin_sub_overflow(cells[in->a].v, cells[in->b].v, &r) ||
                r > MB_OSR_SAFE_MAX || r < -MB_OSR_SAFE_MAX)
                OSR_WRITE_CELL_F(in->a, cells[in->a].fv - cells[in->b].fv);
            else
                OSR_WRITE_CELL(in->a, r);
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_CELL_IMM: {
            int64_t r;
            if (cells[in->a].is_obj)
                goto deopt;
            if (cells[in->a].is_float ||
                __builtin_add_overflow(cells[in->a].v, in->imm, &r) ||
                r > MB_OSR_SAFE_MAX || r < -MB_OSR_SAFE_MAX) {
                double fr = cells[in->a].fv + (double)in->imm;
                OSR_WRITE_CELL_F(in->a, fr);
                if (in->c >= 0) OSR_WRITE_CELL_F(in->c, fr);
            } else {
                OSR_WRITE_CELL(in->a, r);
                if (in->c >= 0) OSR_WRITE_CELL(in->c, r);
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_FIELD2_CELL: {
            int64_t x, y, r; double fx, fy; int isfx, isfy;
            if (cells[in->c].is_obj || cells[in->b].is_obj ||
                cells[in->b2].is_obj || cells[in->b].is_float ||
                cells[in->b2].is_float ||
                !mb_osr_array_field_read_num(ctx, cells, in->a,
                                             cells[in->b].v + in->imm,
                                             in->atom, &guard_shape[ip],
                                             &guard_offset[ip], &x,
                                             &fx, &isfx) ||
                !mb_osr_array_field_read_num(ctx, cells, in->a2,
                                             cells[in->b2].v + in->imm2,
                                             in->atom2, &guard2_shape[ip],
                                             &guard2_offset[ip], &y,
                                             &fy, &isfy))
                goto deopt;
            {
                double fr;
                if (mb_osr_acc_apply2(in, e->scale_const[ip],
                                      cells[in->c].v,
                                      cells[in->c].fv,
                                      cells[in->c].is_float,
                                      x, fx, isfx, y, fy, isfy,
                                      &r, &fr)) {
                    OSR_WRITE_CELL_F(in->c, fr);
                    if (in->t >= 0) OSR_WRITE_CELL_F(in->t, fr);
                } else {
                    OSR_WRITE_CELL(in->c, r);
                    if (in->t >= 0) OSR_WRITE_CELL(in->t, r);
                }
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_FIELD_CELL: {
            int64_t x, r; double fx; int isfx;
            if (cells[in->c].is_obj || cells[in->b].is_obj ||
                cells[in->b].is_float ||
                !mb_osr_array_field_read_num(ctx, cells, in->a,
                                             cells[in->b].v + in->imm,
                                             in->atom, &guard_shape[ip],
                                             &guard_offset[ip], &x,
                                             &fx, &isfx))
                goto deopt;
            {
                double fr;
                if (mb_osr_acc_apply(in, cells[in->c].v,
                                     cells[in->c].fv,
                                     cells[in->c].is_float, x, fx,
                                     isfx, &r, &fr)) {
                    OSR_WRITE_CELL_F(in->c, fr);
                    if (in->t >= 0) OSR_WRITE_CELL_F(in->t, fr);
                } else {
                    OSR_WRITE_CELL(in->c, r);
                    if (in->t >= 0) OSR_WRITE_CELL(in->t, r);
                }
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_LOCFIELD_CELL: {
            int64_t x, r; double fx; int isfx;
            if (cells[in->c].is_obj || !cells[in->a].is_obj ||
                !cells[in->a].obj ||
                !mb_osr_field_read_num(ctx, cells[in->a].obj, in->atom,
                                       &guard_shape[ip],
                                       &guard_offset[ip], &x, &fx,
                                       &isfx))
                goto deopt;
            {
                double fr;
                if (mb_osr_acc_apply(in, cells[in->c].v,
                                     cells[in->c].fv,
                                     cells[in->c].is_float, x, fx,
                                     isfx, &r, &fr)) {
                    OSR_WRITE_CELL_F(in->c, fr);
                    if (in->t >= 0) OSR_WRITE_CELL_F(in->t, fr);
                } else {
                    OSR_WRITE_CELL(in->c, r);
                    if (in->t >= 0) OSR_WRITE_CELL(in->t, r);
                }
            }
            ip++;
            break;
        }
        case MB_OSR_OP_ADD_LOCFIELD2_CELL: {
            int64_t x, y, r; double fx, fy; int isfx, isfy;
            if (cells[in->c].is_obj || !cells[in->a].is_obj ||
                !cells[in->a].obj || !cells[in->a2].is_obj ||
                !cells[in->a2].obj ||
                !mb_osr_field_read_num(ctx, cells[in->a].obj, in->atom,
                                       &guard_shape[ip],
                                       &guard_offset[ip], &x, &fx,
                                       &isfx) ||
                !mb_osr_field_read_num(ctx, cells[in->a2].obj, in->atom2,
                                       &guard2_shape[ip],
                                       &guard2_offset[ip], &y, &fy,
                                       &isfy))
                goto deopt;
            {
                double fr;
                if (mb_osr_acc_apply2(in, e->scale_const[ip],
                                      cells[in->c].v,
                                      cells[in->c].fv,
                                      cells[in->c].is_float,
                                      x, fx, isfx, y, fy, isfy,
                                      &r, &fr)) {
                    OSR_WRITE_CELL_F(in->c, fr);
                    if (in->t >= 0) OSR_WRITE_CELL_F(in->t, fr);
                } else {
                    OSR_WRITE_CELL(in->c, r);
                    if (in->t >= 0) OSR_WRITE_CELL(in->t, r);
                }
            }
            ip++;
            break;
        }
        case MB_OSR_OP_CMP_CELL_FIELD_IF_FALSE: {
            int64_t out; double fout; int isf;
            int take;
            if (cells[in->a].is_obj || !cells[in->b].is_obj ||
                !cells[in->b].obj ||
                !mb_osr_field_read_num(ctx, cells[in->b].obj, in->atom,
                                       &guard_shape[ip],
                                       &guard_offset[ip], &out, &fout,
                                       &isf))
                goto deopt;
            take = !((cells[in->a].is_float || isf)
                         ? mb_osr_cmp_f(in->c, cells[in->a].fv, fout)
                         : mb_osr_cmp(in->c, cells[in->a].v, out));
            if (!take) {
                ip++;
                if (ip >= e->n_ir)
                    goto exit_fallthrough;
                break;
            }
            if (in->target < 0) {
                if (!mb_osr_commit(ctx, e, cells))
                    return 2;
                if (mb_osr_trace())
                    fprintf(stderr, "[osr] exit head=%d resume=%d iters=%ld\n",
                            e->head, in->target_exit, iterations);
                *resume_off = in->target_exit;
                return 1;
            }
            if (in->target <= ip) {
                /* Same backedge accounting as GOTO: a bottom-tested
                 * loop can backedge through this fused compare. */
                iterations++;
                if (in->target == 0) {
                    memset(logged, 0, (size_t)e->n_cells);
                    log_n = 0; /* heap writes now committed at head */
                    for (i = 0; i < e->n_cells; i++)
                        dirty_at_head[i] = cells[i].dirty;
                }
                if ((iterations & 8191) == 0) {
                    ctx->interrupt_counter -= 8192;
                    if (!ctx->rt->interrupt_handler) {
                        if (ctx->interrupt_counter <= 0)
                            ctx->interrupt_counter = 10000;
                    } else if (ctx->interrupt_counter <= 0) {
                        goto deopt;
                    }
                }
            }
            ip = in->target;
            break;
        }
        case MB_OSR_OP_GOTO:
        case MB_OSR_OP_IF_FALSE:
        case MB_OSR_OP_IF_TRUE:
        case MB_OSR_OP_CMP_IF_FALSE: {
            int take;
            if (in->op == MB_OSR_OP_GOTO) {
                take = 1;
            } else if (in->op == MB_OSR_OP_CMP_IF_FALSE) {
                if (ref_cell[sp - 2] != -1 || ref_cell[sp - 1] != -1)
                    goto deopt;
                take = !((fflag[sp - 2] || fflag[sp - 1])
                             ? mb_osr_cmp_f(in->a, fst[sp - 2],
                                            fst[sp - 1])
                             : mb_osr_cmp(in->a, st[sp - 2], st[sp - 1]));
                sp -= 2;
            } else {
                int truthy;
                sp--;
                if (ref_cell[sp] != -1)
                    goto deopt;
                truthy = fflag[sp]
                             ? (fst[sp] != 0 && fst[sp] == fst[sp])
                             : st[sp] != 0;
                take = in->op == MB_OSR_OP_IF_FALSE ? !truthy : truthy;
            }
            if (!take) {
                ip++;
                if (ip >= e->n_ir)
                    goto exit_fallthrough;
                break;
            }
            if (in->target < 0) {
                /* branch out of the slice: loop exit */
                if (!mb_osr_commit(ctx, e, cells))
                    return 2;
                if (mb_osr_trace())
                    fprintf(stderr, "[osr] exit head=%d resume=%d iters=%ld\n",
                            e->head, in->target_exit, iterations);
                *resume_off = in->target_exit;
                return 1;
            }
            if (in->target <= ip) {
                iterations++;
                if (in->target == 0) {
                    memset(logged, 0, (size_t)e->n_cells);
                    log_n = 0; /* heap writes now committed at head */
                    for (i = 0; i < e->n_cells; i++)
                        dirty_at_head[i] = cells[i].dirty;
                }
                if ((iterations & 8191) == 0) {
                    /* Charge the interrupt counter for the chunk. With
                     * no handler installed (the common case) there is
                     * nothing to poll, so keep executing instead of
                     * deopting to the interpreter every 8192 iterations
                     * and paying re-snapshot/commit each time. Only an
                     * expired counter with a real handler takes the
                     * rollback/commit/poll/deopt path below: rolling
                     * back first keeps the committed state exactly the
                     * loop-head state even inside a nested loop. */
                    ctx->interrupt_counter -= 8192;
                    if (!ctx->rt->interrupt_handler) {
                        if (ctx->interrupt_counter <= 0)
                            ctx->interrupt_counter = 10000;
                    } else if (ctx->interrupt_counter <= 0) {
                    mb_osr_log_restore(log_slot, log_old, log_size, log_n,
                                   log_old_f, log_old_val);
                    log_n = 0;
                    for (i = 0; i < e->n_cells; i++) {
                        if (logged[i]) {
                            cells[i].v = save[i];
                            cells[i].fv = savef[i];
                            cells[i].is_float = save_float[i];
                            cells[i].is_undef = save_undef[i];
                        }
                        cells[i].dirty = dirty_at_head[i];
                    }
                    if (!mb_osr_commit(ctx, e, cells))
                        return 2;
                    if (mbjs_poll_interrupts(ctx))
                        return 2;
                    if (mb_osr_trace())
                        fprintf(stderr, "[osr] poll deopt head=%d iters=%ld\n",
                                e->head, iterations);
                    *resume_off = ck_resume;
                    return 1;
                    }
                }
            }
            ip = in->target;
            break;
        }
        case MB_OSR_OP_CALL_INLINE: {
            MBOSRInline *il;
            int64_t out_v;
            double out_f;
            int out_isf, k;
            if (in->c < 0 || in->c >= MB_OSR_MAX_INLINES ||
                ref_cell[sp - in->a - 1] != -3 ||
                objst[sp - in->a - 1] != cells[in->b].obj)
                goto deopt;
            for (k = 0; k < in->a; k++)
                if (ref_cell[sp - in->a + k] != -1)
                    goto deopt;
            il = &e->inlines[in->c];
            if (il->state != 1 || il->obj != cells[in->b].obj ||
                !mb_osr_exec_inline(il, in->a, st, fst, fflag,
                                    sp - in->a, &out_v, &out_f,
                                    &out_isf))
                goto deopt;
            sp -= in->a;
            if (out_isf && mb_osr_is_int_double(out_f)) {
                st[sp - 1] = (int64_t)out_f;
                fst[sp - 1] = out_f;
                fflag[sp - 1] = 0;
            } else {
                st[sp - 1] = out_isf ? 0 : out_v;
                fst[sp - 1] = out_isf ? out_f : (double)out_v;
                fflag[sp - 1] = (uint8_t)out_isf;
            }
            ref_cell[sp - 1] = -1;
            ip++;
            break;
        }
        default:
            goto deopt;
        }
        if (ip >= e->n_ir)
            goto exit_fallthrough;
    }

exit_fallthrough:
    if (!mb_osr_commit(ctx, e, cells))
        return 2;
    if (mb_osr_trace())
        fprintf(stderr, "[osr] fallthrough head=%d resume=%d iters=%ld\n",
                e->head, e->end, iterations);
    *resume_off = e->end;
    return 1;

deopt:
    /* Roll back this iteration's writes: state is exactly the loop-head
     * state, committed, and the interpreter resumes at the head. */
    mb_osr_log_restore(log_slot, log_old, log_size, log_n,
                                   log_old_f, log_old_val);
    log_n = 0;
    for (i = 0; i < e->n_cells; i++) {
        if (logged[i]) {
            cells[i].v = save[i];
            cells[i].fv = savef[i];
            cells[i].is_float = save_float[i];
            cells[i].is_undef = save_undef[i];
        }
        cells[i].dirty = dirty_at_head[i];
    }
    if (!mb_osr_commit(ctx, e, cells))
        return 2;
    e->deopts++;
    if (mb_osr_trace())
        fprintf(stderr, "[osr] deopt head=%d ip=%d iters=%ld deopts=%d\n",
                e->head, ip, iterations, e->deopts);
    *resume_off = ck_resume;
    return 1;
#undef OSR_WRITE_CELL
}

/* Backedge hook from the stack interpreter. head_off is the branch
 * target, backedge_end_off the offset just past the branch instruction.
 * Returns 0 to take the branch normally, 1 to resume at *resume_off,
 * 2 when an exception is pending. */
static int mbjs_osr_backedge(MBJSContext *ctx, MBJSFunctionBytecode *b,
                             MBJSValue *arg_buf, MBJSValue *var_buf,
                             MBJSVarRef **var_refs,
                             int head_off, int backedge_end_off,
                             int *resume_off)
{
    MBOSRCtx *oc;
    MBOSREntry *e = NULL;
    int i, r;

    if (!mb_osr_enabled())
        return 0;
    if (MBJS_GetMochiLLI(ctx->rt) == MBJS_MOCHILLI_OFF)
        return 0;
    if (ctx->rt->dump_flags & 0x80) /* bytecode-step dump: stay literal */
        return 0;
    if (head_off < 0 || backedge_end_off <= head_off ||
        backedge_end_off > b->byte_code_len)
        return 0;

    oc = (MBOSRCtx *)ctx->rt->osr_cache;
    if (!oc) {
        oc = (MBOSRCtx *)mbjs_mallocz_rt(ctx->rt, sizeof(MBOSRCtx));
        if (!oc)
            return 0;
        oc->last_head = -1;
        ctx->rt->osr_cache = oc;
    }

    if (oc->last && oc->last_bc == (const void *)b &&
        oc->last_bc_buf == b->byte_code_buf &&
        oc->last_bc_len == b->byte_code_len &&
        oc->last_head == head_off &&
        oc->last->end == backedge_end_off &&
        oc->last->cpool == (const void *)b->cpool &&
        oc->last->cpool_count == b->cpool_count) {
        e = oc->last;
    } else {
        uint32_t hash = mb_osr_hash(b);
        for (i = 0; i < MB_OSR_CACHE_SIZE; i++) {
            MBOSREntry *c = &oc->entries[i];
            if (c->state != 0 && c->bc_buf == b->byte_code_buf &&
                c->bc_len == b->byte_code_len && c->hash == hash &&
                c->head == head_off && c->end == backedge_end_off) {
                e = c;
                break;
            }
        }
        if (!e) {
            e = &oc->entries[oc->next_slot];
            oc->next_slot = (oc->next_slot + 1) % MB_OSR_CACHE_SIZE;
            mb_osr_native_free_entry(e);
            memset(e, 0, sizeof(*e));
            e->bc_buf = b->byte_code_buf;
            e->cpool = (const void *)b->cpool;
            e->bc_len = b->byte_code_len;
            e->cpool_count = b->cpool_count;
            e->hash = hash;
            e->head = head_off;
            e->end = backedge_end_off;
            e->state = 2; /* rejected until translation proves otherwise */
        }
        oc->last = e;
        oc->last_bc = (const void *)b;
        oc->last_bc_buf = b->byte_code_buf;
        oc->last_bc_len = b->byte_code_len;
        oc->last_head = head_off;
    }

    if (++e->count < MB_OSR_THRESHOLD)
        return 0;
    if (e->state == 2) {
        if (e->translated)
            return 0; /* translated once, rejected */
        /* Translate once, now that the loop is proven hot. */
        e->translated = 1;
        if (!mb_osr_translate(b, head_off, backedge_end_off, e->ir,
                              e->bc_off, &e->n_ir, e->cells,
                              &e->n_cells, e->scale_const, e->mix3)) {
            if (mb_osr_trace())
                fprintf(stderr, "[osr] reject slice head=%d end=%d pc=%d op=%d\n",
                        head_off, backedge_end_off, mb_osr_reject_pc,
                        mb_osr_reject_op);
            return 0;
        }
        e->state = 1;
        if (mb_osr_trace()) {
            int k;
            fprintf(stderr, "[osr] compiled head=%d end=%d ir=%d cells=%d ops=",
                    head_off, backedge_end_off, e->n_ir, e->n_cells);
            for (k = 0; k < e->n_ir; k++)
                fprintf(stderr, "%d/%d ", e->ir[k].op, e->ir[k].a);
            fprintf(stderr, "cells=");
            for (k = 0; k < e->n_cells; k++)
                fprintf(stderr, "%d:%d:%u ", e->cells[k].kind,
                        e->cells[k].idx, e->cells[k].atom);
            fprintf(stderr, "\n");
        }
    }
    if (e->deopts > 16 || e->rejects > 8)
        return 0;

    r = mb_osr_execute(ctx, e, arg_buf, var_buf, var_refs, resume_off);
    if (r == 0) {
        e->rejects++;
        if (mb_osr_trace())
            fprintf(stderr, "[osr] entry reject head=%d rejects=%d\n",
                    head_off, e->rejects);
        return 0;
    }
    return r;
}

#endif /* MB_OSR_H */
