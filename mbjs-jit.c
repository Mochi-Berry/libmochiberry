/*
 * mbjs-jit.c — just-in-time compilation foundation for MBJS (libmochiberry).
 *
 * See mbjs-jit.h for the design. Compilation tries the direct machine-code
 * tier first (mbjs-turboj.c: source -> x86-64 in executable memory, no C
 * compiler), with Tier 1 argument guards and deoptimization to the
 * interpreter. Sources outside that subset fall back to the general-purpose
 * backend: the source is embedded in a tiny C shim, compiled with the system
 * C compiler at -O2, loaded via dlopen(), and called through a function
 * pointer with the MBJS_Call() contract.
 *
 * When there is no toolchain or dlopen (bare-metal, custom OS, freestanding
 * builds) the backend resolves to "none" and everything degrades to the
 * interpreter without changing the API. The direct tier only needs
 * VirtualAlloc/mmap, so it still works on hosts without a C compiler.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <time.h>
#endif

#include "mbjs-jit.h"
#include "mbjs-turboj.h"

/* jit_disk_load()/jit_disk_store() use getpid(), mkdir() and rename() outside
 * any platform guard, so the Windows declarations have to be pulled in here. */
#ifdef _WIN32
#include <process.h>
#include <direct.h>
#ifndef mkdir
#define mkdir(path, mode) _mkdir(path)
#endif
#endif

#if !defined(MBJS_MEM_NO_LIBC) && !defined(__EMSCRIPTEN__)
#define MBJS_JIT_USE_DLOPEN 1
#include <limits.h>
#include <sys/stat.h>
#ifdef _WIN32
/* MinGW's dlfcn.h is not always present; the dlfcn API maps 1:1 onto
 * LoadLibrary/GetProcAddress, so provide it inline instead. */
#include <windows.h>
#define RTLD_NOW 0
#define RTLD_LOCAL 0
typedef void *(*jit_dlopen_fn)(const char *, int);
typedef void *(*jit_dlsym_fn)(void *, const char *);
typedef int (*jit_dlclose_fn)(void *);
static HMODULE jit_dlopen(const char *path, int mode) { (void)mode; return LoadLibraryA(path); }
static FARPROC jit_dlsym_raw(HMODULE h, const char *name) { return GetProcAddress(h, name); }
static int jit_dlclose(HMODULE h) { return FreeLibrary(h) ? 0 : -1; }
#define dlopen jit_dlopen
#define dlsym jit_dlsym_raw
#define dlclose jit_dlclose
#define dlerror() ((const char *)"win32 dlopen/dlsym failed")
#else
#include <dlfcn.h>
#endif
#include <unistd.h>
#endif

#ifdef _WIN32
#include <windows.h>
#define JIT_SHLIB_EXT ".dll"
#else
#define JIT_SHLIB_EXT ".so"
#endif

#if defined(__GNUC__) || defined(__clang__)
#define MBJS_JIT_PRINTF(a, b) __attribute__((format(printf, a, b)))
#else
#define MBJS_JIT_PRINTF(a, b)
#endif

/* ------------------------------------------------------------------ */
/* Internal state                                                      */
/* ------------------------------------------------------------------ */

typedef struct MBJSJitHotEntry {
    char *name;
    char *source;
    unsigned count;
    int failed;      /* compilation already attempted and failed */
    MBJSJitFn fn;    /* cached native pointer, may be NULL */
} MBJSJitHotEntry;

typedef struct MBJSJitCompiled {
    MBJSJitFn fn;                    /* the native entry point            */
    void (*cleanup)(MBJSContext *);  /* frees the shim's cached JS value  */
    void *handle;                    /* dlopen/LoadLibrary handle         */
} MBJSJitCompiled;

typedef struct MBJSJitCacheEntry {
    char *name;      /* may be NULL (falls back to source for identity) */
    char *source;
    MBJSJitFn fn;    /* compiled native entry, never NULL while alive   */
} MBJSJitCacheEntry;

typedef struct MBJSJitTurboEntry {
    char *name;      /* may be NULL (falls back to source for identity) */
    char *source;
    MBJSTurboProgram *prog;
} MBJSJitTurboEntry;

/* Bounded so the call path never grows without limit on constrained
 * devices; the oldest entry is dropped when the cache is full. */
#define MBJS_JIT_CALL_CACHE_MAX 64

struct MBJSJit {
    MBJSJitBackend backend;   /* resolved backend */
    int cc_available;         /* toolchain + dlopen available? */
    char *cc;
    char *cc_flags;
    char *inc_dir;
    char *lib_dir;
    char *tmp_dir;            /* owned scratch directory */
    char *cache_dir;          /* persistent .so cache directory (optional) */
    unsigned hot_threshold;
    MBJSJitStats stats;
    MBJSJitHotEntry *hot;
    size_t hot_count;
    size_t hot_cap;
    MBJSJitCompiled *compiled;  /* every successful compilation            */
    size_t compiled_count;
    size_t compiled_cap;
    MBJSJitCacheEntry *cache;   /* mbjs_jit_call() fn cache (bounded)      */
    size_t cache_count;
    size_t cache_cap;
    /* Tier 0/1 direct machine-code programs, keyed like the fn cache. */
    MBJSJitTurboEntry *turbo;
    size_t turbo_count;
    size_t turbo_cap;
    int allow_turbo;            /* AUTO requests Tier 0/1 before CC       */
    int allow_external;         /* provider allowed (false for BACKEND_NONE) */
    int used_external;          /* mochijitty .mbcd provider produced code */
    char last_error[256];
};

#define MBJS_JIT_ENTRY "mbjs_jit_entry"

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static void jit_seterr(MBJSJit *jit, const char *fmt, ...) MBJS_JIT_PRINTF(2, 3);
static void jit_seterr(MBJSJit *jit, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(jit->last_error, sizeof(jit->last_error), fmt, ap);
    va_end(ap);
}

static void jit_set_empty_err(MBJSJit *jit)
{
    jit->last_error[0] = '\0';
}

/* Escape arbitrary bytes into a C string literal body. */
static char *jit_escape_c_string(const char *src)
{
    size_t len = strlen(src);
    /* Worst case: every byte becomes 4 chars (\ooo). */
    char *out = (char *)malloc(len * 4 + 1);
    char *q = out;
    const unsigned char *p = (const unsigned char *)src;

    if (out == NULL)
        return NULL;
    while (*p) {
        unsigned char c = *p++;
        switch (c) {
        case '"':  *q++ = '\\'; *q++ = '"';  break;
        case '\\': *q++ = '\\'; *q++ = '\\'; break;
        case '\n': *q++ = '\\'; *q++ = 'n';  break;
        case '\r': *q++ = '\\'; *q++ = 'r';  break;
        case '\t': *q++ = '\\'; *q++ = 't';  break;
        default:
            if (c < 0x20 || c == 0x7f) {
                q += snprintf(q, 5, "\\%03o", (unsigned)c);
            } else {
                *q++ = (char)c;
            }
            break;
        }
    }
    *q = '\0';
    return out;
}

