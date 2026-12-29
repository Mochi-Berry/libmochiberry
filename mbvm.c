/*
 * mbvm.c — MochiVM: the MochiBerry bytecode runner.
 *
 * mbvm runs MochiBerry bytecode images (.mbc, produced by `mbjsc -b`).
 * It reads .mbc files ONLY: source files, C files and other formats are
 * rejected — compile them first (`mbjsc -b -o prog.mbc prog.js`), or emit
 * the compilable .mbcc listing with `mbjsc --mbcc`.
 *
 *   mbvm prog.mbc                 run the bytecode image (interpreter + tier 0)
 *   mbvm --jit prog.mbc           JIT tier: per-function native code at run time
 *                                 (TurboJet whole-program hook + MochiLLI)
 *   mbvm --aot prog.mbc           AOT image: run as a precompiled bytecode
 *                                 binary (JIT tiers off, deterministic)
 *   mbvm --isolated prog.mbc      isolated run: own runtime + arena + context
 *                                 per module, no host module loader
 *   mbvm --no-isolated a.mbc b.mbc   shared runtime/context (default): globals
 *                                 set by a.mbc are visible to b.mbc, host
 *                                 modules (std/os/bjson) are loadable
 *
 * Every runtime is backed by an MBJSMemArena (mbjs-mem): a deterministic,
 * non-GC arena allocator. The arena is passed as the engine's allocator
 * through MBJS_NewRuntime2(); at exit it is audited so a leaked handle fails
 * the run instead of leaking silently.
 *
 * Per-function tiers follow the same selector as the interpreter and the
 * standalone binary: MochiLLI tier 0 (threaded + copy-and-patch) and the
 * TurboJet whole-program hook (MBJS_TURBO_WHOLE=1) are chosen in
 * MBJS_CallInternal; --mochilli/--no-mochilli and --jit/--aot steer them.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#ifdef _WIN32
#include <process.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "mbjs.h"
#include "mbjs-libc.h"
#include "mbjs-mem.h"
#include "mbcc.h"
#include "mbc-container.h"

#define PROG_NAME "mbvm"
#ifdef _WIN32
#define MBVM_EXE_SUFFIX ".exe"
#else
#define MBVM_EXE_SUFFIX ""
#endif

typedef enum RunMode {
    RUN_IMAGE, /* default: bytecode image, engine per-function tiers */
    RUN_JIT,   /* --jit: JIT tier forced on                          */
    RUN_AOT,   /* --aot: AOT image, runtime JIT tiers off            */
} RunMode;

static void help(void)
{
    printf("MochiVM (mbvm) version %s\n"
           "usage: " PROG_NAME " [options] program.mbc [args...]\n"
           "\n"
           "mbvm runs .mbc bytecode images only (compile first:\n"
           "  mbjsc -b -o program.mbc program.js).\n"
           "\n"
           "options are:\n"
           "  --jit         JIT tier: compile functions to native code at run\n"
           "                time (TurboJet whole-program hook + MochiLLI)\n"
           "  --aot         AOT image: run the bytecode as a precompiled image\n"
           "                with the runtime JIT tiers off (deterministic)\n"
           "  --isolated    isolated run: every .mbc gets its own runtime,\n"
           "                arena and context; no host module loader\n"
           "  --no-isolated non-isolated run (default): all .mbc inputs share\n"
           "                one runtime/context and may load host modules\n"
           "  --mochilli[=full|off|auto]\n"
           "                MochiLLI tier 0: 'full' = use it first, 'off' =\n"
           "                100%% pure stack interpreter, 'auto' = TurboJet\n"
           "                first (default: auto)\n"
           "  --no-mochilli same as --mochilli=off\n"
           "  --mem-limit N set the arena memory budget to N bytes (0=unlimited)\n"
           "  --superset N  select a MochiBerry language superset (Takegawa TGPM)\n"
           "  --stack N     set the JS stack limit to N bytes\n"
           "  --no-await    do not await top-level promises\n"
           "  --info        print module info (image size/fnv1a, functions,\n"
           "                MochiLLI-native vs bytecode-image) and exit\n"
           "  --emit-mbcc FILE\n"
           "                assemble the loaded .mbc into a .mbcc (MochiBerry\n"
           "                Compiled Code) C99 listing and exit (one input;\n"
           "                FILE may be '-' for stdout)\n"
           "  --emit-mbc FILE\n"
           "                write the .mbc as an MBC1 container (upgrades\n"
           "                legacy raw images; FILE may be '-')\n"
           "  --obj         also compile the emitted .mbcc to <base>.o (--cc)\n"
           "  --native      also compile the emitted .mbcc to a standalone\n"
           "                MochiLLI-native runner <base>[.exe] (gcc/clang)\n"
           "  --engine      also compile the emitted .mbcc into an engine AOT\n"
           "                binary <base>-engine[.exe] (-DMBCC_MAIN\n"
           "                -DMBCC_ENGINE, linked against the engine sources in\n"
           "                $MBJS_ENGINE_DIR or the current directory, or\n"
           "                $MBJS_LIB when set)\n"
           "  --cc NAME     compiler for --obj/--native: gcc (default), clang,\n"
           "                mcc, mochicc (mcc/mochicc from $MCC/$MOCHICC or\n"
           "                /e/mochicc)\n"
           "  --run         after --native/--engine, execute the built binary\n"
           "  --no-cache    force --engine to rebuild even on a cache hit\n"
           "                (env MBVM_NO_CACHE=1 has the same effect)\n"
           "  -v --verbose  print the selected mode/runtime to stderr\n"
           "  --version     print the mbvm version\n"
           "  -h --help     show this help\n",
           MBJS_GetVersion());
}

