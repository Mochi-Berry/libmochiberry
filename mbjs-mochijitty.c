/*
 * mbjs-mochijitty.c — engine bridge to the mochijitty .mbcd dictionary.
 *
 * Tier 2-5 (VectorJet(2), VectorJet(3), MochiTurboJ(4), TurboJet(5)) are
 * owned by mochijitty and stored in MochiJitty-<arch>.mbcd (x86_64, aarch64, riscv64, arm).
 * The dictionary is auto-detected in the current directory: the exact
 * host-arch file wins, legacy mochijit-/mochijitty-<arch>.mbcd names are
 * read as fallbacks, and MOCHIJITTY_MBCD names one file explicitly. The
 * loader still validates arch/OS/compiler-ABI/CPU before executing a slice.
 *
 * Tier 0 (MochiLLI) stays internal to the interpreter (mb-lli.c), including
 * its runtime switches (--mochilli=full|off|auto, MBJS_MOCHILLI).
 */
#include "mbjs-mochijitty.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mochijitty.h"

#define MJ_SLOTS 32
#define MJ_FIELDS 64

typedef struct MjShimSlot {
    int used;
    int tier;
    void *entry;
    MjBlock *block;
    int nfields;
    int nparams;
    char fields[MJ_FIELDS][64];
    char ftypes[MJ_FIELDS][64];
    char params[16][64];
    int param_field[16];
    char *source;
    char *name;
} MjShimSlot;

static MjEngine *g_engine;
static MjShimSlot g_slots[MJ_SLOTS];
static int g_trace;
static int g_last_slot = -1;
static int g_refresh_done;

static MBJSJitFn mj_slot_thunk(int i);
static int mj_shim_run(MjShimSlot *s, MBJSContext *ctx, MBJSValue this_val,
                        int argc, MBJSValue *argv, int allow_fallback,
                        MBJSValue *out);

static int mj_trace_on(void)
{
    const char *v = getenv("MOCHIJITTY_TRACE");
    return v && v[0] && strcmp(v, "0") != 0;
}

static void mj_warn(const char *msg)
{
    if (mj_trace_on()) fprintf(stderr, "mochijitty: %s\n", msg);
}

static int mj_meta_list(const char *meta, const char *key, char out[][64],
                         int max)
{
    char pat[48];
    const char *p;
    int n = 0;
    if (!meta || !key) return 0;
    snprintf(pat, sizeof pat, "\"%s\":\"", key);
    p = strstr(meta, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p && *p != '"' && n < max) {
        int k = 0;
        while (*p && *p != ',' && *p != '"' && k < 63)
            out[n][k++] = *p++;
        out[n][k] = 0;
        if (k > 0) n++;
        if (*p == ',') p++;
    }
    return n;
}

static int mj_parse_params(const char *source, char out[][64], int max)
{
    const char *p = source ? strstr(source, "function") : NULL;
    int n = 0;
    if (!p && source) p = source;
    p = p ? strchr(p, '(') : NULL;
    if (!p) return 0;
    p++;
    while (*p && *p != ')' && n < max) {
        const char *st;
        int len = 0;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p == ')' || !*p) break;
        st = p;
        while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
               (*p >= '0' && *p <= '9') || *p == '_' || *p == '$')
            p++;
        len = (int)(p - st);
        if (len > 0 && len < 64) {
            memcpy(out[n], st, (size_t)len);
            out[n][len] = 0;
            n++;
        }
        while (*p && *p != ',' && *p != ')') p++;
        if (*p == ',') p++;
    }
    return n;
}

/* Source-string variants used to match dictionaries baked from files that
 * may carry a trailing newline or CRLF line endings. */
