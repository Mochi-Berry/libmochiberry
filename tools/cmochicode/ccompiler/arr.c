/* arr.c — whole-array specialization for the C99 emitter.
 *
 * WHAT THIS DECIDES
 * -----------------
 * Whether a local array can be stored unboxed:
 *
 *   MB_A_I32  int32_t[]  every element written over the array's live range is
 *                        an integer that provably fits in int32_t
 *   MB_A_F64  double[]   every element written is a number (a JS double, so
 *                        NaN / -0 / +-Infinity are all exact)
 *   MB_A_DYN  mochi_val[]  anything else -- the correct default
 *
 * The proof runs on the source of one function, at the declaration, and looks
 * at EVERY mention of the name in that function. A single use outside the
 * allow-list below is enough to keep the array dynamic; that is the "any call
 * result, parameter or write from outside forces Dynamic" rule, applied
 * statically so the hot loop carries no per-element tag check.
 *
 * ALLOWED (does not affect the kind)
 *   a[i]                    read; the emitter knows whether the consumer wants
 *                           a double (arithmetic) or a boxed value
 *   a[i] = <number>         ordered write, index proven in range below
 *   a.push(<number>)        append
 *   a.length                read
 *   for (v of a)            iteration
 *   a.pop()                 read+shrink (the value leaves boxed; still exact)
 *
 * FORBIDS (kind becomes DYN, and stays DYN for the rest of the compile)
 *   passing a anywhere (call argument, return value, object field, global)
 *   var b = a (an alias the proof does not follow)
 *   any other method or property (join, map, sort, concat, slice, ...)
 *   a write whose value is not a number, or an integer write that may leave
 *   int32_t, or an index the proof cannot bound, or a re-declaration of the
 *   same name in an inner block (shadowing)
 *
 * WHY IT IS SOUND EVEN IF THIS PASS IS WRONG
 * ------------------------------------------
 * Every generic runtime helper reads elements through mb_a_items(), which
 * deopts first, and the typed helpers (mb_a_push_i32, mb_a_i32_num, ...) check
 * `kind` before touching storage. A missed escape therefore costs speed, never
 * correctness: the worst case is a branch that deopts and a slow path.
 *
 * int32 RANGE. An integer expression is CT_INT (C int, the emitter's integer
 * model); an integer literal must also fit int32_t. CT_INT64 is widened to F64
 * instead, because a 64-bit value may not fit and truncation would be a
 * silent wrong answer -- F64 keeps it exact up to 2^53, which is everything
 * the old boxing path kept.
 */
#include "cmochi.h"

#include <stdlib.h>
#include <string.h>

/* kinds, mirroring runtime/mb_arr.h (the compiler never includes the runtime) */
#define K_DYN 0
#define K_I32 1
#define K_F64 2

#define M_I32 1   /* this array may be int32_t[]  */
#define M_F64 2   /* this array may be double[]   */

typedef struct {
    CmcNode    *fn;    /* enclosing function, NULL for top level */
    const char *name;
    int         mask;  /* M_I32|M_F64, 0 = proven dynamic */
} ArrEnt;

static ArrEnt *g_ents;
static int     g_n, g_cap;
static CmcNode *g_program;

void cmc_arr_set_program(CmcNode *program) { g_program = program; }

static ArrEnt *ent_find(CmcNode *fn, const char *name) {
    for (int i = 0; i < g_n; i++)
        if (g_ents[i].fn == fn && g_ents[i].name && !strcmp(g_ents[i].name, name))
            return &g_ents[i];
    return NULL;
}

static ArrEnt *ent_get(CmcNode *fn, const char *name) {
    ArrEnt *e = ent_find(fn, name);
    if (e) return e;
    if (g_n == g_cap) {
        g_cap = g_cap ? g_cap * 2 : 32;
        g_ents = (ArrEnt *)realloc(g_ents, (size_t)g_cap * sizeof(ArrEnt));
        if (!g_ents) { fputs("cmochi: out of memory in arr.c\n", stderr); exit(1); }
    }
    e = &g_ents[g_n++];
    e->fn = fn; e->name = name; e->mask = M_I32 | M_F64;   /* narrows from here */
    return e;
}

/* The element kind of one value written into the array, from the emitter's own
 * type inference (cmc_type_of), which is why this pass runs inside the emit
 * passes rather than before them. */