static void mbvm_setenv(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

/* Only .mbc bytecode images are accepted as input. */
static int is_mbc_file(const char *path)
{
    size_t n = strlen(path);
    return n > 4 && strcmp(path + n - 4, ".mbc") == 0;
}

static uint8_t *read_file(const char *path, size_t *plen)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long sz;

    if (!f) {
        fprintf(stderr, PROG_NAME ": cannot open '%s'\n", path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    buf = (uint8_t *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    buf[sz] = 0;
    *plen = (size_t)sz;
    fclose(f);
    return buf;
}

/* One runtime + arena + context bundle. In isolated mode each input file
 * gets its own bundle; in non-isolated mode they all share one. */
typedef struct VmEnv {
    MBJSMemArena arena;
    MBJSRuntime *rt;
    MBJSContext *ctx;
    int mochilli_mode;
    const char *superset;
    size_t mem_limit;
    size_t stack_size;
    int isolated;
} VmEnv;

static int env_open(VmEnv *env)
{
    mbjs_mem_arena_init(&env->arena, 0);
    mbjs_mem_arena_set_limit(&env->arena, env->mem_limit);
    env->rt = MBJS_NewRuntime2(mbjs_mem_mf(), &env->arena);
    if (!env->rt) {
        fprintf(stderr, PROG_NAME ": failed to create runtime\n");
        mbjs_mem_arena_destroy(&env->arena);
        return -1;
    }
    mbjs_std_init_handlers(env->rt);
    MBJS_SetMaxStackSize(env->rt, env->stack_size);
    if (env->mochilli_mode >= 0) {
        if (MBJS_SetMochiLLI(env->rt, env->mochilli_mode) < 0) {
            fprintf(stderr, PROG_NAME ": bad --mochilli mode\n");
            return -1;
        }
    }
    if (env->superset) {
        if (MBJS_SetSuperset(env->rt, env->superset) < 0) {
            fprintf(stderr, PROG_NAME ": unknown superset '%s'\n", env->superset);
            return -1;
        }
    }
    if (!env->isolated) {
        /* non-isolated: host modules (std/os/bjson) are loadable. */
        MBJS_SetModuleLoaderFunc2(env->rt, NULL, mbjs_module_loader,
                                  mbjs_module_check_attributes, NULL);
    }
    env->ctx = MBJS_NewContext(env->rt);
    if (!env->ctx) {
        fprintf(stderr, PROG_NAME ": failed to create context\n");
        return -1;
    }
    mbjs_std_add_helpers(env->ctx, 0, NULL);
    return 0;
}

static int env_close(VmEnv *env)
{
    int ret = 0;

    if (env->ctx)
        MBJS_FreeContext(env->ctx);
    if (env->rt)
        MBJS_FreeRuntime(env->rt);
    env->ctx = NULL;
    env->rt = NULL;
    /* Arena audit: any still-TAKEN handle is a leak we turn into a failure. */
    if (mbjs_mem_arena_audit(&env->arena).taken > 0) {
        fprintf(stderr, PROG_NAME ": arena leak detected (%zu taken handles)\n",
                mbjs_mem_arena_audit(&env->arena).taken);
        ret = -1;
    }
    mbjs_mem_arena_destroy(&env->arena);
    return ret;
}

/* Load one .mbc image and return the deserialized value + buffer. */
static int load_mbc(VmEnv *env, const char *path, uint8_t **out_buf,
                    MBJSValue *out_val)
{
    uint8_t *buf;
    size_t buf_len = 0;
    MBJSValue val;

    *out_buf = NULL;
    *out_val = MBJS_UNDEFINED;
    buf = read_file(path, &buf_len);
    if (!buf)
        return 1;
    if (buf_len < 8) {
        fprintf(stderr, PROG_NAME ": '%s' is too small to be an .mbc image\n", path);
        free(buf);
        return 1;
    }
    val = MBJS_ReadObject(env->ctx, buf, buf_len, MBJS_READ_OBJ_BYTECODE);
    if (MBJS_IsException(val)) {
        mbjs_std_dump_error(env->ctx);
        free(buf);
        return 1;
    }
    if (!MBJS_IsFunction(env->ctx, val) &&
        MBJS_VALUE_GET_TAG(val) != MBJS_TAG_FUNCTION_BYTECODE &&
        MBJS_VALUE_GET_TAG(val) != MBJS_TAG_MODULE) {
        fprintf(stderr, PROG_NAME ": '%s' is not a function/module image\n", path);
        MBJS_FreeValue(env->ctx, val);
        free(buf);
        return 1;
    }
    *out_buf = buf;
    *out_val = val;
    return 0;
}

/* --info: describe the .mbc module without running it. */
static int info_mbc(VmEnv *env, const char *path)
{
    uint8_t *buf = NULL;
    MBJSValue val;
    size_t raw_len = 0;
    uint8_t *raw = read_file(path, &raw_len);

    if (raw) {
        const uint8_t *payload = NULL;
        size_t payload_len = 0;
        const char *reason = NULL;
        if (mbc1_is_cmochi_bundle(raw, raw_len)) {
            printf("container: cmochicode AOT bundle (MBC1 magic, bundle layout), %zu bytes, not a bytecode container\n", raw_len);
        } else if (mbc_is_mbc2(raw, raw_len)) {
            printf("container: MBC2 (not supported by this mbvm yet), %zu bytes\n", raw_len);
        } else if (mbc1_is_container(raw, raw_len)) {
            if (mbc1_unwrap(raw, raw_len, &payload, &payload_len, &reason) == 0)
                printf("container: MBC1 sectioned, %zu bytes, CODE payload %zu bytes, bc_version %u, crc32 ok\n",
                       raw_len, payload_len, (unsigned)payload[0]);
            else
                printf("container: MBC1 damaged: %s\n", reason ? reason : "?");
        } else {
            printf("container: legacy raw payload, %zu bytes (pre-MBC1, still runnable)\n",
                   raw_len);
        }
        free(raw);
    }
    if (load_mbc(env, path, &buf, &val) != 0)
        return 1;
    mbcc_info_function(stdout, env->ctx, val, path);
    MBJS_FreeValue(env->ctx, val);
    free(buf);
    return 0;
}

/* Turn a path into a C identifier prefix for the .mbcc module name. */
static void cname_from_path(const char *path, char *out, size_t n)
{
    const char *base = path, *p;
    size_t o = 0;

    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
    }
    while (*base && *base != '.' && o + 1 < n) {
        unsigned char c = (unsigned char)*base++;
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c - 'A' + 'a');
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            c = '_';
        out[o++] = (char)c;
    }
    out[o] = 0;
    if (o == 0 || (out[0] >= '0' && out[0] <= '9')) {
        memmove(out + 2, out, o + 1);
        out[0] = 'm';
        out[1] = '_';
    }
}

/* --emit-mbcc: assemble the .mbc into a compilable .mbcc C99 listing.
 * out_path "-" writes to stdout (no progress line). */
static int emit_mbcc_mbc(VmEnv *env, const char *path, const char *out_path)
{
    uint8_t *buf = NULL;
    MBJSValue val;
    FILE *fo;
    char cname[128];
    int rc, to_stdout = !strcmp(out_path, "-");

    if (load_mbc(env, path, &buf, &val) != 0)
        return 1;
    cname_from_path(path, cname, sizeof(cname));
    fo = to_stdout ? stdout : fopen(out_path, "w");
    if (!fo) {
        fprintf(stderr, PROG_NAME ": cannot write '%s'\n", out_path);
        MBJS_FreeValue(env->ctx, val);
        free(buf);
        return 1;
    }
    rc = mbcc_emit_function(env->ctx, fo, val, path, cname);
    if (!to_stdout)
        fclose(fo);
    MBJS_FreeValue(env->ctx, val);
    free(buf);
    if (rc != 0) {
        fprintf(stderr, PROG_NAME ": failed to emit %s\n", out_path);
        return 1;
    }
    if (!to_stdout)
        fprintf(stderr, PROG_NAME ": wrote %s\n", out_path);
    return 0;
}

/* ---- compile helpers for --obj / --native ----------------------------- */

static int file_exists(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (!f)
        return 0;
    fclose(f);
    return 1;
}

static int copy_file(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb"), *out;
    char buf[8192];
    size_t n;

    if (!in)
        return 1;
    out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return 1;
    }
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            fclose(in);
            fclose(out);
            return 1;
        }
    }
    fclose(in);
    fclose(out);
    return 0;
}