static void mj_trim_variant(const char *src, char *out, size_t out_sz)
{
    size_t n = strlen(src), a = 0, b = n, k = 0;
    while (a < b && (src[a] == ' ' || src[a] == '\t' || src[a] == '\n' ||
                      src[a] == '\r'))
        a++;
    while (b > a && (src[b - 1] == ' ' || src[b - 1] == '\t' ||
                      src[b - 1] == '\n' || src[b - 1] == '\r'))
        b--;
    for (size_t i = a; i < b && k + 1 < out_sz; i++) {
        if (src[i] == '\r' && i + 1 < b && src[i + 1] == '\n') continue;
        out[k++] = src[i];
    }
    out[k] = 0;
}

static MjEngine *mj_engine_get(void)
{
    if (g_engine) return g_engine;
    g_trace = mj_trace_on();
    {
        MjOptions opt;
        const char *cache = getenv("MOCHIJITTY_CACHE");
        memset(&opt, 0, sizeof opt);
        if (cache && cache[0]) opt.cache_dir = cache;
        g_engine = mj_new(&opt);
    }
    if (g_engine && g_trace) {
        char msg[1200];
        snprintf(msg, sizeof msg, "dictionary %s",
                 mbjs_mochijitty_dict_path());
        mj_warn(msg);
    }
    return g_engine;
}

static int mj_tier_from_env(void)
{
    const char *s = getenv("MOCHIJITTY_TIER");
    int v;
    if (!s || !s[0]) s = getenv("MBJS_JIT_TIER");
    if (!s || !s[0] || !strcmp(s, "auto")) return -1;
    if (!strcmp(s, "off") || !strcmp(s, "none") || !strcmp(s, "0")) return 0;
    if (strstr(s, "VectorJet(2)") || strstr(s, "vectorjet2")) return MJ_TIER_VECTORJET2;
    if (strstr(s, "VectorJet(3)") || strstr(s, "vectorjet3")) return MJ_TIER_VECTORJET3;
    if (strstr(s, "MochiTurboJ(4)") || strstr(s, "mochiturboj4")) return MJ_TIER_TURBOJET4;
    if (strstr(s, "TurboJet(5)") || strstr(s, "turbojet5")) return MJ_TIER_TURBOJET5;
    if (strstr(s, "PGO") || strstr(s, "pgo")) return MJ_TIER_MOCHITURBOJ_PGO;
    v = atoi(s);
    if (v >= 2 && v <= 6) {
        static const int map[] = { 0, 0, MJ_TIER_VECTORJET2,
                                     MJ_TIER_VECTORJET3, MJ_TIER_TURBOJET4,
                                     MJ_TIER_TURBOJET5,
                                     MJ_TIER_MOCHITURBOJ_PGO };
        return map[v];
    }
    if (v == MJ_TIER_VECTORJET2 || v == MJ_TIER_VECTORJET3 ||
        v == MJ_TIER_TURBOJET4 || v == MJ_TIER_TURBOJET5 ||
        v == MJ_TIER_MOCHITURBOJ_PGO)
        return v;
    return -1;
}

static const char *mj_default_tier_index(const int **tiers, int *count)
{
    static const int auto_tiers[] = {
        MJ_TIER_TURBOJET5, MJ_TIER_TURBOJET4,
        MJ_TIER_VECTORJET3, MJ_TIER_VECTORJET2
    };
    static int one[1];
    int t = mj_tier_from_env();
    if (t > 0) {
        one[0] = t;
        *tiers = one;
        *count = 1;
    } else {
        *tiers = auto_tiers;
        *count = (int)(sizeof auto_tiers / sizeof auto_tiers[0]);
    }
    return NULL;
}

static int mj_slot_find(const char *source, int tier)
{
    for (int i = 0; i < MJ_SLOTS; i++) {
        if (!g_slots[i].used) continue;
        if (g_slots[i].tier == tier && g_slots[i].source &&
            strcmp(g_slots[i].source, source) == 0)
            return i;
    }
    return -1;
}

static int mj_slot_alloc(void)
{
    for (int i = 0; i < MJ_SLOTS; i++)
        if (!g_slots[i].used) return i;
    return -1;
}