/* Turn a name into a safe file-name fragment. */
static void jit_sanitize(char *dst, size_t dst_size, const char *name)
{
    size_t i, n = strlen(name);
    if (n == 0)
        n = 1;
    if (n > dst_size - 1)
        n = dst_size - 1;
    for (i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            c = '_';
        dst[i] = c;
    }
    dst[n] = '\0';
}

/* Resolve a possibly-relative path to an absolute one (best effort). */
static void jit_absolutize(char *dst, size_t dst_size, const char *path)
{
    const char *res;
    size_t n;

    if (path == NULL) {
        dst[0] = '\0';
        return;
    }
#ifdef _WIN32
    if (path[0] != '/' && path[0] != '\\' &&
        !(path[0] != '\0' && path[1] == ':')) {
        char exe[MAX_PATH];
        char cand[MAX_PATH];
        DWORD k = GetModuleFileNameA(NULL, exe, sizeof(exe));
        if (k > 0 && k < sizeof(exe)) {
            char *slash = strrchr(exe, '\\');
            if (slash != NULL) {
                int need = (int)(slash - exe + 1);
                if ((size_t)need + strlen(path) + 1 <= sizeof(cand)) {
                    memcpy(cand, exe, need);
                    memcpy(cand + need, path, strlen(path) + 1);
                    if (GetFileAttributesA(cand) != INVALID_FILE_ATTRIBUTES) {
                        if ((size_t)need + strlen(path) + 1 > dst_size)
                            dst[dst_size - 1] = '\0';
                        else {
                            memcpy(dst, cand, strlen(cand) + 1);
                            return;
                        }
                    }
                    /* Fall back to the process CWD: the caller may be
                     * running from the repository root (e.g. `make jittest`),
                     * where the default "dist/include" exists relative to cwd. */
                    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
                        res = path; /* falls through to the common tail below */
                    } else if ((size_t)need + strlen(path) + 1 <= dst_size) {
                        /* Neither anchor exists: keep the exe-anchored path so the
                         * compiler error message points at the exe-side location. */
                        memcpy(dst, cand, strlen(cand) + 1);
                        return;
                    }
                }
            }
        }
    }
    res = path;
#else
    {
        char tmp[PATH_MAX];
        res = NULL;
        if (path[0] != '/') {
            if (realpath(path, tmp) != NULL)
                res = tmp;
        }
        if (res == NULL)
            res = path;
    }
#endif
    n = strlen(res);
    if (n >= dst_size)
        n = dst_size - 1;
    memcpy(dst, res, n);
    dst[n] = '\0';
}


/* Run a shell command. On Windows, cmd.exe mis-parses a command
 * line that mixes several quoted tokens ("prog" -I"a" "b"): it fails
 * with "The filename, directory name, or volume label syntax is
 * incorrect." before any process starts — even though the very same
 * line works from a .bat file. Wrapping the WHOLE line in one pair of
 * quotes makes cmd strip exactly that outer pair and parse the rest
 * normally. Verified on Windows 10 (cmd 10.0.19045) via CRT system(). */
static int jit_system(const char *cmd)
{
#ifdef _WIN32
    size_t n = strlen(cmd);
    char *wrapped = (char *)malloc(n + 3);
    int rc;
    if (wrapped == NULL)
        return -1;
    wrapped[0] = '"';
    memcpy(wrapped + 1, cmd, n);
    wrapped[n + 1] = '"';
    wrapped[n + 2] = '\0';
    rc = system(wrapped);
    free(wrapped);
    return rc;
#else
    return system(cmd);
#endif
}

static int jit_probe_cc(const char *cc)
{
    char cmd[512];
    int rc;
    if (cc == NULL || cc[0] == '\0')
        return 0;
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd), "\"%s\" --version >nul 2>&1", cc);
#else
    snprintf(cmd, sizeof(cmd), "\"%s\" --version >/dev/null 2>&1", cc);
#endif
    rc = jit_system(cmd);
    return rc == 0;
}


static const char *jit_default_cc(void)
{
    static const char *cands[] = {
#ifdef _WIN32
        "gcc.exe", "clang.exe", "cc.exe",
#else
        "gcc", "clang", "cc",
#endif
        NULL
    };
#ifdef _WIN32
    /* cmd.exe's bare-name PATH search is unreliable on some hosts
     * (observed failing on Windows 10 with a valid PATH), so resolve the
     * candidate to an absolute path with the Win32 search first. */
    static char resolved[MAX_PATH];
#endif
    const char *cc = getenv("CC");
    int i;
    if (cc != NULL && cc[0] != '\0')
        return cc;
    for (i = 0; cands[i] != NULL; i++) {
#ifdef _WIN32
        DWORD n = SearchPathA(NULL, cands[i], NULL, sizeof(resolved),
                              resolved, NULL);
        if (n > 0 && n < sizeof(resolved) && jit_probe_cc(resolved))
            return resolved;
#else
        if (jit_probe_cc(cands[i]))
            return cands[i];
#endif
    }
#ifdef _WIN32
    return "gcc.exe";
#else
    return "cc";
#endif
}


static int jit_make_scratch(MBJSJit *jit, const char *tmp_dir)
{
#ifdef MBJS_JIT_USE_DLOPEN
#ifdef _WIN32
    {
        char base[512];
        const char *t = tmp_dir;
        static long seq = 0;
        if (t == NULL) {
            t = getenv("TMPDIR");
            if (t == NULL) t = getenv("TMP");
            if (t == NULL) t = getenv("TEMP");
            if (t == NULL) t = ".";
        }
        snprintf(base, sizeof(base), "%s/mbjsjit%ld-%d", t, (long)getpid(),
                 (int)seq++);
        if (_mkdir(base) == 0 || errno == EEXIST) {
            jit->tmp_dir = strdup(base);
            return jit->tmp_dir != NULL ? 0 : -1;
        }
        return -1;
    }
#else
    {
        char base[512];
        const char *t = tmp_dir;
        if (t == NULL) {
            t = getenv("TMPDIR");
            if (t == NULL)
                t = "/tmp";
        }
        snprintf(base, sizeof(base), "%s/mbjsjitXXXXXX", t);
        {
            char *d = strdup(base);
            if (d == NULL)
                return -1;
            if (mkdtemp(d) != NULL) {
                jit->tmp_dir = d;
                return 0;
            }
            free(d);
        }
        return -1;
    }
#endif
#else
    (void)jit;
    (void)tmp_dir;
    return -1;
#endif
}


