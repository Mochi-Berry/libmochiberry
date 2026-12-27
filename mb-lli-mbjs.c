/*
 * mb-lli-mbjs.c - engine bytecode (mbjs-opcode.h) -> MochiLLI IR translator.
 *
 * INTERNAL to the engine core. MBJS_CallInternal() asks this file to turn one
 * function's final bytecode into a checked LLI program. If the function uses
 * anything outside the int32 fast-path subset (calls, closures, globals,
 * objects, strings, floats, ...) translation returns 0 and the engine keeps
 * its portable stack interpreter. Nothing is ever executed speculatively:
 * every checked op deoptimizes (vm->deopt) the moment the real JS semantics
 * need a slow path, and the engine then reruns the function on its own
 * interpreter, which owns the full semantics.
 *
 * Opcode numbering
 * ----------------
 * The MBOP_* enum below is built from the same X-macro list the engine uses
 * (DEF entries in mbjs-opcode.h, in order), so MBOP_foo == OP_foo without a
 * hand-maintained table. Temporary `def` opcodes never appear in final
 * bytecode and are excluded exactly as the engine's enum excludes them.
 *
 * Branch encoding
 * ---------------
 * Engine: target = operand_pos + rel, where operand_pos = opcode_pos + 1 and
 * rel is i32 (goto/if_false/if_true), i16 (goto16) or i8 (*8 variants).
 * LLI:    target = next_instruction + rel32 (rel32 relative to the byte after
 * the 5-byte branch).
 * Both are resolved through a bc_offset -> lli_offset label table plus a
 * fixup pass; a forward jump whose target is not an instruction start makes
 * translation fail rather than emit a branch into operand data.
 *
 * Copyright (c) 2026 MochiBerry. MIT license.
 */
#include "mb-lli.h"
#include <string.h>

enum {
#define DEF(id, size, n_pop, n_push, f) MBOP_##id,
#define def(id, size, n_pop, n_push, f)
#include "mbjs-opcode.h"
#undef def
#undef DEF
    MBOP_COUNT_
};

static const uint8_t mbop_size[MBOP_COUNT_] = {
#define DEF(id, size, n_pop, n_push, f) (uint8_t)(size),
#define def(id, size, n_pop, n_push, f)
#include "mbjs-opcode.h"
#undef def
#undef DEF
};

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static int32_t rd_i32(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return (int32_t)u;
}

typedef struct {
    uint32_t operand_pos; /* where the 4-byte LLI offset lives */
    int32_t target_bc;    /* engine bytecode offset of the label */
} MbLliFixup;

#define MB_LLI_MAX_FIXUPS (MB_LLI_MAX_BC / 2 + 8)

static int put_u8(uint8_t *out, size_t cap, size_t *pp, uint8_t v)
{
    if (*pp >= cap) return 0;
    out[(*pp)++] = v;
    return 1;
}

static int put_i32(uint8_t *out, size_t cap, size_t *pp, int32_t v)
{
    uint32_t u = (uint32_t)v;
    if (*pp + 4 > cap) return 0;
    out[(*pp)++] = (uint8_t)(u & 0xff);
    out[(*pp)++] = (uint8_t)((u >> 8) & 0xff);
    out[(*pp)++] = (uint8_t)((u >> 16) & 0xff);
    out[(*pp)++] = (uint8_t)((u >> 24) & 0xff);
    return 1;
}

