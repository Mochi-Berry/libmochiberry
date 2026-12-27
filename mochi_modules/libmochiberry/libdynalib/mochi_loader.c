/*
 * mochi_loader.c — MBABI1 module loader + dispatcher (C99, portable).
 * See mochi_loader.h for the contract.
 *
 * License: MIT (MochiBerry).
 */
#include "mochi_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || defined(__CYGWIN__)
#  define MOCHI_OS_WINDOWS 1
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

struct MochiLoadedModule {
    void                      *handle;
    const MochiModuleManifest *manifest;
    const MochiCallThunk      *thunks;
    uint32_t                   thunk_count;
    MochiDispatchTable         dispatch;   /* view, valid when thunk_count > 0 */
    int                        has_dispatch_view;
    char                      *path;
};

/* ------------------------------------------------------------------ */
/* platform shims                                                      */
/* ------------------------------------------------------------------ */

static void *os_open_library(const char *path, char *err, size_t errcap)
{
#if defined(MOCHI_OS_WINDOWS)
    HMODULE h = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h && err && errcap)
        snprintf(err, errcap, "LoadLibraryExA(%s) failed (error %lu)", path,
                 (unsigned long)GetLastError());
    return (void *)h;
#else
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h && err && errcap) {
        const char *de = dlerror();
        snprintf(err, errcap, "dlopen(%s) failed: %s", path, de ? de : "unknown error");
    }
    return h;
#endif
}

static void os_close_library(void *handle)
{
#if defined(MOCHI_OS_WINDOWS)
    FreeLibrary((HMODULE)handle);
#else
    dlclose(handle);
#endif
}

static void *os_find_symbol(void *handle, const char *name)
{
#if defined(MOCHI_OS_WINDOWS)
    return (void *)GetProcAddress((HMODULE)handle, name);
#else
    return dlsym(handle, name);
#endif
}

static void *fn_to_ptr(void *raw)
{
    void *fn = NULL;
    memcpy(&fn, &raw, sizeof fn < sizeof raw ? sizeof fn : sizeof raw);
    return fn;
}

/* ------------------------------------------------------------------ */
/* load / close                                                        */
/* ------------------------------------------------------------------ */

static int manifest_is_sane(const MochiModuleManifest *m)
{
    uint32_t i;
    if (!m || !m->symbols || !m->module_name) return 0;
    if (m->symbol_count > 4096u) return 0;
    for (i = 0; i < m->symbol_count; i++) {
        const MochiSymbolDesc *s = &m->symbols[i];
        if (!s->name || !s->fn_ptr) return 0;
        if (s->ret_type >= MB_TYPE__COUNT) return 0;
        if (s->arg_count > MOCHI_ABI_ARG_MAX) return 0;
        if (s->arg_count > 0 && !s->arg_types) return 0;
        {
            uint32_t j;
            for (j = 0; j < s->arg_count; j++)
                if (s->arg_types[j] >= MB_TYPE__COUNT) return 0;
        }
    }
    return 1;
}

MochiLoadedModule *mochi_module_load(const char *path, char *err, size_t errcap)
{
    MochiLoadedModule *m;
    void *handle;
    void *raw_ex, *raw_v1;

    if (err && errcap) err[0] = '\0';
    if (!path || !*path) {
        if (err && errcap) snprintf(err, errcap, "empty module path");
        return NULL;
    }
    handle = os_open_library(path, err, errcap);
    if (!handle) return NULL;

    m = (MochiLoadedModule *)calloc(1, sizeof *m);
    if (!m) {
        os_close_library(handle);
        if (err && errcap) snprintf(err, errcap, "out of memory");
        return NULL;
    }
    m->handle = handle;
    m->path = (char *)malloc(strlen(path) + 1);
    if (m->path) strcpy(m->path, path);

    /* Preferred: extended manifest (v1 prefix + typed thunks). */
    raw_ex = os_find_symbol(handle, MOCHI_ABI_MANIFEST_EX_SYMBOL);
    if (raw_ex) {
        MochiManifestExFn ex_fn = NULL;
        void *fp = fn_to_ptr(raw_ex);
        memcpy(&ex_fn, &fp, sizeof ex_fn);
        if (ex_fn) {
            const MochiModuleManifestEx *ex = ex_fn();
            if (ex && ex->v1.magic == MOCHI_ABI_MAGIC &&
                ex->v1.abi_version == MOCHI_ABI_VERSION && manifest_is_sane(&ex->v1)) {
                m->manifest = &ex->v1;
                if (ex->thunks && ex->thunk_count == ex->v1.symbol_count) {
                    m->thunks = ex->thunks;
                    m->thunk_count = ex->thunk_count;
                    m->dispatch.magic = MOCHI_DISPATCH_MAGIC;
                    m->dispatch.version = MOCHI_DISPATCH_VERSION;
                    m->dispatch.count = (uint16_t)ex->thunk_count;
                    m->dispatch.thunks = ex->thunks;
                    m->has_dispatch_view = 1;
                }
            }
        }
    }

    /* Fallback: plain v1 manifest. */
    if (!m->manifest) {
        raw_v1 = os_find_symbol(handle, MOCHI_ABI_MANIFEST_SYMBOL);
        if (!raw_v1) {
            if (err && errcap)
                snprintf(err, errcap,
                         "%s: not a MochiBerry MBABI1 module (missing %s)",
                         path, MOCHI_ABI_MANIFEST_SYMBOL);
            mochi_module_close(m);
            return NULL;
        }
        {
            MochiManifestFn fn = NULL;
            void *fp = fn_to_ptr(raw_v1);
            memcpy(&fn, &fp, sizeof fn);
            if (fn) {
                const MochiModuleManifest *v1 = fn();
                if (v1 && v1->magic == MOCHI_ABI_MAGIC &&
                    v1->abi_version == MOCHI_ABI_VERSION && manifest_is_sane(v1)) {
                    m->manifest = v1;
                } else if (v1 && v1->magic != MOCHI_ABI_MAGIC) {
                    if (err && errcap)
                        snprintf(err, errcap, "%s: bad MBABI magic 0x%08lx (expected 0x%08x)",
                                 path, (unsigned long)v1->magic, (unsigned)MOCHI_ABI_MAGIC);
                } else if (err && errcap) {
                    snprintf(err, errcap, "%s: unsupported or malformed MBABI manifest", path);
                }
            }
        }
        if (!m->manifest) {
            mochi_module_close(m);
            return NULL;
        }
    }
    return m;
}

