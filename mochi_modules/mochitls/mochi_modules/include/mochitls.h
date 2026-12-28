#ifndef MOCHITLS_H
#define MOCHITLS_H
#include "mbjs.h"
/* Fused registration (mbjs:mochitls); plugin builds export the same code
   as mbjs_init_module. Hex-in/hex-out transport ABI: see
   mochi_modules/src/mochitls.c header for the full export list. */
MBJSModuleDef *mbjs_init_module_mochitls(MBJSContext *ctx, const char *name);
#endif