/* ------------------------------------------------------------------ */
/* Hot table                                                           */
/* ------------------------------------------------------------------ */

static MBJSJitHotEntry *jit_hot_find(MBJSJit *jit, const char *name)
{
    size_t i;
    for (i = 0; i < jit->hot_count; i++) {
        if (strcmp(jit->hot[i].name, name) == 0)
            return &jit->hot[i];
    }
    return NULL;
}

/* --- call-path fn cache ------------------------------------------------ */

static MBJSJitCacheEntry *jit_cache_find(MBJSJit *jit, const char *source,
                                         const char *name)
{
    size_t i;
    for (i = 0; i < jit->cache_count; i++) {
        if (jit->cache[i].source == NULL)
            continue;
        if (name != NULL && jit->cache[i].name != NULL) {
            /* Identity is the caller-provided name when both sides have one. */
            if (strcmp(jit->cache[i].name, name) == 0)
                return &jit->cache[i];
            continue;
        }
        if (strcmp(jit->cache[i].source, source) == 0)
            return &jit->cache[i];
    }
    return NULL;
}

/* Store a compiled fn. Keeps at most MBJS_JIT_CALL_CACHE_MAX entries:
 * when full, the oldest entry is dropped (FIFO; simple and deterministic).
 * Returns 1 on success, 0 on allocation failure (the fn stays usable, it
 * just is not cached). */
static int jit_cache_store(MBJSJit *jit, const char *source, const char *name,
                           MBJSJitFn fn)
{
    MBJSJitCacheEntry *e;
    char *src_dup, *name_dup;
    size_t slot;

    if (jit == NULL || source == NULL || fn == NULL)
        return 0;
    /* Already cached (possible via observe()): refresh, do not duplicate. */
    e = jit_cache_find(jit, source, name);
    if (e != NULL)
        return 1;

    src_dup = strdup(source);
    name_dup = name != NULL ? strdup(name) : NULL;
    if (src_dup == NULL || (name != NULL && name_dup == NULL)) {
        free(src_dup);
        free(name_dup);
        return 0;
    }

    if (jit->cache_count == jit->cache_cap) {
        size_t new_cap = jit->cache_cap ? jit->cache_cap * 2 : 8;
        MBJSJitCacheEntry *nc = (MBJSJitCacheEntry *)realloc(
            jit->cache, new_cap * sizeof(*nc));
        if (nc == NULL) {
            free(src_dup);
            free(name_dup);
            return 0;
        }
        jit->cache = nc;
        jit->cache_cap = new_cap;
    }

    if (jit->cache_count >= MBJS_JIT_CALL_CACHE_MAX) {
        /* Drop the oldest entry to keep the cache bounded. */
        free(jit->cache[0].source);
        free(jit->cache[0].name);
        if (jit->cache_count > 1)
            memmove(&jit->cache[0], &jit->cache[1],
                    (jit->cache_count - 1) * sizeof(*jit->cache));
        jit->cache_count--;
    }

    slot = jit->cache_count++;
    jit->cache[slot].source = src_dup;
    jit->cache[slot].name = name_dup;
    jit->cache[slot].fn = fn;
    return 1;
}

static MBJSJitHotEntry *jit_hot_add(MBJSJit *jit, const char *name,
                                    const char *source)
{
    MBJSJitHotEntry *e;

    if (jit->hot_count == jit->hot_cap) {
        size_t new_cap = jit->hot_cap ? jit->hot_cap * 2 : 8;
        MBJSJitHotEntry *nh = (MBJSJitHotEntry *)realloc(
            jit->hot, new_cap * sizeof(*nh));
        if (nh == NULL)
            return NULL;
        jit->hot = nh;
        jit->hot_cap = new_cap;
    }
    e = &jit->hot[jit->hot_count++];
    memset(e, 0, sizeof(*e));
    e->name = strdup(name);
    e->source = strdup(source);
    if (e->name == NULL || e->source == NULL) {
        free(e->name);
        free(e->source);
        e->name = NULL;
        e->source = NULL;
        jit->hot_count--;
        return NULL;
    }
    jit->stats.hot_tracked++;
    return e;
}

/* ------------------------------------------------------------------ */
/* Persistent compilation cache (.mbjso)                                */
/* ------------------------------------------------------------------ */

/* FNV-1a 64-bit. Not cryptographic — we only need a stable identity key
 * for (source, engine version, cc flags). */
