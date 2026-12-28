/*
 * mbjs stand alone interpreter
 *
 * Copyright (c) 2017-2021 Fabrice Bellard
 * Copyright (c) 2017-2021 Charlie Gordon
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <inttypes.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__) && !defined(__wasi__)
#include <sys/resource.h>
#endif
#if !defined(_WIN32) && !defined(__wasi__) && !defined(EMSCRIPTEN)
#include <sys/resource.h>
#endif
#if !defined(_WIN32) && !defined(EMSCRIPTEN) && !defined(__wasi__)
#include <sys/resource.h>
#endif

#include "cutils.h"
#include "mbjs.h"
#include "mbjs-mochijitty.h"
#include "mbjs-libc.h"
#include "mbts.h"

#if defined(MBJS_BUILD_MOCHINODE) && __has_include("mochinode_fused.h")
#include "mochinode_fused.h"
#endif
#if defined(MBJS_BUILD_MOCHIOSSL)
#include "mochiossil.h"
#include "mochitls.h"
#endif

#ifdef MBJS_USE_MIMALLOC
#include <mimalloc.h>
#endif

extern const uint8_t mbjsc_standalone[];
extern const uint32_t mbjsc_standalone_size;

/* native C REPL (mbjs-repl.c); takes MBJSContext** so .reset can rebuild it */
int mbjs_repl_run(MBJSContext **pctx, int autoline, int autoclean, int typestricty);
/* context factory (mbjs-cli.c) used by the REPL's .reset */
MBJSContext *MBJS_NewCustomContext(MBJSRuntime *rt);

#if defined(EMSCRIPTEN) || defined(__wasi__)
// Standalone executables (the --compile option and detecting/running an
// executable with appended bytecode) can't work in these environments.
#define emscripten_or_wasi 1
#else
#define emscripten_or_wasi 0
#endif

static int mbjs__argc;
static char **mbjs__argv;

static void mbjs_cli_leak_handler(MBJSRuntime *rt, size_t bytes,
                                   size_t blocks, void *opaque)
{
    (void)rt;
    (void)opaque;
    fprintf(stderr, "mbjs: memory leak detected: %zu bytes in %zu block%s\n",
            bytes, blocks, blocks == 1 ? "" : "s");
}

// Must match standalone.js
#define TRAILER_SIZE 12
static const char trailer_magic[] = "mbjs2";
static const int trailer_magic_size = sizeof(trailer_magic) - 1;
static const int trailer_size = TRAILER_SIZE;

static bool is_standalone(const char *exe)
{
    FILE *exe_f = fopen(exe, "rb");
    if (!exe_f)
        return false;
    if (fseek(exe_f, -trailer_size, SEEK_END) < 0)
        goto fail;
    uint8_t buf[TRAILER_SIZE];
    if (fread(buf, 1, trailer_size, exe_f) != trailer_size)
        goto fail;
    fclose(exe_f);
    return !memcmp(buf, trailer_magic, trailer_magic_size);
fail:
    fclose(exe_f);
    return false;
}

static MBJSValue load_standalone_module(MBJSContext *ctx)
{
    MBJSModuleDef *m;
    MBJSValue obj, val;
    obj = MBJS_ReadObject(ctx, mbjsc_standalone, mbjsc_standalone_size, MBJS_READ_OBJ_BYTECODE);
    if (MBJS_IsException(obj))
        goto exception;
    assert(MBJS_VALUE_GET_TAG(obj) == MBJS_TAG_MODULE);
    if (MBJS_ResolveModule(ctx, obj) < 0) {
        MBJS_FreeValue(ctx, obj);
        goto exception;
    }
    if (mbjs_module_set_import_meta(ctx, obj, false, true) < 0) {
        MBJS_FreeValue(ctx, obj);
        goto exception;
    }
    val = MBJS_EvalFunction(ctx, MBJS_DupValue(ctx, obj));
    val = mbjs_std_await(ctx, val);

    if (MBJS_IsException(val)) {
        MBJS_FreeValue(ctx, obj);
    exception:
        mbjs_std_dump_error(ctx);
        exit(1);
    }
    MBJS_FreeValue(ctx, val);

    m = MBJS_VALUE_GET_PTR(obj);
    MBJS_FreeValue(ctx, obj);
    return MBJS_GetModuleNamespace(ctx, m);
}