size_t mb_lli_compile_mbjs(const uint8_t *bc, size_t bc_len, int arg_count,
                           uint8_t *out, size_t out_cap)
{
    uint32_t labels[MB_LLI_MAX_BC + 1];
    MbLliFixup fixups[MB_LLI_MAX_FIXUPS];
    size_t off = 0, p = 0, nfix = 0;
    int saw_return = 0;
    size_t i;

    if (!bc || !out || bc_len == 0 || bc_len > MB_LLI_MAX_BC)
        return 0;
    if (arg_count < 0 || arg_count > MB_LLI_MAX_LOCALS)
        return 0;

    for (i = 0; i <= bc_len; i++)
        labels[i] = 0xffffffffu;

    /* Marker: tier 0b (copy-and-patch) only compiles the certified untyped
     * subset and rejects unknown opcodes, so checked programs must start
     * with an opcode it does not know. */
    if (!put_u8(out, out_cap, &p, MB_LLI_OP_checked_nop))
        return 0;

#define LOC_VAR(idx) ((int)(idx) >= 0 && (idx) + arg_count < MB_LLI_MAX_LOCALS)
#define LOC_ARG(idx) ((int)(idx) >= 0 && (int)(idx) < arg_count)

    while (off < bc_len) {
        uint8_t op = bc[off];
        size_t size;
        size_t operand_pos;

        if (off != 0) {
            /* fallthrough from previous instruction: record label */
        }
        labels[off] = (uint32_t)p;
        if (op >= MBOP_COUNT_)
            return 0;
        size = mbop_size[op];
        if (size == 0 || off + size > bc_len)
            return 0;

        switch (op) {
        case MBOP_nop:
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_nop)) return 0;
            break;

        case MBOP_push_i32:
        case MBOP_push_i8:
        case MBOP_push_i16:
        case MBOP_push_minus1:
        case MBOP_push_0:
        case MBOP_push_1:
        case MBOP_push_2:
        case MBOP_push_3:
        case MBOP_push_4:
        case MBOP_push_5:
        case MBOP_push_6:
        case MBOP_push_7: {
            int32_t v;
            if (op == MBOP_push_i32) v = rd_i32(bc + off + 1);
            else if (op == MBOP_push_i8) v = (int8_t)bc[off + 1];
            else if (op == MBOP_push_i16) v = (int16_t)rd_u16(bc + off + 1);
            else if (op == MBOP_push_minus1) v = -1;
            else v = (int32_t)(op - MBOP_push_0);
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_push_i32)) return 0;
            if (!put_i32(out, out_cap, &p, v)) return 0;
            break;
        }

        case MBOP_undefined:
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_undefined)) return 0;
            break;
        case MBOP_null:
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_null)) return 0;
            break;
        case MBOP_push_false:
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_false)) return 0;
            break;
        case MBOP_push_true:
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_true)) return 0;
            break;

        case MBOP_drop:
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_drop)) return 0;
            break;
        case MBOP_dup:
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_dup)) return 0;
            break;

        case MBOP_return:
        case MBOP_return_undef:
            if (op == MBOP_return_undef &&
                !put_u8(out, out_cap, &p, MB_LLI_OP_undefined))
                return 0;
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_checked_return)) return 0;
            saw_return = 1;
            break;

        /* ---- locals / arguments ---- */
        case MBOP_get_loc:
        case MBOP_put_loc:
        case MBOP_set_loc: {
            int idx = rd_u16(bc + off + 1);
            uint8_t lli_op;
            if (!LOC_VAR(idx)) return 0;
            lli_op = (op == MBOP_get_loc) ? MB_LLI_OP_get_loc :
                     (op == MBOP_put_loc) ? MB_LLI_OP_put_loc :
                                            MB_LLI_OP_set_loc;
            if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)(idx + arg_count))) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)((idx + arg_count) >> 8)))
                return 0;
            break;
        }
        case MBOP_get_loc8:
        case MBOP_put_loc8:
        case MBOP_set_loc8: {
            int idx = bc[off + 1];
            uint8_t lli_op;
            if (!LOC_VAR(idx)) return 0;
            lli_op = (op == MBOP_get_loc8) ? MB_LLI_OP_get_loc :
                     (op == MBOP_put_loc8) ? MB_LLI_OP_put_loc :
                                             MB_LLI_OP_set_loc;
            if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)(idx + arg_count))) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)((idx + arg_count) >> 8)))
                return 0;
            break;
        }
        case MBOP_get_loc0:
        case MBOP_get_loc1:
        case MBOP_get_loc2:
        case MBOP_get_loc3:
        case MBOP_put_loc0:
        case MBOP_put_loc1:
        case MBOP_put_loc2:
        case MBOP_put_loc3:
        case MBOP_set_loc0:
        case MBOP_set_loc1:
        case MBOP_set_loc2:
        case MBOP_set_loc3: {
            int idx;
            uint8_t lli_op;
            if (op >= MBOP_put_loc0 && op <= MBOP_put_loc3) {
                idx = (int)(op - MBOP_put_loc0);
                lli_op = MB_LLI_OP_put_loc;
            } else if (op >= MBOP_set_loc0 && op <= MBOP_set_loc3) {
                idx = (int)(op - MBOP_set_loc0);
                lli_op = MB_LLI_OP_set_loc;
            } else {
                idx = (int)(op - MBOP_get_loc0);
                lli_op = MB_LLI_OP_get_loc;
            }
            if (!LOC_VAR(idx)) return 0;
            if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)(idx + arg_count))) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)((idx + arg_count) >> 8)))
                return 0;
            break;
        }
        case MBOP_get_loc0_loc1:
            if (!LOC_VAR(0) || !LOC_VAR(1)) return 0;
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_get_loc)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)arg_count)) return 0;
            if (!put_u8(out, out_cap, &p, 0)) return 0;
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_get_loc)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)(arg_count + 1))) return 0;
            if (!put_u8(out, out_cap, &p, 0)) return 0;
            break;

        case MBOP_get_arg:
        case MBOP_put_arg:
        case MBOP_set_arg: {
            int idx = rd_u16(bc + off + 1);
            uint8_t lli_op;
            if (!LOC_ARG(idx)) return 0;
            lli_op = (op == MBOP_get_arg) ? MB_LLI_OP_get_arg :
                     (op == MBOP_put_arg) ? MB_LLI_OP_put_arg :
                                            MB_LLI_OP_set_arg;
            if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)idx)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)(idx >> 8))) return 0;
            break;
        }
        case MBOP_get_arg0:
        case MBOP_get_arg1:
        case MBOP_get_arg2:
        case MBOP_get_arg3:
        case MBOP_put_arg0:
        case MBOP_put_arg1:
        case MBOP_put_arg2:
        case MBOP_put_arg3:
        case MBOP_set_arg0:
        case MBOP_set_arg1:
        case MBOP_set_arg2:
        case MBOP_set_arg3: {
            int idx;
            uint8_t lli_op;
            if (op >= MBOP_put_arg0 && op <= MBOP_put_arg3) {
                idx = (int)(op - MBOP_put_arg0);
                lli_op = MB_LLI_OP_put_arg;
            } else if (op >= MBOP_set_arg0 && op <= MBOP_set_arg3) {
                idx = (int)(op - MBOP_set_arg0);
                lli_op = MB_LLI_OP_set_arg;
            } else {
                idx = (int)(op - MBOP_get_arg0);
                lli_op = MB_LLI_OP_get_arg;
            }
            if (!LOC_ARG(idx)) return 0;
            if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)idx)) return 0;
            if (!put_u8(out, out_cap, &p, 0)) return 0;
            break;
        }

        case MBOP_set_loc_uninitialized:
        case MBOP_get_loc_check:
        case MBOP_put_loc_check:
        case MBOP_put_loc_check_init: {
            int idx = rd_u16(bc + off + 1);
            uint8_t lli_op;
            if (!LOC_VAR(idx)) return 0;
            lli_op = (op == MBOP_set_loc_uninitialized) ? MB_LLI_OP_set_loc_uninit :
                     (op == MBOP_get_loc_check) ? MB_LLI_OP_get_loc_check :
                     (op == MBOP_put_loc_check) ? MB_LLI_OP_put_loc_check :
                                                  MB_LLI_OP_put_loc_check_init;
            if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)(idx + arg_count))) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)((idx + arg_count) >> 8)))
                return 0;
            break;
        }

        case MBOP_inc_loc:
        case MBOP_dec_loc:
        case MBOP_add_loc: {
            int idx = bc[off + 1];
            uint8_t lli_op;
            if (!LOC_VAR(idx)) return 0;
            lli_op = (op == MBOP_inc_loc) ? MB_LLI_OP_checked_inc_loc :
                     (op == MBOP_dec_loc) ? MB_LLI_OP_dec_loc :
                                            MB_LLI_OP_add_loc;
            if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)(idx + arg_count))) return 0;
            break;
        }

        case MBOP_post_inc:
        case MBOP_post_dec:
        case MBOP_neg:
        case MBOP_not:
        case MBOP_lnot:
            {
                uint8_t lli_op;
                if (op == MBOP_post_inc) lli_op = MB_LLI_OP_post_inc;
                else if (op == MBOP_post_dec) lli_op = MB_LLI_OP_post_dec;
                else if (op == MBOP_neg) lli_op = MB_LLI_OP_neg;
                else if (op == MBOP_not) lli_op = MB_LLI_OP_bitnot;
                else lli_op = MB_LLI_OP_lnot;
                if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            }
            break;

        case MBOP_inc:
        case MBOP_dec:
            /* unary: push 1 then the checked add/sub, matching OP_inc fast path */
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_push_i32)) return 0;
            if (!put_i32(out, out_cap, &p, 1)) return 0;
            if (!put_u8(out, out_cap, &p, op == MBOP_inc ?
                        MB_LLI_OP_checked_add : MB_LLI_OP_checked_sub))
                return 0;
            break;

        case MBOP_mul:
        case MBOP_mod:
        case MBOP_add:
        case MBOP_sub:
        case MBOP_shl:
        case MBOP_sar:
        case MBOP_shr:
        case MBOP_and:
        case MBOP_xor:
        case MBOP_or:
        case MBOP_lt:
        case MBOP_lte:
        case MBOP_gt:
        case MBOP_gte:
        case MBOP_eq:
        case MBOP_neq:
        case MBOP_strict_eq:
        case MBOP_strict_neq: {
            uint8_t lli_op;
            switch (op) {
            case MBOP_mul: lli_op = MB_LLI_OP_checked_mul; break;
            case MBOP_mod: lli_op = MB_LLI_OP_checked_mod; break;
            case MBOP_add: lli_op = MB_LLI_OP_checked_add; break;
            case MBOP_sub: lli_op = MB_LLI_OP_checked_sub; break;
            case MBOP_shl: lli_op = MB_LLI_OP_shl; break;
            case MBOP_sar: lli_op = MB_LLI_OP_sar; break;
            case MBOP_shr: lli_op = MB_LLI_OP_shr; break;
            case MBOP_and: lli_op = MB_LLI_OP_and; break;
            case MBOP_xor: lli_op = MB_LLI_OP_xor; break;
            case MBOP_or: lli_op = MB_LLI_OP_or; break;
            case MBOP_lt: lli_op = MB_LLI_OP_checked_lt; break;
            case MBOP_lte: lli_op = MB_LLI_OP_lte; break;
            case MBOP_gt: lli_op = MB_LLI_OP_gt; break;
            case MBOP_gte: lli_op = MB_LLI_OP_gte; break;
            case MBOP_eq: lli_op = MB_LLI_OP_eq; break;
            case MBOP_neq: lli_op = MB_LLI_OP_neq; break;
            case MBOP_strict_eq: lli_op = MB_LLI_OP_strict_eq; break;
            default: lli_op = MB_LLI_OP_strict_neq; break;
            }
            if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            break;
        }

        /* ---- MochiBerry superinstructions ---- */
        case MBOP_add_loc_loc: {
            int dst = bc[off + 1];
            int src = bc[off + 2];
            if (!LOC_VAR(dst) || !LOC_VAR(src)) return 0;
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_get_loc)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)(src + arg_count))) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)((src + arg_count) >> 8))) return 0;
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_add_loc)) return 0;
            if (!put_u8(out, out_cap, &p, (uint8_t)(dst + arg_count))) return 0;
            break;
        }

        case MBOP_cmp_if_false: {
            int32_t rel = rd_i32(bc + off + 1);
            int32_t target = (int32_t)off + 1 + rel;
            unsigned kind = rd_u16(bc + off + 5);
            uint8_t cmp_op;
            switch (kind & 0xff) {
            case 0: cmp_op = MB_LLI_OP_checked_lt; break;
            case 1: cmp_op = MB_LLI_OP_lte; break;
            case 2: cmp_op = MB_LLI_OP_gt; break;
            case 3: cmp_op = MB_LLI_OP_gte; break;
            case 4: cmp_op = MB_LLI_OP_eq; break;
            case 5: cmp_op = MB_LLI_OP_neq; break;
            case 6: cmp_op = MB_LLI_OP_strict_eq; break;
            default: cmp_op = MB_LLI_OP_strict_neq; break;
            }
            if (!put_u8(out, out_cap, &p, cmp_op)) return 0;
            if (!put_u8(out, out_cap, &p, MB_LLI_OP_checked_if_false)) return 0;
            operand_pos = p;
            if (!put_i32(out, out_cap, &p, 0)) return 0;
            if (nfix >= MB_LLI_MAX_FIXUPS) return 0;
            fixups[nfix].operand_pos = (uint32_t)operand_pos;
            fixups[nfix].target_bc = target;
            nfix++;
            break;
        }

        /* ---- branches ---- */
        case MBOP_if_false:
        case MBOP_if_true:
        case MBOP_goto:
        case MBOP_goto8:
        case MBOP_if_false8:
        case MBOP_if_true8:
        case MBOP_goto16: {
            int32_t rel, target;
            uint8_t lli_op;
            if (op == MBOP_goto8 || op == MBOP_if_false8 || op == MBOP_if_true8)
                rel = (int8_t)bc[off + 1];
            else if (op == MBOP_goto16)
                rel = (int16_t)rd_u16(bc + off + 1);
            else
                rel = rd_i32(bc + off + 1);
            target = (int32_t)off + 1 + rel;

            lli_op = (op == MBOP_goto || op == MBOP_goto8 || op == MBOP_goto16)
                         ? MB_LLI_OP_goto
                         : (op == MBOP_if_true || op == MBOP_if_true8)
                               ? MB_LLI_OP_if_true
                               : MB_LLI_OP_checked_if_false;
            if (!put_u8(out, out_cap, &p, lli_op)) return 0;
            operand_pos = p;
            if (!put_i32(out, out_cap, &p, 0)) return 0;
            if (nfix >= MB_LLI_MAX_FIXUPS) return 0;
            fixups[nfix].operand_pos = (uint32_t)operand_pos;
            fixups[nfix].target_bc = target;
            nfix++;
            break;
        }

        default:
            /* Anything else (calls, closures, globals, objects, strings,
             * floats, exceptions, ...) is outside the checked subset. */
            return 0;
        }

        off += size;
    }

    if (off != bc_len || !saw_return)
        return 0;

    /* Resolve branches: LLI offsets are relative to the end of the branch. */
    for (i = 0; i < nfix; i++) {
        int32_t target_bc = fixups[i].target_bc;
        uint32_t operand_pos = fixups[i].operand_pos;
        uint32_t target_lli;
        int32_t rel;

        if (target_bc < 0 || (size_t)target_bc >= bc_len)
            return 0;
        target_lli = labels[target_bc];
        if (target_lli == 0xffffffffu)
            return 0;
        rel = (int32_t)target_lli - (int32_t)(operand_pos + 4);
        out[operand_pos + 0] = (uint8_t)((uint32_t)rel & 0xff);
        out[operand_pos + 1] = (uint8_t)(((uint32_t)rel >> 8) & 0xff);
        out[operand_pos + 2] = (uint8_t)(((uint32_t)rel >> 16) & 0xff);
        out[operand_pos + 3] = (uint8_t)(((uint32_t)rel >> 24) & 0xff);
    }

    return p;

#undef LOC_VAR
#undef LOC_ARG
}
