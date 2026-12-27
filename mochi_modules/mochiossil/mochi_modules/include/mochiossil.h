#ifndef MOCHIOSSL_H
#define MOCHIOSSL_H
#include "mbjs.h"
/* Fused registration (mbjs:mochiossil / mbjs:mochicrypto); plugin builds
   export the same code as mbjs_init_module. Hex-in/hex-out ABI: see
   mochi_modules/src/mochiossil.c header for the full export list. */
MBJSModuleDef *mbjs_init_module_mochiossil(MBJSContext *ctx, const char *name);
#endif