void mochi_module_close(MochiLoadedModule *m)
{
    if (!m) return;
    if (m->handle) os_close_library(m->handle);
    free(m->path);
    free(m);
}

const MochiModuleManifest *mochi_module_manifest(const MochiLoadedModule *m)
{
    return m ? m->manifest : NULL;
}

const MochiDispatchTable *mochi_module_dispatch(const MochiLoadedModule *m)
{
    return (m && m->has_dispatch_view) ? &m->dispatch : NULL;
}

const char *mochi_module_path(const MochiLoadedModule *m)
{
    return (m && m->path) ? m->path : "";
}

const char *mochi_module_name(const MochiLoadedModule *m)
{
    return (m && m->manifest && m->manifest->module_name) ? m->manifest->module_name : "";
}

/* ------------------------------------------------------------------ */
/* symbol lookup                                                       */
/* ------------------------------------------------------------------ */

int mochi_module_index(const MochiLoadedModule *m, const char *name)
{
    uint32_t i;
    if (!m || !m->manifest || !name) return -1;
    for (i = 0; i < m->manifest->symbol_count; i++) {
        const char *sn = m->manifest->symbols[i].name;
        if (sn && strcmp(sn, name) == 0) return (int)i;
    }
    return -1;
}

const MochiSymbolDesc *mochi_module_symbol(const MochiLoadedModule *m, uint32_t index)
{
    if (!m || !m->manifest || index >= m->manifest->symbol_count) return NULL;
    return &m->manifest->symbols[index];
}

const MochiSymbolDesc *mochi_module_find(const MochiLoadedModule *m, const char *name)
{
    int idx = mochi_module_index(m, name);
    return idx < 0 ? NULL : &m->manifest->symbols[idx];
}

int mochi_module_signature(const MochiSymbolDesc *sym, char *buf, size_t cap)
{
    if (!sym) return -1;
    return mochi_ffi_format_sig(sym->ret_type, sym->arg_types, sym->arg_count, buf, cap);
}

/* ------------------------------------------------------------------ */
/* calls                                                               */
/* ------------------------------------------------------------------ */

int mochi_module_call_index(const MochiLoadedModule *m, uint32_t index,
                            const MochiValue *args, uint32_t argc, MochiValue *out)
{
    const MochiSymbolDesc *sym;
    if (!m || !m->manifest) return MOCHI_LOAD_E_ARG;
    sym = mochi_module_symbol(m, index);
    if (!sym) return MOCHI_LOAD_E_ARG;
    if (argc > 0 && !args) return MOCHI_FFI_E_SIG;
    if (m->thunks && index < m->thunk_count && m->thunks[index]) {
        int rc = m->thunks[index](sym->fn_ptr, args, argc, out);
        return (rc == MOCHI_FFI_OK) ? MOCHI_FFI_OK : rc;
    }
    if (argc != (uint32_t)sym->arg_count) return MOCHI_FFI_E_ARGC;
    return mochi_ffi_call(sym->fn_ptr, sym->ret_type, sym->arg_types,
                          argc, args, out);
}

int mochi_module_call(const MochiLoadedModule *m, const char *name,
                      const MochiValue *args, uint32_t argc, MochiValue *out)
{
    int idx = mochi_module_index(m, name);
    if (idx < 0) return MOCHI_LOAD_E_ARG;
    return mochi_module_call_index(m, (uint32_t)idx, args, argc, out);
}