static int eval_buf(MBJSContext *ctx, const void *buf, int buf_len,
                    const char *filename, int eval_flags,
                    int already_stripped)
{
    bool use_realpath;
    MBJSValue val;
    int ret;

    /* --superset=typescript (or a .ts/.tsx/.mts/.cts filename): erase type
       syntax before the engine ever sees the source. Line numbers in errors
       are preserved by the eraser. */
    {
        const char *sbuf = (const char *)buf;
        int slen = buf_len;
        char *js = NULL;
        if (!already_stripped && buf_len > 0 &&
            (mbts_superset || mbts_is_ts_filename(filename))) {
            const char *diag = NULL;
            int dline = 0, dcol = 0;
            size_t jslen = 0;
            int is_tsx = (filename && strstr(filename, ".tsx")) ? 1 : 0;
            MBTSStatus st =
                mbts_strip((const char *)buf, (size_t)buf_len, is_tsx,
                           &diag, &dline, &dcol, &js, &jslen);
            if (st == MBTS_DIAG) {
                fprintf(stderr, "%s:%d:%d: TypeScript: %s\n",
                        filename, dline, dcol,
                        diag ? diag : "unsupported syntax");
                return -1;
            }
            if (st == MBTS_OK && js) {
                sbuf = js;
                slen = (int)jslen;
                if (filename && strstr(filename, ".ts")) {
                    FILE *df = fopen("E:/tmp/mbnj/cli_stripped.js", "wb");
                    if (df) { fwrite(js, 1, jslen, df); fclose(df); }
                }
            }
            /* OOM: fall through with the original source (will fail with a
               clear syntax error rather than a mysterious crash) */
        }
        if ((eval_flags & MBJS_EVAL_TYPE_MASK) == MBJS_EVAL_TYPE_MODULE) {
            /* for the modules, we compile then run to be able to set
               import.meta */
            val = MBJS_Eval(ctx, sbuf, slen, filename,
                      eval_flags | MBJS_EVAL_FLAG_COMPILE_ONLY);
            if (!MBJS_IsException(val)) {
                // ex. "<cmdline>" pr "/dev/stdin"
                use_realpath =
                    !(*filename == '<' || !strncmp(filename, "/dev/", 5));
                if (mbjs_module_set_import_meta(ctx, val, use_realpath, true) < 0) {
                    mbjs_std_dump_error(ctx);
                    ret = -1;
                    goto end;
                }
                val = MBJS_EvalFunction(ctx, val);
            }
            val = mbjs_std_await(ctx, val);
        } else {
            val = MBJS_Eval(ctx, sbuf, slen, filename, eval_flags);
        }
        if (js)
            MBTS_Free(js);
        if (MBJS_IsException(val)) {
            mbjs_std_dump_error(ctx);
            ret = -1;
        } else {
            ret = 0;
        }
        goto end;
    }
end:
    MBJS_FreeValue(ctx, val);
    return ret;
}

/* Strip TS type syntax from a loaded file buffer in place.
   Returns 1 if the buffer was replaced, 0 if untouched, -1 on a TS
   diagnostic (already printed). */
static int mbts_strip_file_buffer(MBJSContext *ctx, uint8_t **pbuf,
                                  size_t *plen, const char *filename)
{
    const char *diag = NULL;
    int dline = 0, dcol = 0;
    size_t jslen = 0;
    char *js = NULL;
    int is_tsx = (filename && strstr(filename, ".tsx")) ? 1 : 0;
    MBTSStatus st = mbts_strip((const char *)*pbuf, *plen, is_tsx,
                               &diag, &dline, &dcol, &js, &jslen);
    if (st == MBTS_DIAG) {
        fprintf(stderr, "%s:%d:%d: TypeScript: %s\n",
                filename, dline, dcol, diag ? diag : "unsupported syntax");
        return -1;
    }
    if (st == MBTS_OK && js) {
        /* mbts_strip allocates with plain malloc(); the runtime buffer must
           be freed with the engine allocator (MBJS_FreeRuntime walks the
           arena), so copy into an mbjs_malloc()'d block instead of handing
           the malloc()'d pointer to mbjs_free(). */
        uint8_t *nbuf = mbjs_malloc(ctx, jslen + 1);
        if (!nbuf) {
            MBTS_Free(js);
            return 0;
        }
        memcpy(nbuf, js, jslen);
        nbuf[jslen] = '\0';
        MBTS_Free(js);
        mbjs_free(ctx, *pbuf);
        *pbuf = nbuf;
        *plen = jslen;
        if (filename && strstr(filename, ".ts")) {
            FILE *df = fopen("E:/tmp/mbnj/cli_stripped.js", "wb");
            if (df) { fwrite(nbuf, 1, jslen, df); fclose(df); }
        }
        return 1;
    }
    return 0;
}

static int eval_file(MBJSContext *ctx, const char *filename, int module)
{
    uint8_t *buf;
    int ret, eval_flags;
    size_t buf_len;
    int stripped = 0;

    buf = mbjs_load_file(ctx, &buf_len, filename);
    if (!buf) {
        perror(filename);
        exit(1);
    }

    /* TS superset must be erased BEFORE module detection: the detector
       parses the buffer as JS, so raw TS-only syntax (`export = A;`,
       `enum`, interface ...) would be misread as a script. */
    if (buf_len > 0 &&
        (mbts_superset || mbts_is_ts_filename(filename))) {
        int r = mbts_strip_file_buffer(ctx, &buf, &buf_len, filename);
        if (r < 0)
            return -1;
        if (r > 0)
            stripped = 1;
    }

    if (module < 0) {
        module = (mbjs__has_suffix(filename, ".mjs") ||
                  MBJS_DetectModule((const char *)buf, buf_len));
    }
    if (module)
        eval_flags = MBJS_EVAL_TYPE_MODULE;
    else
        eval_flags = MBJS_EVAL_TYPE_GLOBAL;
    ret = eval_buf(ctx, buf, buf_len, filename, eval_flags, stripped);
    mbjs_free(ctx, buf);
    return ret;
}

