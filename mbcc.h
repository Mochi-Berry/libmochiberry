/*
 * mbcc.h - MochiBerry Compiled Code (.mbcc) emitter.
 *
 * .mbcc is the assembled form of a compiled MochiBerry program: readable,
 * assembly-flavoured text (MLIR / C-- / LLVM-IR / C hybrid style) that is at
 * the same time valid C99, so gcc, clang, mcc and mochicc can compile it.
 *
 * One .mbcc file carries:
 *   - the raw MBC1 bytecode image (the AOT payload the engine executes),
 *   - a per-function listing decoded from the engine bytecode,
 *   - native C functions for every function that MochiLLI (mb-lli.h) can
 *     lower, written with the MochiLLI opcode mnemonics (MBCC_OP_*) and
 *     basic-block labels, ready for the C compiler to optimise,
 *   - a module descriptor (mbcc_module) and an optional main().
 *
 * Copyright (c) 2026 MochiBerry. MIT license.
 */
#ifndef MBCC_H
#define MBCC_H

#include <stdio.h>
#include <stdint.h>

#include "mbjs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Emit a complete .mbcc translation unit for the compiled function/module
 * value `obj` into `fo`. `filename` is the original source name (comments),
 * `cname` a short C identifier prefix. Returns 0 on success, -1 on error. */
int mbcc_emit_function(MBJSContext *ctx, FILE *fo, MBJSValue obj,
                       const char *filename, const char *cname);

/* Print module/function metadata (image size, fnv1a, per-function args/vars/
 * stack/closures and whether MochiLLI lowers it) to `fo`. Used by
 * `mbvm --info`. Returns 0 on success. */
int mbcc_info_function(FILE *fo, MBJSContext *ctx, MBJSValue obj,
                       const char *label);

/* Extract the embedded `mbcc_image[]` bytes from a .mbcc source text. The
 * caller owns *out (free() it). Returns 0 on success, -1 when no valid image
 * is present. */
int mbcc_extract_image(const char *text, size_t len, uint8_t **out,
                        size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* MBCC_H */