static uint64_t jit_cache_hash(const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    uint64_t h = 1469598103934665603ULL;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void jit_cache_hash_str(uint64_t *h, const char *s)
{
    const unsigned char *p = (const unsigned char *)(s != NULL ? s : "");
    for (; *p; p++) {
        *h ^= *p;
        *h *= 1099511628211ULL;
    }
}

/* Build the cache key for `source`: hash(source | version | cc_flags | ptr
 * size). The engine version and flags are part of the key so a rebuilt
 * engine or a different toolchain self-invalidates stale .so files. The key
 * is hex-encoded into `out` (17 bytes incl. NUL). */
static void jit_cache_key(const MBJSJit *jit, const char *source, char *out,
                          size_t out_size)
{
    uint64_t h = 1469598103934665603ULL;
    char ver[64];

    snprintf(ver, sizeof(ver), "%d.%d.%d-%zu", MBJS_VERSION_MAJOR,
             MBJS_VERSION_MINOR, MBJS_VERSION_PATCH, sizeof(void *));
    jit_cache_hash_str(&h, source);
    jit_cache_hash_str(&h, ver);
    jit_cache_hash_str(&h, jit->cc_flags);
    snprintf(out, out_size, "%016llx", (unsigned long long)h);
}

/* Try to dlopen a cached shared object for `source`. On success the entry point is
 * returned and the compiled-table bookkeeping is filled in (the cleanup
 * symbol is resolved the same way as a fresh compile). Returns NULL when
 * there is no cache, no hit, or the cached file is unusable (the caller
 * then falls through to a normal compilation). */
#ifdef MBJS_JIT_USE_DLOPEN
static MBJSJitFn jit_disk_load(MBJSJit *jit, const char *source,
                               const char *name, const char *key)
{
    char so_path[1024];
    void *handle;
    MBJSJitFn fn;
    void (*cleanup)(MBJSContext *);

    (void)name;
    if (jit->cache_dir == NULL)
        return NULL;
    snprintf(so_path, sizeof(so_path), "%s/%s" JIT_SHLIB_EXT, jit->cache_dir, key);
    handle = dlopen(so_path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        /* Not cached (or unloadable — treat as a miss, never fatal). */
        jit->stats.cache_disk_misses++;
        return NULL;
    }
    fn = (MBJSJitFn)dlsym(handle, MBJS_JIT_ENTRY);
    if (fn == NULL) {
        dlclose(handle);
        jit->stats.cache_disk_errors++;
        return NULL;
    }
    cleanup = (void (*)(MBJSContext *))dlsym(handle, "mbjs_jit_cleanup");
    /* Record the entry so mbjs_jit_cleanup_all() releases the shim's cached
     * JS value at teardown — same bookkeeping as the compile path. */
    if (jit->compiled_count == jit->compiled_cap) {
        size_t new_cap = jit->compiled_cap ? jit->compiled_cap * 2 : 8;
        MBJSJitCompiled *nc = (MBJSJitCompiled *)realloc(
            jit->compiled, new_cap * sizeof(*nc));
        if (nc == NULL) {
            dlclose(handle);
            jit->stats.cache_disk_errors++;
            return NULL;
        }
        jit->compiled = nc;
        jit->compiled_cap = new_cap;
    }
    if (jit->compiled_count < jit->compiled_cap) {
        MBJSJitCompiled *c = &jit->compiled[jit->compiled_count++];
        c->fn = fn;
        c->cleanup = cleanup;
        c->handle = handle;
    }
    jit->stats.cache_disk_hits++;
    jit_set_empty_err(jit);
    return fn;
}
#else
/* No dlopen on this platform (freestanding/no-libc): the disk cache can
 * never hit, so return NULL and fall through to a normal compile or the
 * interpreter — the same contract as MBJS_JIT_BACKEND_NONE. */
static MBJSJitFn jit_disk_load(MBJSJit *jit, const char *source,
                               const char *name, const char *key)
{
    (void)jit; (void)source; (void)name; (void)key;
    return NULL;
}
#endif /* MBJS_JIT_USE_DLOPEN */

/* Best-effort store of the freshly compiled .so into the persistent cache:
 * mkdir the cache dir, write a temp file, rename over the final name so a
 * concurrent reader never sees a half-written .so. Failures are counted,
 * never fatal. */
static void jit_disk_store(MBJSJit *jit, const char *so_path,
                           const char *key)
{
    char dir[1024], tmp_path[2048], final_path[2048];
    char buf[16384];
    FILE *f, *g;
    size_t n;

    if (jit->cache_dir == NULL)
        return;
    snprintf(dir, sizeof(dir), "%s", jit->cache_dir);
    snprintf(final_path, sizeof(final_path), "%s/%s" JIT_SHLIB_EXT, dir, key);
    snprintf(tmp_path, sizeof(tmp_path), "%s/.%s.tmp%ld", dir, key,
             (long)getpid());

    if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
        jit->stats.cache_disk_errors++;
        return;
    }
    g = fopen(tmp_path, "wb");
    if (g == NULL) {
        jit->stats.cache_disk_errors++;
        return;
    }
    f = fopen(so_path, "rb");
    if (f == NULL) {
        fclose(g);
        remove(tmp_path);
        jit->stats.cache_disk_errors++;
        return;
    }
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (fwrite(buf, 1, n, g) != n) {
            fclose(f);
            fclose(g);
            remove(tmp_path);
            jit->stats.cache_disk_errors++;
            return;
        }
    }
    fclose(f);
    if (fclose(g) != 0 || rename(tmp_path, final_path) != 0) {
        remove(tmp_path);
        jit->stats.cache_disk_errors++;
        return;
    }
    jit->stats.cache_disk_writes++;
}

/* ------------------------------------------------------------------ */
/* The CC backend: runtime C compilation + dlopen                       */
/* ------------------------------------------------------------------ */