static int64_t parse_limit(const char *arg) {
    char *p;
    unsigned long unit = 1024; /* default to traditional KB */
    double d = strtod(arg, &p);

    if (p == arg) {
        fprintf(stderr, "Invalid limit: %s\n", arg);
        return -1;
    }

    if (*p) {
        switch (*p++) {
        case 'b': case 'B': unit = 1UL <<  0; break;
        case 'k': case 'K': unit = 1UL << 10; break; /* IEC kibibytes */
        case 'm': case 'M': unit = 1UL << 20; break; /* IEC mebibytes */
        case 'g': case 'G': unit = 1UL << 30; break; /* IEC gigibytes */
        default:
            fprintf(stderr, "Invalid limit: %s, unrecognized suffix, only k,m,g are allowed\n", arg);
            return -1;
        }
        if (*p) {
            fprintf(stderr, "Invalid limit: %s, only one suffix allowed\n", arg);
            return -1;
        }
    }

    return (int64_t)(d * unit);
}

static MBJSValue mbjs_gc(MBJSContext *ctx, MBJSValueConst this_val,
                     int argc, MBJSValueConst *argv)
{
    MBJS_RunGC(MBJS_GetRuntime(ctx));
    return MBJS_UNDEFINED;
}

static MBJSValue mbjs_navigator_get_userAgent(MBJSContext *ctx, MBJSValueConst this_val)
{
    char version[32];
    snprintf(version, sizeof(version), "MochiBerry/%s", MBJS_GetVersion());
    return MBJS_NewString(ctx, version);
}

static const MBJSCFunctionListEntry navigator_proto_funcs[] = {
    MBJS_CGETSET_DEF2("userAgent", mbjs_navigator_get_userAgent, NULL, MBJS_PROP_CONFIGURABLE | MBJS_PROP_ENUMERABLE),
    MBJS_PROP_STRING_DEF("[Symbol.toStringTag]", "Navigator", MBJS_PROP_CONFIGURABLE),
};

/* Fresh realm in the same runtime: new context, own intrinsics/global.
   Exposed for test262 $262.createRealm; returns the realm global object. */
static MBJSValue mbjs_create_realm(MBJSContext *ctx, MBJSValueConst this_val,
                                   int argc, MBJSValueConst *argv)
{
    MBJSContext *rctx = MBJS_NewCustomContext(MBJS_GetRuntime(ctx));
    if (!rctx)
        return MBJS_ThrowOutOfMemory(ctx);
    mbjs_load_patches(rctx, NULL);
    return MBJS_GetGlobalObject(rctx);
}

static MBJSValue mbjs_htmldda_call(MBJSContext *ctx, MBJSValueConst this_val,
                                   int argc, MBJSValueConst *argv)
{
    /* document.all-like: callable, returns null (matches run-test262 host) */
    return MBJS_NULL;
}

static MBJSValue mbjs_make_htmldda(MBJSContext *ctx, MBJSValueConst this_val,
                                   int argc, MBJSValueConst *argv)
{
    MBJSValue obj = MBJS_NewCFunction(ctx, mbjs_htmldda_call, "all", 0);
    if (!MBJS_IsException(obj))
        MBJS_SetIsHTMLDDA(ctx, obj);
    return obj;
}

static MBJSValue mbjs_eval_script(MBJSContext *ctx, MBJSValueConst this_val,
                                  int argc, MBJSValueConst *argv)
{
    const char *str;
    size_t len;
    MBJSValue ret;
    if (!argc || !MBJS_IsString(argv[0]))
        return MBJS_ThrowTypeError(ctx, "evalScript: string expected");
    str = MBJS_ToCStringLen(ctx, &len, argv[0]);
    if (!str)
        return MBJS_EXCEPTION;
    ret = MBJS_Eval(ctx, str, len, "<evalScript>", MBJS_EVAL_TYPE_GLOBAL);
    MBJS_FreeCString(ctx, str);
    return ret;
}

static const MBJSCFunctionListEntry global_obj[] = {
    MBJS_CFUNC_DEF("gc", 0, mbjs_gc),
    MBJS_CFUNC_DEF("__mbjsCreateRealm", 0, mbjs_create_realm),
    MBJS_CFUNC_DEF("__mbjsIsHTMLDDA", 0, mbjs_make_htmldda),
    MBJS_CFUNC_DEF("__mbjsEvalScript", 1, mbjs_eval_script),
};

