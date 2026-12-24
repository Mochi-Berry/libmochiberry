/*
 * mbjs-turboj.c - compatibility shim (phase 3 of the JIT migration).
 *
 * The canonical source lives in mochijitty:
 *   E:/mochijitty/src/mbjs-turboj.c
 *
 * This file only forwards to it so the engine build keeps one copy and the
 * duplicate emitter is gone. Do not add code here.
 *
 * Two checkout layouts are supported: mochijitty two directories above this
 * repo (the original E:/ layout) or as a plain sibling of this repo (what a
 * fresh clone following the README produces).
 */
#if __has_include("../../mochijitty/src/mbjs-turboj.c")
#include "../../mochijitty/src/mbjs-turboj.c"
#elif __has_include("../mochijitty/src/mbjs-turboj.c")
#include "../mochijitty/src/mbjs-turboj.c"
#else
#error "mbjs-turboj.c: mochijitty checkout not found. Clone https://github.com/Mochi-Berry/mochijitty next to this repo (../mochijitty) or two directories above it (../../mochijitty), then rebuild."
#endif