static int mj_slot_build(MjShimSlot *s, MjBlock *blk, int tier,
                          const char *source, const char *name)
{
    memset(s, 0, sizeof *s);
    s->entry = mj_entry(blk);
    if (!s->entry) return 0;
    s->block = blk;
    s->tier = tier;
    s->nfields = mj_meta_list(blk->meta, "fields", s->fields, MJ_FIELDS);
    (void)mj_meta_list(blk->meta, "field_types", s->ftypes, MJ_FIELDS);
    if (s->nfields <= 0) return 0;
    s->nparams = mj_parse_params(source, s->params, 16);
    for (int i = 0; i < s->nparams; i++) {
        s->param_field[i] = -1;
        for (int j = 0; j < s->nfields; j++) {
            if (strcmp(s->params[i], s->fields[j]) != 0) continue;
            if (strcmp(s->ftypes[j], "ptr") == 0) {
                /* A JS numeric shim cannot fabricate an array/pointer
                 * argument: refuse the slot so the embedded tiers or the
                 * interpreter preserve semantics. */
                return 0;
            }
            s->param_field[i] = j;
            break;
        }
    }
    s->source = (char *)malloc(strlen(source) + 1);
    s->name = (char *)malloc(strlen(name ? name : "mochijitty") + 1);
    if (!s->source || !s->name) {
        free(s->source);
        free(s->name);
        s->source = NULL;
        s->name = NULL;
        return 0;
    }
    strcpy(s->source, source);
    strcpy(s->name, name ? name : "mochijitty");
    s->used = 1;
    return 1;
}

static MBJSValue mj_interp_fallback(MjShimSlot *s, MBJSContext *ctx,
                                     MBJSValue this_val, int argc,
                                     MBJSValue *argv)
{
    MBJSValue fn, r;
    fn = MBJS_Eval(ctx, s->source, strlen(s->source), s->name,
                    MBJS_EVAL_TYPE_GLOBAL);
    if (MBJS_IsException(fn)) return fn;
    r = MBJS_Call(ctx, fn, this_val, argc, argv);
    MBJS_FreeValue(ctx, fn);
    return r;
}

static void mj_trace_source(const char *what, const char *source)
{
    char preview[81];
    size_t n;
    if (!mj_trace_on() || !source) return;
    n = strlen(source);
    snprintf(preview, sizeof preview, "%.80s", source);
    for (size_t i = 0; i < strlen(preview); i++)
        if (preview[i] == '\n' || preview[i] == '\r') preview[i] = ' ';
    fprintf(stderr, "mochijitty: %s hash=%016llx len=%lu src=\"%s\"\n",
            what, (unsigned long long)mbcd_hash(source, n),
            (unsigned long)n, preview);
}

static int mj_shim_run(MjShimSlot *s, MBJSContext *ctx, MBJSValue this_val,
                        int argc, MBJSValue *argv, int allow_fallback,
                        MBJSValue *out)
{
    long long a[MJ_FIELDS];
    long long r;
    if (s->nfields > MJ_FIELDS) return 0;
    memset(a, 0, sizeof a);
    for (int i = 0; i < s->nparams; i++) {
        int fi = s->param_field[i];
        int tag;
        if (fi < 0) continue;
        if (i >= argc)
            goto fallback;
        tag = MBJS_VALUE_GET_TAG(argv[i]);
        if (tag == MBJS_TAG_INT)
            a[fi] = MBJS_VALUE_GET_INT(argv[i]);
        else if (tag == MBJS_TAG_BOOL)
            a[fi] = MBJS_VALUE_GET_BOOL(argv[i]);
        else if (tag == MBJS_TAG_FLOAT64) {
            double d = MBJS_VALUE_GET_FLOAT64(argv[i]);
            if (d != d || d > 9007199254740992.0 || d < -9007199254740992.0)
                goto fallback;
            a[fi] = (long long)d;
        } else {
            goto fallback;
        }
    }
    r = ((long long (*)(long long *, int))s->entry)(a, s->nfields);
    *out = MBJS_NewInt64(ctx, r);
    return 1;
fallback:
    if (!allow_fallback) return 0;
    *out = mj_interp_fallback(s, ctx, this_val, argc, argv);
    return 1;
}