static MBJSJitFn jit_compile_cc(MBJSJit *jit, MBJSContext *ctx,
                                const char *source, const char *name)
{
    char safe[64];
    char c_path[1024];
    char so_path[1024];
    char cmd[8192];
    char cc_safe[512];
    char flags_safe[1024];
    char inc_safe[512];
    char c_path_safe[1024];
    char so_path_safe[1024];
    char lib_safe[512];
    char key[17];
    char *esc;
    FILE *f;
    void *handle;
    MBJSJitFn fn;
#ifdef __APPLE__
    const char *shared_flags = "-dynamiclib -undefined dynamic_lookup";
#else
    const char *shared_flags = "-shared";
#endif

    (void)ctx;
    if (!jit->cc_available) {
        jit_seterr(jit, "jit: backend unavailable (no toolchain/dlopen)");
        jit->stats.compile_failed++;
        return NULL;
    }
    if (source == NULL || source[0] == '\0') {
        jit_seterr(jit, "jit: empty source");
        jit->stats.compile_failed++;
        return NULL;
    }

    /* Persistent cache fast path: a previous process already compiled this
     * (source, engine version, cc flags) — dlopen it and skip cc entirely. */
    jit_cache_key(jit, source, key, sizeof(key));
    fn = jit_disk_load(jit, source, name, key);
    if (fn != NULL)
        return fn;

    jit->stats.compile_attempts++;

    esc = jit_escape_c_string(source);
    if (esc == NULL) {
        jit_seterr(jit, "jit: out of memory");
        jit->stats.compile_failed++;
        return NULL;
    }
    jit_sanitize(safe, sizeof(safe), name ? name : "fn");
    snprintf(c_path, sizeof(c_path), "%s/%s.c", jit->tmp_dir, safe);
    snprintf(so_path, sizeof(so_path), "%s/%s" JIT_SHLIB_EXT, jit->tmp_dir, safe);

    f = fopen(c_path, "w");
    if (f == NULL) {
        free(esc);
        jit_seterr(jit, "jit: cannot write %s", c_path);
        jit->stats.compile_failed++;
        return NULL;
    }
    /* The shim is built as a DLL/shared object loaded by this same process.
     * On Windows a DLL cannot bind against the host exe, so the MBJS_*
     * entry points are resolved from the host module at first use via
     * GetModuleHandleA/GetProcAddress. On POSIX the shim links directly. */
#ifdef _WIN32
    fprintf(f,
        "/* generated by mbjs-jit — do not edit */\n"
        "#include <windows.h>\n"
        "#include \"mbjs.h\"\n"
        "static const char src[] = \"%s\";\n"
        "static int inited = 0;\n"
        "static MBJSValue cached_fn;\n"
        "typedef MBJSValue (*jit_eval_t)(MBJSContext *, const char *, size_t,\n"
        "                                const char *, int);\n"
        "typedef MBJSValue (*jit_call_t)(MBJSContext *, MBJSValueConst,\n"
        "                                MBJSValueConst, int, MBJSValueConst *);\n"
        "typedef void (*jit_free_t)(MBJSContext *, MBJSValue);\n"
        "static jit_eval_t j_eval;\n"
        "static jit_call_t j_call;\n"
        "static jit_free_t j_free;\n"
        "static int j_ok;\n"
        "static int j_resolve(void)\n"
        "{\n"
        "    if (j_ok)\n"
        "        return 1;\n"
        "    {\n"
        "        HMODULE h = GetModuleHandleA(NULL);\n"
        "        if (h == NULL)\n"
        "            return 0;\n"
        "        j_eval = (jit_eval_t)(void *)GetProcAddress(h, \"MBJS_Eval\");\n"
        "        j_call = (jit_call_t)(void *)GetProcAddress(h, \"MBJS_Call\");\n"
        "        j_free = (jit_free_t)(void *)GetProcAddress(h, \"MBJS_FreeValue\");\n"
        "        j_ok = (j_eval && j_call && j_free) ? 1 : 0;\n"
        "        return j_ok;\n"
        "    }\n"
        "}\n"
        "MBJS_EXTERN MBJSValue %s(MBJSContext *ctx, MBJSValue this_val,\n"
        "                         int argc, MBJSValue *argv)\n"
        "{\n"
        "    if (!j_resolve())\n"
        "        return MBJS_UNDEFINED; /* host exports missing: caller falls back */\n"
        "    if (!inited) {\n"
        "        MBJSValue v = j_eval(ctx, src, sizeof(src) - 1,\n"
        "                                \"<jit:%s>\", MBJS_EVAL_TYPE_GLOBAL);\n"
        "        if (MBJS_IsException(v))\n"
        "            return v; /* try again on the next call */\n"
        "        cached_fn = v;\n"
        "        inited = 1;\n"
        "    }\n"
        "    return j_call(ctx, cached_fn, this_val, argc, argv);\n"
        "}\n"
        "/* Called by mbjs_jit_cleanup_all() before runtime teardown so the\n"
        " * cached JS function does not trip the engine's GC leak assert. */\n"
        "MBJS_EXTERN void mbjs_jit_cleanup(MBJSContext *ctx)\n"
        "{\n"
        "    if (inited) {\n"
        "        j_free(ctx, cached_fn);\n"
        "        inited = 0;\n"
        "    }\n"
        "}\n",
        esc, MBJS_JIT_ENTRY, safe);
#else
    fprintf(f,
        "/* generated by mbjs-jit — do not edit */\n"
        "#include \"mbjs.h\"\n"
        "static const char src[] = \"%s\";\n"
        "static int inited = 0;\n"
        "static MBJSValue cached_fn;\n"
        "MBJS_EXTERN MBJSValue %s(MBJSContext *ctx, MBJSValue this_val,\n"
        "                         int argc, MBJSValue *argv)\n"
        "{\n"
        "    if (!inited) {\n"
        "        MBJSValue v = MBJS_Eval(ctx, src, sizeof(src) - 1,\n"
        "                                \"<jit:%s>\", MBJS_EVAL_TYPE_GLOBAL);\n"
        "        if (MBJS_IsException(v))\n"
        "            return v; /* try again on the next call */\n"
        "        cached_fn = v;\n"
        "        inited = 1;\n"
        "    }\n"
        "    return MBJS_Call(ctx, cached_fn, this_val, argc, argv);\n"
        "}\n"
        "/* Called by mbjs_jit_cleanup_all() before runtime teardown so the\n"
        " * cached JS function does not trip the engine's GC leak assert. */\n"
        "MBJS_EXTERN void mbjs_jit_cleanup(MBJSContext *ctx)\n"
        "{\n"
        "    if (inited) {\n"
        "        MBJS_FreeValue(ctx, cached_fn);\n"
        "        inited = 0;\n"
        "    }\n"
        "}\n",
        esc, MBJS_JIT_ENTRY, safe);
#endif
    free(esc);
    if (fclose(f) != 0) {
        jit_seterr(jit, "jit: cannot close %s", c_path);
        jit->stats.compile_failed++;
        return NULL;
    }

    /* Bound every interpolated string before building the shell command.
     * The shim does not link the engine: on Windows it resolves MBJS_* from
     * the host module at load; on POSIX it links against libmochiberry. */

    snprintf(cc_safe, sizeof(cc_safe), "%s", jit->cc);
#ifdef _WIN32
    {
        /* cmd.exe mis-tokenizes a command line whose quoted program name
         * is followed by more quoted arguments (it merges them into one
         * token), so invoke the compiler directly, bypassing the shell. */
        char *flagstr = (char *)malloc(strlen(jit->cc_flags) + 1);
        char *argv[40];
        char incflag[512];
        int ac = 0, rc;
        char *tok;
        if (flagstr == NULL) {
            jit_seterr(jit, "jit: out of memory");
            jit->stats.compile_failed++;
            return NULL;
        }
        memcpy(flagstr, jit->cc_flags, strlen(jit->cc_flags) + 1);
        argv[ac++] = (char *)jit->cc;
        for (tok = strtok(flagstr, " "); tok != NULL && ac < 36;
             tok = strtok(NULL, " "))
            argv[ac++] = tok;
        argv[ac++] = (char *)shared_flags;
        snprintf(incflag, sizeof(incflag), "-I%s", jit->inc_dir);
        argv[ac++] = incflag;
        argv[ac++] = (char *)c_path;
        argv[ac++] = (char *)"-o";
        argv[ac++] = (char *)so_path;
        argv[ac] = NULL;
        rc = _spawnvp(_P_WAIT, jit->cc, (const char * const *)argv);
        free(flagstr);
        if (rc != 0) {
            jit_seterr(jit, "jit: %s failed to compile the generated C shim",
                       cc_safe);
            jit->stats.compile_failed++;
            return NULL;
        }
    }
#else
    snprintf(flags_safe, sizeof(flags_safe), "%s", jit->cc_flags);
    snprintf(inc_safe, sizeof(inc_safe), "%s", jit->inc_dir);
    snprintf(lib_safe, sizeof(lib_safe), "%s", jit->lib_dir);
    snprintf(c_path_safe, sizeof(c_path_safe), "%s", c_path);
    snprintf(so_path_safe, sizeof(so_path_safe), "%s", so_path);
    snprintf(cmd, sizeof(cmd),
             "\"%s\" %s %s -I\"%s\" \"%s\" -o \"%s\" 2>&1",
             cc_safe, flags_safe, shared_flags, inc_safe,
             c_path_safe, so_path_safe);
    if (jit_system(cmd) != 0) {
        jit_seterr(jit, "jit: %s failed to compile the generated C shim",
                   cc_safe);
        jit->stats.compile_failed++;
        return NULL;
    }
#endif

#ifdef MBJS_JIT_USE_DLOPEN
    handle = dlopen(so_path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        jit_seterr(jit, "jit: dlopen failed: %s", dlerror());
        jit->stats.compile_failed++;
        return NULL;
    }
    fn = (MBJSJitFn)dlsym(handle, MBJS_JIT_ENTRY);
    if (fn == NULL) {
        jit_seterr(jit, "jit: dlsym(%s) failed", MBJS_JIT_ENTRY);
        dlclose(handle);
        jit->stats.compile_failed++;
        return NULL;
    }
    /* Remove the generated .c unless the caller wants to inspect it. */
    if (getenv("MBJS_JIT_KEEP_C") == NULL)
        remove(c_path);

    /* The handle must stay open as long as `fn` is callable; the scratch
     * dir (with the .so) is removed by mbjs_jit_free(). */
    {
        MBJSJitCompiled *c;
        void (*cleanup)(MBJSContext *);

        if (jit->compiled_count == jit->compiled_cap) {
            size_t new_cap = jit->compiled_cap ? jit->compiled_cap * 2 : 8;
            MBJSJitCompiled *nc = (MBJSJitCompiled *)realloc(
                jit->compiled, new_cap * sizeof(*nc));
            if (nc != NULL) {
                jit->compiled = nc;
                jit->compiled_cap = new_cap;
            }
        }
        cleanup = (void (*)(MBJSContext *))dlsym(handle, "mbjs_jit_cleanup");
        if (jit->compiled_count < jit->compiled_cap) {
            c = &jit->compiled[jit->compiled_count++];
            c->fn = fn;
            c->cleanup = cleanup;
            c->handle = handle;
        }
    }
    /* Persist the freshly compiled .so for the next boot (best effort). */
    jit_disk_store(jit, so_path, key);
    jit->stats.compile_ok++;
    jit_set_empty_err(jit);
    return fn;
#else
    jit_seterr(jit, "jit: dlopen not available on this platform");
    jit->stats.compile_failed++;
    return NULL;
#endif
}