const char *mochi_strerror(int code)
{
    switch (code) {
    case MOCHI_FFI_OK:     return "ok";
    case MOCHI_FFI_E_ARGC: return "argument count mismatch";
    case MOCHI_FFI_E_SIG:  return "invalid signature or argument";
    case MOCHI_FFI_E_LIMIT:return "too many arguments for generic dispatcher";
    case MOCHI_LOAD_E_OPEN:  return "cannot open library";
    case MOCHI_LOAD_E_SYMBOL:return "missing MBABI symbol";
    case MOCHI_LOAD_E_ABI:   return "unsupported MBABI manifest";
    case MOCHI_LOAD_E_NOMEM: return "out of memory";
    case MOCHI_LOAD_E_ARG:   return "unknown symbol or invalid argument";
    case MOCHI_LOAD_E_CALL:  return "call failed";
    default: return "unknown error";
    }
}

/* ------------------------------------------------------------------ */
/* JSON rendering                                                      */
/* ------------------------------------------------------------------ */

typedef struct JsonBuf {
    char  *p;
    size_t len;
    size_t cap;
    int    oom;
} JsonBuf;

static void jb_reserve(JsonBuf *b, size_t extra)
{
    if (b->oom) return;
    if (b->len + extra + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 256;
        char *np;
        while (ncap < b->len + extra + 1) ncap *= 2;
        np = (char *)realloc(b->p, ncap);
        if (!np) { b->oom = 1; return; }
        b->p = np;
        b->cap = ncap;
    }
}

static void jb_putn(JsonBuf *b, const char *s, size_t n)
{
    jb_reserve(b, n);
    if (b->oom) return;
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static void jb_puts(JsonBuf *b, const char *s) { jb_putn(b, s, strlen(s)); }
static void jb_putc(JsonBuf *b, char c) { jb_putn(b, &c, 1); }

static void jb_json_string(JsonBuf *b, const char *s)
{
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    jb_putc(b, '"');
    for (; *p; p++) {
        switch (*p) {
        case '"':  jb_puts(b, "\\\""); break;
        case '\\': jb_puts(b, "\\\\"); break;
        case '\n': jb_puts(b, "\\n"); break;
        case '\r': jb_puts(b, "\\r"); break;
        case '\t': jb_puts(b, "\\t"); break;
        default:
            if (*p < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof tmp, "\\u%04x", (unsigned)*p);
                jb_puts(b, tmp);
            } else {
                jb_putc(b, (char)*p);
            }
        }
    }
    jb_putc(b, '"');
}

char *mochi_module_to_json(const MochiLoadedModule *m)
{
    JsonBuf b;
    uint32_t i;
    memset(&b, 0, sizeof b);
    if (!m || !m->manifest) return NULL;

    jb_puts(&b, "{\"abi\":\"MBABI1\",\"magic\":\"MBA1\",\"abi_version\":");
    {
        char tmp[32];
        snprintf(tmp, sizeof tmp, "%u", (unsigned)m->manifest->abi_version);
        jb_puts(&b, tmp);
    }
    jb_puts(&b, ",\"module\":");
    jb_json_string(&b, m->manifest->module_name);
    jb_puts(&b, ",\"path\":");
    jb_json_string(&b, m->path ? m->path : "");
    jb_puts(&b, ",\"dispatch\":");
    jb_puts(&b, m->has_dispatch_view ? "\"thunk\"" : "\"generic\"");
    jb_puts(&b, ",\"symbols\":[");
    for (i = 0; i < m->manifest->symbol_count; i++) {
        const MochiSymbolDesc *s = &m->manifest->symbols[i];
        char sig[128];
        uint32_t j;
        if (i) jb_putc(&b, ',');
        jb_puts(&b, "{\"name\":");
        jb_json_string(&b, s->name);
        jb_puts(&b, ",\"ret\":");
        jb_json_string(&b, mochi_ffi_type_name(s->ret_type));
        jb_puts(&b, ",\"args\":[");
        for (j = 0; j < s->arg_count; j++) {
            if (j) jb_putc(&b, ',');
            jb_json_string(&b, mochi_ffi_type_name(s->arg_types[j]));
        }
        jb_puts(&b, "],\"sig\":");
        if (mochi_module_signature(s, sig, sizeof sig) == 0) jb_json_string(&b, sig);
        else jb_puts(&b, "null");
        jb_puts(&b, ",\"flags\":[");
        {
            int first = 1;
            if (s->flags & MOCHI_SYM_FLAG_PURE)      { jb_puts(&b, "\"pure\""); first = 0; }
            if (s->flags & MOCHI_SYM_FLAG_ASYNC_SAFE){ if (!first) jb_putc(&b, ','); jb_puts(&b, "\"async_safe\""); first = 0; }
            if (s->flags & MOCHI_SYM_FLAG_THREADSAFE){ if (!first) jb_putc(&b, ','); jb_puts(&b, "\"threadsafe\""); first = 0; }
            (void)first;
        }
        jb_puts(&b, "],\"has_thunk\":");
        jb_puts(&b, (m->thunks && i < m->thunk_count && m->thunks[i]) ? "true" : "false");
        jb_putc(&b, '}');
    }
    jb_puts(&b, "]}");
    if (b.oom) { free(b.p); return NULL; }
    return b.p;
}

void mochi_string_free(char *s)
{
    free(s);
}
