#ifndef MOCHIYUVA_MBJS_RUNTIME_H
#define MOCHIYUVA_MBJS_RUNTIME_H

#include "mbjs.h"

#include <stddef.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

typedef struct MBJSRuntime {
    MBJSModuleDef *(*NewCModule)(MBJSContext *, const char *, MBJSModuleInitFunc *);
    int (*AddModuleExportList)(MBJSContext *, MBJSModuleDef *, const MBJSCFunctionListEntry *, int);
    int (*SetModuleExportList)(MBJSContext *, MBJSModuleDef *, const MBJSCFunctionListEntry *, int);
    MBJSValue (*NewStringLen)(MBJSContext *, const char *, size_t);
    const char *(*ToCStringLen)(MBJSContext *, size_t *, MBJSValueConst);
    void (*FreeCString)(MBJSContext *, const char *);
    MBJSValue (*ThrowTypeError)(MBJSContext *, const char *, ...);
    int (*ToFloat64)(MBJSContext *, double *, MBJSValueConst);
    MBJSValue (*NewBigInt64)(MBJSContext *, int64_t);
    MBJSValue (*NewBigUint64)(MBJSContext *, uint64_t);
    int (*ToBigInt64)(MBJSContext *, int64_t *, MBJSValueConst);
    int (*ToBigUint64)(MBJSContext *, uint64_t *, MBJSValueConst);
    int ready;
} MBJSRuntime;

static const char *mbjs_runtime_resolve(MBJSRuntime *rt)
{
    void *host;

    memset(rt, 0, sizeof(*rt));
#ifdef _WIN32
    host = (void *)GetModuleHandleA(NULL);
    if (!host)
        return "GetModuleHandleA(NULL)";
#else
    host = dlopen(NULL, RTLD_NOW | RTLD_GLOBAL);
    if (!host)
        return "dlopen(NULL)";
#endif

#ifdef _WIN32
#define YUVA_RT_SYM(field, name)                                            \
    do {                                                                    \
        FARPROC p__ = GetProcAddress((HMODULE)host, (name));                \
        if (!p__)                                                           \
            return (name);                                                  \
        memcpy(&(rt->field), &p__, sizeof(p__));                            \
    } while (0)
#else
#define YUVA_RT_SYM(field, name)                                            \
    do {                                                                    \
        void *p__ = dlsym(host, (name));                                    \
        if (!p__)                                                           \
            return (name);                                                  \
        memcpy(&(rt->field), &p__, sizeof(p__));                            \
    } while (0)
#endif

    YUVA_RT_SYM(NewCModule, "MBJS_NewCModule");
    YUVA_RT_SYM(AddModuleExportList, "MBJS_AddModuleExportList");
    YUVA_RT_SYM(SetModuleExportList, "MBJS_SetModuleExportList");
    YUVA_RT_SYM(NewStringLen, "MBJS_NewStringLen");
    YUVA_RT_SYM(ToCStringLen, "MBJS_ToCStringLen2");
    YUVA_RT_SYM(FreeCString, "MBJS_FreeCString");
    YUVA_RT_SYM(ThrowTypeError, "MBJS_ThrowTypeError");
    YUVA_RT_SYM(ToFloat64, "MBJS_ToFloat64");
    YUVA_RT_SYM(NewBigInt64, "MBJS_NewBigInt64");
    YUVA_RT_SYM(NewBigUint64, "MBJS_NewBigUint64");
    YUVA_RT_SYM(ToBigInt64, "MBJS_ToBigInt64");
    YUVA_RT_SYM(ToBigUint64, "MBJS_ToBigUint64");

#undef YUVA_RT_SYM

    rt->ready = 1;
    return NULL;
}

#endif