static MBJSJitFn mj_lookup(const char *source, int tier)
{
    MjEngine *e = mj_engine_get();
    int existing;
    char trimmed[4096];
    char with_nl[4096];
    char with_crlf[4096];
    char with_nl2[4096];
    char with_crlf2[4096];
    const char *variants[7];
    int nvariants = 1;
    if (!e) return NULL;
    if (mj_tier_from_env() == 0) return NULL;
    existing = mj_slot_find(source, tier);
    if (existing >= 0) {
        g_last_slot = existing;
        return mj_slot_thunk(existing);
    }

    variants[0] = source;
    if (strlen(source) < sizeof trimmed) {
        mj_trim_variant(source, trimmed, sizeof trimmed);
        if (strcmp(trimmed, source) != 0) variants[nvariants++] = trimmed;
    }
    /* JS-side bake hashes the file bytes, which normally end with a newline
     * (LF or CRLF); the engine hands us the function source without it. */
    if (strlen(source) + 3 < sizeof with_nl) {
        snprintf(with_nl, sizeof with_nl, "%s\n", source);
        variants[nvariants++] = with_nl;
        snprintf(with_crlf, sizeof with_crlf, "%s\r\n", source);
        variants[nvariants++] = with_crlf;
    }
    if (nvariants < 6 && strlen(trimmed) + 3 < sizeof with_nl2 &&
        strcmp(trimmed, source) != 0) {
        snprintf(with_nl2, sizeof with_nl2, "%s\n", trimmed);
        variants[nvariants++] = with_nl2;
        snprintf(with_crlf2, sizeof with_crlf2, "%s\r\n", trimmed);
        variants[nvariants++] = with_crlf2;
    }
    for (int v = 0; v < nvariants; v++) {
        MjBlock *blk = mj_cache_lookup(e, variants[v], 1, (MjTier)tier);
        int idx;
        if (!blk) continue;
        idx = mj_slot_alloc();
        if (idx < 0) {
            mj_block_free(blk);
            return NULL;
        }
        if (!mj_slot_build(&g_slots[idx], blk, tier, source, "<mochijitty>")) {
            mj_block_free(blk);
            mj_warn("dictionary entry has no usable field metadata");
            return NULL;
        }
        g_last_slot = idx;
        if (g_trace) {
            char msg[256];
            snprintf(msg, sizeof msg, "tier %d (%s) hit for %s", tier,
                     mj_tier_name(tier),
                     g_slots[idx].name ? g_slots[idx].name : "<anon>");
            mj_warn(msg);
        }
        return mj_slot_thunk(idx);
    }
    return NULL;
}

/* mj_dict_find_near: locate the host-arch .mbcd dictionary in the current
 * directory. Priority: MochiJitty-<arch>.mbcd, then the legacy
 * mochijit-<arch>.mbcd / mochijitty-<arch>.mbcd spellings, then any other
 * MochiJitty-*.mbcd (mj_cache_load rejects a wrong arch, so a shared folder
 * holding several arch dictionaries still picks the right one first). */