/* also used to initialize the worker context */
MBJSContext *MBJS_NewCustomContext(MBJSRuntime *rt)
{
    MBJSContext *ctx;
    ctx = MBJS_NewContext(rt);
    if (!ctx)
        return NULL;
    /* system modules */
    mbjs_init_module_std(ctx, "mbjs:std");
    mbjs_init_module_os(ctx, "mbjs:os");
    mbjs_init_module_bjson(ctx, "mbjs:bjson");
#if defined(MBJS_BUILD_MOCHINODE) && __has_include("mochinode_fused.h")
    /* libmochiberry bridges fused into the engine (dynalib + net + sqlite).
     * Only present when the fused source layer is built in. */
    mbjs_init_module_dynalib(ctx, "mbjs:mochinode_dynalib");
    mbjs_init_module_net(ctx, "mbjs:mochinode_net");
    mbjs_init_module_sqlite(ctx, "mbjs:mochinode_sqlite");
    /* MBABI1 addon bridge (dinac-built .dll/.so) + global dynalib() backend. */
    mbjs_init_module_mochiaddon(ctx, "mbjs:mochinode_mochiaddon");
#endif
#if defined(MBJS_BUILD_MOCHIOSSL)
    /* OpenSSL EVP crypto backend; mochicrypto is the same module (the
       BCrypt original's name) so both shim names connect. */
    mbjs_init_module_mochiossil(ctx, "mbjs:mochiossil");
    mbjs_init_module_mochiossil(ctx, "mbjs:mochicrypto");
    /* OpenSSL TLS + TCP transport behind mochitls (Node tls) / mochiws (ws). */
    mbjs_init_module_mochitls(ctx, "mbjs:mochitls");
#endif

    MBJSValue global = MBJS_GetGlobalObject(ctx);
    MBJS_SetPropertyFunctionList(ctx, global, global_obj, countof(global_obj));
    MBJSValue args = MBJS_NewArray(ctx);
    int i;
    for(i = 0; i < mbjs__argc; i++) {
        MBJS_SetPropertyUint32(ctx, args, i, MBJS_NewString(ctx, mbjs__argv[i]));
    }
    MBJS_SetPropertyStr(ctx, global, "execArgv", args);
    MBJS_SetPropertyStr(ctx, global, "argv0", MBJS_NewString(ctx, mbjs__argv[0]));
    MBJSValue navigator_proto = MBJS_NewObject(ctx);
    MBJS_SetPropertyFunctionList(ctx, navigator_proto, navigator_proto_funcs, countof(navigator_proto_funcs));
    MBJSValue navigator = MBJS_NewObjectProto(ctx, navigator_proto);
    MBJS_DefinePropertyValueStr(ctx, global, "navigator", navigator, MBJS_PROP_CONFIGURABLE | MBJS_PROP_ENUMERABLE);
    MBJS_FreeValue(ctx, global);
    MBJS_FreeValue(ctx, navigator_proto);

    return ctx;
}

struct trace_malloc_data {
    uint8_t *base;
};

static inline unsigned long long mbjs_trace_malloc_ptr_offset(uint8_t *ptr,
                                                struct trace_malloc_data *dp)
{
    return ptr - dp->base;
}

static void MBJS_PRINTF_FORMAT_ATTR(2, 3) mbjs_trace_malloc_printf(void *opaque, MBJS_PRINTF_FORMAT const char *fmt, ...)
{
    va_list ap;
    int c;

    va_start(ap, fmt);
    while ((c = *fmt++) != '\0') {
        if (c == '%') {
            /* only handle %p and %zd */
            if (*fmt == 'p') {
                uint8_t *ptr = va_arg(ap, void *);
                if (ptr == NULL) {
                    printf("NULL");
                } else {
                    printf("H%+06lld.%zd",
                           mbjs_trace_malloc_ptr_offset(ptr, opaque),
                           mbjs__malloc_usable_size(ptr));
                }
                fmt++;
                continue;
            }
            if (fmt[0] == 'z' && fmt[1] == 'd') {
                size_t sz = va_arg(ap, size_t);
                printf("%zd", sz);
                fmt += 2;
                continue;
            }
        }
        putc(c, stdout);
    }
    va_end(ap);
}

static void mbjs_trace_malloc_init(struct trace_malloc_data *s)
{
    free(s->base = malloc(8));
}

static void *mbjs_trace_calloc(void *opaque, size_t count, size_t size)
{
    void *ptr;
    ptr = calloc(count, size);
    mbjs_trace_malloc_printf(opaque, "C %zd %zd -> %p\n", count, size, ptr);
    return ptr;
}

static void *mbjs_trace_malloc(void *opaque, size_t size)
{
    void *ptr;
    ptr = malloc(size);
    mbjs_trace_malloc_printf(opaque, "A %zd -> %p\n", size, ptr);
    return ptr;
}

static void mbjs_trace_free(void *opaque, void *ptr)
{
    if (!ptr)
        return;
    mbjs_trace_malloc_printf(opaque, "F %p\n", ptr);
    free(ptr);
}

static void *mbjs_trace_realloc(void *opaque, void *ptr, size_t size)
{
    mbjs_trace_malloc_printf(opaque, "R %zd %p", size, ptr);
    ptr = realloc(ptr, size);
    mbjs_trace_malloc_printf(opaque, " -> %p\n", ptr);
    return ptr;
}

static const MBJSMallocFunctions trace_mf = {
    mbjs_trace_calloc,
    mbjs_trace_malloc,
    mbjs_trace_free,
    mbjs_trace_realloc,
    mbjs__malloc_usable_size
};