/* ------------------------------------------------------------------ */
/* Tier 0/1: direct machine code (MochiJIT -> TurboJet)               */
/* ------------------------------------------------------------------ */

/* Monotonic microseconds; used only for turbo_compile_us stats. */
static unsigned long jit_now_us(void)
{
#if defined(_WIN32) && defined(MBJS_JIT_USE_DLOPEN)
    LARGE_INTEGER freq, ctr;
    if (!QueryPerformanceFrequency(&freq) || !QueryPerformanceCounter(&ctr))
        return 0;
    return (unsigned long)(ctr.QuadPart / (freq.QuadPart / 1000000));
#elif !defined(_WIN32) && !defined(MBJS_MEM_NO_LIBC)
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long)ts.tv_sec * 1000000UL +
           (unsigned long)(ts.tv_nsec / 1000);
#else
    return 0;
#endif
}

static MBJSTurboProgram *jit_turbo_find(MBJSJit *jit, const char *source,
                                        const char *name)
{
    size_t i;
    for (i = 0; i < jit->turbo_count; i++) {
        MBJSJitTurboEntry *e = &jit->turbo[i];
        if (e->source == NULL)
            continue;
        if (name != NULL && e->name != NULL) {
            if (strcmp(e->name, name) == 0)
                return e->prog;
            continue;
        }
        if (strcmp(e->source, source) == 0)
            return e->prog;
    }
    return NULL;
}

static int jit_turbo_track(MBJSJit *jit, const char *source, const char *name,
                           MBJSTurboProgram *prog)
{
    MBJSJitTurboEntry *e;
    if (jit->turbo_count == jit->turbo_cap) {
        size_t new_cap = jit->turbo_cap ? jit->turbo_cap * 2 : 8;
        MBJSJitTurboEntry *nt = (MBJSJitTurboEntry *)realloc(
            jit->turbo, new_cap * sizeof(*nt));
        if (nt == NULL)
            return 0;
        jit->turbo = nt;
        jit->turbo_cap = new_cap;
    }
    e = &jit->turbo[jit->turbo_count];
    e->source = strdup(source);
    e->name = name != NULL ? strdup(name) : NULL;
    if (e->source == NULL || (name != NULL && e->name == NULL)) {
        free(e->source);
        free(e->name);
        return 0;
    }
    e->prog = prog;
    jit->turbo_count++;
    mbjs_turbo_set_counters(prog, &jit->stats.turbo_calls,
                            &jit->stats.turbo_deopts, &jit->stats.interp_calls);
    return 1;
}

/* Compile-or-find a Tier 0 machine-code program. Returns NULL when the
 * source is outside the supported subset (the caller keeps the CC path). */
static MBJSTurboProgram *jit_turbo_get(MBJSJit *jit, const char *source,
                                       const char *name)
{
    MBJSTurboProgram *prog;
    char err[256];
    unsigned long t0, dt;

    prog = jit_turbo_find(jit, source, name);
    if (prog != NULL)
        return prog;
    if (!mbjs_turbo_available())
        return NULL;

    t0 = jit_now_us();
    prog = mbjs_turbo_compile(source, name, err, sizeof(err));
    dt = jit_now_us() - t0;
    if (prog == NULL) {
        jit->stats.turbo_compile_fails++;
        if (getenv("MBJS_JIT_DEBUG") != NULL)
            fprintf(stderr, "mbjs-jit: turboj skipped %s: %s\n",
                    name != NULL ? name : "<anon>", err);
        return NULL;
    }
    jit->stats.turbo_compiles++;
    jit->stats.turbo_compile_us += dt;
    if (!jit_turbo_track(jit, source, name, prog)) {
        mbjs_turbo_free(prog);
        return NULL;
    }
    return prog;
}

/* Optional external provider (mochijitty): asked before the embedded
 * tiers, so the engine can hand JIT ownership to a module. */
static MBJSExternalJitFn jit_external = NULL;

#if defined(__GNUC__)
extern MBJSJitFn mbjs_mochijitty_compile(MBJSContext *ctx,
                                         const char *source,
                                         const char *name, char *err,
                                         size_t errsz) __attribute__((weak));
