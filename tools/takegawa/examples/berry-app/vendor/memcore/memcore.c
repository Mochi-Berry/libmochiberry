/*
 * memcore.c - the example native module for TGPM.
 *
 * A native module is a shared library the MochiBerry engine loads directly and
 * whose exports become an ESM namespace. There is exactly ONE initialiser
 * symbol the engine looks up, and it is fixed by the engine ABI:
 *
 *   MBJS_MODULE_EXTERN MBJSModuleDef *mbjs_init_module(MBJSContext *ctx,
 *                                                      const char *module_name)
 *
 * `mochi.json` records the same name in `entrySymbol` so `takegawa` can check a
 * package is loadable before linking it. If you rename one, rename the other.
 *
 * Exports:
 *   bump(n)  -> n + 1
 *   version  -> "1.0.0"
 *   abi      -> "MB_ABI"     (must match the engine, or install refuses)
 *
 * Build (see build.sh):
 *   gcc -O2 -shared -fPIC -DMBJS_NG_MODULE_BUILD -o native/windows-x86_64/memcore.dll \
 *       memcore.c -I"$MOCHIBERRY_DIR"
 *
 * NOTE: no libmbjs.a on the link line. The engine host image already exports
 * its whole API (269 symbols in mbjs.exe); linking the static archive into the
 * module as well creates a second engine inside the module and segfaults at
 * load time. Headers only.
 */

/*
 * How this module reaches the engine.
 *
 * The engine host (mbjs.exe / takegawa.exe) exports its whole API by name -
 * 269 MBJS_* symbols in the export table. This module resolves the handful it
 * needs at load time, from the host image:
 *
 *   - link libmbjs_hostapi.a and you get an import table that breaks whenever
 *     the engine is rebuilt with different symbols;
 *   - link libmbjs.a and you get a SECOND engine inside this module, which
 *     segfaults on load (proved: exit 139, no JS output at all);
 *   - GetProcAddress on the host image has neither problem.
 *
 * This is the same contract the MochiBerry native modules use.
 */

#include "mbjs.h"
#include "mbjs-libc.h"
#include <windows.h>

/* The engine API this module calls. Each entry is filled once, at load. */
static struct {
    MBJSModuleDef *(*NewCModule)(MBJSContext *, const char *, MBJSModuleInitFunc *);
    int (*AddModuleExport)(MBJSContext *, MBJSModuleDef *, const char *);
    int (*SetModuleExport)(MBJSContext *, MBJSModuleDef *, const char *, MBJSValue);
    MBJSValue (*NewCFunction2)(MBJSContext *, MBJSCFunctionType *, const char *,
                               int, MBJSCFunctionEnum, int);
    MBJSValue (*NewStringLen)(MBJSContext *, const char *, size_t);
    int (*ToInt32)(MBJSContext *, int *, MBJSValueConst);
} rt;

/* Resolve every symbol we need from the host engine image. Returns the name of
   the first symbol that is missing, or NULL when all of them resolved. */
static const char *mb_resolve_runtime(void) {
    struct { const char *name; void **slot; } tab[] = {
        { "MBJS_NewCModule",     (void **)&rt.NewCModule },
        { "MBJS_AddModuleExport",(void **)&rt.AddModuleExport },
        { "MBJS_SetModuleExport",(void **)&rt.SetModuleExport },
        { "MBJS_NewCFunction2",  (void **)&rt.NewCFunction2 },
        { "MBJS_NewStringLen",   (void **)&rt.NewStringLen },
        { "MBJS_ToInt32",        (void **)&rt.ToInt32 },
    };
    HMODULE host = GetModuleHandleA(NULL);   /* the host engine image */
    if (!host)
        return "host image";
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
        *tab[i].slot = (void *)GetProcAddress(host, tab[i].name);
        if (!*tab[i].slot)
            return tab[i].name;
    }
    return NULL;
}

/* --- the exports ------------------------------------------------------- */

static MBJSValue js_bump(MBJSContext *ctx, MBJSValueConst this_val, int argc,
                         MBJSValueConst *argv) {
    int n = 0;
    if (argc > 0) rt.ToInt32(ctx, &n, argv[0]);
    return MBJS_NewInt32(ctx, n + 1);
}

/*
 * Engine entry point. The symbol name is part of the ABI contract, not a
 * convenience, and it must be exported (dllexport on Windows).
 */
MBJS_MODULE_EXTERN MBJSModuleDef *mbjs_init_module(MBJSContext *ctx,
                                                   const char *module_name) {
    const char *missing = mb_resolve_runtime();
    MBJSModuleDef *m;
    MBJSCFunctionType fn;

    if (missing)
        return NULL;      /* NULL is what "unloadable" means to the engine */
    m = rt.NewCModule(ctx, module_name, NULL);
    if (!m)
        return NULL;

    /* Declare the export names first, then set their values - that is the
       order the engine's module machinery expects. */
    rt.AddModuleExport(ctx, m, "bump");
    rt.AddModuleExport(ctx, m, "version");
    rt.AddModuleExport(ctx, m, "abi");

    fn.generic = js_bump;   /* the union member MBJS_CFUNC_generic reads */
    rt.SetModuleExport(ctx, m, "bump",
                       rt.NewCFunction2(ctx, &fn, "bump", 1,
                                        MBJS_CFUNC_generic, 0));
    rt.SetModuleExport(ctx, m, "version", rt.NewStringLen(ctx, "1.0.0", 5));
    rt.SetModuleExport(ctx, m, "abi", rt.NewStringLen(ctx, "MB_ABI", 5));

    return m;
}