#ifdef MBJS_USE_MIMALLOC
static void *mbjs_mi_calloc(void *opaque, size_t count, size_t size)
{
    return mi_calloc(count, size);
}

static void *mbjs_mi_malloc(void *opaque, size_t size)
{
    return mi_malloc(size);
}

static void mbjs_mi_free(void *opaque, void *ptr)
{
    if (!ptr)
        return;
    mi_free(ptr);
}

static void *mbjs_mi_realloc(void *opaque, void *ptr, size_t size)
{
    return mi_realloc(ptr, size);
}

static const MBJSMallocFunctions mi_mf = {
    mbjs_mi_calloc,
    mbjs_mi_malloc,
    mbjs_mi_free,
    mbjs_mi_realloc,
    mi_malloc_usable_size
};
#endif

#define PROG_NAME "mbjs"

void help(int exit_status)
{
    printf("MochiBerry version %s\n"
           "  base: %s (taken %s)\n"
           "usage: " PROG_NAME " [options] [file [args]]\n"
           "-h  --help         list options\n"
           "-v  --version      print version string and then exit\n"
           "-e  --eval EXPR    evaluate EXPR\n"
           "-i  --interactive  go to interactive mode\n"
           "    --autoline     in interactive mode, auto multi-line (no /begin /run)\n"
           "    --superset=typescript\n"
           "                   accept TypeScript sources (.ts/.mts/.cts/.tsx):\n"
           "                   erase type syntax, no type checking (like Bun/Deno)\n"
           "    --autoclean    in interactive mode, rebuild fresh context after each /run\n"
"    --typestricty=N  strictness level (REPL + eval):\n"
"                   0=default 1=sandbox 2=hardened (compile-time checks)\n"
"                   3=lockwall (1+2 combined, checks are hard errors)\n"
           "-C  --script       load as JS classic script (default=autodetect)\n"
           "-m  --module       load as ES module (default=autodetect)\n"
           "-I  --include file include an additional file\n"
           "    --std          make 'std', 'os' and 'bjson' available to script\n"
           "    --mochilli[=full|off|auto]\n"
           "                   MochiLLI tier 0: 'full' = use it first (default\n"
           "                   when the flag has no value), 'off' = 100%% pure\n"
           "                   stack interpreter, 'auto' = TurboJet first\n"
           "    --no-mochilli  same as --mochilli=off\n"
           "-T  --trace        trace memory allocation\n"
           "-d  --dump         dump the memory usage stats\n"
           "-D  --dump-flags   flags for dumping debug data (see DUMP_* defines)\n",
           MBJS_GetVersion(), MBJS_GetBaseVersion(), MBJS_GetBaseDate());
    if (!emscripten_or_wasi)
        printf("-c  --compile FILE compile the given JS file as a standalone executable\n"
               "-o  --out FILE     output file for standalone executables\n"
               "    --exe          select the executable to use as the base, defaults to the current one\n");
    printf("    --memory-limit n       limit the memory usage to 'n' Kbytes\n"
           "    --stack-size n         limit the stack size to 'n' Kbytes\n"
           "-q  --quit         just instantiate the interpreter and quit\n");
    exit(exit_status);
}