/* Replace a trailing suffix of `path` with `suffix` into `out`. */
static void path_swap_ext(const char *path, const char *ext, const char *suffix,
                          char *out, size_t cap)
{
    size_t n = strlen(path), el = strlen(ext);
    if (n > el && !strcmp(path + n - el, ext))
        n -= el;
    if (n >= cap)
        n = cap - 1;
    memcpy(out, path, n);
    out[n] = 0;
    if (strlen(out) + strlen(suffix) + 1 < cap)
        strcat(out, suffix);
}

#ifdef _WIN32
/* Find `name` on PATH (Windows ';' separated); writes the full path. */
static int resolve_on_path(const char *name, char *out, size_t cap)
{
    const char *path, *p;

    if (strchr(name, '/') || strchr(name, '\\')) {
        snprintf(out, cap, "%s", name);
        return file_exists(name) ? 0 : 1;
    }
    path = getenv("PATH");
    p = path;
    while (p && *p) {
        const char *semi = strchr(p, ';');
        const char *start = p;
        size_t len = semi ? (size_t)(semi - p) : strlen(p);
        char cand[1024];

        while (len > 0 && (*start == '"' || *start == ' ')) { start++; len--; }
        while (len > 0 && (start[len - 1] == '"' || start[len - 1] == ' ')) len--;
        if (len > 0 && len < sizeof(cand) - 16) {
            snprintf(cand, sizeof(cand), "%.*s/%s", (int)len, start, name);
            if (file_exists(cand)) {
                snprintf(out, cap, "%s", cand);
                return 0;
            }
            snprintf(cand, sizeof(cand), "%.*s/%s.exe", (int)len, start, name);
            if (file_exists(cand)) {
                snprintf(out, cap, "%s", cand);
                return 0;
            }
        }
        if (!semi)
            break;
        p = semi + 1;
    }
    return 1;
}
#endif

/* Run a child process by argv (no shell): args go to the compiler verbatim,
 * so spaces, Windows paths and MSYS paths all survive. PATH lookup is done by
 * the OS, which sees the Windows-form PATH the runtime handed us. */
