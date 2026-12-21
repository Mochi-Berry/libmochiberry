/*
 * mochinode_fused.h — engine-native registration of the libmochiberry bridges.
 *
 * When the bridges are compiled INTO the engine (MBJS_RUNTIME_EMBEDDED), the
 * plugin loader's GetProcAddress dance is bypassed and these init functions
 * are called directly from MBJS_NewCustomContext(), exactly like the builtin
 * mbjs:std / mbjs:os / mbjs:bjson modules. The JS side then imports them by
 * name ("mbjs:mochinode_dynalib", ...).
 */
#ifndef MOCHINODE_FUSED_H
#define MOCHINODE_FUSED_H

#include "mbjs.h"

MBJSModuleDef *mbjs_init_module_dynalib(MBJSContext *ctx, const char *name);
MBJSModuleDef *mbjs_init_module_net(MBJSContext *ctx, const char *name);
MBJSModuleDef *mbjs_init_module_sqlite(MBJSContext *ctx, const char *name);
MBJSModuleDef *mbjs_init_module_mochiaddon(MBJSContext *ctx, const char *name);

#endif /* MOCHINODE_FUSED_H */