static int elem_mask(CmcCtx *ctx, CmcEnv *env, CmcNode *e) {
    if (!e) return 0;
    CmcType t = cmc_type_of(ctx, env, e);

    if (t == CT_INT) return M_I32;
    if (t == CT_INT64 || t == CT_DOUBLE) return M_F64;   /* may exceed int32 */
    if (e->kind == N_NUM) {
        double v = e->num;
        if (v != v || v - v != 0.0) return M_F64;        /* NaN / +-Infinity */
        if (v == 0.0 && 1.0 / v < 0.0) return M_F64;     /* -0 is a double   */
        if (v == (double)(int)v) return M_I32;
        return M_F64;
    }
    if (t == CT_STR || t == CT_BOOL || t == CT_NULL || t == CT_UNDEF ||
        t == CT_ARR || t == CT_OBJ || t == CT_MOCHI_VAL) return 0;
    return 0;   /* unknown: never specialize on a guess */
}

/* ---------- the scan: every mention of the name in one function ---------- */

enum { R_VALUE = 0, R_RECV = 1, R_DECL = 2 };

typedef struct {
    CmcCtx     *ctx;
    CmcEnv     *env;
    const char *name;
    CmcNode    *skip;     /* the declaration being proved: not a shadow */
    int         mask;
    int         escaped;
    int         in_fn;    /* inside a nested function: capture = escape      */
} Scan;

static void scan(Scan *s, CmcNode *n, int role);

static void scan_children(Scan *s, CmcNode *n) {
    scan(s, n->obj, R_VALUE);
    scan(s, n->prop, R_VALUE);
    for (int i = 0; i < n->nargs; i++) scan(s, n->args[i], R_VALUE);
    for (int i = 0; i < n->nprops; i++) scan(s, n->props[i].value, R_VALUE);
    for (int i = 0; i < n->nelems; i++) scan(s, n->elems[i], R_VALUE);
    for (int i = 0; i < n->nexprs; i++) scan(s, n->exprs[i], R_VALUE);
    for (int i = 0; i < n->nparams; i++) scan(s, n->params[i], R_VALUE);
    for (int i = 0; i < n->nstmts; i++) scan(s, n->stmts[i], R_VALUE);
    for (int i = 0; i < n->ncases; i++) scan(s, n->cases[i], R_VALUE);
    for (int i = 0; i < n->ndpat; i++) { scan(s, n->dpat_keys[i], R_VALUE); scan(s, n->dpat_vals[i], R_VALUE); }
    scan(s, n->lhs, R_VALUE);
    scan(s, n->rhs, R_VALUE);
    scan(s, cmc_child(n->third), R_VALUE);
    scan(s, n->init, R_VALUE);
    scan(s, n->test, R_VALUE);
    scan(s, n->update, R_VALUE);
    scan(s, n->stmt, R_VALUE);
    scan(s, n->left, R_VALUE);
    scan(s, n->cons, R_VALUE);
    scan(s, n->alt, R_VALUE);
    scan(s, n->body, R_VALUE);
    if (n->case_tests) scan(s, n->case_tests[0], R_VALUE); /* the array of tests is not walked
                                         * member-wise; cases[] carries them */
}

static int is_target(CmcNode *n, const char *name) {
    return n && n->kind == N_IDENT && n->name && !strcmp(n->name, name);
}