#else
extern MBJSJitFn mbjs_mochijitty_compile(MBJSContext *ctx,
                                         const char *source,
                                         const char *name, char *err,
                                         size_t errsz);
#endif

void mbjs_jit_set_external(MBJSExternalJitFn fn)
{
    jit_external = fn;
}

/* Single entry point used by compile/call/observe: external provider first,
 * then direct machine code, then runtime C compilation. */
static MBJSJitFn jit_compile_any(MBJSJit *jit, MBJSContext *ctx,
                                 const char *source, const char *name)
{
    if (jit->allow_external && jit_external != NULL) {
        char xerr[256];
        MBJSJitFn xfn = jit_external(ctx, source, name, xerr, sizeof(xerr));
        if (xfn != NULL) {
            jit->stats.compile_attempts++;
            jit->stats.compile_ok++;
            jit->used_external = 1;
            return xfn;
        }
    }
    if (jit->allow_turbo) {
        MBJSTurboProgram *prog = jit_turbo_get(jit, source, name);
        if (prog != NULL)
            return (MBJSJitFn)mbjs_turbo_entry(prog);
    }
    return jit_compile_cc(jit, ctx, source, name);
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

MBJSJit *mbjs_jit_new(MBJSJitBackend backend, const MBJSJitOptions *opts)
{
    MBJSJit *jit = (MBJSJit *)calloc(1, sizeof(*jit));
    const char *cc = NULL;
    int cc_ok = 0;
    int want_turbo = (backend == MBJS_JIT_BACKEND_AUTO);
    int requested_none = (backend == MBJS_JIT_BACKEND_NONE);

    if (jit == NULL)
        return NULL;

    /* Auto-detect the mochijitty dictionary provider unless the embedder
     * already installed its own external provider. */
    if (jit_external == NULL && mbjs_mochijitty_compile != NULL)
        jit_external = mbjs_mochijitty_compile;

#ifdef MBJS_JIT_USE_DLOPEN
    if (opts != NULL && opts->cc != NULL && opts->cc[0] != '\0')
        cc = opts->cc;
    else
        cc = jit_default_cc();
    cc_ok = jit_probe_cc(cc);
#else
    (void)opts;
    (void)cc;
    cc_ok = 0;
#endif

    if (backend == MBJS_JIT_BACKEND_AUTO)
        backend = cc_ok ? MBJS_JIT_BACKEND_CC : MBJS_JIT_BACKEND_NONE;
    else if (backend == MBJS_JIT_BACKEND_CC && !cc_ok)
        backend = MBJS_JIT_BACKEND_NONE;

    jit->backend = backend;
    jit->cc_available = (backend == MBJS_JIT_BACKEND_CC) && cc_ok;
    /* Tier 0/1 direct code only needs executable memory, not a C compiler. */
    jit->allow_turbo = want_turbo;
    jit->allow_external = !requested_none;
    jit->hot_threshold = (opts != NULL && opts->hot_threshold)
                             ? opts->hot_threshold
                             : 100;

    if (jit->cc_available) {
        jit->cc = strdup(cc);
        jit->cc_flags = strdup((opts != NULL && opts->cc_flags != NULL)
                                   ? opts->cc_flags
                                   : "-O2 -fPIC");
        jit->inc_dir = (char *)calloc(1, 512);
        jit->lib_dir = (char *)calloc(1, 512);
        jit->cache_dir = (opts != NULL && opts->cache_dir != NULL &&
                          opts->cache_dir[0] != '\0')
                             ? strdup(opts->cache_dir) : NULL;
        if (jit->cc == NULL || jit->cc_flags == NULL ||
            jit->inc_dir == NULL || jit->lib_dir == NULL ||
            (opts != NULL && opts->cache_dir != NULL &&
             opts->cache_dir[0] != '\0' && jit->cache_dir == NULL)) {
            free(jit->cc);
            free(jit->cc_flags);
            free(jit->inc_dir);
            free(jit->lib_dir);
            free(jit->cache_dir);
            jit->cc = NULL;
            jit->cc_flags = NULL;
            jit->inc_dir = NULL;
            jit->lib_dir = NULL;
            jit->cache_dir = NULL;
            backend = MBJS_JIT_BACKEND_NONE;
        } else {
            jit_absolutize(jit->inc_dir, 512,
                           (opts != NULL && opts->inc_dir != NULL)
                               ? opts->inc_dir
                               : "dist/include");
            jit_absolutize(jit->lib_dir, 512,
                           (opts != NULL && opts->lib_dir != NULL)
                               ? opts->lib_dir
                               : "dist");
            if (jit_make_scratch(jit, opts != NULL ? opts->tmp_dir : NULL) != 0) {
                /* No scratch space: degrade to interpreter-only. */
                free(jit->cc);
                free(jit->cc_flags);
                free(jit->inc_dir);
                free(jit->lib_dir);
                free(jit->cache_dir);
                jit->cc = NULL;
                jit->cc_flags = NULL;
                jit->inc_dir = NULL;
                jit->lib_dir = NULL;
                jit->cache_dir = NULL;
                backend = MBJS_JIT_BACKEND_NONE;
            }
        }
        if (backend == MBJS_JIT_BACKEND_NONE) {
            jit->backend = MBJS_JIT_BACKEND_NONE;
            jit->cc_available = 0;
            jit->allow_turbo = 0;
        }
    }
    jit_set_empty_err(jit);
    return jit;
}

void mbjs_jit_free(MBJSJit *jit)
{
    size_t i;
    if (jit == NULL)
        return;
    for (i = 0; i < jit->hot_count; i++) {
        free(jit->hot[i].name);
        free(jit->hot[i].source);
    }
    free(jit->hot);
    for (i = 0; i < jit->cache_count; i++) {
        free(jit->cache[i].name);
        free(jit->cache[i].source);
    }
    free(jit->cache);
    for (i = 0; i < jit->turbo_count; i++) {
        free(jit->turbo[i].source);
        free(jit->turbo[i].name);
        mbjs_turbo_free(jit->turbo[i].prog);
    }
    free(jit->turbo);
    /* Unload the compiled shims before the scratch dir is removed:
     * on Windows a loaded DLL cannot be deleted. */
    for (i = 0; i < jit->compiled_count; i++) {
        if (jit->compiled[i].handle != NULL)
            dlclose(jit->compiled[i].handle);
    }
    free(jit->compiled);
    free(jit->cc);
    free(jit->cc_flags);
    free(jit->inc_dir);
    free(jit->lib_dir);
    free(jit->cache_dir);
#ifdef MBJS_JIT_USE_DLOPEN
    if (jit->tmp_dir != NULL) {
        char cmd[640];
        /* Remove the scratch dir (best effort; the loaded .so stays mapped
         * until the process exits, which is what keeps `fn` valid). */
#ifdef _WIN32
        snprintf(cmd, sizeof(cmd), "rd /s /q \"%s\"", jit->tmp_dir);
#else
        snprintf(cmd, sizeof(cmd), "rm -rf \"%s\"", jit->tmp_dir);
#endif
        if (jit_system(cmd) != 0) {
            /* best effort only: a leftover scratch dir is harmless */
        }
    }
#endif
    free(jit->tmp_dir);
    free(jit);
}

const char *mbjs_jit_backend_name(const MBJSJit *jit)
{
    if (jit == NULL)
        return "none";
    return jit->backend == MBJS_JIT_BACKEND_CC ? "cc" : "none";
}

MBJSJitTier mbjs_jit_tier(const MBJSJit *jit)
{
    if (jit == NULL)
        return MBJS_JIT_TIER_NONE;
    if (jit->used_external)
        return MBJS_JIT_TIER_MOCHIJITTY;
    if (jit->stats.turbo_compiles > 0)
        return MBJS_JIT_TIER_TURBO;
    if (jit->backend == MBJS_JIT_BACKEND_NONE)
        return MBJS_JIT_TIER_NONE;
    if (jit->stats.compile_ok > 0 || jit->stats.cache_disk_hits > 0)
        return MBJS_JIT_TIER_CC;
    return MBJS_JIT_TIER_NONE;
}

const char *mbjs_jit_tier_name(const MBJSJit *jit)
{
    switch (mbjs_jit_tier(jit)) {
    case MBJS_JIT_TIER_MOCHI:
        return "mochijitty";
    case MBJS_JIT_TIER_TURBO:
        return "turbojet";
    case MBJS_JIT_TIER_CC:
        return "cc";
    case MBJS_JIT_TIER_MOCHIJITTY:
        return "mochijitty";
    default:
        return "none";
    }
}

const char *mbjs_jit_last_error(const MBJSJit *jit)
{
    return jit != NULL ? jit->last_error : "jit: NULL";
}

MBJSJitFn mbjs_jit_compile(MBJSJit *jit, MBJSContext *ctx, const char *source,
                           const char *name)
{
    if (jit == NULL)
        return NULL;
    if (jit->backend != MBJS_JIT_BACKEND_CC &&
        !(jit->allow_external && jit_external != NULL) &&
        !jit->allow_turbo) {
        jit_seterr(jit, "jit: backend is \"none\" (interpreter only)");
        jit->stats.compile_failed++;
        return NULL;
    }
    return jit_compile_any(jit, ctx, source, name);
}

MBJSValue mbjs_jit_call(MBJSJit *jit, MBJSContext *ctx, const char *source,
                        const char *name, MBJSValue this_val, int argc,
                        MBJSValue *argv)
{
    MBJSJitCacheEntry *e;
    MBJSJitFn fn = NULL;
    MBJSValue fn_val, ret;

    if (jit == NULL || source == NULL) {
        /* No JIT / no source: cannot even run the interpreter fallback. */
        if (ctx != NULL)
            return MBJS_ThrowTypeError(ctx, "mbjs_jit_call: bad args");
        return MBJS_UNDEFINED;
    }

    if (jit->backend == MBJS_JIT_BACKEND_CC ||
        (jit->allow_external && jit_external != NULL) ||
        jit->allow_turbo) {
        /* Fast path: a previously compiled fn for this source. The first
         * call compiles (mochijitty dictionary, direct code, or cc + dlopen)
         * and caches; hot loops then dispatch straight to native code. */
        e = jit_cache_find(jit, source, name);
        if (e != NULL) {
            jit->stats.cache_hits++;
            jit->stats.native_calls++;
            return e->fn(ctx, this_val, argc, argv);
        }
        fn = jit_compile_any(jit, ctx, source, name);
        if (fn != NULL) {
            jit->stats.native_calls++;
            jit_cache_store(jit, source, name, fn);
            return fn(ctx, this_val, argc, argv);
        }
    }
    /* Interpreter fallback: evaluate the source and call it. */
    jit->stats.interp_calls++;
    fn_val = MBJS_Eval(ctx, source, strlen(source),
                       name ? name : "<jit-fallback>", MBJS_EVAL_TYPE_GLOBAL);
    if (MBJS_IsException(fn_val))
        return fn_val;
    ret = MBJS_Call(ctx, fn_val, this_val, argc, argv);
    MBJS_FreeValue(ctx, fn_val);
    return ret;
}

MBJSJitFn mbjs_jit_observe(MBJSJit *jit, MBJSContext *ctx, const char *source,
                           const char *name)
{
    MBJSJitHotEntry *e;
    const char *key = name ? name : source;

    if (jit == NULL || source == NULL)
        return NULL;
    e = jit_hot_find(jit, key);
    if (e == NULL)
        e = jit_hot_add(jit, key, source);
    if (e == NULL)
        return NULL;
    e->count++;
    if (e->fn != NULL) {
        jit->stats.native_calls++;
        return e->fn;
    }
    if (e->failed)
        return NULL;
    if (e->count < jit->hot_threshold)
        return NULL;
    e->fn = jit_compile_any(jit, ctx, e->source, e->name);
    if (e->fn != NULL) {
        jit->stats.hot_compiled++;
        jit->stats.native_calls++;
        /* Share the native fn with the call-path cache. */
        jit_cache_store(jit, e->source, e->name, e->fn);
        return e->fn;
    }
    e->failed = 1;
    return NULL;
}

void mbjs_jit_cleanup_all(MBJSJit *jit, MBJSContext *ctx)
{
    size_t i;
    if (jit == NULL || ctx == NULL)
        return;
    for (i = 0; i < jit->compiled_count; i++) {
        if (jit->compiled[i].cleanup != NULL)
            jit->compiled[i].cleanup(ctx);
        /* The shim guards with its own `inited` flag, and mbjs_jit_free()
         * needs compiled[] to stay intact so it can unload the module —
         * do not drop the entries here. */
    }
    for (i = 0; i < jit->turbo_count; i++)
        mbjs_turbo_cleanup(jit->turbo[i].prog, ctx);
}

MBJSJitStats mbjs_jit_stats(const MBJSJit *jit)
{
    MBJSJitStats s;
    memset(&s, 0, sizeof(s));
    if (jit != NULL)
        s = jit->stats;
    return s;
}