int main(int argc, char **argv)
{
    (void)mbjs_mochijitty_init();
    MBJSRuntime *rt;
    MBJSContext *ctx;
    struct trace_malloc_data trace_data = { NULL };
    int r = 0;
    int optind = 1;
    MBJSValue ret = MBJS_UNDEFINED;
    char exebuf[MBJS__PATH_MAX];
    size_t exebuf_size = sizeof(exebuf);
    char *compile_file = NULL;
    char *exe = NULL;
    char *out = NULL;
    int standalone = 0;
    char *expr = NULL;
    char *dump_flags_str = NULL;
    int interactive = 0;
    int autoline = 0;
    int autoclean = 0;
    int typestricty = 0;
    int superset_ts = 0;
    int dump_memory = 0;
    int dump_flags = 0;
    int trace_memory = 0;
    int mochilli_mode = -1;
    int empty_run = 0;
    int module = -1;
    int load_std = 0;
    char *include_list[32];
    int i, include_count = 0;
    int64_t memory_limit = -1;
    int64_t stack_size = -1; /* use the engine default (1 MiB) so deep JS
                                recursion raises RangeError before the real
                                C stack is exhausted on every platform */

    /* save for later */
    mbjs__argc = argc;
    mbjs__argv = argv;

    /* check if this is a standalone executable */
    if (!emscripten_or_wasi &&
            !mbjs_exepath(exebuf, &exebuf_size) && is_standalone(exebuf)) {
        standalone = 1;
        goto start;
    }

    dump_flags_str = getenv("MBJS_DUMP_FLAGS");
    dump_flags = dump_flags_str ? strtol(dump_flags_str, NULL, 16) : 0;

    /* cannot use getopt because we want to pass the command line to
       the script */
    while (optind < argc && *argv[optind] == '-') {
        char *arg = argv[optind] + 1;
        char *longopt = "";
        char *optarg = NULL;
        /* a single - is not an option, it also stops argument scanning */
        if (!*arg)
            break;
        optind++;
        if (*arg == '-') {
            longopt = arg + 1;
            optarg = strchr(longopt, '=');
            if (optarg)
                *optarg++ = '\0';
            arg += strlen(arg);
            /* -- stops argument scanning */
            if (!*longopt)
                break;
        }
        for (; *arg || *longopt; longopt = "") {
            char opt = *arg;
            if (opt) {
                arg++;
                if (!optarg && *arg)
                    optarg = arg;
            }
            if (opt == 'h' || opt == '?' || !strcmp(longopt, "help")) {
                help(0);
            }
            if (opt == 'v' || !strcmp(longopt, "version")) {
                printf("MochiBerry %s (base: %s, taken %s)\n",
                       MBJS_GetVersion(), MBJS_GetBaseVersion(), MBJS_GetBaseDate());
                return 0;
            }
            if (opt == 'e' || !strcmp(longopt, "eval")) {
                if (!optarg) {
                    if (optind >= argc) {
                        fprintf(stderr, "mbjs: missing expression for -e\n");
                        exit(1);
                    }
                    optarg = argv[optind++];
                }
                expr = optarg;
                break;
            }
            if (opt == 'I' || !strcmp(longopt, "include")) {
                if (optind >= argc) {
                    fprintf(stderr, "expecting filename");
                    exit(1);
                }
                if (include_count >= countof(include_list)) {
                    fprintf(stderr, "too many included files");
                    exit(1);
                }
                include_list[include_count++] = argv[optind++];
                continue;
            }
            if (opt == 'i' || !strcmp(longopt, "interactive")) {
                interactive++;
                break;
            }
            if (!strcmp(longopt, "autoline")) {
                /* REPL: auto multi-line, no /begin ... /run needed */
                autoline = 1;
                break;
            }
            if (!strcmp(longopt, "autoclean")) {
                /* REPL: after each /run, rebuild a fresh context (isolated) */
                autoclean = 1;
                break;
            }
            if (!strcmp(longopt, "typestricty")) {
                /* --typestricty=N : 0 default | 1 sandbox | 2 hardened
                   (compile-time checks) | 3 lockwall (1+2 combined) */
                const char *vs = optarg;
                if (vs && vs[0] == '=') vs++;
                if (!vs || !vs[0]) {
                    fprintf(stderr, "mbjs: --typestricty expects 0..3\n");
                    return 1;
                }
                int lv = atoi(vs);
                if (lv < 0 || lv > 3) {
                    fprintf(stderr, "mbjs: --typestricty expects 0..3\n");
                    return 1;
                }
                typestricty = lv;
                break;
            }
            if (!strcmp(longopt, "superset")) {
                /* --superset=typescript : strip TS types before eval */
                if (optarg && (!strcmp(optarg, "typescript") ||
                               !strcmp(optarg, "ts")))
                    superset_ts = 1;
                else {
                    fprintf(stderr,
                            "mbjs: --superset expects 'typescript'\n");
                    return 1;
                }
                break;
            }
            if (opt == 'm' || !strcmp(longopt, "module")) {
                module = 1;
                continue;
            }
            if (opt == 'C' || !strcmp(longopt, "script")) {
                module = 0;
                continue;
            }
            if (opt == 'd' || !strcmp(longopt, "dump")) {
                dump_memory++;
                continue;
            }
            if (opt == 'D' || !strcmp(longopt, "dump-flags")) {
                dump_flags = optarg ? strtol(optarg, NULL, 16) : 0;
                break;
            }
            if (opt == 'T' || !strcmp(longopt, "trace")) {
                trace_memory++;
                continue;
            }
            if (!strcmp(longopt, "std")) {
                load_std = 1;
                continue;
            }
    if (opt == 'q' || !strcmp(longopt, "quit")) {
        empty_run++;
        continue;
    }
    if (!strcmp(longopt, "mochilli")) {
        if (!optarg || !*optarg)
            mochilli_mode = MBJS_MOCHILLI_FULL;
        else if (!strcmp(optarg, "full") || !strcmp(optarg, "on") ||
                 !strcmp(optarg, "1") || !strcmp(optarg, "yes"))
            mochilli_mode = MBJS_MOCHILLI_FULL;
        else if (!strcmp(optarg, "off") || !strcmp(optarg, "pure") ||
                 !strcmp(optarg, "stack") || !strcmp(optarg, "none") ||
                 !strcmp(optarg, "0") || !strcmp(optarg, "no"))
            mochilli_mode = MBJS_MOCHILLI_OFF;
        else if (!strcmp(optarg, "auto"))
            mochilli_mode = MBJS_MOCHILLI_AUTO;
        else {
            fprintf(stderr, "mbjs: --mochilli expects 'full', 'off' or 'auto'\n");
            return 1;
        }
        break;
    }
    if (!strcmp(longopt, "no-mochilli")) {
        mochilli_mode = MBJS_MOCHILLI_OFF;
        break;
    }
            if (!strcmp(longopt, "memory-limit")) {
                if (!optarg) {
                    if (optind >= argc) {
                        fprintf(stderr, "expecting memory limit");
                        exit(1);
                    }
                    optarg = argv[optind++];
                }
                memory_limit = parse_limit(optarg);
                break;
            }
            if (!strcmp(longopt, "stack-size")) {
                if (!optarg) {
                    if (optind >= argc) {
                        fprintf(stderr, "expecting stack size");
                        exit(1);
                    }
                    optarg = argv[optind++];
                }
                stack_size = parse_limit(optarg);
                break;
            }
            if (!emscripten_or_wasi &&
                    (opt == 'c' || !strcmp(longopt, "compile"))) {
                if (!optarg) {
                    if (optind >= argc) {
                        fprintf(stderr, "mbjs: missing file for -c\n");
                        exit(1);
                    }
                    optarg = argv[optind++];
                }
                compile_file = optarg;
                break;
            }
            if (!emscripten_or_wasi && (opt == 'o' || !strcmp(longopt, "out"))) {
                if (!optarg) {
                    if (optind >= argc) {
                        fprintf(stderr, "mbjs: missing file for -o\n");
                        exit(1);
                    }
                    optarg = argv[optind++];
                }
                out = optarg;
                break;
            }
            if (!emscripten_or_wasi && !strcmp(longopt, "exe")) {
                if (!optarg) {
                    if (optind >= argc) {
                        fprintf(stderr, "mbjs: missing file for --exe\n");
                        exit(1);
                    }
                    optarg = argv[optind++];
                }
                exe = optarg;
                break;
            }
            if (opt) {
                fprintf(stderr, "mbjs: unknown option '-%c'\n", opt);
            } else {
                fprintf(stderr, "mbjs: unknown option '--%s'\n", longopt);
            }
            help(1);
        }
    }

    if (!emscripten_or_wasi && compile_file && !out)
        help(1);

start:

    if (trace_memory) {
        mbjs_trace_malloc_init(&trace_data);
        rt = MBJS_NewRuntime2(&trace_mf, &trace_data);
    } else {
#ifdef MBJS_USE_MIMALLOC
        rt = MBJS_NewRuntime2(&mi_mf, NULL);
#else
        rt = MBJS_NewRuntime();
#endif
    }
    if (!rt) {
        fprintf(stderr, "mbjs: cannot allocate JS runtime\n");
        exit(2);
    }
    MBJS_SetLeakHandler(rt, mbjs_cli_leak_handler, NULL);
    if (mochilli_mode >= 0) {
        if (MBJS_SetMochiLLI(rt, mochilli_mode)) {
            fprintf(stderr, "mbjs: bad --mochilli mode\n");
            exit(2);
        }
    }
    /* like node, the main thread may block in Atomics.wait */
    MBJS_SetCanBlock(rt, !getenv("MBJS_CAN_BLOCK_FALSE"));
    if (memory_limit >= 0)
        MBJS_SetMemoryLimit(rt, (size_t)memory_limit);
    if (stack_size >= 0) {
#if !defined(_WIN32) && !defined(EMSCRIPTEN) && !defined(__wasi__)
        /* The 128 MB default matches the Windows PE stack reserve, but a
           POSIX main thread typically has an 8 MB RLIMIT_STACK. Telling
           the engine it may use more stack than the OS gave us turns
           deep recursion into a segfault instead of a RangeError, so
           cap the engine limit at the real rlimit minus a margin for
           C frames below the JS entry point. */
        struct rlimit rl;
        if (getrlimit(RLIMIT_STACK, &rl) == 0 &&
                rl.rlim_cur != RLIM_INFINITY) {
            /* First try to actually get the stack we ask the engine
               for: raise the soft limit toward the hard limit, the
               POSIX equivalent of the Windows PE stack reserve. The
               main-thread stack grows on fault up to RLIMIT_STACK. */
            rlim_t want = (rlim_t)stack_size + 1024 * 1024;
            if (rl.rlim_cur < want) {
                struct rlimit nrl = rl;
                nrl.rlim_cur = want;
                if (rl.rlim_max != RLIM_INFINITY &&
                        nrl.rlim_cur > rl.rlim_max)
                    nrl.rlim_cur = rl.rlim_max;
                if (setrlimit(RLIMIT_STACK, &nrl) == 0)
                    rl = nrl;
            }
            int64_t cap = (int64_t)rl.rlim_cur - 1024 * 1024;
            if (cap < 1024 * 1024)
                cap = 1024 * 1024;
            if (stack_size > cap)
                stack_size = cap;
        }
#endif
        MBJS_SetMaxStackSize(rt, (size_t)stack_size);
    }
    if (dump_flags != 0)
        MBJS_SetDumpFlags(rt, dump_flags);
    mbjs_std_set_worker_new_context_func(MBJS_NewCustomContext);
    mbts_superset = (superset_ts != 0);
    mbjs_std_init_handlers(rt);
    ctx = MBJS_NewCustomContext(rt);
    if (!ctx) {
        fprintf(stderr, "mbjs: cannot allocate JS context\n");
        exit(2);
    }

    /* loader for ES6 modules */
    MBJS_SetModuleLoaderFunc2(rt, NULL, mbjs_module_loader, mbjs_module_check_attributes, NULL);

    /* exit on unhandled promise rejections */
    MBJS_SetHostPromiseRejectionTracker(rt, mbjs_std_promise_rejection_tracker, NULL);

    if (!empty_run) {
        mbjs_std_add_helpers(ctx, argc - optind, argv + optind);

        /* Boot-time feature patches (Temporal, V8 shims, ES2025/2026).
           Non-fatal by design: a gap must never block engine start. */
        mbjs_load_patches(ctx, NULL);

        /* make 'std' and 'os' visible to non module code */
        if (load_std) {
            const char *str =
                "import * as bjson from 'mbjs:bjson';\n"
                "import * as std from 'mbjs:std';\n"
                "import * as os from 'mbjs:os';\n"
                "globalThis.bjson = bjson;\n"
                "globalThis.std = std;\n"
                "globalThis.os = os;\n";
            eval_buf(ctx, str, strlen(str), "<input>", MBJS_EVAL_TYPE_MODULE, 0);
        }

        for(i = 0; i < include_count; i++) {
            if (eval_file(ctx, include_list[i], 0))
                goto fail;
        }

        if (standalone) {
            MBJSValue ns = load_standalone_module(ctx);
            if (MBJS_IsException(ns))
                goto fail;
            MBJSValue func = MBJS_GetPropertyStr(ctx, ns, "runStandalone");
            MBJS_FreeValue(ctx, ns);
            if (MBJS_IsException(func))
                goto fail;
            ret = MBJS_Call(ctx, func, MBJS_UNDEFINED, 0, NULL);
            MBJS_FreeValue(ctx, func);
        } else if (compile_file) {
            MBJSValue ns = load_standalone_module(ctx);
            if (MBJS_IsException(ns))
                goto fail;
            MBJSValue func = MBJS_GetPropertyStr(ctx, ns, "compileStandalone");
            MBJS_FreeValue(ctx, ns);
            if (MBJS_IsException(func))
                goto fail;
            MBJSValue args[3];
            args[0] = MBJS_NewString(ctx, compile_file);
            args[1] = MBJS_NewString(ctx, out);
            args[2] = exe != NULL ? MBJS_NewString(ctx, exe) : MBJS_UNDEFINED;
            ret = MBJS_Call(ctx, func, MBJS_UNDEFINED, 3, (MBJSValueConst *)args);
            MBJS_FreeValue(ctx, func);
            MBJS_FreeValue(ctx, args[0]);
            MBJS_FreeValue(ctx, args[1]);
            MBJS_FreeValue(ctx, args[2]);
        } else if (expr) {
            int flags = module ? MBJS_EVAL_TYPE_MODULE : 0;
            if (eval_buf(ctx, expr, strlen(expr), "<cmdline>", flags, 0))
                goto fail;
        } else if (optind >= argc) {
            /* interactive mode */
            interactive = 1;
        } else {
            const char *filename;
            filename = argv[optind];
            if (eval_file(ctx, filename, module))
                goto fail;
        }
        if (interactive) {
            MBJS_SetHostPromiseRejectionTracker(rt, NULL, NULL);
            /* native C REPL (mbjs-repl.c) — replaces repl.js bytecode */
            mbjs_repl_run(&ctx, autoline, autoclean, typestricty);
        }
        if (standalone || compile_file) {
            if (MBJS_IsException(ret)) {
                r = 1;
            } else {
                MBJS_FreeValue(ctx, ret);
                r = mbjs_std_loop(ctx);
            }
        } else {
            r = mbjs_std_loop(ctx);
        }
        if (r) {
            mbjs_std_dump_error(ctx);
            goto fail;
        }
    }

    if (dump_memory) {
        MBJSMemoryUsage stats;
        MBJS_ComputeMemoryUsage(rt, &stats);
        MBJS_DumpMemoryUsage(stdout, &stats, rt);
    }
    mbjs_std_free_handlers(rt);
    MBJS_FreeContext(ctx);
    MBJS_FreeRuntime(rt);

    if (empty_run && dump_memory) {
        clock_t t[5];
        double best[5] = {0};
        int i, j;
        for (i = 0; i < 100; i++) {
            t[0] = clock();
            rt = MBJS_NewRuntime();
            t[1] = clock();
            ctx = MBJS_NewContext(rt);
            t[2] = clock();
            MBJS_FreeContext(ctx);
            t[3] = clock();
            MBJS_FreeRuntime(rt);
            t[4] = clock();
            for (j = 4; j > 0; j--) {
                double ms = 1000.0 * (t[j] - t[j - 1]) / CLOCKS_PER_SEC;
                if (i == 0 || best[j] > ms)
                    best[j] = ms;
            }
        }
        printf("\nInstantiation times (ms): %.3f = %.3f+%.3f+%.3f+%.3f\n",
               best[1] + best[2] + best[3] + best[4],
               best[1], best[2], best[3], best[4]);
    }
    return 0;
 fail:
    mbjs_std_free_handlers(rt);
    MBJS_FreeContext(ctx);
    MBJS_FreeRuntime(rt);
    return 1;
}