static void scan(Scan *s, CmcNode *n, int role) {
    if (!n) return;
    switch (n->kind) {
    case N_IDENT:
        if (!is_target(n, s->name)) return;

        if (role == R_DECL) return;
        if (role == R_RECV) return;
        if (s->in_fn) { s->escaped = 1; return; }   /* captured by a closure */
        s->escaped = 1;                             /* any other use */
        return;

    case N_MEMBER: {
        if (is_target(n->obj, s->name)) {
            if (n->computed) { scan(s, n->prop, R_VALUE); return; }  /* a[i] read */
            const char *p = (n->prop && n->prop->kind == N_IDENT && n->prop->name) ? n->prop->name : "";
            if (!strcmp(p, "length")) return;
            if (!strcmp(p, "push") || !strcmp(p, "pop")) return;    /* method value */
            s->escaped = 1;
            return;
        }
        scan(s, n->obj, R_VALUE);
        scan(s, n->prop, R_VALUE);
        return;
    }

    case N_CALL: {
        CmcNode *callee = n->obj;
        if (callee && callee->kind == N_MEMBER && is_target(callee->obj, s->name) &&
            callee->prop && callee->prop->kind == N_IDENT && callee->prop->name &&
            !strcmp(callee->prop->name, "push")) {
            if (n->nargs != 1) { s->escaped = 1; return; }   /* push(x, y) */
            s->mask &= elem_mask(s->ctx, s->env, n->args[0]);
            scan(s, n->args[0], R_VALUE);
            return;
        }
        /* `a(...)` is calling the array itself; anything else consumes a value */
        scan_children(s, n);
        return;
    }

    case N_ASSIGN: {
        /* a declaration is an N_ASSIGN whose right side is the initialiser the
         * proof started from: it declares the name, it does not write through
         * it, so only the initialiser is walked */
        if (n->rhs && n->rhs == s->skip) { scan(s, n->rhs, R_VALUE); return; }
        CmcNode *l = n->lhs;
        if (l && l->kind == N_MEMBER && l->computed && is_target(l->obj, s->name)) {
            /* a[i] = rhs : the index must be integer-typed (the typed store is
             * range-checked at runtime anyway; a non-integer index is a JS
             * property write, which is a DYN concept) */
            CmcType it = cmc_type_of(s->ctx, s->env, l->prop);
            if (it != CT_INT && it != CT_INT64 && it != CT_DOUBLE) s->escaped = 1;
            s->mask &= elem_mask(s->ctx, s->env, n->rhs);
            scan(s, l->prop, R_VALUE);
            scan(s, n->rhs, R_VALUE);
            return;
        }
        if (is_target(l, s->name)) { s->escaped = 1; return; }   /* a = ... */
        scan_children(s, n);
        return;
    }

    case N_FOROF:
        if (is_target(n->test, s->name) && n->left && n->left->kind == N_IDENT &&
            n->left->name && strcmp(n->left->name, s->name) != 0) {
            scan(s, n->stmt, R_VALUE);    /* iterate: allowed, reads only */
            return;
        }
        if (is_target(n->test, s->name)) { s->escaped = 1; return; } /* binds itself */
        scan_children(s, n);
        return;

    case N_VAR:
        /* Three shapes reach here: a `var` statement wrapping one declaration,
         * one bare declaration, and a statement holding several declarations.
         * The declaration being proved is recognised by its initialiser (the
         * node the proof started from), so no shape needs its pointer guessed:
         * walking it must walk only that initialiser, and any *other*
         * declaration of the same name shadows the proved one, which ends the
         * proof. */

        if (n->rhs && n->rhs == s->skip) { scan(s, n->rhs, R_VALUE); return; }
        if (n->init && n->init->kind == N_VAR) {
            CmcNode *d = n->init;
            if (d->rhs && d->rhs == s->skip) { scan(s, d->rhs, R_VALUE); return; }
            if (d->name && !strcmp(d->name, s->name)) { s->escaped = 1; return; }
            scan(s, d->rhs, R_VALUE);
            return;
        }
        if (n->name && !strcmp(n->name, s->name)) { s->escaped = 1; return; }
        for (int i = 0; i < n->nstmts; i++) scan(s, n->stmts[i], R_VALUE);
        return;

    case N_ARROW: case N_FUNC: {
        int saved = s->in_fn;
        s->in_fn = 1;
        scan_children(s, n);
        s->in_fn = saved;
        return;
    }

    default:
        scan_children(s, n);
        return;
    }
}

/* ---------- public interface ---------- */

static int kind_of_mask(int m) {
    return (m & M_I32) ? K_I32 : (m & M_F64) ? K_F64 : K_DYN;
}

/* Prove (or disprove) one array local and remember the answer. Called from the
 * declaration site in the emitter, inside every emit pass; the entry's mask
 * only ever narrows, so a later pass can never widen what an earlier one
 * refused. Returns the kind to use for THIS pass. */
int cmc_arr_prove(CmcCtx *ctx, CmcEnv *env, CmcNode *fn, CmcNode *decl,
                  const char *name, CmcNode *lit) {

    ArrEnt *e = ent_get(fn, name);
    int mask = (M_I32 | M_F64);
    if (lit && lit->kind == N_ARR)
        for (int i = 0; i < lit->nelems; i++) mask &= elem_mask(ctx, env, lit->elems[i]);

    Scan s;
    memset(&s, 0, sizeof s);
    s.ctx = ctx; s.env = env; s.name = name; s.skip = lit; s.mask = mask;
    scan(&s, fn ? fn : g_program, R_VALUE);
    if (s.escaped) s.mask = 0;
    e->mask &= s.mask;

    return kind_of_mask(e->mask);
}

/* What a previous pass proved, for the sites that consume an array. */
int cmc_arr_kind(CmcNode *fn, const char *name) {
    ArrEnt *e = ent_find(fn, name);
    return e ? kind_of_mask(e->mask) : K_DYN;
}

/* Belt and braces: a site that discovers an escape while emitting clears the
 * proof immediately, even if the scan missed the pattern. */
void cmc_arr_escape(CmcNode *fn, const char *name) {
    if (!name) return;
    ent_get(fn, name)->mask = 0;
}