#if defined(_WIN32)
#include <windows.h>
#else
#include <dirent.h>
#endif
static const char *mj_bridge_host_arch(void)
{
#if defined(__aarch64__) || defined(_M_ARM64)
    return "aarch64";
#elif defined(__riscv) && (__riscv_xlen == 64)
    return "riscv64";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm";
#else
    return "x86_64";
#endif
}
static int mj_file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}
static int mj_dict_find_near(const char *hint, int flags, char *path, size_t pathsz)
{
    static const char *prefixes[] = { "MochiJitty-", "mochijit-", "mochijitty-" };
    size_t i;
    (void)hint; (void)flags;
    if (!path || pathsz < 2) return -1;
    path[0] = 0;
    for (i = 0; i < sizeof prefixes / sizeof prefixes[0]; i++) {
        snprintf(path, pathsz, "%s%s.mbcd", prefixes[i],
                 mj_bridge_host_arch());
        if (mj_file_exists(path)) return MJ_OK;
    }
    path[0] = 0;
#if defined(_WIN32)
    {
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA("MochiJitty-*.mbcd", &fd);
        if (h == INVALID_HANDLE_VALUE) return -1;
        snprintf(path, pathsz, "%s", fd.cFileName);
        FindClose(h);
        return MJ_OK;
    }
#else
    {
        DIR *d = opendir(".");
        struct dirent *de;
        if (!d) return -1;
        while ((de = readdir(d)) != NULL) {
            size_t n = strlen(de->d_name);
            if (strncmp(de->d_name, "MochiJitty-", 11) == 0 && n > 5 &&
                strcmp(de->d_name + n - 5, ".mbcd") == 0) {
                snprintf(path, pathsz, "%s", de->d_name);
                break;
            }
        }
        closedir(d);
        return path[0] ? MJ_OK : -1;
    }
#endif
}

static void mj_refresh_dictionary(void)
{
    char path[1024];
    MjEngine *e = mj_engine_get();
    if (!e) return;
    const char *explicit_path = getenv("MOCHIJITTY_MBCD");
    if (explicit_path && explicit_path[0])
        mj_cache_load(e, explicit_path, NULL, 0);
    else if (mj_dict_find_near(NULL, 0, path, sizeof path) == MJ_OK)
        mj_cache_load(e, path, NULL, 0);
}

static MBJSJitFn mj_lookup_any(const char *source)
{
    const int *tiers;
    int count;
    MBJSJitFn fn;
    MjEngine *e = mj_engine_get();
    if (!e) return NULL;
    mj_default_tier_index(&tiers, &count);
    if (mj_tier_from_env() == 0) return NULL;
    /* The dictionary may have appeared after this engine was created:
     * refresh once, then cache misses per source in the caller. No
     * dictionary at all means no need to hash every function source. */
    if (mj_block_count(e) == 0 && !g_refresh_done) {
        g_refresh_done = 1;
        mj_refresh_dictionary();
    }
    if (mj_block_count(e) == 0) return NULL;
    for (int i = 0; i < count; i++) {
        fn = mj_lookup(source, tiers[i]);
        if (fn) return fn;
    }
    return NULL;
}

int mbjs_mochijitty_init(void)
{
    (void)mj_engine_get();
    return g_engine != NULL ? 1 : 0;
}

int mbjs_mochijitty_active(void)
{
    const char *p = mbjs_mochijitty_dict_path();
    return p && p[0] ? 1 : 0;
}

const char *mbjs_mochijitty_dict_path(void)
{
    static char path[1024];
    if (!g_engine) {
        if (!mj_engine_get()) return "";
    }
    path[0] = 0;
    mj_cache_path(g_engine, 0, path, sizeof path);
    return path;
}

MBJSJitFn mbjs_mochijitty_compile(MBJSContext *ctx, const char *source,
                                   const char *name, char *err, size_t errsz)
{
    MBJSJitFn fn;
    MjEngine *e;
    int t;
    (void)ctx;
    if (err && errsz) err[0] = 0;
    if (!source) return NULL;
    e = mj_engine_get();
    if (!e) return NULL;
    if (mj_tier_from_env() == 0) return NULL;
    fn = mj_lookup_any(source);
    if (fn) return fn;

    /* Explicit JIT compilation bakes the missing slice at the requested tier
     * (default tier 3 = VectorJet(3)) and persists it in the dictionary. The
     * interpreter hook stays lookup-only so normal execution never blocks on
     * a C compiler. */
    t = mj_tier_from_env();
    if (t < 0) t = MJ_TIER_VECTORJET3;
    {
        MjBlock *blk;
        char e2[256] = {0};
        blk = mj_compile_slice(e, source, name ? name : "<mochijitty>", 1,
                                (MjTier)t, e2, sizeof e2);
        if (blk) {
            int idx;
            mj_block_free(blk);
            idx = mj_slot_find(source, t);
            if (idx >= 0) return mj_slot_thunk(idx);
            fn = mj_lookup(source, t);
            if (fn) return fn;
        } else if (err && errsz) {
            snprintf(err, errsz, "mochijitty: %s", e2);
        }
    }
    return NULL;
}

