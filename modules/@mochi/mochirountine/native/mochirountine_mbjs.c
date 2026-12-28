/* mochirountine_mbjs.c - binding JS (mbjs) untuk MochiRountine.
 *
 * Pola loader mbjs: import "*.so" -> dlopen + mbjs_init_module(ctx, name)
 * (mbjs-libc.c mbjs_module_loader_so). Binding TIDAK link libmbjs.a
 * (itu bikin runtime/atom table kedua); entry point engine di-resolve
 * dari host image saat load, pola yang sama dengan mbjs_runtime.h
 * (mochinode): dlsym(dlopen(NULL), "MBJS_*").
 *
 * CATATAN host Linux saat ini: mbjs dibangun -fvisibility=hidden dan
 * MBJS_EXTERN kosong kecuali BUILDING_MBJS_SHARED (mbjs.h), jadi
 * --export-dynamic/ENABLE_EXPORTS tidak mengekspor MBJS_* apa pun dan
 * dlsym gagal. Selama itu belum diperbaiki di engine, binding jatuh
 * ke fallback: baca .symtab host dari /proc/self/exe (binary belum
 * stripped) + base dari /proc/self/maps. Fallback gagal bersih
 * (init return NULL) bila host stripped. resolveMode() melaporkan
 * jalur yang terpakai: "dlsym" | "symtab".
 *
 * Model nilai: JS value tidak pernah lewat void* native. Tiap fiber
 * menyimpan send/yield/result/exception sebagai MBJSValue (dup) di
 * registry binding; channel mengkode id kotak nilai sebagai void*.
 *
 * Satu MBJSContext = satu thread JS. Scheduler karena itu dibatasi
 * workers=1 untuk body JS (fiber tetap stackful + migrasi tidak
 * dipakai); M:N penuh tetap tersedia dari C murni (mochirountine.h).
 */
#define _GNU_SOURCE
#include "mbjs.h"
#include "mochirountine.h"

#include <dlfcn.h>
#include <elf.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------- resolve entry point engine dari host ---------- */
typedef struct {
    MBJSModuleDef *(*NewCModule)(MBJSContext *, const char *, MBJSModuleInitFunc *);
    int (*AddModuleExportList)(MBJSContext *, MBJSModuleDef *,
                               const MBJSCFunctionListEntry *, int);
    int (*SetModuleExportList)(MBJSContext *, MBJSModuleDef *,
                               const MBJSCFunctionListEntry *, int);
    MBJSValue (*Call)(MBJSContext *, MBJSValueConst, MBJSValueConst, int,
                      MBJSValueConst *);
    MBJSValue (*DupValue)(MBJSContext *, MBJSValueConst);
    void (*FreeValue)(MBJSContext *, MBJSValue);
    MBJSValue (*GetException)(MBJSContext *);
    MBJSValue (*Throw)(MBJSContext *, MBJSValue);
    MBJSValue (*ThrowTypeError)(MBJSContext *, const char *, ...);
    int (*ToInt32)(MBJSContext *, int32_t *, MBJSValueConst);
    int (*ToFloat64)(MBJSContext *, double *, MBJSValueConst);
    MBJSValue (*NewObject)(MBJSContext *);
    int (*SetPropertyStr)(MBJSContext *, MBJSValueConst, const char *,
                          MBJSValue);
    MBJSValue (*NewStringLen)(MBJSContext *, const char *, size_t);
    int (*IsFunction)(MBJSContext *, MBJSValueConst);
    MBJSRuntime *(*GetRuntime)(MBJSContext *);
    void (*UpdateStackTop)(MBJSRuntime *);
    /* Opsional (host lama mungkin belum punya): budget stack per fiber.
       NULL = binding hanya UpdateStackTop seperti dulu. */
    void (*SetMaxStackSize)(MBJSRuntime *, size_t);
    size_t (*GetMaxStackSize)(MBJSRuntime *);
    uintptr_t (*GetStackTop)(MBJSRuntime *);
    void (*SetStackTop)(MBJSRuntime *, uintptr_t);
    int (*SetMochiLLI)(MBJSRuntime *, int);
    int (*GetMochiLLI)(MBJSRuntime *);
    const char *mode; /* "dlsym" | "symtab" */
} HostApi;

static HostApi H;
static int h_ready;

#define HOST_SYMS(X)                                                        \
    X(NewCModule); X(AddModuleExportList); X(SetModuleExportList); X(Call); \
    X(DupValue); X(FreeValue); X(GetException); X(Throw);                  \
    X(ThrowTypeError); X(ToInt32); X(ToFloat64); X(NewObject);             \
    X(SetPropertyStr); X(NewStringLen); X(IsFunction); X(GetRuntime);       \
    X(UpdateStackTop); X(SetMochiLLI); X(GetMochiLLI);
#define HOST_SYMS_OPTIONAL(X)                                               \
    X(SetMaxStackSize); X(GetMaxStackSize); X(GetStackTop); X(SetStackTop);