static int run_argv(char *const argv[], int verbose)
{
    int i;

    if (verbose) {
        fprintf(stderr, PROG_NAME ": $");
        for (i = 0; argv[i]; i++)
            fprintf(stderr, " %s", argv[i]);
        fprintf(stderr, "\n");
    }
#ifdef _WIN32
    {
        /* Resolve the executable ourselves: the CRT _spawnvp lookup returns
         * -1 for PATH entries on this toolchain, while fopen/_spawnv on the
         * resolved path works. */
        char resolved[1200];
        const char *exe = argv[0];
        intptr_t rc;
        if (resolve_on_path(argv[0], resolved, sizeof(resolved)) == 0)
            exe = resolved;
        rc = _spawnv(_P_WAIT, exe, (const char *const *)argv);
        if (rc == 0)
            return 0;
        if (rc < 0) {
            fprintf(stderr, PROG_NAME ": cannot execute '%s'\n", argv[0]);
            return 1;
        }
        return (int)rc;
    }
#else
    {
        pid_t pid = fork();
        int st = 0;
        if (pid == 0) {
            execvp(argv[0], argv);
            _exit(127);
        }
        if (pid < 0) {
            fprintf(stderr, PROG_NAME ": cannot fork for '%s'\n", argv[0]);
            return 1;
        }
        if (waitpid(pid, &st, 0) < 0)
            return 1;
        return (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 0 : 1;
    }
#endif
}

/* Compile a .mbcc into an object file with the selected C compiler. */
static int compile_mbcc_obj(const char *mbcc, const char *out_o, const char *cc,
                            int verbose)
{
    if (!strcmp(cc, "mcc") || !strcmp(cc, "mochicc")) {
        char tmp[2048];
        const char *exe;
        int rc;

        /* mcc/mochicc expect a .c input file name. */
        snprintf(tmp, sizeof(tmp), "%s.mbcc_unit.c", out_o);
        if (copy_file(mbcc, tmp) != 0) {
            fprintf(stderr, PROG_NAME ": cannot stage %s for %s\n", mbcc, cc);
            return 1;
        }
        if (!strcmp(cc, "mcc")) {
            char *argv[8];
            exe = getenv("MCC");
            if (!exe || !*exe)
#ifdef _WIN32
                exe = "E:/mochicc/mcc.exe";
#else
                exe = "mcc";
#endif
            argv[0] = (char *)exe;
            argv[1] = tmp;
            argv[2] = "-ofmt";
            argv[3] = "obj";
            argv[4] = "-o";
            argv[5] = (char *)out_o;
            argv[6] = NULL;
            rc = run_argv(argv, verbose);
        } else {
            char *argv[9];
            exe = getenv("MOCHICC");
            if (!exe || !*exe)
#ifdef _WIN32
                exe = "E:/mochicc/mochicc.exe";
#else
                exe = "mochicc";
#endif
            argv[0] = (char *)exe;
            argv[1] = "cc";
            argv[2] = tmp;
            argv[3] = "-o";
            argv[4] = (char *)out_o;
            argv[5] = "-c";
            argv[6] = NULL;
            rc = run_argv(argv, verbose);
        }
        remove(tmp);
        return rc;
    }
    /* gcc, clang or any gcc-style compiler path given via --cc. */
    {
        char *argv[12];
        argv[0] = (char *)cc;
        argv[1] = "-x";
        argv[2] = "c";
        argv[3] = "-O2";
        argv[4] = "-c";
        argv[5] = (char *)mbcc;
        argv[6] = "-o";
        argv[7] = (char *)out_o;
        argv[8] = NULL;
        return run_argv(argv, verbose);
    }
}

/* Compile a .mbcc into the standalone MochiLLI-native runner. */
static int compile_mbcc_native(const char *mbcc, const char *out_exe,
                               const char *cc, int verbose)
{
    char *argv[12];

    if (!strcmp(cc, "mcc") || !strcmp(cc, "mochicc")) {
        fprintf(stderr,
                PROG_NAME ": --native needs a gcc-style compiler (mcc/mochicc "
                "cannot pass -DMBCC_MAIN); use --obj\n");
        return 1;
    }
    argv[0] = (char *)cc;
    argv[1] = "-x";
    argv[2] = "c";
    argv[3] = "-DMBCC_MAIN";
    argv[4] = "-O2";
    argv[5] = (char *)mbcc;
    argv[6] = "-o";
    argv[7] = (char *)out_exe;
    argv[8] = NULL;
    return run_argv(argv, verbose);
}

/* Engine AOT: compile a .mbcc with -DMBCC_MAIN -DMBCC_ENGINE, linked either
 * against $MBJS_LIB or the engine sources in $MBJS_ENGINE_DIR / cwd. */
static const char *const mbcc_engine_srcs[] = {
    "dtoa.c", "libregexp.c", "libunicode.c", "mbjs.c", "mbjs-libc.c",
    "mbjs-mem.c", "mbjs-jit.c", "mbjs-turboj.c", "mbjs-llvm.c",
    "mbjs-superset.c", "mbts.c", "mbjs-opt.c", "mb-lli.c", "mb-lli-cp.c",
    "mb-lli-mbjs.c"
};

/* ---- engine-AOT cache -------------------------------------------------
 * <out>-engine.exe.cache holds fnv1a64 of: compiler name, .mbcc bytes,
 * engine dir, and every engine source file (or $MBJS_LIB) used to link. */
static uint64_t mbvm_hash_bytes(uint64_t h, const void *data, size_t n)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static int mbvm_hash_file(const char *path, uint64_t *h)
{
    FILE *f = fopen(path, "rb");
    char buf[8192];
    size_t n;
    long sz;

    if (!f)
        return 1;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    rewind(f);
    *h = mbvm_hash_bytes(*h, &sz, sizeof(sz));
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        *h = mbvm_hash_bytes(*h, buf, n);
    fclose(f);
    return 0;
}

static uint64_t engine_cache_key(const char *mbcc, const char *cc,
                                 const char *dir, const char *lib)
{
    uint64_t h = 1469598103934665603ULL;
    int i, nsrc = (int)(sizeof(mbcc_engine_srcs) / sizeof(mbcc_engine_srcs[0]));

    h = mbvm_hash_bytes(h, "mbcc-engine-cache-v1", 20);
    h = mbvm_hash_bytes(h, cc, strlen(cc) + 1);
    h = mbvm_hash_bytes(h, dir, strlen(dir) + 1);
    if (mbvm_hash_file(mbcc, &h) != 0)
        return 0;
    if (lib && *lib) {
        if (mbvm_hash_file(lib, &h) != 0)
            return 0;
    } else {
        for (i = 0; i < nsrc; i++) {
            char p[1400];
            snprintf(p, sizeof(p), "%s/%s", dir, mbcc_engine_srcs[i]);
            if (mbvm_hash_file(p, &h) != 0)
                continue; /* optional/missing source */
        }
    }
    return h ? h : 1;
}

static int engine_cache_lookup(const char *out_exe, uint64_t key)
{
    char sp[1400], line[128];
    unsigned long long v;
    FILE *f;

    if (!file_exists(out_exe))
        return 0;
    snprintf(sp, sizeof(sp), "%s.cache", out_exe);
    f = fopen(sp, "r");
    if (!f)
        return 0;
    if (!fgets(line, sizeof(line), f)) {
        fclose(f);
        return 0;
    }
    fclose(f);
    if (sscanf(line, "mbcc-cache-v1 %llx", &v) != 1)
        return 0;
    return (uint64_t)v == key;
}

static void engine_cache_store(const char *out_exe, uint64_t key)
{
    char sp[1400];
    FILE *f;

    snprintf(sp, sizeof(sp), "%s.cache", out_exe);
    f = fopen(sp, "w");
    if (!f)
        return;
    fprintf(f, "mbcc-cache-v1 %016llx\n", (unsigned long long)key);
    fclose(f);
}

static int compile_mbcc_engine(const char *mbcc, const char *out_exe,
                               const char *cc, int verbose, int no_cache)
{
    const char *dir = getenv("MBJS_ENGINE_DIR");
    const char *lib = getenv("MBJS_LIB");
    char include_arg[1200];
    char *argv[64];
    char paths[32][1200];
    char *pool[32];
    int argc = 0, np = 0, i, nsrc;
    int rc;
    uint64_t cache_key = 0;

    if (!dir || !*dir)
        dir = ".";
    if (!strcmp(cc, "mcc") || !strcmp(cc, "mochicc")) {
        fprintf(stderr, PROG_NAME ": --engine needs a gcc-style compiler\n");
        return 1;
    }
    /* the engine headers must be reachable */
    {
        FILE *h;
        char hdr[1400];
        snprintf(hdr, sizeof(hdr), "%s/mbjs-libc.h", dir);
        h = fopen(hdr, "rb");
        if (!h) {
            fprintf(stderr,
                    PROG_NAME ": --engine: no engine sources in '%s' "
                    "(set MBJS_ENGINE_DIR or run from the engine repo)\n", dir);
            return 1;
        }
        fclose(h);
    }
    if (!no_cache)
        cache_key = engine_cache_key(mbcc, cc, dir, lib);
    if (cache_key && engine_cache_lookup(out_exe, cache_key)) {
        fprintf(stderr, PROG_NAME ": --engine cache hit (%s)\n", out_exe);
        return 0;
    }
    snprintf(include_arg, sizeof(include_arg), "-I%s", dir);
    argv[argc++] = (char *)cc;
    argv[argc++] = "-std=c11";
    argv[argc++] = "-O1";
    argv[argc++] = "-D_GNU_SOURCE";
    argv[argc++] = "-DMBCC_MAIN";
    argv[argc++] = "-DMBCC_ENGINE";
    argv[argc++] = include_arg;
    argv[argc++] = "-x";
    argv[argc++] = "c";
    argv[argc++] = (char *)mbcc;
    argv[argc++] = "-x";
    argv[argc++] = "none";
    if (lib && *lib) {
        argv[argc++] = (char *)lib;
        argv[argc++] = "-lm";
    } else {
        nsrc = (int)(sizeof(mbcc_engine_srcs) / sizeof(mbcc_engine_srcs[0]));
        for (i = 0; i < nsrc; i++) {
            char p[1200];
            FILE *f;
            snprintf(p, sizeof(p), "%s/%s", dir, mbcc_engine_srcs[i]);
            f = fopen(p, "rb");
            if (!f) {
                if (!strcmp(mbcc_engine_srcs[i], "mbjs-mulch.c"))
                    continue;
                fprintf(stderr, PROG_NAME ": --engine: missing engine source '%s'\n", p);
                return 1;
            }
            fclose(f);
            if (np >= 32 || argc + 4 >= 64)
                break;
            snprintf(paths[np], sizeof(paths[np]), "%s", p);
            pool[np] = paths[np];
            argv[argc++] = pool[np];
            np++;
        }
        argv[argc++] = "-lm";
#ifdef _WIN32
        argv[argc++] = "-lws2_32";
#endif
    }
    argv[argc++] = "-o";
    argv[argc++] = (char *)out_exe;
    argv[argc] = NULL;
    rc = run_argv(argv, verbose);
    if (rc == 0 && cache_key)
        engine_cache_store(out_exe, cache_key);
    return rc;
}

/* Execute a freshly built binary, inheriting stdout/stderr. */
static int run_built(const char *exe, int verbose)
{
    char *argv[2];
    argv[0] = (char *)exe;
    argv[1] = NULL;
    return run_argv(argv, verbose);
}

/* --emit-mbcc [+ --obj / --native / --engine] [+ --run]: assemble and
 * optionally compile/run. */
static int mbcc_pipeline(VmEnv *env, const char *mbc, const char *mbcc_out,
                         int do_obj, int do_native, int do_engine,
                         int do_run, int no_cache, const char *cc, int verbose)
{
    char base[1024], out[1200], run_path[1200];

    run_path[0] = 0;
    if (emit_mbcc_mbc(env, mbc, mbcc_out) != 0)
        return 1;
    if (!do_obj && !do_native && !do_engine)
        return 0;
    if (!strcmp(mbcc_out, "-")) {
        fprintf(stderr, PROG_NAME ": --obj/--native need a file for --emit-mbcc, not '-'\n");
        return 1;
    }
    path_swap_ext(mbcc_out, ".mbcc", "", base, sizeof(base));
    if (do_obj) {
        snprintf(out, sizeof(out), "%s.o", base);
        if (compile_mbcc_obj(mbcc_out, out, cc, verbose) != 0 || !file_exists(out)) {
            fprintf(stderr, PROG_NAME ": %s compile failed for %s\n", cc, mbcc_out);
            return 1;
        }
        fprintf(stderr, PROG_NAME ": wrote %s\n", out);
    }
    if (do_native) {
        snprintf(out, sizeof(out), "%s%s", base, MBVM_EXE_SUFFIX);
        if (compile_mbcc_native(mbcc_out, out, cc, verbose) != 0 || !file_exists(out)) {
            fprintf(stderr, PROG_NAME ": native compile failed for %s\n", mbcc_out);
            return 1;
        }
        fprintf(stderr, PROG_NAME ": wrote %s (standalone MochiLLI runner: %s <fn> [int args])\n",
                out, out);
        snprintf(run_path, sizeof(run_path), "%s", out);
    }
    if (do_engine) {
        snprintf(out, sizeof(out), "%s-engine%s", base, MBVM_EXE_SUFFIX);
        if (compile_mbcc_engine(mbcc_out, out, cc, verbose, no_cache) != 0 ||
            !file_exists(out)) {
            fprintf(stderr, PROG_NAME ": engine AOT compile failed for %s\n", mbcc_out);
            return 1;
        }
        fprintf(stderr, PROG_NAME ": wrote %s (engine AOT binary, %s)\n",
                out, out);
        snprintf(run_path, sizeof(run_path), "%s", out);
    }
    if (do_run && run_path[0])
        return run_built(run_path, verbose);
    return 0;
}

/* Load one .mbc image and run it in env. Returns 0 on success. */
static int run_mbc(VmEnv *env, const char *path, RunMode mode, bool do_await,
                   int script_argc, char **script_argv)
{
    uint8_t *buf;
    size_t buf_len = 0;
    MBJSValue val;
    int ret = 0;

    (void)script_argc;
    (void)script_argv;
    if (!is_mbc_file(path)) {
        fprintf(stderr,
                PROG_NAME ": '%s' is not a .mbc bytecode file\n"
                "  mbvm runs .mbc images only; compile it first:\n"
                "    mbjsc -b -o %s.mbc %s\n",
                path, path, path);
        return 1;
    }
    buf = read_file(path, &buf_len);
    if (!buf)
        return 1;
    if (buf_len < 8) {
        fprintf(stderr, PROG_NAME ": '%s' is too small to be an .mbc image\n", path);
        free(buf);
        return 1;
    }

    if (mode == RUN_JIT) {
        /* JIT tier: make sure the whole-program TurboJet hook is active
         * regardless of an inherited MBJS_TURBO_WHOLE=0. */
        mbvm_setenv("MBJS_TURBO_WHOLE", "1");
    } else if (mode == RUN_AOT) {
        /* AOT image: runtime JIT tiers off, only the bytecode image and the
         * interpreter (plus MochiLLI tier 0 when enabled) run. */
        mbvm_setenv("MBJS_TURBO_WHOLE", "0");
    }

    val = MBJS_ReadObject(env->ctx, buf, buf_len, MBJS_READ_OBJ_BYTECODE);
    if (MBJS_IsException(val)) {
        mbjs_std_dump_error(env->ctx);
        free(buf);
        return 1;
    }
    if (!MBJS_IsFunction(env->ctx, val) &&
        MBJS_VALUE_GET_TAG(val) != MBJS_TAG_FUNCTION_BYTECODE &&
        MBJS_VALUE_GET_TAG(val) != MBJS_TAG_MODULE) {
        fprintf(stderr, PROG_NAME ": '%s' is not a function/module image\n", path);
        MBJS_FreeValue(env->ctx, val);
        free(buf);
        return 1;
    }
    {
        MBJSValue res = MBJS_EvalFunction(env->ctx, val);
        if (MBJS_IsException(res)) {
            mbjs_std_dump_error(env->ctx);
            free(buf);
            return 1;
        }
        if (!MBJS_IsException(res) && do_await) {
            MBJSValue awaited = mbjs_std_await(env->ctx, res);
            if (MBJS_IsException(awaited)) {
                mbjs_std_dump_error(env->ctx);
                ret = 1;
            }
            MBJS_FreeValue(env->ctx, awaited);
        } else {
            MBJS_FreeValue(env->ctx, res);
        }
    }
    free(buf);
    return ret;
}

int main(int argc, char **argv)
{
    int optind = 1;
    RunMode mode = RUN_IMAGE;
    int mode_jit = 0, mode_aot = 0;
    int isolated = 0;        /* default: non-isolated (shared runtime) */
    int flag_info = 0, verbose = 0;
    int compile_obj = 0, compile_native = 0, compile_engine = 0;
    int flag_run = 0, no_cache = 0;
    const char *cc = "gcc";
    const char *emit_mbcc_path = NULL;
    const char *emit_mbc_path = NULL;
    char default_mbcc[1200];
    int mochilli_mode = -1;
    const char *superset = NULL;
    size_t mem_limit = 0, stack_size = MBJS_DEFAULT_STACK_SIZE;
    bool do_await = true;
    int ret = 0;
    VmEnv shared;
    int shared_open = 0;

    while (optind < argc) {
        const char *arg = argv[optind++];
        if (!strcmp(arg, "-h") || !strcmp(arg, "--help")) {
            help();
            return 0;
        } else if (!strcmp(arg, "--version")) {
            printf("MochiVM (mbvm) version %s\n", MBJS_GetVersion());
            return 0;
        } else if (!strcmp(arg, "--info")) {
            flag_info = 1;
        } else if (!strcmp(arg, "-v") || !strcmp(arg, "--verbose")) {
            verbose = 1;
        } else if (!strcmp(arg, "--emit-mbcc")) {
            if (optind >= argc) { fprintf(stderr, PROG_NAME ": missing file for --emit-mbcc\n"); return 1; }
            emit_mbcc_path = argv[optind++];
        } else if (!strcmp(arg, "--emit-mbc")) {
            if (optind >= argc) { fprintf(stderr, PROG_NAME ": missing file for --emit-mbc\n"); return 1; }
            emit_mbc_path = argv[optind++];
        } else if (!strcmp(arg, "--obj")) {
            compile_obj = 1;
        } else if (!strcmp(arg, "--native")) {
            compile_native = 1;
        } else if (!strcmp(arg, "--engine")) {
            compile_engine = 1;
        } else if (!strcmp(arg, "--run")) {
            flag_run = 1;
        } else if (!strcmp(arg, "--no-cache")) {
            no_cache = 1;
        } else if (!strcmp(arg, "--cc")) {
            if (optind >= argc) { fprintf(stderr, PROG_NAME ": missing value for --cc\n"); return 1; }
            cc = argv[optind++];
        } else if (!strncmp(arg, "--cc=", 5)) {
            cc = arg + 5;
        } else if (!strcmp(arg, "--jit")) {
            mode_jit = 1;
        } else if (!strcmp(arg, "--aot")) {
            mode_aot = 1;
        } else if (!strcmp(arg, "--isolated")) {
            isolated = 1;
        } else if (!strcmp(arg, "--no-isolated")) {
            isolated = 0;
        } else if (!strcmp(arg, "--no-await")) {
            do_await = false;
        } else if (!strcmp(arg, "--mochilli")) {
            mochilli_mode = MBJS_MOCHILLI_FULL;
        } else if (!strncmp(arg, "--mochilli=", 11)) {
            const char *v = arg + 11;
            if (!strcmp(v, "auto"))
                mochilli_mode = MBJS_MOCHILLI_AUTO;
            else if (!strcmp(v, "full") || !strcmp(v, "on") || !strcmp(v, "1"))
                mochilli_mode = MBJS_MOCHILLI_FULL;
            else if (!strcmp(v, "off") || !strcmp(v, "pure") ||
                     !strcmp(v, "stack") || !strcmp(v, "0") ||
                     !strcmp(v, "no"))
                mochilli_mode = MBJS_MOCHILLI_OFF;
            else {
                fprintf(stderr, PROG_NAME ": --mochilli expects 'full', 'off' or 'auto'\n");
                return 1;
            }
        } else if (!strcmp(arg, "--no-mochilli")) {
            mochilli_mode = MBJS_MOCHILLI_OFF;
        } else if (!strcmp(arg, "--mem-limit")) {
            if (optind >= argc) { fprintf(stderr, PROG_NAME ": missing value for --mem-limit\n"); return 1; }
            mem_limit = (size_t)strtoull(argv[optind++], NULL, 0);
        } else if (!strcmp(arg, "--stack")) {
            if (optind >= argc) { fprintf(stderr, PROG_NAME ": missing value for --stack\n"); return 1; }
            stack_size = (size_t)strtoull(argv[optind++], NULL, 0);
        } else if (!strcmp(arg, "--superset")) {
            if (optind >= argc) { fprintf(stderr, PROG_NAME ": missing value for --superset\n"); return 1; }
            superset = argv[optind++];
        } else if (!strncmp(arg, "--superset=", 11)) {
            superset = arg + 11;
        } else if (arg[0] == '-') {
            fprintf(stderr, PROG_NAME ": unknown option '%s'\n", arg);
            return 1;
        } else {
            /* first non-option: the program image; the rest are script args */
            optind--;
            break;
        }
    }

    if (mode_jit && mode_aot) {
        fprintf(stderr, PROG_NAME ": --jit and --aot are mutually exclusive\n");
        return 1;
    }
    if (mode_jit)
        mode = RUN_JIT;
    else if (mode_aot)
        mode = RUN_AOT;

    if (optind >= argc) {
        help();
        return 1;
    }
    {
        int nfiles = argc - optind;
        int f;

        /* Validate every input up front so a bad argument never starts a
         * partial run. */
        for (f = 0; f < nfiles; f++) {
            if (!is_mbc_file(argv[optind + f])) {
                fprintf(stderr,
                        PROG_NAME ": '%s' is not a .mbc bytecode file\n"
                        "  mbvm runs .mbc images only; compile it first:\n"
                        "    mbjsc -b -o %s.mbc %s\n",
                        argv[optind + f], argv[optind + f], argv[optind + f]);
                return 1;
            }
        }

        if (emit_mbcc_path && nfiles != 1) {
            fprintf(stderr, PROG_NAME ": --emit-mbcc takes exactly one .mbc input\n");
            return 1;
        }
        if ((compile_obj || compile_native || compile_engine) && nfiles != 1) {
            fprintf(stderr, PROG_NAME ": --obj/--native/--engine take exactly one .mbc input\n");
            return 1;
        }
        if (flag_run && !(compile_native || compile_engine)) {
            fprintf(stderr, PROG_NAME ": --run needs --native or --engine\n");
            return 1;
        }
        if ((no_cache = no_cache || (getenv("MBVM_NO_CACHE") && getenv("MBVM_NO_CACHE")[0] == '1'))) {
            /* env switch folded into the flag */
        }


        /* --emit-mbc: produce a runnable .mbc (copy for .mbc, extract the
         * embedded mbcc_image[] for .mbcc). */
        if (emit_mbc_path) {
            size_t ilen = 0;
            uint8_t *img = read_file(argv[optind], &ilen);
            if (!img)
                return 1;
            if (!mbc1_is_container(img, ilen)) {
                /* upgrade legacy raw / extracted images to MBC1 on emit */
                size_t wrapped_len = 0;
                uint8_t *wrapped = mbc1_wrap(img, ilen, &wrapped_len);
                if (!wrapped) { free(img); return 1; }
                free(img);
                img = wrapped;
                ilen = wrapped_len;
            }
            if (!strcmp(emit_mbc_path, "-")) {
                if (fwrite(img, 1, ilen, stdout) != ilen) {
                    free(img);
                    return 1;
                }
            } else {
                FILE *of = fopen(emit_mbc_path, "wb");
                if (!of) {
                    fprintf(stderr, PROG_NAME ": cannot write '%s'\n", emit_mbc_path);
                    free(img);
                    return 1;
                }
                if (fwrite(img, 1, ilen, of) != ilen) {
                    fclose(of);
                    free(img);
                    return 1;
                }
                fclose(of);
                fprintf(stderr, PROG_NAME ": wrote %s (%zu bytes)\n", emit_mbc_path, ilen);
            }
            free(img);
            if (!(compile_obj || compile_native || compile_engine))
                return 0;
        }

        if ((compile_obj || compile_native || compile_engine) && !emit_mbcc_path) {
            /* default: assemble next to the .mbc (<name>.mbc -> <name>.mbcc) */
            path_swap_ext(argv[optind], ".mbc", ".mbcc", default_mbcc,
                          sizeof(default_mbcc));
            emit_mbcc_path = default_mbcc;
        }
        if (verbose) {
            const char *mname = mode == RUN_JIT ? "jit" :
                                mode == RUN_AOT ? "aot" : "image";
            fprintf(stderr,
                    PROG_NAME ": mode=%s runtime=%s files=%d mochilli=%s%s\n",
                    mname, isolated ? "isolated" : "shared", nfiles,
                    mochilli_mode >= 0 ? MBJS_MochiLLIName(mochilli_mode) : "auto",
                    flag_info ? " info" :
                    (emit_mbcc_path ? " emit-mbcc" : ""));
        }

        memset(&shared, 0, sizeof(shared));
        shared.mochilli_mode = mochilli_mode;
        shared.superset = superset;
        shared.mem_limit = mem_limit;
        shared.stack_size = stack_size;
        shared.isolated = isolated;

        if (!isolated) {
            if (env_open(&shared) != 0)
                return 1;
            shared_open = 1;
        }

        for (f = 0; f < nfiles; f++) {
            const char *path = argv[optind + f];
            if (isolated) {
                VmEnv own;
                memset(&own, 0, sizeof(own));
                own.mochilli_mode = mochilli_mode;
                own.superset = superset;
                own.mem_limit = mem_limit;
                own.stack_size = stack_size;
                own.isolated = 1;
                if (env_open(&own) != 0) {
                    ret = 1;
                    break;
                }
                if (flag_info) {
                    if (info_mbc(&own, path) != 0)
                        ret = 1;
                } else if (emit_mbcc_path) {
                    if (mbcc_pipeline(&own, path, emit_mbcc_path, compile_obj,
                                      compile_native, compile_engine, flag_run,
                                      no_cache, cc, verbose) != 0)
                        ret = 1;
                } else if (run_mbc(&own, path, mode, do_await, 0, NULL) != 0) {
                    ret = 1;
                }
                if (env_close(&own) != 0)
                    ret = 1;
            } else {
                if (flag_info) {
                    if (info_mbc(&shared, path) != 0)
                        ret = 1;
                } else if (emit_mbcc_path) {
                    if (mbcc_pipeline(&shared, path, emit_mbcc_path, compile_obj,
                                      compile_native, compile_engine, flag_run,
                                      no_cache, cc, verbose) != 0)
                        ret = 1;
                } else if (run_mbc(&shared, path, mode, do_await, 0, NULL) != 0) {
                    ret = 1;
                }
            }
        }

        if (shared_open) {
            if (env_close(&shared) != 0)
                ret = 1;
        }
    }
    return ret;
}