int mbjs_mochijitty_try_call(MBJSContext *ctx, const char *source,
                              int source_len, MBJSValue this_val, int argc,
                              MBJSValueConst *argv, MBJSValue *out)
{
    char stack[4096];
    char *buf = stack;
    MBJSJitFn fn;
    int idx;
    if (mj_tier_from_env() == 0) return 2;
    if (source == NULL || source_len <= 0) return 2;
    if ((size_t)source_len + 1 > sizeof stack) {
        buf = (char *)malloc((size_t)source_len + 1);
        if (!buf) return 2;
    }
    memcpy(buf, source, (size_t)source_len);
    buf[source_len] = 0;
    mj_trace_source("try", buf);
    g_last_slot = -1;
    fn = mj_lookup_any(buf);
    free(buf == stack ? NULL : buf);
    if (!fn || g_last_slot < 0) return 2;
    idx = g_last_slot;
    if (mj_shim_run(&g_slots[idx], ctx, this_val, argc, (MBJSValue *)argv, 0,
                     out))
        return 1;
    return 0;
}

#define MJ_THUNK(i) \
    static MBJSValue mj_thunk_##i(MBJSContext *ctx, MBJSValue this_val, \
                                    int argc, MBJSValue *argv) { \
        MBJSValue out = MBJS_UNDEFINED; \
        if (!mj_shim_run(&g_slots[i], ctx, this_val, argc, argv, 1, &out)) \
            return MBJS_NewInt32(ctx, 0); \
        return out; \
    }
MJ_THUNK(0) MJ_THUNK(1) MJ_THUNK(2) MJ_THUNK(3)
MJ_THUNK(4) MJ_THUNK(5) MJ_THUNK(6) MJ_THUNK(7)
MJ_THUNK(8) MJ_THUNK(9) MJ_THUNK(10) MJ_THUNK(11)
MJ_THUNK(12) MJ_THUNK(13) MJ_THUNK(14) MJ_THUNK(15)
MJ_THUNK(16) MJ_THUNK(17) MJ_THUNK(18) MJ_THUNK(19)
MJ_THUNK(20) MJ_THUNK(21) MJ_THUNK(22) MJ_THUNK(23)
MJ_THUNK(24) MJ_THUNK(25) MJ_THUNK(26) MJ_THUNK(27)
MJ_THUNK(28) MJ_THUNK(29) MJ_THUNK(30) MJ_THUNK(31)

static MBJSJitFn mj_slot_thunk(int i)
{
    switch (i) {
    case 0: return mj_thunk_0; case 1: return mj_thunk_1;
    case 2: return mj_thunk_2; case 3: return mj_thunk_3;
    case 4: return mj_thunk_4; case 5: return mj_thunk_5;
    case 6: return mj_thunk_6; case 7: return mj_thunk_7;
    case 8: return mj_thunk_8; case 9: return mj_thunk_9;
    case 10: return mj_thunk_10; case 11: return mj_thunk_11;
    case 12: return mj_thunk_12; case 13: return mj_thunk_13;
    case 14: return mj_thunk_14; case 15: return mj_thunk_15;
    case 16: return mj_thunk_16; case 17: return mj_thunk_17;
    case 18: return mj_thunk_18; case 19: return mj_thunk_19;
    case 20: return mj_thunk_20; case 21: return mj_thunk_21;
    case 22: return mj_thunk_22; case 23: return mj_thunk_23;
    case 24: return mj_thunk_24; case 25: return mj_thunk_25;
    case 26: return mj_thunk_26; case 27: return mj_thunk_27;
    case 28: return mj_thunk_28; case 29: return mj_thunk_29;
    case 30: return mj_thunk_30; case 31: return mj_thunk_31;
    default: return NULL;
    }
}