static int resolve_dlsym(void)
{
    void *host = dlopen(NULL, RTLD_NOW | RTLD_GLOBAL);
    if (!host) return -1;
#define TRY(field)                                                          \
    do {                                                                    \
        void *p = dlsym(host, "MBJS_" #field);                              \
        if (!p) return -1;                                                  \
        memcpy(&H.field, &p, sizeof p);                                     \
    } while (0)
    HOST_SYMS(TRY)
#undef TRY
#define TRY_OPT(field)                                                      \
    do {                                                                    \
        void *p = dlsym(host, "MBJS_" #field);                              \
        if (p) memcpy(&H.field, &p, sizeof p);                              \
    } while (0)
    HOST_SYMS_OPTIONAL(TRY_OPT)
#undef TRY_OPT
    H.mode = "dlsym";
    return 0;
}

/* Fallback: .symtab /proc/self/exe. Hanya ELF64, hanya bila tidak stripped. */
static int resolve_symtab(void)
{
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n < 0) return -1;
    exe[n] = '\0';
    FILE *fp = fopen(exe, "rb");
    if (!fp) return -1;
    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    unsigned char *buf = malloc(fsz > 0 ? (size_t)fsz : 1);
    if (!buf || fread(buf, 1, (size_t)fsz, fp) != (size_t)fsz) {
        free(buf); fclose(fp); return -1;
    }
    fclose(fp);
    if (fsz < (long)sizeof(Elf64_Ehdr) ||
        memcmp(buf, ELFMAG, SELFMAG) != 0 || buf[EI_CLASS] != ELFCLASS64) {
        free(buf); return -1;
    }
    Elf64_Ehdr *eh = (Elf64_Ehdr *)buf;
    uintptr_t base = 0;
    if (eh->e_type == ET_DYN) { /* PIE: base = mapping offset-0 file exe */
        FILE *mp = fopen("/proc/self/maps", "r");
        char line[PATH_MAX + 128];
        if (!mp) { free(buf); return -1; }
        while (fgets(line, sizeof line, mp)) {
            char *endp, *path = strchr(line, '/');
            unsigned long start = strtoul(line, &endp, 16), off = 1;
            if (endp && *endp == '-') { /* lewati "-end perms", ambil offset */
                char *q = strchr(endp, ' ');
                if (q) q = strchr(q + 1, ' ');
                if (q) off = strtoul(q + 1, NULL, 16);
            }
            if (path && off == 0 && strncmp(path, exe, strlen(exe)) == 0) {
                base = (uintptr_t)start;
                break;
            }
        }
        fclose(mp);
        if (!base) { free(buf); return -1; }
    }
    int found = 0, want = 0;
#define COUNT(field) want++;
    HOST_SYMS(COUNT)
#undef COUNT
    for (int i = 0; i < eh->e_shnum; i++) {
        Elf64_Shdr *sh = (Elf64_Shdr *)(buf + eh->e_shoff +
                                         (size_t)i * sizeof(Elf64_Shdr));
        if (sh->sh_type != SHT_SYMTAB) continue;
        Elf64_Shdr *str = (Elf64_Shdr *)(buf + eh->e_shoff +
                                          (size_t)sh->sh_link * sizeof(Elf64_Shdr));
        size_t cnt = sh->sh_size / sizeof(Elf64_Sym);
        for (size_t k = 0; k < cnt; k++) {
            Elf64_Sym *sym = (Elf64_Sym *)(buf + sh->sh_offset +
                                           k * sizeof(Elf64_Sym));
            if (!sym->st_value || sym->st_name >= str->sh_size) continue;
            const char *name = (const char *)(buf + str->sh_offset + sym->st_name);
            void *addr = (void *)(base + (uintptr_t)sym->st_value);
#define MATCH(field)                                                        \
            if (!H.field && strcmp(name, "MBJS_" #field) == 0) {            \
                memcpy(&H.field, &addr, sizeof addr); found++; continue;    \
            }
            HOST_SYMS(MATCH)
#undef MATCH
#define MATCH_OPT(field)                                                    \
            if (!H.field && strcmp(name, "MBJS_" #field) == 0) {            \
                memcpy(&H.field, &addr, sizeof addr); continue;             \
            }
            HOST_SYMS_OPTIONAL(MATCH_OPT)
#undef MATCH_OPT
        }
    }
    free(buf);
    if (found != want) return -1;
    H.mode = "symtab";
    return 0;
}

static int host_resolve(void)
{
    if (h_ready) return 0;
    memset(&H, 0, sizeof H);
    if (resolve_dlsym() != 0) {
        memset(&H, 0, sizeof H);
        if (resolve_symtab() != 0) return -1;
    }
    h_ready = 1;
    return 0;
}

/* ---------- registry fiber/chan/sched/kotak nilai ---------- */
typedef struct {
    int used, done, has_exc, sched_owned;
    size_t stack_size;      /* kelas stack fiber ini (budget JS) */
    uintptr_t saved_top;    /* anchor overflow stack fiber ini */
    mr_fiber *f;
    MBJSContext *ctx;
    MBJSValue fn, send, yieldv, result, exc;
} JFiber;
typedef struct { int used; mr_chan *c; } JChan;
typedef struct { int used; mr_sched *s; } JSched;

static JFiber **g_fibers; static int g_fibers_cap;
static JChan **g_chans;   static int g_chans_cap;
static JSched **g_scheds; static int g_scheds_cap;
static MBJSValue *g_boxes; static int *g_box_free; static char *g_box_used;
static int g_boxes_cap, g_box_free_n;
static __thread JFiber *tls_current;

/* Registry array POINTER: struct dialokasi sendiri-sendiri supaya
   realloc registry tidak memindahkan alamat yang dipegang arg
   mr_fiber/tls_current (bug segfault 2000 fiber). Slot 0 = invalid. */
static int slot_alloc(void ***arr, int *cap, size_t elem)
{
    if (!*arr) {
        *cap = 64;
        *arr = calloc((size_t)*cap, sizeof(void *));
        if (!*arr) return -1;
    }
    for (int i = 1; i < *cap; i++)
        if (!(*arr)[i]) {
            (*arr)[i] = calloc(1, elem);
            return (*arr)[i] ? i : -1;
        }
    int old = *cap;
    *cap *= 2;
    void **na = realloc(*arr, (size_t)*cap * sizeof(void *));
    if (!na) return -1;
    memset(na + old, 0, (size_t)(*cap - old) * sizeof(void *));
    *arr = na;
    (*arr)[old] = calloc(1, elem);
    return (*arr)[old] ? old : -1;
}
static void slot_free(void **arr, int id)
{
    free(arr[id]);
    arr[id] = NULL;
}
static JFiber *fiber_of(MBJSContext *ctx, MBJSValueConst v)
{
    int32_t id;
    if (H.ToInt32(ctx, &id, v) || id <= 0 || id >= g_fibers_cap ||
        !g_fibers[id])
        return NULL;
    return g_fibers[id];
}
static JChan *chan_of(MBJSContext *ctx, MBJSValueConst v)
{
    int32_t id;
    if (H.ToInt32(ctx, &id, v) || id <= 0 || id >= g_chans_cap ||
        !g_chans[id])
        return NULL;
    return g_chans[id];
}
static JSched *sched_of(MBJSContext *ctx, MBJSValueConst v)
{
    int32_t id;
    if (H.ToInt32(ctx, &id, v) || id <= 0 || id >= g_scheds_cap ||
        !g_scheds[id])
        return NULL;
    return g_scheds[id];
}
static int box_put(MBJSContext *ctx, MBJSValueConst v)
{
    int id;
    if (g_box_free_n > 0) {
        id = g_box_free[--g_box_free_n];
    } else {
        if (!g_boxes) {
            g_boxes_cap = 64;
            g_boxes = malloc((size_t)g_boxes_cap * sizeof *g_boxes);
            g_box_free = malloc((size_t)g_boxes_cap * sizeof *g_box_free);
            g_box_used = calloc((size_t)g_boxes_cap, 1);
            if (!g_boxes || !g_box_free || !g_box_used) return -1;
            for (int i = 0; i < g_boxes_cap; i++) g_boxes[i] = MBJS_UNDEFINED;
            id = 1;
        } else {
            id = -1;
            for (int i = 1; i < g_boxes_cap; i++)
                if (!g_box_used[i]) { id = i; break; }
            if (id < 0) {
                int old = g_boxes_cap;
                g_boxes_cap *= 2;
                g_boxes = realloc(g_boxes, (size_t)g_boxes_cap * sizeof *g_boxes);
                g_box_free = realloc(g_box_free,
                                     (size_t)g_boxes_cap * sizeof *g_box_free);
                g_box_used = realloc(g_box_used, (size_t)g_boxes_cap);
                if (!g_boxes || !g_box_free || !g_box_used) return -1;
                memset(g_box_used + old, 0, (size_t)(g_boxes_cap - old));
                for (int i = old; i < g_boxes_cap; i++)
                    g_boxes[i] = MBJS_UNDEFINED;
                id = old;
            }
        }
    }
    g_box_used[id] = 1;
    g_boxes[id] = H.DupValue(ctx, v);
    return id;
}
static MBJSValue box_take(int id) /* pindahkan kepemilikan ke pemanggil */
{
    if (id <= 0 || id >= g_boxes_cap) return MBJS_UNDEFINED;
    MBJSValue v = g_boxes[id];
    g_boxes[id] = MBJS_UNDEFINED;
    g_box_used[id] = 0;
    if (g_box_free_n < g_boxes_cap) g_box_free[g_box_free_n++] = id;
    return v;
}
static void box_drop(MBJSContext *ctx, int id)
{
    MBJSValue v = box_take(id);
    H.FreeValue(ctx, v);
}

/* ---------- budget stack per fiber ----------
 * Akar segfault JIT lama ada dua: (1) scratch compiler JIT ~304-340 KiB
 * di stack C, melebihi stack fiber maks 256 KiB (sudah dipindah ke heap
 * di engine: mb-lli-cp.c); (2) budget overflow engine default 1 MiB
 * di-anchor ke SP fiber, jadi limit-nya jauh di bawah guard page dan
 * cek overflow tidak pernah menyala sebelum hardware. Di sini tiap
 * fiber meng-anchor budget-nya sendiri (stack_size - margin) dan
 * pemanggil memulihkan anchor-nya sesudah resume/run, jadi rekursi JS
 * terlalu dalam di fiber = RangeError stack overflow, bukan SIGSEGV,
 * dan JIT tidak perlu lagi dimatikan global. */
#define MR_JS_STACK_MARGIN (8 * 1024)
typedef struct { uintptr_t top; size_t budget; int have; } StackAnchor;
static StackAnchor anchor_save(MBJSContext *ctx)
{
    StackAnchor a; a.top = 0; a.budget = 0; a.have = 0;
    if (H.GetStackTop && H.GetMaxStackSize) {
        MBJSRuntime *rt = H.GetRuntime(ctx);
        a.top = H.GetStackTop(rt);
        a.budget = H.GetMaxStackSize(rt);
        a.have = 1;
    }
    return a;
}
static void anchor_restore(MBJSContext *ctx, StackAnchor a)
{
    MBJSRuntime *rt = H.GetRuntime(ctx);
    if (a.have && H.SetStackTop && H.SetMaxStackSize) {
        H.SetMaxStackSize(rt, a.budget);
        H.SetStackTop(rt, a.top);
    } else {
        H.UpdateStackTop(rt);
    }
}
/* Bangun di fiber j (entry pertama atau sesudah switch): pasang lagi
 * anchor milik fiber ini, bukan SP saat ini (fiber lain bisa saja yang
 * terakhir meng-anchor) dan bukan budget pemanggil. */
static void anchor_fiber(MBJSContext *ctx, JFiber *j, int first_entry)
{
    MBJSRuntime *rt = H.GetRuntime(ctx);
    if (H.SetMaxStackSize && j->stack_size > MR_JS_STACK_MARGIN)
        H.SetMaxStackSize(rt, j->stack_size - MR_JS_STACK_MARGIN);
    if (first_entry || !j->saved_top || !H.SetStackTop) {
        H.UpdateStackTop(rt);
        if (H.GetStackTop) j->saved_top = H.GetStackTop(rt);
    } else {
        H.SetStackTop(rt, j->saved_top);
    }
}
/* Fiber yang benar-benar sedang jalan. tls_current saja tidak cukup:
 * sesudah switch scheduler, fiber yang bangun lagi bukan yang terakhir
 * masuk jfiber_main, jadi tls_current bisa menunjuk fiber lain. */
static JFiber *self_jfiber(void)
{
    mr_fiber *me = mr_self();
    if (!me) return NULL;
    if (tls_current && tls_current->f == me) return tls_current;
    for (int i = 1; i < g_fibers_cap; i++)
        if (g_fibers[i] && g_fibers[i]->f == me) {
            tls_current = g_fibers[i];
            return tls_current;
        }
    return NULL;
}
static void anchor_self(MBJSContext *ctx)
{
    JFiber *j = self_jfiber();
    if (j) anchor_fiber(ctx, j, 0);
    else H.UpdateStackTop(H.GetRuntime(ctx));
}

/* ---------- trampoline: body JS jalan di stack fiber ---------- */
static void *jfiber_main(void *arg)
{
    JFiber *j = arg;
    tls_current = j;
    anchor_fiber(j->ctx, j, 1);
    MBJSValue r = H.Call(j->ctx, j->fn, MBJS_UNDEFINED, 1, &j->send);
    if (MBJS_IsException(r)) {
        j->exc = H.GetException(j->ctx);
        j->has_exc = 1;
    } else {
        j->result = r;
    }
    j->done = 1;
    tls_current = NULL;
    return NULL;
}
static JFiber *jfiber_new(MBJSContext *ctx, MBJSValueConst fn)
{
    int id = slot_alloc((void ***)&g_fibers, &g_fibers_cap, sizeof(JFiber));
    if (id < 0) return NULL;
    JFiber *j = g_fibers[id];
    j->used = 1;
    j->ctx = ctx;
    j->fn = H.DupValue(ctx, fn);
    j->send = j->yieldv = j->result = j->exc = MBJS_UNDEFINED;
    return j;
}
static int jfiber_id(JFiber *j)
{
    for (int i = 1; i < g_fibers_cap; i++)
        if (g_fibers[i] == j) return i;
    return 0;
}
static void stack_top(MBJSContext *ctx)
{
    /* Sesudah blocking/switch: anchor fiber yang sedang jalan lagi. */
    anchor_self(ctx);
}
static MBJSValue outcome(MBJSContext *ctx, JFiber *j)
{
    /* {done, value} atau lempar exception fiber apa adanya */
    if (j->has_exc) {
        MBJSValue e = j->exc;
        j->exc = MBJS_UNDEFINED;
        j->has_exc = 0;
        return H.Throw(ctx, e);
    }
    MBJSValue o = H.NewObject(ctx);
    H.SetPropertyStr(ctx, o, "done", MBJS_NewBool(ctx, j->done != 0));
    H.SetPropertyStr(ctx, o, "value",
                     H.DupValue(ctx, j->done ? j->result : j->yieldv));
    return o;
}
static int arg_stack(MBJSContext *ctx, int argc, MBJSValueConst *argv, int i)
{
    int32_t v = MR_STACK_LARGE;
    if (argc > i && !MBJS_IsUndefined(argv[i]))
        H.ToInt32(ctx, &v, argv[i]);
    /* body JS: interpreter makan ~19KiB stack; kelas TINY 16KiB
       segfault di guard page, jadi minimum JS = SMALL 32KiB */
    if (v <= 0) return MR_STACK_LARGE;
    return v < MR_STACK_SMALL ? MR_STACK_SMALL : v;
}

/* ---------- fungsi JS ---------- */
static MBJSValue js_fiber_create(MBJSContext *ctx, MBJSValueConst thisv,
                                 int argc, MBJSValueConst *argv)
{
    (void)thisv;
    if (argc < 1 || !H.IsFunction(ctx, argv[0]))
        return H.ThrowTypeError(ctx, "fiber(fn[, stackSize])");
    JFiber *j = jfiber_new(ctx, argv[0]);
    if (!j) return H.ThrowTypeError(ctx, "fiber: registry penuh");
    j->stack_size = (size_t)arg_stack(ctx, argc, argv, 1);
    j->f = mr_fiber_create(jfiber_main, j, j->stack_size);
    if (!j->f) {
        H.FreeValue(ctx, j->fn);
        slot_free((void **)g_fibers, jfiber_id(j));
        return H.ThrowTypeError(ctx, "fiber: stack alloc gagal");
    }
    return MBJS_NewInt32(ctx, jfiber_id(j));
}
static MBJSValue js_resume(MBJSContext *ctx, MBJSValueConst thisv,
                           int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JFiber *j = argc > 0 ? fiber_of(ctx, argv[0]) : NULL;
    if (!j) return H.ThrowTypeError(ctx, "resume(fiberId[, value])");
    if (j->sched_owned)
        return H.ThrowTypeError(ctx, "resume: fiber scheduler jalan via run()");
    if (j->done) return outcome(ctx, j);
    H.FreeValue(ctx, j->send);
    j->send = argc > 1 ? H.DupValue(ctx, argv[1]) : MBJS_UNDEFINED;
    JFiber *prev = tls_current;
    StackAnchor caller = anchor_save(ctx);
    tls_current = j;
    mr_resume(j->f, NULL, NULL);
    tls_current = prev;
    anchor_restore(ctx, caller); /* balik ke stack/budget pemanggil */
    return outcome(ctx, j);
}
static MBJSValue js_yield(MBJSContext *ctx, MBJSValueConst thisv,
                          int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JFiber *j = self_jfiber();
    if (!j)
        return H.ThrowTypeError(ctx, "yieldValue() hanya di dalam fiber");
    H.FreeValue(ctx, j->yieldv);
    j->yieldv = argc > 0 ? H.DupValue(ctx, argv[0]) : MBJS_UNDEFINED;
    mr_yield(NULL);
    stack_top(ctx); /* bangun lagi di stack fiber ini */
    if (mr_cancelled() && j->sched_owned) {
        /* kooperatif: shim JS yang memutuskan throw; tandai lewat nilai
           khusus tidak bisa, jadi lempar Error biasa di sini */
        return H.ThrowTypeError(ctx, "mochirountine: cancelled");
    }
    return H.DupValue(ctx, j->send);
}
static MBJSValue js_fiber_done(MBJSContext *ctx, MBJSValueConst thisv,
                               int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JFiber *j = argc > 0 ? fiber_of(ctx, argv[0]) : NULL;
    return MBJS_NewBool(ctx, j && j->done);
}
static MBJSValue js_fiber_destroy(MBJSContext *ctx, MBJSValueConst thisv,
                                  int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JFiber *j = argc > 0 ? fiber_of(ctx, argv[0]) : NULL;
    if (!j) return MBJS_UNDEFINED;
    if (!j->done && mr_fiber_done(j->f) == 0 && j->f)
        return H.ThrowTypeError(ctx, "destroy: fiber belum selesai");
    mr_fiber_destroy(j->f);
    H.FreeValue(ctx, j->fn);
    H.FreeValue(ctx, j->send);
    H.FreeValue(ctx, j->yieldv);
    H.FreeValue(ctx, j->result);
    H.FreeValue(ctx, j->exc);
    slot_free((void **)g_fibers, jfiber_id(j));
    return MBJS_UNDEFINED;
}
static MBJSValue js_stack_used(MBJSContext *ctx, MBJSValueConst thisv,
                               int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JFiber *j = argc > 0 ? fiber_of(ctx, argv[0]) : NULL;
    return MBJS_NewInt32(ctx, j ? (int32_t)mr_fiber_stack_used(j->f) : 0);
}
static MBJSValue js_self(MBJSContext *ctx, MBJSValueConst thisv,
                         int argc, MBJSValueConst *argv)
{
    (void)thisv; (void)argc; (void)argv;
    { JFiber *j = self_jfiber();
    return MBJS_NewInt32(ctx, j ? jfiber_id(j) : 0); }
}

/* scheduler (workers=1 untuk body JS, lihat header) */
static MBJSValue js_sched_create(MBJSContext *ctx, MBJSValueConst thisv,
                                 int argc, MBJSValueConst *argv)
{
    (void)thisv;
    int32_t workers = 1;
    if (argc > 0 && !MBJS_IsUndefined(argv[0]))
        H.ToInt32(ctx, &workers, argv[0]);
    if (workers != 1)
        return H.ThrowTypeError(ctx,
            "sched(workers): body JS satu MBJSContext hanya aman workers=1; "
            "M:N penuh dari C (mr_sched_create)");
    int id = slot_alloc((void ***)&g_scheds, &g_scheds_cap, sizeof(JSched));
    if (id < 0) return H.ThrowTypeError(ctx, "sched: registry penuh");
    g_scheds[id]->used = 1;
    g_scheds[id]->s = mr_sched_create(1);
    return MBJS_NewInt32(ctx, id);
}
static MBJSValue js_go(MBJSContext *ctx, MBJSValueConst thisv,
                       int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JSched *s = argc > 0 ? sched_of(ctx, argv[0]) : NULL;
    if (!s || argc < 2 || !H.IsFunction(ctx, argv[1]))
        return H.ThrowTypeError(ctx, "go(schedId, fn[, stackSize])");
    JFiber *j = jfiber_new(ctx, argv[1]);
    if (!j) return H.ThrowTypeError(ctx, "go: registry penuh");
    j->sched_owned = 1;
    if (argc > 3) { /* argumen awal go(fn, arg) */
        H.FreeValue(ctx, j->send);
        j->send = H.DupValue(ctx, argv[3]);
    }
    j->stack_size = (size_t)arg_stack(ctx, argc, argv, 2);
    j->f = mr_go(s->s, jfiber_main, j, j->stack_size);
    if (!j->f) {
        H.FreeValue(ctx, j->fn); H.FreeValue(ctx, j->send);
        slot_free((void **)g_fibers, jfiber_id(j));
        return H.ThrowTypeError(ctx, "go: stack alloc gagal");
    }
    return MBJS_NewInt32(ctx, jfiber_id(j));
}
static MBJSValue js_sched_run(MBJSContext *ctx, MBJSValueConst thisv,
                              int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JSched *s = argc > 0 ? sched_of(ctx, argv[0]) : NULL;
    if (!s) return H.ThrowTypeError(ctx, "run(schedId)");
    StackAnchor caller = anchor_save(ctx);
    mr_sched_run(s->s);
    tls_current = NULL;
    anchor_restore(ctx, caller);
    return MBJS_NewInt32(ctx, (int32_t)mr_switch_count(s->s));
}
static MBJSValue js_sched_destroy(MBJSContext *ctx, MBJSValueConst thisv,
                                  int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JSched *s = argc > 0 ? sched_of(ctx, argv[0]) : NULL;
    if (s) {
        mr_sched_destroy(s->s);
        for (int i = 1; i < g_scheds_cap; i++)
            if (g_scheds[i] == s) slot_free((void **)g_scheds, i);
    }
    return MBJS_UNDEFINED;
}
static MBJSValue js_join(MBJSContext *ctx, MBJSValueConst thisv,
                         int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JFiber *j = argc > 0 ? fiber_of(ctx, argv[0]) : NULL;
    if (!j) return H.ThrowTypeError(ctx, "join(fiberId)");
    int r = mr_join(j->f, NULL);
    stack_top(ctx);
    if (r != MR_OK && !j->done)
        return H.ThrowTypeError(ctx, "join: fiber belum selesai");
    return outcome(ctx, j);
}
static MBJSValue js_sleep(MBJSContext *ctx, MBJSValueConst thisv,
                          int argc, MBJSValueConst *argv)
{
    (void)thisv;
    int32_t ms = 0;
    if (argc > 0) H.ToInt32(ctx, &ms, argv[0]);
    mr_sleep_ms(ms > 0 ? ms : 0);
    stack_top(ctx);
    if (mr_cancelled())
        return H.ThrowTypeError(ctx, "mochirountine: cancelled");
    return MBJS_UNDEFINED;
}
static MBJSValue js_cancel(MBJSContext *ctx, MBJSValueConst thisv,
                           int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JFiber *j = argc > 0 ? fiber_of(ctx, argv[0]) : NULL;
    return MBJS_NewInt32(ctx, j ? mr_cancel(j->f) : MR_ERR);
}
static MBJSValue js_cancelled(MBJSContext *ctx, MBJSValueConst thisv,
                              int argc, MBJSValueConst *argv)
{
    (void)thisv; (void)argc; (void)argv;
    return MBJS_NewBool(ctx, mr_cancelled() != 0);
}

/* channel: nilai lewat kotak registry, void* = id kotak */
static MBJSValue js_chan_create(MBJSContext *ctx, MBJSValueConst thisv,
                                int argc, MBJSValueConst *argv)
{
    (void)thisv;
    int32_t cap = 0;
    if (argc > 0 && !MBJS_IsUndefined(argv[0]))
        H.ToInt32(ctx, &cap, argv[0]);
    int id = slot_alloc((void ***)&g_chans, &g_chans_cap, sizeof(JChan));
    if (id < 0) return H.ThrowTypeError(ctx, "chan: registry penuh");
    g_chans[id]->used = 1;
    g_chans[id]->c = mr_chan_create(cap > 0 ? (size_t)cap : 0);
    return MBJS_NewInt32(ctx, id);
}
static MBJSValue chan_result(MBJSContext *ctx, int code, void *v)
{
    MBJSValue o = H.NewObject(ctx);
    H.SetPropertyStr(ctx, o, "code", MBJS_NewInt32(ctx, code));
    H.SetPropertyStr(ctx, o, "value",
                     code == MR_OK ? box_take((int)(uintptr_t)v)
                                   : MBJS_UNDEFINED);
    return o;
}
static MBJSValue js_chan_send(MBJSContext *ctx, MBJSValueConst thisv,
                              int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JChan *c = argc > 0 ? chan_of(ctx, argv[0]) : NULL;
    if (!c || argc < 2) return H.ThrowTypeError(ctx, "chanSend(chanId, value)");
    int box = box_put(ctx, argv[1]);
    if (box < 0) return H.ThrowTypeError(ctx, "chanSend: kotak nilai penuh");
    int r = mr_chan_send(c->c, (void *)(uintptr_t)box);
    stack_top(ctx);
    if (r != MR_OK) box_drop(ctx, box);
    return MBJS_NewInt32(ctx, r);
}
static MBJSValue js_chan_recv(MBJSContext *ctx, MBJSValueConst thisv,
                              int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JChan *c = argc > 0 ? chan_of(ctx, argv[0]) : NULL;
    if (!c) return H.ThrowTypeError(ctx, "chanRecv(chanId)");
    void *v = NULL;
    int r = mr_chan_recv(c->c, &v);
    stack_top(ctx);
    return chan_result(ctx, r, v);
}
static MBJSValue js_chan_try_send(MBJSContext *ctx, MBJSValueConst thisv,
                                  int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JChan *c = argc > 0 ? chan_of(ctx, argv[0]) : NULL;
    if (!c || argc < 2) return H.ThrowTypeError(ctx, "chanTrySend(chanId, value)");
    int box = box_put(ctx, argv[1]);
    if (box < 0) return H.ThrowTypeError(ctx, "chanTrySend: kotak nilai penuh");
    int r = mr_chan_try_send(c->c, (void *)(uintptr_t)box);
    if (r != MR_OK) box_drop(ctx, box);
    return MBJS_NewInt32(ctx, r);
}
static MBJSValue js_chan_try_recv(MBJSContext *ctx, MBJSValueConst thisv,
                                  int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JChan *c = argc > 0 ? chan_of(ctx, argv[0]) : NULL;
    if (!c) return H.ThrowTypeError(ctx, "chanTryRecv(chanId)");
    void *v = NULL;
    int r = mr_chan_try_recv(c->c, &v);
    return chan_result(ctx, r, v);
}
static MBJSValue js_chan_close(MBJSContext *ctx, MBJSValueConst thisv,
                               int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JChan *c = argc > 0 ? chan_of(ctx, argv[0]) : NULL;
    if (c) mr_chan_close(c->c);
    return MBJS_UNDEFINED;
}
static MBJSValue js_chan_destroy(MBJSContext *ctx, MBJSValueConst thisv,
                                 int argc, MBJSValueConst *argv)
{
    (void)thisv;
    JChan *c = argc > 0 ? chan_of(ctx, argv[0]) : NULL;
    if (c) {
        mr_chan_destroy(c->c);
        for (int i = 1; i < g_chans_cap; i++)
            if (g_chans[i] == c) slot_free((void **)g_chans, i);
    }
    return MBJS_UNDEFINED;
}

/* info */
static MBJSValue js_backend(MBJSContext *ctx, MBJSValueConst thisv,
                            int argc, MBJSValueConst *argv)
{
    (void)thisv; (void)argc; (void)argv;
    const char *b = mr_backend();
    return H.NewStringLen(ctx, b, strlen(b));
}
static MBJSValue js_resolve_mode(MBJSContext *ctx, MBJSValueConst thisv,
                                 int argc, MBJSValueConst *argv)
{
    (void)thisv; (void)argc; (void)argv;
    return H.NewStringLen(ctx, H.mode, strlen(H.mode));
}
static MBJSValue js_overhead(MBJSContext *ctx, MBJSValueConst thisv,
                             int argc, MBJSValueConst *argv)
{
    (void)thisv; (void)argc; (void)argv;
    return MBJS_NewInt32(ctx, (int32_t)mr_fiber_overhead_bytes());
}
static MBJSValue js_pool_stats(MBJSContext *ctx, MBJSValueConst thisv,
                               int argc, MBJSValueConst *argv)
{
    (void)thisv; (void)argc; (void)argv;
    size_t pooled = 0, bytes = 0;
    mr_pool_stats(&pooled, &bytes);
    MBJSValue o = H.NewObject(ctx);
    /* float64: bytes reservasi pool gampang lewat int32 (2000 stack x
     * 1MiB reservasi = 2GiB) dan dulu terbaca 0/negatif di JS */
    H.SetPropertyStr(ctx, o, "pooled", __JS_NewFloat64((double)pooled));
    H.SetPropertyStr(ctx, o, "bytes", __JS_NewFloat64((double)bytes));
    return o;
}

static MBJSValue js_jit_mode(MBJSContext *ctx, MBJSValueConst thisv,
                             int argc, MBJSValueConst *argv)
{
    (void)thisv; (void)argc; (void)argv;
    return MBJS_NewInt32(ctx, H.GetMochiLLI(H.GetRuntime(ctx)));
}

static const MBJSCFunctionListEntry mr_exports[] = {
    MBJS_CFUNC_DEF("fiberCreate", 2, js_fiber_create),
    MBJS_CFUNC_DEF("resume", 2, js_resume),
    MBJS_CFUNC_DEF("yieldValue", 1, js_yield),
    MBJS_CFUNC_DEF("fiberDone", 1, js_fiber_done),
    MBJS_CFUNC_DEF("fiberDestroy", 1, js_fiber_destroy),
    MBJS_CFUNC_DEF("stackUsed", 1, js_stack_used),
    MBJS_CFUNC_DEF("selfId", 0, js_self),
    MBJS_CFUNC_DEF("schedCreate", 1, js_sched_create),
    MBJS_CFUNC_DEF("go", 4, js_go),
    MBJS_CFUNC_DEF("schedRun", 1, js_sched_run),
    MBJS_CFUNC_DEF("schedDestroy", 1, js_sched_destroy),
    MBJS_CFUNC_DEF("join", 1, js_join),
    MBJS_CFUNC_DEF("sleepMs", 1, js_sleep),
    MBJS_CFUNC_DEF("cancel", 1, js_cancel),
    MBJS_CFUNC_DEF("cancelled", 0, js_cancelled),
    MBJS_CFUNC_DEF("chanCreate", 1, js_chan_create),
    MBJS_CFUNC_DEF("chanSend", 2, js_chan_send),
    MBJS_CFUNC_DEF("chanRecv", 1, js_chan_recv),
    MBJS_CFUNC_DEF("chanTrySend", 2, js_chan_try_send),
    MBJS_CFUNC_DEF("chanTryRecv", 1, js_chan_try_recv),
    MBJS_CFUNC_DEF("chanClose", 1, js_chan_close),
    MBJS_CFUNC_DEF("chanDestroy", 1, js_chan_destroy),
    MBJS_CFUNC_DEF("backend", 0, js_backend),
    MBJS_CFUNC_DEF("resolveMode", 0, js_resolve_mode),
    MBJS_CFUNC_DEF("overheadBytes", 0, js_overhead),
    MBJS_CFUNC_DEF("poolStats", 0, js_pool_stats),
    MBJS_CFUNC_DEF("jitMode", 0, js_jit_mode),
};

static int mr_mod_init(MBJSContext *ctx, MBJSModuleDef *m)
{
    return H.SetModuleExportList(ctx, m, mr_exports,
                                 (int)(sizeof mr_exports / sizeof mr_exports[0]));
}

MBJSModuleDef *mbjs_init_module(MBJSContext *ctx, const char *name)
{
    if (host_resolve() != 0) {
        fprintf(stderr,
                "mochirountine: entry point MBJS_* tidak ketemu di host "
                "(dlsym gagal, .symtab tidak ada/stripped)\n");
        return NULL;
    }
    /* JIT TIDAK lagi dimatikan global. Akar segfault lama: scratch
       compiler copy-and-patch ~304-340 KiB di stack C (fiber maks
       256 KiB) + budget overflow 1 MiB yang tidak pernah menyala di
       stack fiber. Engine memindah scratch ke heap dan menunda compile
       native bila sisa budget <64 KiB; binding meng-anchor budget per
       fiber (lihat anchor_fiber). MOCHIROUNTINE_NO_JIT=1 memaksa
       interpreter murni untuk perbandingan/eksperimen. */
    if (getenv("MOCHIROUNTINE_NO_JIT"))
        H.SetMochiLLI(H.GetRuntime(ctx), MBJS_MOCHILLI_OFF);
    MBJSModuleDef *m = H.NewCModule(ctx, name, mr_mod_init);
    if (!m) return NULL;
    H.AddModuleExportList(ctx, m, mr_exports,
                          (int)(sizeof mr_exports / sizeof mr_exports[0]));
    return m;
}
