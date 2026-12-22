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

#include "mbjs.h"
#include "mbjs-libc.h"
#include "mbjs-mem.h"
#include "mbcc.h"

#define PROG_NAME "mbvm"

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
           "                Compiled Code) C99 listing and exit (one input)\n"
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

/* --emit-mbcc: assemble the .mbc into a compilable .mbcc C99 listing. */
static int emit_mbcc_mbc(VmEnv *env, const char *path, const char *out_path)
{
    uint8_t *buf = NULL;
    MBJSValue val;
    FILE *fo;
    char cname[128];
    int rc;

    if (load_mbc(env, path, &buf, &val) != 0)
        return 1;
    cname_from_path(path, cname, sizeof(cname));
    fo = fopen(out_path, "w");
    if (!fo) {
        fprintf(stderr, PROG_NAME ": cannot write '%s'\n", out_path);
        MBJS_FreeValue(env->ctx, val);
        free(buf);
        return 1;
    }
    rc = mbcc_emit_function(env->ctx, fo, val, path, cname);
    fclose(fo);
    MBJS_FreeValue(env->ctx, val);
    free(buf);
    if (rc != 0) {
        fprintf(stderr, PROG_NAME ": failed to emit %s\n", out_path);
        return 1;
    }
    fprintf(stderr, PROG_NAME ": wrote %s\n", out_path);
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
    const char *emit_mbcc_path = NULL;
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
        if (verbose) {
            const char *mname = mode == RUN_JIT ? "jit" :
                                mode == RUN_AOT ? "aot" : "image";
            fprintf(stderr,
                    PROG_NAME ": mode=%s runtime=%s files=%d mochilli=%s%s\n",
                    mname, isolated ? "isolated" : "shared", nfiles,
                    mochilli_mode >= 0 ? MBJS_MochiLLIName(mochilli_mode) : "auto",
                    flag_info ? " info" : (emit_mbcc_path ? " emit-mbcc" : ""));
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
                    if (emit_mbcc_mbc(&own, path, emit_mbcc_path) != 0)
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
                    if (emit_mbcc_mbc(&shared, path, emit_mbcc_path) != 0)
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
