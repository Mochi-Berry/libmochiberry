/*
 * mbts_strip.c - MochiBerry TypeScript type eraser (lexer-driven, self-contained).
 *
 * Byte-offset-preserving TypeScript -> JavaScript erasure: every erased span is
 * replaced by spaces (newlines inside the span stay newlines) so the output has
 * exactly the same length as the input and runtime line:col diagnostics still
 * point at the original .ts source.
 *
 * Self-contained: its own scanner, its own output buffer, its own context
 * struct.  Only MBTS_OK / MBTS_DIAG / MBTS_OOM and MBTSStatus come from mbts.h.
 * No symbol from mbts.c is referenced.  Every helper is static and mbtsc_
 * prefixed; only mbts_strip() and MBTS_Free() are exported.
 *
 * Clean build:
 *   gcc -O2 -std=c11 -Wall -Wextra -I. -D_GNU_SOURCE -c mbts_strip.c -o build/mbts_strip.o
 */

#include "mbts.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stddef.h>

/* ------------------------------------------------------------------ */
/* Context / frame structs + forward declarations (landmine #2: every */
/* forward declaration precedes its first use).                        */
/* ------------------------------------------------------------------ */
typedef struct mbtsc_Frame {
    char kind;        /* 'p' paren, 'b' bracket, 'c' brace, 'T' template,
                         'S' template substitution */
    int  is_params;   /* paren is a parameter list                  */
    int  is_params_def; /* paren is *definitely* a parameter list
                           (function keyword, `=>`, or `{` body)   */
    int  is_control;  /* paren belongs to if/for/while/switch/...   */
    int  is_class;    /* brace is a class body                      */
    int  is_object;   /* brace is an object literal                 */
    int  is_ns;       /* brace is a namespace body                  */
    size_t ns_s, ns_e; /* namespace name span (for is_ns frames)   */
    int  ns_flat;     /* namespace was `A.B.C` (flattened lowering) */
    size_t ns_full_s, ns_full_e; /* full dotted path span for ns_flat */
    int  ns_export_parent; /* nested `export namespace`: assign into parent */
    int  ternary;     /* a '?' is pending at this level             */
    int  expect_var;  /* const/let/var seen at this level           */
    int  is_ctor;     /* paren is a constructor parameter list      */
} mbtsc_Frame;

typedef struct mbtsc_Ctx {
    const char *src;
    size_t      len;
    char       *out;
    mbtsc_Frame stk[128];
    size_t      n;          /* stack height (>= 1)                    */
    char        prev_sig;   /* last significant code char (0 = none)  */
    int         prev_expr;  /* prev token can end an expression       */
    int         at_stmt;    /* at a statement start                   */
    int         pending_class;   /* saw 'class', next '{' is a body   */
    int         class_hdr;       /* in a class header (extends/implements) */
    int         class_heritage;  /* extends/implements already seen in header */
    int         class_extends;   /* current class has an extends clause */
    size_t      dec_s[8], dec_e[8];       /* pending decorator expressions */
    int         ndec;
    size_t      clsdec_s[8], clsdec_e[8]; /* class decorators */
    int         nclsdec;
    size_t      dec_cls_s, dec_cls_e;     /* name of the decorated class */
    int         dec_has_cls;
    size_t      memdec_s[16][4], memdec_e[16][4];
    int         ndec_for_mem[16];
    size_t      memname_s[16], memname_e[16];
    int         nmemdec;
    int         ctor_pending;    /* saw 'constructor' in class body   */
    int         rettype;         /* just closed params ')': next ':'  */
    int         ns_depth;        /* >0 inside a namespace body        */
    int         pending_ns;      /* next '{' is a namespace body      */
    size_t      ns_name_s, ns_name_e;   /* current namespace name span */
    int         pending_ns_flat;        /* next namespace is dotted     */
    size_t      pending_ns_full_s, pending_ns_full_e; /* full path span  */
    int         pending_ns_export_parent; /* next ns assigns into parent */
    int         is_module;       /* file has a top-level import/export */
    /* ctor parameter-property names: source spans [s,e), in order */
    size_t      cprop_s[32], cprop_e[32];
    int         ncprop;
    const char *msg;        /* refusal message, NULL when none        */
    size_t      at;         /* refusal byte offset                    */
    /* splices: source span [start,end) replaced by generated code (for
       enum/namespace/param-props lowering).  The span is erased in place
       (spaces, newlines kept) and the code is spliced in at rebuild. */
    struct mbtsc_splice {
        size_t start, end;
        char  *code;
        size_t code_len;
    } *splices;
    int         nsplices;
    int         splice_cap;
} mbtsc_Ctx;

static int    mbtsc_is_ws(int c);
static int    mbtsc_is_ident_start(int c);
static int    mbtsc_is_ident_char(int c);
static size_t mbtsc_scan_ident_end(const char *src, size_t len, size_t i);
static size_t mbtsc_skip_ws(const char *src, size_t len, size_t i);
static size_t mbtsc_skip_comment(const char *src, size_t len, size_t i);
static size_t mbtsc_skip_quoted(const char *src, size_t len, size_t i, int q);
static size_t mbtsc_skip_regex(const char *src, size_t len, size_t i);
static size_t mbtsc_skip_template(const char *src, size_t len, size_t i);
static size_t mbtsc_scan_type(const char *src, size_t len, size_t i,
                              int stop_at_arrow);
static size_t mbtsc_match_angle(const char *src, size_t len, size_t i, int *ok);
static size_t mbtsc_match_brace(const char *src, size_t len, size_t i, int *ok);
static size_t mbtsc_stmt_end(const char *src, size_t len, size_t pos);
static void   mbtsc_erase(mbtsc_Ctx *c, size_t a, size_t b);
static int    mbtsc_refuse(mbtsc_Ctx *c, const char *msg, size_t at);
static void   mbtsc_pos(const char *src, size_t len, size_t off,
                        int *line, int *col);
static int    mbtsc_word_at(const char *src, size_t len, size_t i, const char *kw);
static int    mbtsc_is_type_look(const char *src, size_t a, size_t b);
static int    mbtsc_scan(mbtsc_Ctx *c);
static int    mbtsc_scan_import(mbtsc_Ctx *c, size_t start, size_t *out_i);
static int    mbtsc_scan_export(mbtsc_Ctx *c, size_t start, size_t *out_i);
static int    mbtsc_lower_enum(mbtsc_Ctx *c, size_t a, size_t *pi);
static int    mbtsc_lower_ctor_cprops(mbtsc_Ctx *c, const char *s, size_t len,
                                      size_t after_paren);
static int    mbtsc_lower_namespace(mbtsc_Ctx *c, size_t a, size_t *pi);
static int    mbtsc_splice(mbtsc_Ctx *c, size_t start, size_t end,
                           const char *code, size_t code_len);

/* ------------------------------------------------------------------ */
/* Tiny character predicates.  Bytes >= 0x80 are identifier characters  */
/* so UTF-8 sequences are never split.                                  */
/* ------------------------------------------------------------------ */
static int mbtsc_is_ws(int c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == '\f' || c == '\v';
}

static int mbtsc_is_ident_start(int c)
{
    return c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           c == '_' || c == '$';
}

static int mbtsc_is_ident_char(int c)
{
    return mbtsc_is_ident_start(c) || (c >= '0' && c <= '9');
}

static size_t mbtsc_scan_ident_end(const char *src, size_t len, size_t i)
{
    while (i < len && mbtsc_is_ident_char((unsigned char)src[i]))
        i++;
    return i;
}

static size_t mbtsc_skip_ws(const char *src, size_t len, size_t i)
{
    while (i < len && mbtsc_is_ws((unsigned char)src[i]))
        i++;
    return i;
}

/* true when kw matches at i and is not glued to a longer word */
static int mbtsc_word_at(const char *src, size_t len, size_t i, const char *kw)
{
    size_t k = 0;
    while (kw[k] != '\0') {
        if (i + k >= len || src[i + k] != kw[k])
            return 0;
        k++;
    }
    if (i + k < len && mbtsc_is_ident_char((unsigned char)src[i + k]))
        return 0;
    return 1;
}

/*
 * Heuristic: does the angle-group content in [a,b) look like a type argument
 * list rather than a comparison?  Requires at least one uppercase letter, a
 * dot, or a nested type-ish token.
 */
static int mbtsc_is_type_look(const char *src, size_t a, size_t b)
{
    size_t i;
    for (i = a; i < b; i++) {
        unsigned char ch = (unsigned char)src[i];
        if ((ch >= 'A' && ch <= 'Z') || ch == '.' || ch == '<' ||
            ch == '[' || ch == '{' || ch == ',' || ch == '?' || ch == '&')
            return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Lexical skipping.  Each returns the offset just past the construct.  */
/* ------------------------------------------------------------------ */
static size_t mbtsc_skip_comment(const char *src, size_t len, size_t i)
{
    if (i + 1 >= len || src[i] != '/')
        return i;
    if (src[i + 1] == '/') {
        i += 2;
        while (i < len && src[i] != '\n')
            i++;
        return i;
    }
    if (src[i + 1] == '*') {
        i += 2;
        while (i < len) {
            if (src[i] == '*' && i + 1 < len && src[i + 1] == '/')
                return i + 2;
            i++;
        }
        return len;
    }
    return i;
}

static size_t mbtsc_skip_quoted(const char *src, size_t len, size_t i, int q)
{
    i++; /* opening quote */
    while (i < len) {
        if (src[i] == '\\') {
            i += 2;
            continue;
        }
        if ((unsigned char)src[i] == (unsigned char)q)
            return i + 1;
        if (src[i] == '\n')   /* unterminated: bail out at the line end */
            return i;
        i++;
    }
    return len;
}

static size_t mbtsc_skip_regex(const char *src, size_t len, size_t i)
{
    int in_cls = 0;
    i++; /* opening slash */
    while (i < len) {
        char ch = src[i];
        if (ch == '\\') {
            i += 2;
            continue;
        }
        if (ch == '\n')
            return i;            /* not a regex after all */
        if (ch == '[') {
            in_cls = 1;
        } else if (ch == ']') {
            in_cls = 0;
        } else if (ch == '/' && !in_cls) {
            i++;
            while (i < len && mbtsc_is_ident_char((unsigned char)src[i]))
                i++;             /* flags */
            return i;
        }
        i++;
    }
    return len;
}

/* consumes a whole template literal starting at the backtick */
static size_t mbtsc_skip_template(const char *src, size_t len, size_t i)
{
    int br = 0;
    i++; /* opening backtick */
    while (i < len) {
        char ch = src[i];
        if (ch == '\\') {
            i += 2;
            continue;
        }
        if (ch == '`' && br == 0)
            return i + 1;
        if (ch == '$' && i + 1 < len && src[i + 1] == '{') {
            br++;
            i += 2;
            continue;
        }
        if (ch == '{' && br > 0) {
            br++;
            i++;
            continue;
        }
        if (ch == '}' && br > 0) {
            br--;
            i++;
            continue;
        }
        i++;
    }
    return len;
}

/* Find the offset just past the balanced '}' that closes the '{' at i. */
static size_t mbtsc_match_brace(const char *src, size_t len, size_t i, int *ok)
{
    int depth = 0;
    *ok = 0;
    if (i >= len || src[i] != '{')
        return i;
    while (i < len) {
        char ch = src[i];
        if (ch == '/' && i + 1 < len && (src[i + 1] == '/' || src[i + 1] == '*')) {
            i = mbtsc_skip_comment(src, len, i);
            continue;
        }
        if (ch == '"' || ch == '\'') {
            i = mbtsc_skip_quoted(src, len, i, ch);
            continue;
        }
        if (ch == '`') {
            i = mbtsc_skip_template(src, len, i);
            continue;
        }
        if (ch == '{') {
            depth++;
        } else if (ch == '}') {
            depth--;
            if (depth == 0) {
                *ok = 1;
                return i + 1;
            }
        }
        i++;
    }
    return len;
}

/*
 * Match an angle-bracket type argument / parameter list.  The '<' is at i.
 * Only characters that can legitimately appear inside a type argument list are
 * accepted; anything else (a semicolon, a stray operator, ...) makes the match
 * fail so the caller copies the text through untouched.
 */
static size_t mbtsc_match_angle(const char *src, size_t len, size_t i, int *ok)
{
    int angle = 0;
    int par = 0, brk = 0, brc = 0;
    *ok = 0;
    if (i >= len || src[i] != '<')
        return i;
    while (i < len) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == '"' || ch == '\'') {
            i = mbtsc_skip_quoted(src, len, i, ch);
            continue;
        }
        if (ch == '`') {
            i = mbtsc_skip_template(src, len, i);
            continue;
        }
        if (ch == '/' && i + 1 < len &&
            (src[i + 1] == '/' || src[i + 1] == '*')) {
            i = mbtsc_skip_comment(src, len, i);
            continue;
        }
        if (ch == '=' && i + 1 < len && src[i + 1] == '>') {
            i += 2;
            continue;
        }
        if (ch == '<') {
            angle++;
        } else if (ch == '>') {
            angle--;
            if (angle == 0 && par == 0 && brk == 0 && brc == 0) {
                *ok = 1;
                return i + 1;
            }
            if (angle < 0)
                return i;
        } else if (ch == ';') {
            if (brc == 0)
                return i;
        } else if (ch == '(') {
            par++;
        } else if (ch == ')') {
            if (par == 0)
                return i;
            par--;
        } else if (ch == '[') {
            brk++;
        } else if (ch == ']') {
            if (brk == 0)
                return i;
            brk--;
        } else if (ch == '{') {
            brc++;
        } else if (ch == '}') {
            if (brc == 0)
                return i;
            brc--;
        } else if (mbtsc_is_ident_char(ch) || mbtsc_is_ws(ch) ||
                   ch == ',' || ch == '|' || ch == '&' || ch == '.' ||
                   ch == '=' || ch == '?' || ch == ':' || ch == '!' ||
                   ch == '@') {
            /* allowed inside a type argument list */
        } else {
            return i;
        }
        i++;
    }
    return len;
}
/* mbts_strip_part2.c - helpers: type scanner, statement end, erase, diag */

/* Scan a type expression starting at pos (just after ':' / 'as' / '=' etc).
   Returns end offset (exclusive), or 0 if nothing type-like was consumed.
   stop_at_arrow: for return-type positions, stop at '=>' at depth 0. */
static size_t mbtsc_scan_type(const char *src, size_t len, size_t pos, int stop_at_arrow)
{
    size_t i = pos;
    int angle = 0, par = 0, brk = 0, brc = 0;
    int par_root = 0, type_arrow = 0, par_root_type = 0;
    int par_root_inner_arrow = 0, saw_type_arrow = 0;
    if (pos >= len)
        return 0;
    while (i < len) {
        unsigned char ch = (unsigned char)src[i];
        if (mbtsc_is_ws(ch)) { i++; continue; }
        if (ch == '/' && i + 1 < len && (src[i + 1] == '/' || src[i + 1] == '*')) {
            i = mbtsc_skip_comment(src, len, i);
            continue;
        }
        if (ch == '"' || ch == '\'') {
            i = mbtsc_skip_quoted(src, len, i, ch);
            continue;
        }
        if (ch == '`') {
            i = mbtsc_skip_template(src, len, i);
            continue;
        }
        if (ch == '<') { angle++; i++; continue; }
        if (ch == '>') {
            if (angle > 0) { angle--; i++; continue; }
            break;
        }
        if (ch == '(') {
            if (par == 0) {
                par_root = 1;
                par_root_type = 0;
                par_root_inner_arrow = 0;
            }
            par++; i++; continue;
        }
        if (ch == ')') {
            if (par > 0) {
                par--;
                if (par == 0 && par_root) {
                    type_arrow = par_root_type && !par_root_inner_arrow;
                    par_root = 0;
                    par_root_type = 0;
                    par_root_inner_arrow = 0;
                }
                i++; continue;
            }
            break;
        }
        if (ch == '[') { brk++; i++; continue; }
        if (ch == ']') {
            if (brk > 0) { brk--; i++; continue; }
            break;
        }
        if (ch == '{') {
            if (angle == 0 && par == 0 && brk == 0 && brc == 0) {
                int ok = 0;
                size_t end = mbtsc_match_brace(src, len, i, &ok);
                if (!ok)
                    break;
                {
                    size_t j = mbtsc_skip_ws(src, len, end);
                    if (j < len && src[j] == '{') { /* object type then body */
                        i = end;
                        continue;
                    }
                }
                if (stop_at_arrow)
                    break;               /* '{' is the function body */
                i = end;                 /* object type literal */
                continue;
            }
            brc++; i++; continue;
        }
        if (ch == '}') {
            if (brc > 0) { brc--; i++; continue; }
            break;
        }
        if (ch == ';' || ch == ',') {
            if (angle == 0 && par == 0 && brk == 0 && brc == 0)
                break;
            i++; continue;
        }
        if (ch == '=') {
            if (i + 1 < len && src[i + 1] == '>') {
                if (stop_at_arrow && saw_type_arrow && par == 0 && angle == 0 &&
                    brk == 0 && brc == 0)
                    break;
                if (type_arrow || par > 0 || angle > 0 || brk > 0 || brc > 0) {
                    if (par > 0 && brc == 0)
                        par_root_type = 1;
                    if (par > 0)
                        par_root_inner_arrow = 1;
                    if (par == 0 && angle == 0 && brk == 0 && brc == 0)
                        saw_type_arrow = 1;
                    type_arrow = 0;
                    i += 2;
                    continue;
                }
                if (stop_at_arrow)
                    break;
                i += 2;
                continue;
            }
            if (angle == 0 && par == 0 && brk == 0 && brc == 0)
                break;
            i++; continue;
        }
        if (ch == '-' && i + 1 < len && src[i + 1] == '>') {
            if (angle == 0 && par == 0 && brk == 0 && brc == 0 && stop_at_arrow)
                break;
            i += 2; continue;
        }
        if (ch == ':' && par > 0 && brc == 0)
            par_root_type = 1;
        if (ch == '|' || ch == '&' || ch == '?' || ch == ':' || ch == '.' ||
            ch == '!' || ch == '~' || ch == '*' || ch == '+' || ch == '@') {
            i++; continue;
        }
        if (mbtsc_is_ident_start(ch)) {
            i = mbtsc_scan_ident_end(src, len, i);
            continue;
        }
        if (ch >= '0' && ch <= '9') {
            while (i < len && (mbtsc_is_ident_char((unsigned char)src[i]) || src[i] == '.'))
                i++;
            continue;
        }
        break;
    }
    return (i > pos) ? i : 0;
}

/* Find the offset just past the terminating ';' (or '}' for block-like
   statements) of the statement beginning at pos.  Handles ASI on newline. */
static size_t mbtsc_stmt_end(const char *src, size_t len, size_t pos)
{
    size_t i = pos;
    int brc = 0;
    while (i < len) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == ' ' || ch == '\t' || ch == '\r') { i++; continue; }
        if (ch == '\n') {
            if (brc == 0) {
                size_t j = i;
                while (j > pos && mbtsc_is_ws((unsigned char)src[j - 1]))
                    j--;
                if (j > pos) {
                    char pc = src[j - 1];
                    if (!(pc == ',' || pc == ';' || pc == '=' || pc == ':' ||
                          pc == '+' || pc == '-' || pc == '*' || pc == '%' ||
                          pc == '&' || pc == '|' || pc == '!' || pc == '?' ||
                          pc == '<' || pc == '>' || pc == '(' || pc == '[' ||
                          pc == '{' || pc == '/' || pc == '.' || pc == '~' ||
                          pc == '^' || pc == '@'))
                        return i; /* ASI */
                }
            }
            i++; continue;
        }
        if (ch == '/' && i + 1 < len && (src[i + 1] == '/' || src[i + 1] == '*')) {
            i = mbtsc_skip_comment(src, len, i);
            continue;
        }
        if (ch == '"' || ch == '\'') {
            i = mbtsc_skip_quoted(src, len, i, ch);
            continue;
        }
        if (ch == '`') {
            i = mbtsc_skip_template(src, len, i);
            continue;
        }
        if (ch == '{') {
            if (brc == 0) {
                int ok = 0;
                size_t e = mbtsc_match_brace(src, len, i, &ok);
                if (ok) { i = e; continue; }
            }
            brc++; i++; continue;
        }
        if (ch == '}') {
            if (brc > 0) brc--;
            i++; continue;
        }
        if (ch == ';' && brc == 0)
            return i + 1;
        i++;
    }
    return len;
}

/* End of a `type` alias statement.  Unlike mbtsc_stmt_end this ignores ASI:
   a multi-line union may continue after a `}` on the previous line. */
static size_t mbtsc_type_alias_end(const char *src, size_t len, size_t pos)
{
    size_t i = pos;
    int angle = 0, par = 0, brk = 0, brc = 0;
    while (i < len) {
        char ch = src[i];
        if (ch == '"' || ch == '\'') { i = mbtsc_skip_quoted(src, len, i, ch); continue; }
        if (ch == '`') { i = mbtsc_skip_template(src, len, i); continue; }
        if (ch == '/' && i + 1 < len && (src[i + 1] == '/' || src[i + 1] == '*')) {
            i = mbtsc_skip_comment(src, len, i);
            continue;
        }
        if (ch == '=' && i + 1 < len && src[i + 1] == '>') { i += 2; continue; }
        if (ch == '\n' && !angle && !par && !brk && !brc) {
            size_t j = i, k;
            while (j > pos && mbtsc_is_ws((unsigned char)src[j - 1])) j--;
            if (j > pos) {
                char pc = src[j - 1];
                if (pc == ',' || pc == ';' || pc == '=' || pc == ':' ||
                    pc == '+' || pc == '-' || pc == '*' || pc == '%' ||
                    pc == '&' || pc == '|' || pc == '!' || pc == '?' ||
                    pc == '<' || pc == '>' || pc == '(' || pc == '[' ||
                    pc == '{' || pc == '/' || pc == '.' || pc == '~' ||
                    pc == '^' || pc == '@') {
                    i++;
                    continue;
                }
            }
            k = i + 1;
            while (k < len && mbtsc_is_ws((unsigned char)src[k])) k++;
            if (k < len && (src[k] == '|' || src[k] == '&')) {
                i++;
                continue;
            }
            return i;
        }
        if (ch == '<') { angle++; i++; continue; }
        if (ch == '>') { if (angle > 0) angle--; i++; continue; }
        if (ch == '(') { par++; i++; continue; }
        if (ch == ')') { if (par > 0) par--; i++; continue; }
        if (ch == '[') { brk++; i++; continue; }
        if (ch == ']') { if (brk > 0) brk--; i++; continue; }
        if (ch == '{') { brc++; i++; continue; }
        if (ch == '}') { if (brc > 0) brc--; i++; continue; }
        if (ch == ';' && !angle && !par && !brk && !brc)
            return i + 1;
        i++;
    }
    return len;
}

/* Erase [a,b): every byte becomes a space except newlines stay. */
static void mbtsc_erase(mbtsc_Ctx *c, size_t a, size_t b)
{
    size_t k;
    if (b > c->len) b = c->len;
    if (a >= b) return;
    for (k = a; k < b; k++) {
        if (c->out[k] != '\n')
            c->out[k] = ' ';
    }
}

/* Record a refusal (returns 0 = failure sentinel). */
static int mbtsc_refuse(mbtsc_Ctx *c, const char *msg, size_t at)
{
    c->msg = msg;
    c->at = at;
    return 0;
}

/* 1-based line/col for byte offset off. */
static void mbtsc_pos(const char *src, size_t len, size_t off, int *line, int *col)
{
    size_t i;
    int ln = 1, cl = 1;
    if (off > len) off = len;
    for (i = 0; i < off; i++) {
        if (src[i] == '\n') { ln++; cl = 1; }
        else cl++;
    }
    if (line) *line = ln;
    if (col) *col = cl;
}/* mbts_strip_part3.c - main lexer-driven scanner */

/* Find the offset just past the balanced ')' that closes the '(' at i. */
static size_t mbtsc_match_paren(const char *src, size_t len, size_t i, int *ok)
{
    int depth = 0;
    *ok = 0;
    if (i >= len || src[i] != '(')
        return i;
    while (i < len) {
        char ch = src[i];
        if (ch == '/' && i + 1 < len && (src[i + 1] == '/' || src[i + 1] == '*')) {
            i = mbtsc_skip_comment(src, len, i);
            continue;
        }
        if (ch == '"' || ch == '\'') {
            i = mbtsc_skip_quoted(src, len, i, ch);
            continue;
        }
        if (ch == '`') {
            i = mbtsc_skip_template(src, len, i);
            continue;
        }
        if (ch == '(') {
            depth++;
        } else if (ch == ')') {
            depth--;
            if (depth == 0) {
                *ok = 1;
                return i + 1;
            }
        }
        i++;
    }
    return len;
}

/* Is this `function` a declaration signature (overload/ambient, no body)? */
static int mbtsc_is_fn_signature(const char *src, size_t len, size_t pos)
{
    size_t i = pos;
    while (i < len) {
        char ch = src[i];
        if (ch == '"' || ch == '\'') { i = mbtsc_skip_quoted(src, len, i, ch); continue; }
        if (ch == '`') { i = mbtsc_skip_template(src, len, i); continue; }
        if (ch == '/' && i + 1 < len && (src[i + 1] == '/' || src[i + 1] == '*')) {
            i = mbtsc_skip_comment(src, len, i);
            continue;
        }
        if (ch == '(') {
            int ok = 0;
            size_t e = mbtsc_match_paren(src, len, i, &ok);
            if (!ok) return 0;
            i = e;
            continue;
        }
        if (ch == '{') {
            int ok = 0;
            size_t e = mbtsc_match_brace(src, len, i, &ok);
            size_t j;
            if (!ok) return 0;
            j = mbtsc_skip_ws(src, len, e);
            return j < len && src[j] == ';';
        }
        if (ch == ';')
            return 1;
        i++;
    }
    return 0;
}

/* Find the end (just past '>') of a balanced <...> group starting at open. */
static size_t mbtsc_angle_end(const char *s, size_t len, size_t open, int *ok)
{
    size_t k = open + 1;
    int depth = 1;
    *ok = 0;
    while (k < len && depth > 0) {
        char d = s[k];
        if (d == '"' || d == '\'') { k = mbtsc_skip_quoted(s, len, k, d); continue; }
        if (d == '`') { k = mbtsc_skip_template(s, len, k); continue; }
        if (d == '/' && k + 1 < len && (s[k + 1] == '/' || s[k + 1] == '*')) {
            k = mbtsc_skip_comment(s, len, k);
            continue;
        }
        if (d == '<') depth++;
        else if (d == '>') depth--;
        k++;
    }
    if (depth == 0) *ok = 1;
    return k;
}

/* Erase a balanced <...> type argument group starting at open. */
static size_t mbtsc_erase_angle(mbtsc_Ctx *c, size_t open)
{
    int ok = 0;
    size_t e = mbtsc_angle_end(c->src, c->len, open, &ok);
    mbtsc_erase(c, open, e);
    return e;
}

/* Process a class heritage clause starting at an 'extends'/'implements'
   keyword, up to (not including) the class body '{'.  `implements` is pure
   type syntax and is erased entirely; `extends` carries the runtime base
   expression, so only its optional generic type arguments are erased.
   Returns the brace pos. */
static size_t mbtsc_erase_class_types(mbtsc_Ctx *c, size_t start, int is_extends)
{
    const char *s = c->src;
    size_t len = c->len, i = start;
    int par = 0, brk = 0;
    while (i < len) {
        char ch = s[i];
        if (ch == '"' || ch == '\'') { i = mbtsc_skip_quoted(s, len, i, ch); continue; }
        if (ch == '`') { i = mbtsc_skip_template(s, len, i); continue; }
        if (ch == '/' && i + 1 < len && (s[i + 1] == '/' || s[i + 1] == '*')) {
            i = mbtsc_skip_comment(s, len, i);
            continue;
        }
        if (ch == '(') { par++; i++; continue; }
        if (ch == ')') { if (par > 0) par--; i++; continue; }
        if (ch == '[') { brk++; i++; continue; }
        if (ch == ']') { if (brk > 0) brk--; i++; continue; }
        if (ch == '{' && par == 0 && brk == 0) {
            if (!is_extends)
                mbtsc_erase(c, start, i);
            return i;
        }
        if (is_extends && ch == '<' && par == 0 && brk == 0) {
            i = mbtsc_erase_angle(c, i);
            continue;
        }
        i++;
    }
    return i;
}

/* is this token one of the modifiers we erase? */
static int mbtsc_is_modifier(const char *src, size_t a, size_t b)
{
    static const char *const mods[] = {
        "public", "private", "protected", "readonly", "abstract", "override", 0
    };
    size_t n = b - a, k = 0;
    for (k = 0; mods[k]; k++) {
        size_t m = strlen(mods[k]);
        if (n == m && memcmp(src + a, mods[k], m) == 0)
            return 1;
    }
    return 0;
}

/* Was the paren at `open` preceded (after ws + optional identifier + optional
   generic `<...>`) by the `function` keyword?  `function f(...)` /
   `function f<T>(...)`.  Used to tell a genuine function parameter list from
   a call inside a ternary. */
static int mbtsc_paren_prev_function(const char *src, size_t len, size_t open)
{
    size_t i = open;
    while (i > 0 && mbtsc_is_ws((unsigned char)src[i - 1])) i--;
    while (i > 0 && mbtsc_is_ident_char((unsigned char)src[i - 1])) i--;
    while (i > 0 && mbtsc_is_ws((unsigned char)src[i - 1])) i--;
    /* skip a generic argument group `<...>` (may be nested) so
       `function f<T>(...)` still sees `function` */
    if (i > 0 && src[i - 1] == '>') {
        int depth = 0;
        size_t k = i - 1;
        while (k > 0) {
            char ch = src[k - 1];
            if (ch == '>') depth++;
            else if (ch == '<') { if (--depth == 0) break; }
            k--;
        }
        if (depth == 0) {
            i = (k > 0) ? k - 1 : 0;
            while (i > 0 && mbtsc_is_ws((unsigned char)src[i - 1])) i--;
            while (i > 0 && mbtsc_is_ident_char((unsigned char)src[i - 1])) i--;
            while (i > 0 && mbtsc_is_ws((unsigned char)src[i - 1])) i--;
        }
    }
    if (i >= 8 && memcmp(src + i - 8, "function", 8) == 0)
        return 1;
    return 0;
}

/* Decide whether the '(' at open is a parameter list (function/method/arrow)
   rather than a call or grouping.  When def_out is non-NULL it receives 1
   only for a *definite* parameter list: preceded by `function`, followed by
   `=>`, or followed by `{` in a non-control position.  The `:`-only case is
   ambiguous (a call in a ternary is also followed by ':'), so it is reported
   as a parameter list but NOT a definite one. */
static int mbtsc_paren_is_params(const char *src, size_t len, size_t open,
                                 int prev_ctrl, int prev_was_function, char prev_sig,
                                 int *def_out)
{
    int ok = 0;
    size_t close, j;
    char n;
    int def = 0;
    {
        /* control-flow keywords take a parenthesized head, not parameters:
           `for (const x of xs) {}` must not treat `const` as a TS modifier */
        size_t q = open, e;
        while (q > 0 && mbtsc_is_ws((unsigned char)src[q - 1])) q--;
        e = q;
        while (q > 0 && mbtsc_is_ident_char((unsigned char)src[q - 1])) q--;
        {
            size_t wl = e - q;
            if ((wl == 3 && !memcmp(src + q, "for", 3)) ||
                (wl == 2 && !memcmp(src + q, "if", 2)) ||
                (wl == 5 && !memcmp(src + q, "while", 5)) ||
                (wl == 6 && !memcmp(src + q, "switch", 6)) ||
                (wl == 5 && !memcmp(src + q, "catch", 5)) ||
                (wl == 4 && !memcmp(src + q, "with", 4)))
                return 0;
            /* `for await (const x of xs) {}` */
            if (wl == 5 && !memcmp(src + q, "await", 5)) {
                size_t q2 = q, e2;
                while (q2 > 0 && mbtsc_is_ws((unsigned char)src[q2 - 1])) q2--;
                e2 = q2;
                while (q2 > 0 && mbtsc_is_ident_char((unsigned char)src[q2 - 1])) q2--;
                if (e2 - q2 == 3 && !memcmp(src + q2, "for", 3))
                    return 0;
            }
        }
    }
    close = mbtsc_match_paren(src, len, open, &ok);
    if (!ok)
        return 0;
    j = mbtsc_skip_ws(src, len, close);
    if (j >= len)
        return 0;
    n = src[j];
    if (n == ':' && !def_out)
        return 1;                 /* ambiguous: see below */
    if (n == '-' && j + 1 < len && src[j + 1] == '>') {
        def = 1;
        if (def_out) *def_out = 1;
        return 1;
    }
    /* arrow function body: `(params) => body`.  A paren directly followed by
       `=>` is always an arrow parameter list (body is a block or an
       expression), regardless of what preceded the paren — `cond ? (x: T) =>
       x : y` has prev_sig '?'. */
    if (n == '=' && j + 1 < len && src[j + 1] == '>') {
        def = 1;
        if (def_out) *def_out = 1;
        return 1;
    }
    if (n == '{') {
        if (prev_ctrl)
            return 0;
        if (prev_was_function || mbtsc_paren_prev_function(src, len, open)) {
            if (def_out) *def_out = 1;
            return 1;
        }
        if (prev_sig == ')' || mbtsc_is_ident_char((unsigned char)prev_sig) ||
            prev_sig == '>') {
            if (def_out) *def_out = 1;
            return 1;
        }
        return 0;
    }
    if (n == ':' && def_out) {
        /* `f(x): T` — definite only when preceded by `function`; otherwise
           ambiguous (a call inside a ternary is followed by `:` too). */
        if (mbtsc_paren_prev_function(src, len, open)) {
            *def_out = 1;
            return 1;
        }
        *def_out = 0;
        return 1;
    }
    return 0;
}

/* A file with a top-level `import` / `export` statement is an ES module, so
   the `export` keyword must be preserved (the engine loads TS files as
   modules).  A plain script has no legal `export`, so there the keyword is
   erased.  Detection is a light scan for the keywords at statement start,
   outside strings/comments. */
static int mbtsc_detect_module(const char *src, size_t len)
{
    size_t i = 0;
    int stmt_start = 1;
    while (i < len) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == '\n' || ch == ';' || ch == '{' || ch == '}') {
            stmt_start = 1; i++; continue;
        }
        if (mbtsc_is_ws(ch)) { i++; continue; }
        if (ch == '/' && i + 1 < len && (src[i + 1] == '/' || src[i + 1] == '*')) {
            i = mbtsc_skip_comment(src, len, i); continue;
        }
        if (ch == '\'' || ch == '"') { i = mbtsc_skip_quoted(src, len, i, ch); continue; }
        if (ch == '`') { i = mbtsc_skip_template(src, len, i); continue; }
        if (stmt_start && mbtsc_is_ident_start(ch)) {
            size_t e = mbtsc_scan_ident_end(src, len, i);
            size_t n = e - i;
            /* `export` / `import` at statement start is a module statement:
               both are reserved words, never identifiers there. */
            if ((n == 6 && memcmp(src + i, "export", 6) == 0) ||
                (n == 6 && memcmp(src + i, "import", 6) == 0))
                return 1;
            stmt_start = 0;
            i = e;
            continue;
        }
        stmt_start = 0;
        i++;
    }
    return 0;
}

/* Erase keyword plus trailing spaces, but never the newline. */
static void mbtsc_erase_kw(mbtsc_Ctx *c, size_t a, size_t b)
{
    size_t e = b;
    while (e < c->len && (c->src[e] == ' ' || c->src[e] == '\t'))
        e++;
    mbtsc_erase(c, a, e);
}

/* Erase a `type X` / `type X as Y` import specifier starting at the `type`
   keyword [kw, kwe).  Erases through the alias so the remaining list
   (`import { , other }`) stays well-formed. */
static void mbtsc_erase_type_specifier(mbtsc_Ctx *c, size_t kw, size_t kwe)
{
    const char *s = c->src;
    size_t len = c->len;
    size_t end;
    size_t r = mbtsc_skip_ws(s, len, kwe);
    if (r < len && mbtsc_is_ident_start((unsigned char)s[r])) {
        size_t ne = mbtsc_scan_ident_end(s, len, r);      /* name */
        size_t q = mbtsc_skip_ws(s, len, ne);
        if (q + 2 <= len && memcmp(s + q, "as", 2) == 0 &&
            (q + 2 >= len ||
             !mbtsc_is_ident_char((unsigned char)s[q + 2]))) {
            size_t a = mbtsc_skip_ws(s, len, q + 2);
            end = a;
            if (a < len && mbtsc_is_ident_start((unsigned char)s[a]))
                end = mbtsc_scan_ident_end(s, len, a);    /* alias */
        } else {
            end = ne;
        }
    } else {
        end = kwe;
    }
    mbtsc_erase(c, kw, end);
    /* If this was the first (or last) specifier in the list, the comma
       that follows (or precedes) would dangle: `import {, b }` /
       `import { a, }`. Swallow it too. */
    {
        size_t cm = mbtsc_skip_ws(s, len, end);
        size_t before = kw;
        while (before > 0 && mbtsc_is_ws((unsigned char)s[before - 1]))
            before--;
        int first = (before > 0 &&
                     (s[before - 1] == '{' || s[before - 1] == ','));
        if (first && cm < len && s[cm] == ',') {
            mbtsc_erase(c, cm, cm + 1);
            return;
        }
        if (!first && cm >= len && kw > 0) {
            size_t b = kw;
            while (b > 0 && mbtsc_is_ws((unsigned char)s[b - 1]))
                b--;
            if (b >= 2 && s[b - 1] == ',' &&
                (s[b - 2] == ' ' || s[b - 2] == '\t')) {
                /* trailing `a, type X}` -> also erase the preceding comma */
            }
        }
    }
}

/* Handle a `import` statement at start.  Returns 1 on success (i updated). */
static int mbtsc_scan_import(mbtsc_Ctx *c, size_t start, size_t *out_i)
{
    const char *s = c->src;
    size_t len = c->len;
    size_t end = mbtsc_stmt_end(s, len, start);
    size_t p = mbtsc_skip_ws(s, len, start + 6);
    size_t k;

    /* import type ... -> erase whole statement */
    if (p < len && mbtsc_word_at(s, len, p, "type")) {
        mbtsc_erase(c, start, end);
        *out_i = end;
        return 1;
    }
    /* import X = require(...)  /  import X = foo.bar -> erase whole */
    if (p < len && mbtsc_is_ident_start((unsigned char)s[p])) {
        size_t e = mbtsc_scan_ident_end(s, len, p);
        size_t r = mbtsc_skip_ws(s, len, e);
        if (r < len && s[r] == '=') {
            /* `import X = require("m")` -> `import X from "m"`
               `import X = A.B`          -> `const X = A.B;` */
            size_t q = mbtsc_skip_ws(s, len, r + 1);
            size_t idlen = e - p;
            char  *code = NULL;
            size_t clen = 0;
            if (mbtsc_word_at(s, len, q, "require")) {
                size_t lp = mbtsc_skip_ws(s, len, q + 7);
                if (lp < len && s[lp] == '(') {
                    size_t a = mbtsc_skip_ws(s, len, lp + 1);
                    if (a < len && (s[a] == '"' || s[a] == '\'')) {
                        size_t a2 = mbtsc_skip_quoted(s, len, a, s[a]);
                        size_t need = 7 + idlen + 6 + (a2 - a) + 2;
                        code = (char *)malloc(need);
                        if (code) {
                            size_t w = 0;
                            memcpy(code + w, "import ", 7); w += 7;
                            memcpy(code + w, s + p, idlen); w += idlen;
                            memcpy(code + w, " from ", 6); w += 6;
                            memcpy(code + w, s + a, a2 - a); w += (a2 - a);
                            code[w++] = ';';
                            clen = w;
                        }
                    }
                }
            } else {
                size_t xe = end;
                while (xe > q && (mbtsc_is_ws((unsigned char)s[xe - 1]) ||
                                  s[xe - 1] == ';'))
                    xe--;
                if (xe > q) {
                    size_t need = 6 + idlen + 3 + (xe - q) + 2;
                    code = (char *)malloc(need);
                    if (code) {
                        size_t w = 0;
                        memcpy(code + w, "const ", 6); w += 6;
                        memcpy(code + w, s + p, idlen); w += idlen;
                        memcpy(code + w, " = ", 3); w += 3;
                        memcpy(code + w, s + q, xe - q); w += (xe - q);
                        code[w++] = ';';
                        clen = w;
                    }
                }
            }
            if (code && clen && mbtsc_splice(c, start, end, code, clen) == 0) {
                mbtsc_erase(c, start, end);
                free(code);
                *out_i = end;
                return 1;
            }
            free(code);
            mbtsc_erase(c, start, end);
            *out_i = end;
            return 1;
        }
    }
    /* value import: copy through, but erase inline `type` keywords */
    k = start;
    while (k < end) {
        char ch = s[k];
        if (ch == '"' || ch == '\'') { k = mbtsc_skip_quoted(s, len, k, ch); continue; }
        if (ch == '`') { k = mbtsc_skip_template(s, len, k); continue; }
        if (ch == '/' && k + 1 < len && (s[k + 1] == '/' || s[k + 1] == '*')) {
            k = mbtsc_skip_comment(s, len, k);
            continue;
        }
        if (mbtsc_is_ident_start((unsigned char)ch)) {
            size_t e = mbtsc_scan_ident_end(s, len, k);
            if (e - k == 4 && memcmp(s + k, "type", 4) == 0) {
                size_t r = mbtsc_skip_ws(s, len, e);
                if (r < len && mbtsc_is_ident_start((unsigned char)s[r])) {
                    /* type-only specifier: erase `type name` or
                       `type name as alias`, preserving the surrounding
                       whitespace/newlines so line numbers stay aligned. */
                    mbtsc_erase_type_specifier(c, k, e);
                }
            }
            k = e;
            continue;
        }
        k++;
    }
    *out_i = end;
    return 1;
}

/* Find the innermost enclosing namespace name span. */
static int mbtsc_ns_name(const mbtsc_Ctx *c, size_t *s_out, size_t *e_out)
{
    size_t k;
    for (k = c->n; k > 0; k--) {
        if (c->stk[k - 1].is_ns) {
            *s_out = c->stk[k - 1].ns_s;
            *e_out = c->stk[k - 1].ns_e;
            return 1;
        }
    }
    return 0;
}

/* Find a class/function member's body '{', starting after the member name.
   Returns the offset of '{' or 0 when the member has no block body. */
static size_t mbtsc_member_body(const char *s, size_t len, size_t p)
{
    int par = 0, brk = 0;
    while (p < len) {
        char ch = s[p];
        if (ch == '"' || ch == '\'') { p = mbtsc_skip_quoted(s, len, p, ch); continue; }
        if (ch == '`') { p = mbtsc_skip_template(s, len, p); continue; }
        if (ch == '/' && p + 1 < len && (s[p + 1] == '/' || s[p + 1] == '*')) {
            p = mbtsc_skip_comment(s, len, p); continue;
        }
        if (ch == '(') { par++; p++; continue; }
        if (ch == ')') { if (par) par--; p++; continue; }
        if (ch == '[') { brk++; p++; continue; }
        if (ch == ']') { if (brk) brk--; p++; continue; }
        if (ch == '{' && par == 0 && brk == 0)
            return p;
        if (ch == ';' || ch == '=')
            return 0;               /* no block body */
        p++;
    }
    return 0;
}

/* End of a namespace `const`/`let`/`var` member, for splicing the
   `NS.NAME = NAME;` assignment.  Walks the initializer (from `init`, which is
   just after '=' or the member name when there is no initializer) and returns
   the insert offset, plus whether a trailing ';' was consumed (so the caller
   can emit a leading ';' when the member was not terminated by one).  Stops
   before the namespace body's closing '}' so the assignment lands inside the
   IIFE (splicing at the '}' would collide with the namespace tail splice). */
static size_t mbtsc_ns_member_end(const char *s, size_t len, size_t init,
                                  int *had_semi)
{
    size_t i = init;
    int par = 0, brk = 0, brc = 0;
    *had_semi = 0;
    while (i < len) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '"' || ch == '\'') { i = mbtsc_skip_quoted(s, len, i, ch); continue; }
        if (ch == '`') { i = mbtsc_skip_template(s, len, i); continue; }
        if (ch == '/' && i + 1 < len && (s[i + 1] == '/' || s[i + 1] == '*')) {
            i = mbtsc_skip_comment(s, len, i); continue;
        }
        if (ch == '(') { par++; i++; continue; }
        if (ch == ')') { if (par > 0) par--; i++; continue; }
        if (ch == '[') { brk++; i++; continue; }
        if (ch == ']') { if (brk > 0) brk--; i++; continue; }
        if (ch == '{') { brc++; i++; continue; }
        if (ch == '}') {
            if (brc > 0) { brc--; i++; continue; }
            break;                    /* namespace body close */
        }
        if (ch == ';' && par == 0 && brk == 0 && brc == 0) {
            *had_semi = 1;
            return i + 1;
        }
        if (ch == '\n' && par == 0 && brk == 0 && brc == 0) {
            size_t j = i;
            while (j > init && mbtsc_is_ws((unsigned char)s[j - 1])) j--;
            if (j > init) {
                char pc = s[j - 1];
                if (!(pc == ',' || pc == ';' || pc == '=' || pc == ':' ||
                      pc == '+' || pc == '-' || pc == '*' || pc == '%' ||
                      pc == '&' || pc == '|' || pc == '!' || pc == '?' ||
                      pc == '<' || pc == '>' || pc == '(' || pc == '[' ||
                      pc == '{' || pc == '/' || pc == '.' || pc == '~' ||
                      pc == '^' || pc == '@'))
                    return i;         /* ASI: splice before the newline */
            }
            i++; continue;
        }
        i++;
    }
    return i;
}

/* Namespace member export: `export const K = v;` / `export function f(){}`
   / `export class C {}`.  The `export` keyword is erased and a
   `NS.NAME = NAME;` assignment is appended after the member. */
static int mbtsc_ns_export(mbtsc_Ctx *c, size_t start, size_t *out_i)
{
    const char *s = c->src;
    size_t len = c->len;
    size_t p = mbtsc_skip_ws(s, len, start + 6);
    size_t e, n, name_s, name_e, uns, une;
    size_t assign_at, nm, uns_n, cl, q;
    char *code;
    int need_semi = 0;

#ifdef MBTS_TRACE
    {
        int ln = 0, co = 0;
        size_t k2 = 0;
        while (k2 < start && k2 < len) { if (s[k2] == '\n') ln++; k2++; }
        while (co < (int)start && co < (int)len && s[co] != '\n') co++;
        fprintf(stderr, "[ns_export] start=%zu line=%d col=%d ns_depth=%d p=%d kw='%.12s'\n",
                (size_t)start, ln + 1, co, c->ns_depth, p, p < len ? s + p : "");
    }
#endif

    if (!mbtsc_ns_name(c, &uns, &une))
        return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
    if (p >= len || !mbtsc_is_ident_start((unsigned char)s[p]))
        return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
    e = mbtsc_scan_ident_end(s, len, p);
    n = e - p;
    if (n == 5 && memcmp(s + p, "const", 5) == 0) {
        size_t q2 = mbtsc_skip_ws(s, len, e);
        size_t ini;
        int hs = 0;
        if (q2 >= len || !mbtsc_is_ident_start((unsigned char)s[q2]))
            return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
        name_s = q2;
        name_e = mbtsc_scan_ident_end(s, len, q2);
        ini = mbtsc_skip_ws(s, len, name_e);
        if (ini < len && s[ini] == '=') {
            ini = mbtsc_skip_ws(s, len, ini + 1);
        } else {
            ini = name_e;                 /* no initializer */
        }
        assign_at = mbtsc_ns_member_end(s, len, ini, &hs);
        need_semi = !hs;
    } else if (n == 3 && (memcmp(s + p, "let", 3) == 0 || memcmp(s + p, "var", 3) == 0)) {
        size_t q2 = mbtsc_skip_ws(s, len, e);
        size_t ini;
        int hs = 0;
        if (q2 >= len || !mbtsc_is_ident_start((unsigned char)s[q2]))
            return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
        name_s = q2;
        name_e = mbtsc_scan_ident_end(s, len, q2);
        ini = mbtsc_skip_ws(s, len, name_e);
        if (ini < len && s[ini] == '=') {
            ini = mbtsc_skip_ws(s, len, ini + 1);
        } else {
            ini = name_e;
        }
        assign_at = mbtsc_ns_member_end(s, len, ini, &hs);
        need_semi = !hs;
    } else if (n == 8 && memcmp(s + p, "function", 8) == 0) {
        size_t q2 = mbtsc_skip_ws(s, len, e);
        if (q2 >= len || !mbtsc_is_ident_start((unsigned char)s[q2]))
            return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
        name_s = q2;
        name_e = mbtsc_scan_ident_end(s, len, q2);
        {
            size_t body = mbtsc_member_body(s, len, name_e);
            int    ok = 0;
            size_t cl2;
            if (body == 0)
                return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
            cl2 = mbtsc_match_brace(s, len, body, &ok);
            if (!ok)
                return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
            assign_at = cl2;      /* just past the closing '}' */
        }
    } else if (n == 5 && memcmp(s + p, "class", 5) == 0) {
        size_t q2 = mbtsc_skip_ws(s, len, e);
        if (q2 >= len || !mbtsc_is_ident_start((unsigned char)s[q2]))
            return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
        name_s = q2;
        name_e = mbtsc_scan_ident_end(s, len, q2);
        {
            size_t body = mbtsc_member_body(s, len, name_e);
            int    ok = 0;
            size_t cl2;
            if (body == 0)
                return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
            cl2 = mbtsc_match_brace(s, len, body, &ok);
            if (!ok)
                return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
            assign_at = cl2;
        }
    } else if (n == 9 && memcmp(s + p, "namespace", 9) == 0) {
        /* nested `export namespace B` inside another namespace: drop the
           `export`, lower the namespace, and let its closing '}' assign the
           inner object into the parent (`})(B = A.B || (A.B = {}));`). */
        size_t oi = 0;
        mbtsc_erase(c, start, start + 6);
        if (!mbtsc_lower_namespace(c, p, &oi))
            return mbtsc_refuse(c, "namespace needs a transpiler, use tsc", p);
        c->ns_depth++;              /* balanced by the body's closing '}' */
        if (!c->pending_ns_flat)
            c->pending_ns_export_parent = 1;
        *out_i = oi;
        return 1;
    } else {
        return mbtsc_refuse(c, "namespace export needs a transpiler, use tsc", start);
    }

    nm = name_e - name_s;
    uns_n = une - uns;
    cl = uns_n + 2 * nm + 6;
    code = (char *)malloc(cl + 1);
    if (!code)
        return mbtsc_refuse(c, "out of memory", start);
    q = 0;
    if (need_semi)
        code[q++] = ';';               /* member had no ';': terminate it */
    memcpy(code + q, s + uns, uns_n);  q += uns_n;
    memcpy(code + q, ".", 1);           q += 1;
    memcpy(code + q, s + name_s, nm);   q += nm;
    memcpy(code + q, " = ", 3);         q += 3;
    memcpy(code + q, s + name_s, nm);   q += nm;
    memcpy(code + q, ";", 1);           q += 1;
    code[q] = '\0';

    mbtsc_erase(c, start, start + 6);   /* drop the `export` keyword */
#ifdef MBTS_TRACE
    {
        int ln = 0, co = 0;
        size_t k2 = 0;
        while (k2 < assign_at && k2 < len) { if (s[k2] == '\n') ln++; k2++; }
        while (co < (int)assign_at && co < (int)len && s[co] != '\n') co++;
        fprintf(stderr, "[ns_export] splice assign_at=%zu line=%d col=%d code='%s'\n",
                (size_t)assign_at, ln + 1, co, code);
    }
#endif
    if (mbtsc_splice(c, assign_at, assign_at, code, q) != 0) {
        free(code);
        return mbtsc_refuse(c, "out of memory", start);
    }
    free(code);
    *out_i = start + 6;
    return 1;
}

/* Handle a `export` statement at start.  Returns 1 on success (i updated) or 0
   on refusal. */
static int mbtsc_scan_export(mbtsc_Ctx *c, size_t start, size_t *out_i)
{
    const char *s = c->src;
    size_t len = c->len;
    size_t end = mbtsc_stmt_end(s, len, start);
    size_t p = mbtsc_skip_ws(s, len, start + 6);
    size_t k;

    /* inside a namespace: `export` marks a member as exported */
    if (c->ns_depth > 0)
        return mbtsc_ns_export(c, start, out_i);

    if (c->is_module) {
        /* ES module: keep the `export` keyword (the engine loads TS modules
           as ESM) and let the main loop erase the type syntax after it.
           Type-only forms are still erased entirely. */
        if (p < len && mbtsc_is_ident_start((unsigned char)s[p])) {
            size_t e2 = mbtsc_scan_ident_end(s, len, p);
            size_t n2 = e2 - p;
            if (n2 == 4 && memcmp(s + p, "type", 4) == 0) {
                mbtsc_erase(c, start, end);
                *out_i = end;
                return 1;
            }
            if (n2 == 9 && memcmp(s + p, "interface", 9) == 0) {
                mbtsc_erase(c, start, end);
                *out_i = end;
                return 1;
            }
            if (n2 == 7 && memcmp(s + p, "declare", 7) == 0) {
                mbtsc_erase(c, start, end);
                *out_i = end;
                return 1;
            }
            if (n2 == 4 && memcmp(s + p, "enum", 4) == 0)
                return mbtsc_refuse(c, "enum needs a transpiler, use tsc", p);
            if (n2 == 9 && memcmp(s + p, "namespace", 9) == 0) {
                /* keep `export ` and let the main loop lower the namespace:
                   `export namespace N {...}` -> `export var N; (function (N)
                   {...})(N || (N = {}));` */
                *out_i = p;
                return 1;
            }
            if (n2 == 6 && memcmp(s + p, "module", 6) == 0) {
                size_t r = mbtsc_skip_ws(s, len, e2);
                if (r < len && (s[r] == '"' || s[r] == '\'')) {
                    mbtsc_erase(c, start, end);
                    *out_i = end;
                    return 1;
                }
                return mbtsc_refuse(c, "namespace needs a transpiler, use tsc", p);
            }
            /* `export default ...` needs two TS-only forms handled here:
               `export default interface X {}` is type-only (erase it) and
               `export default abstract class` must drop `abstract`. */
            if (n2 == 7 && memcmp(s + p, "default", 7) == 0) {
                size_t q = mbtsc_skip_ws(s, len, e2);
                if (q < len && mbtsc_word_at(s, len, q, "interface")) {
                    mbtsc_erase(c, start, end);
                    *out_i = end;
                    return 1;
                }
                if (q < len && mbtsc_word_at(s, len, q, "abstract")) {
                    size_t qe = mbtsc_scan_ident_end(s, len, q);
                    mbtsc_erase_kw(c, q, qe);
                }
            }
            /* `export default` / `export const|let|var|function|class`:
               preserve the keyword. */
            *out_i = start + 6;
            return 1;
        }
        if (p < len && s[p] == '=') {
            /* `export = expr` — see the non-module path below */
        } else if (p < len && s[p] == '{') {
            /* `export { ... }`: preserve, erase inline `type` keywords */
            k = start;
            while (k < end) {
                char ch = s[k];
                if (ch == '"' || ch == '\'') { k = mbtsc_skip_quoted(s, len, k, ch); continue; }
                if (ch == '`') { k = mbtsc_skip_template(s, len, k); continue; }
                if (ch == '/' && k + 1 < len && (s[k + 1] == '/' || s[k + 1] == '*')) {
                    k = mbtsc_skip_comment(s, len, k);
                    continue;
                }
                if (mbtsc_is_ident_start((unsigned char)ch)) {
                    size_t e3 = mbtsc_scan_ident_end(s, len, k);
                    if (e3 - k == 4 && memcmp(s + k, "type", 4) == 0) {
                        size_t r = mbtsc_skip_ws(s, len, e3);
                        if (r < len && mbtsc_is_ident_start((unsigned char)s[r]))
                            mbtsc_erase_type_specifier(c, k, e3);
                    }
                    k = e3;
                    continue;
                }
                k++;
            }
            *out_i = end;
            return 1;
        }
        /* fall through: `export =` handled below (rewrite at EOF) */
    }

    if (p < len && mbtsc_is_ident_start((unsigned char)s[p])) {
        size_t e = mbtsc_scan_ident_end(s, len, p);
        size_t n = e - p;
        if (n == 4 && memcmp(s + p, "type", 4) == 0) {
            /* `export type T = ...` / `export type { T } from 'x'` is
               type-only: erase the whole statement. */
            mbtsc_erase(c, start, end);
            *out_i = end;
            return 1;
        }
        if (n == 7 && memcmp(s + p, "default", 7) == 0) {
            /* drop `export default`: the value/class/function itself is
               valid ESM anonymous export material. */
            mbtsc_erase(c, start, p + 7);
            *out_i = p + 7;
            return 1;
        }
        if (n == 9 && memcmp(s + p, "interface", 9) == 0) {
            mbtsc_erase(c, start, end);
            *out_i = end;
            return 1;
        }
        if (n == 7 && memcmp(s + p, "declare", 7) == 0) {
            mbtsc_erase(c, start, end);
            *out_i = end;
            return 1;
        }
        if (n == 4 && memcmp(s + p, "enum", 4) == 0)
            return mbtsc_refuse(c, "enum needs a transpiler, use tsc", p);
        if (n == 9 && memcmp(s + p, "namespace", 9) == 0) {
            /* script mode: drop `export`, lower the namespace below */
            mbtsc_erase(c, start, p);
            *out_i = p;
            return 1;
        }
        if (n == 6 && memcmp(s + p, "module", 6) == 0) {
            size_t r = mbtsc_skip_ws(s, len, e);
            if (r < len && (s[r] == '"' || s[r] == '\'')) {
                mbtsc_erase(c, start, end);
                *out_i = end;
                return 1;
            }
            return mbtsc_refuse(c, "namespace needs a transpiler, use tsc", p);
        }
    }
    if (p < len && s[p] == '=') {
        /* `export = expr` is the CommonJS export shape. TypeScript moves it
           to the end of the emitted file, so rewrite it there instead of in
           place: the exported binding may not exist yet at this point
           (`export = A; const A = 1;` would be a TDZ run at module scope).
           Emit a copy of the expression at EOF. */
        size_t ee = mbtsc_stmt_end(s, len, start);
        size_t x = mbtsc_skip_ws(s, len, p + 1);
        size_t xe = ee;
        char *code;
        size_t clen;
        if (x >= ee)
            return mbtsc_refuse(c, "export = needs an expression", p);
        while (xe > x && (s[xe - 1] == ';' || mbtsc_is_ws((unsigned char)s[xe - 1])))
            xe--;
        if (xe <= x)
            return mbtsc_refuse(c, "export = needs an expression", p);
        clen = xe - x + 18;
        code = (char *)malloc(clen);
        if (!code)
            return mbtsc_refuse(c, "out of memory", start);
        memcpy(code, "\nexport default ", 16);
        memcpy(code + 16, s + x, xe - x);
        code[16 + (xe - x)] = ';';
        code[16 + (xe - x) + 1] = '\0';
        mbtsc_erase(c, start, ee);
        if (mbtsc_splice(c, c->len, c->len, code, 16 + (xe - x) + 1) != 0) {
            free(code);
            return mbtsc_refuse(c, "out of memory", start);
        }
        free(code);
        *out_i = ee;
        return 1;
    }

    /* export { ... }  -> erase inline `type` keywords */
    if (p < len && s[p] == '{') {
        k = start;
        while (k < end) {
            char ch = s[k];
            if (ch == '"' || ch == '\'') { k = mbtsc_skip_quoted(s, len, k, ch); continue; }
            if (ch == '`') { k = mbtsc_skip_template(s, len, k); continue; }
            if (ch == '/' && k + 1 < len && (s[k + 1] == '/' || s[k + 1] == '*')) {
                k = mbtsc_skip_comment(s, len, k);
                continue;
            }
            if (mbtsc_is_ident_start((unsigned char)ch)) {
                size_t e = mbtsc_scan_ident_end(s, len, k);
                if (e - k == 4 && memcmp(s + k, "type", 4) == 0) {
                    size_t r = mbtsc_skip_ws(s, len, e);
                    if (r < len && mbtsc_is_ident_start((unsigned char)s[r]))
                        mbtsc_erase_type_specifier(c, k, e);
                }
                k = e;
                continue;
            }
            k++;
        }
        *out_i = end;
        return 1;
    }

    /* export then const/let/var/function/class/default/etc: drop the keyword
       and let the main loop process the rest (types inside get erased). */
    mbtsc_erase(c, start, start + 6);
    *out_i = start + 6;
    return 1;
}

/* Rightmost offset to which a type scan may run without crossing a statement
   boundary: the position of the first newline at depth 0 whose preceding
   non-space char does not continue an expression and whose following non-space
   char does not continue a type (`|`, `&`, `.`, `,`, `>`).  Returns `len` when
   no such boundary exists.  Prevents `x as Foo` (no trailing ';') from
   swallowing the next statement. */
static size_t mbtsc_type_asi_boundary(const char *src, size_t len, size_t pos)
{
    size_t i = pos;
    int angle = 0, par = 0, brk = 0, brc = 0;
    while (i < len) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == '\n' && angle == 0 && par == 0 && brk == 0 && brc == 0) {
            size_t j = i;
            while (j > pos && mbtsc_is_ws((unsigned char)src[j - 1])) j--;
            if (j > pos) {
                char pc = src[j - 1];
                if (!(pc == ',' || pc == ';' || pc == '=' || pc == ':' ||
                      pc == '+' || pc == '-' || pc == '*' || pc == '%' ||
                      pc == '&' || pc == '|' || pc == '!' || pc == '?' ||
                      pc == '<' || pc == '>' || pc == '(' || pc == '[' ||
                      pc == '{' || pc == '/' || pc == '.' || pc == '~' ||
                      pc == '^' || pc == '@')) {
                    size_t k = i + 1;
                    while (k < len && mbtsc_is_ws((unsigned char)src[k])) k++;
                    if (k < len && (src[k] == '|' || src[k] == '&' ||
                                    src[k] == '.' || src[k] == ',' ||
                                    src[k] == '>'))
                        { i++; continue; }   /* type continues on next line */
                    return i;
                }
            }
        }
        if (ch == '\'' || ch == '"') { i = mbtsc_skip_quoted(src, len, i, ch); continue; }
        if (ch == '`') { i = mbtsc_skip_template(src, len, i); continue; }
        if (ch == '/' && i + 1 < len && (src[i + 1] == '/' || src[i + 1] == '*')) {
            i = mbtsc_skip_comment(src, len, i); continue;
        }
        if (ch == '<') angle++;
        else if (ch == '>') { if (angle > 0) angle--; }
        else if (ch == '(') par++;
        else if (ch == ')') { if (par > 0) par--; }
        else if (ch == '[') brk++;
        else if (ch == ']') { if (brk > 0) brk--; }
        else if (ch == '{') brc++;
        else if (ch == '}') { if (brc > 0) brc--; }
        i++;
    }
    return len;
}

/* Erase the type after an `as` / `satisfies` operator at kw_start..kw_end. */
static size_t mbtsc_erase_as(mbtsc_Ctx *c, size_t kw_start, size_t kw_end)
{
    const char *s = c->src;
    size_t len = c->len;
    size_t scan = mbtsc_skip_ws(s, len, kw_end);
    size_t bnd = mbtsc_type_asi_boundary(s, len, scan);
    size_t end = mbtsc_scan_type(s, bnd, scan, 0);
    if (end == 0 && bnd < len)
        end = mbtsc_scan_type(s, len, scan, 0);   /* `as\n Foo` rare: full scan */
    if (end == 0)
        return kw_start;   /* not a type after all: copy through */
    mbtsc_erase(c, kw_start, end);
    return end;
}
/* mbts_strip_part4.c - main scan loop and public entry points */

static mbtsc_Frame *mbtsc_top(mbtsc_Ctx *c)
{
    return &c->stk[c->n - 1];
}

static void mbtsc_push(mbtsc_Ctx *c, char kind)
{
    mbtsc_Frame *f;
    if (c->n >= sizeof(c->stk) / sizeof(c->stk[0]))
        return;
    f = &c->stk[c->n];
    memset(f, 0, sizeof(*f));
    f->kind = kind;
    c->n++;
}

static void mbtsc_pop(mbtsc_Ctx *c)
{
    if (c->n > 1)
        c->n--;
}

/* Is the current token at a member position inside a class body? */
static int mbtsc_at_class_member(mbtsc_Ctx *c, int prev_was_mod)
{
    mbtsc_Frame *t = mbtsc_top(c);
    if (t->kind != 'c' || !t->is_class)
        return 0;
    if (prev_was_mod)
        return 1;
    return c->prev_sig == '{' || c->prev_sig == ';' || c->prev_sig == '}' ||
           c->prev_sig == 0 || c->at_stmt;
}

/*
 * Decide whether the ':' at pos is a type annotation we may erase.
 * Returns 0 = copy through, 1 = annotation (caller erases the type).
 */
static int mbtsc_is_type_pos(mbtsc_Ctx *c, size_t pos)
{
    mbtsc_Frame *t = mbtsc_top(c);
    (void)pos;
    if (c->rettype)
        return 1;
    /* a definite parameter list (`function f(...)`, `(a, b) => ...`,
       `(a, b) { ... }`) is always a type position even inside a ternary. */
    if (t->kind == 'p' && t->is_params_def)
        return 1;                          /* parameter type */
    /* a pending ternary '?' makes a ':' a ternary separator, not an
       annotation — but only when the paren group is not a *definite*
       parameter list (an ambiguous call `m ? f() : y` is a call). */
    if (t->ternary)
        return 0;                          /* ternary colon */
    if (t->kind == 'p' && t->is_params)
        return 1;                          /* parameter type (ambiguous) */
    if (t->kind == 'c' && t->is_class &&
        (mbtsc_is_ident_char((unsigned char)c->prev_sig) || c->prev_sig == '?' ||
         c->prev_sig == '!' || c->prev_sig == ')' || c->prev_sig == ']' ||
         c->prev_sig == '}'))
        return 1;                          /* class field / method return */
    if (t->kind == 'c' && !t->is_object && t->expect_var &&
        (mbtsc_is_ident_char((unsigned char)c->prev_sig) || c->prev_sig == ']' ||
         c->prev_sig == '}' || c->prev_sig == '!'))
        return 1;                          /* const/let/var type */
    return 0;
}

/* Erase a class-member method signature that has no body (an overload
   declaration, an optional method, or an abstract accessor): `m?(): T;`,
   `get x(): T;`, `f(a: A): R;`.  Returns the offset past the signature, or
   0 when the '(' at `open` is a real method body / not a member signature. */
static size_t mbtsc_erase_bodiless_member(mbtsc_Ctx *c, size_t open)
{
    const char *s = c->src;
    size_t len = c->len;
    mbtsc_Frame *t = mbtsc_top(c);
    size_t ms, close, j, te;
    int ok = 0, ad = 0, bd = 0;
    if (!(t->kind == 'c' && t->is_class))
        return 0;
    /* member start: just after the previous ';', '{' or '}' at class level */
    ms = open;
    while (ms > 0 && s[ms - 1] != ';' && s[ms - 1] != '{' && s[ms - 1] != '}')
        ms--;
    while (ms < open && mbtsc_is_ws((unsigned char)s[ms]))
        ms++;
    /* a field initializer / nested call has '=' or '(' at depth 0 before this
       '(' — then this is not a method signature */
    {
        size_t k;
        for (k = ms; k < open; k++) {
            char ch = s[k];
            if (ch == '"' || ch == '\'') { k = mbtsc_skip_quoted(s, len, k, ch) - 1; continue; }
            if (ch == '`') { k = mbtsc_skip_template(s, len, k) - 1; continue; }
            if (ch == '/' && k + 1 < len && (s[k + 1] == '/' || s[k + 1] == '*')) {
                k = mbtsc_skip_comment(s, len, k) - 1; continue;
            }
            if (ch == '<') { ad++; continue; }
            if (ch == '>') { if (ad) ad--; continue; }
            if (ch == '(') { if (!ad && !bd) return 0; continue; }
            if (ch == '[') { bd++; continue; }
            if (ch == ']') { if (bd) bd--; continue; }
            if (ch == '=' && !ad && !bd) return 0;
            if (ch == ';' && !ad && !bd) return 0;
        }
    }
    close = mbtsc_match_paren(s, len, open, &ok);
    if (!ok)
        return 0;
    j = mbtsc_skip_ws(s, len, close);
    if (j < len && s[j] == ':') {
        te = mbtsc_scan_type(s, len, j + 1, 1);
        if (te)
            j = mbtsc_skip_ws(s, len, te);
    }
    if (j < len && s[j] == '{')
        return 0;                       /* real method body */
    {
        size_t sig_end = j;
        if (j < len && s[j] == ';')
            sig_end = j + 1;
        mbtsc_erase(c, ms, sig_end);
        return sig_end;
    }
}

/* Is the '?' at `q` the optional marker of a class member name
   (`m?(): T`, `m?() {}`)?  Rejects a ternary `?` inside a field initializer. */
static int mbtsc_is_member_optional_q(mbtsc_Ctx *c, size_t q)
{
    const char *s = c->src;
    size_t len = c->len;
    mbtsc_Frame *t = mbtsc_top(c);
    size_t b, ms, k;
    int ad = 0, bd = 0;
    if (!(t->kind == 'c' && t->is_class))
        return 0;
    b = q;
    while (b > 0 && mbtsc_is_ws((unsigned char)s[b - 1]))
        b--;
    if (b == 0)
        return 0;
    if (!(mbtsc_is_ident_char((unsigned char)s[b - 1]) || s[b - 1] == ']'))
        return 0;
    ms = b;
    while (ms > 0 && s[ms - 1] != ';' && s[ms - 1] != '{' && s[ms - 1] != '}')
        ms--;
    while (ms < b && mbtsc_is_ws((unsigned char)s[ms]))
        ms++;
    for (k = ms; k < b; k++) {
        char ch = s[k];
        if (ch == '<') { ad++; continue; }
        if (ch == '>') { if (ad) ad--; continue; }
        if (ch == '[') { bd++; continue; }
        if (ch == ']') { if (bd) bd--; continue; }
        if ((ch == '=' || ch == '(' || ch == ';') && !ad && !bd)
            return 0;
    }
    {
        size_t r = mbtsc_skip_ws(s, len, q + 1);
        char nc = (r < len) ? s[r] : 0;
        if (nc == '(' || nc == ';' || nc == '=' || nc == ',' || nc == '{' ||
            nc == '}')
            return 1;
    }
    return 0;
}

/* Consume a run of digits / number literal. */
static size_t mbtsc_skip_number(const char *src, size_t len, size_t i)
{
    size_t start = i;
    while (i < len) {
        char ch = src[i];
        if ((ch >= '0' && ch <= '9') || ch == '_' || ch == '.' || ch == 'e' ||
            ch == 'E' || ch == 'x' || ch == 'X' || ch == 'b' || ch == 'B' ||
            ch == 'o' || ch == 'O' || ch == '+' || ch == '-')
            i++;
        else
            break;
    }
    return (i > start) ? i : start + 1;
}

typedef struct mbtsc_Jb {
    char *p;
    size_t len, cap;
    int fail;
} mbtsc_Jb;

static void mbtsc_jb_putn(mbtsc_Jb *b, const char *s, size_t n)
{
    if (b->fail) return;
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 64;
        char *np;
        while (nc < b->len + n + 1) nc *= 2;
        np = (char *)realloc(b->p, nc);
        if (!np) { b->fail = 1; return; }
        b->p = np;
        b->cap = nc;
    }
    if (n) memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static void mbtsc_jb_puts(mbtsc_Jb *b, const char *s)
{
    mbtsc_jb_putn(b, s, strlen(s));
}

static void mbtsc_jb_putc(mbtsc_Jb *b, char ch)
{
    mbtsc_jb_putn(b, &ch, 1);
}

static void mbtsc_jb_put_expr(mbtsc_Jb *b, const char *s, size_t a, size_t e)
{
    char *out = NULL;
    size_t out_n = 0;
    if (a < e &&
        mbts_strip(s + a, e - a, 0, NULL, NULL, NULL, &out, &out_n) == MBTS_OK &&
        out) {
        mbtsc_jb_putn(b, out, out_n);
        MBTS_Free(out);
    } else {
        if (out) MBTS_Free(out);
        mbtsc_jb_putn(b, s + a, e - a);
    }
}

static size_t mbtsc_dec_expr_end(const char *s, size_t len, size_t i)
{
    int par = 0, brk = 0, brc = 0;
    while (i < len) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '\n' || ch == '\r') break;
        if (ch == '/' && i + 1 < len && s[i + 1] == '/') break;
        if (ch == '"' || ch == '\'' || ch == '`') {
            i = mbtsc_skip_quoted(s, len, i, ch);
            continue;
        }
        if (mbtsc_is_ws(ch)) {
            /* A decorator expression ends at whitespace unless the next token
               continues it (`@foo.bar`, `@foo(x)`, `@foo[0]`, `@foo?.bar`).
               This is what keeps an inline member decorator such as
               `@prop p: number = 1;` from swallowing the member. */
            size_t j = i;
            while (j < len && mbtsc_is_ws((unsigned char)s[j]) &&
                   s[j] != '\n' && s[j] != '\r')
                j++;
            if (j < len && (s[j] == '.' || s[j] == '(' || s[j] == '[' ||
                            (s[j] == '?' && j + 1 < len && s[j + 1] == '.'))) {
                i = j;
                continue;
            }
            break;
        }
        if (ch == '(') par++;
        else if (ch == ')') { if (!par) break; par--; }
        else if (ch == '[') brk++;
        else if (ch == ']') { if (brk) brk--; }
        else if (ch == '{') brc++;
        else if (ch == '}') { if (!brc) break; brc--; }
        i++;
    }
    while (i > 0) {
        unsigned char p = (unsigned char)s[i - 1];
        if (!mbtsc_is_ws(p) || p == '\n' || p == '\r') break;
        i--;
    }
    return i;
}

static void mbtsc_jb_str(mbtsc_Jb *b, const char *s, size_t n)
{
    size_t k;
    mbtsc_jb_putc(b, '"');
    for (k = 0; k < n; k++) {
        char ch = s[k];
        if (ch == '"' || ch == '\\') { mbtsc_jb_putc(b, '\\'); mbtsc_jb_putc(b, ch); }
        else if (ch == '\n') mbtsc_jb_puts(b, "\\n");
        else if (ch == '\r') mbtsc_jb_puts(b, "\\r");
        else if (ch == '\t') mbtsc_jb_puts(b, "\\t");
        else mbtsc_jb_putc(b, ch);
    }
    mbtsc_jb_putc(b, '"');
}

static int mbtsc_jsx_element(mbtsc_Ctx *c, mbtsc_Jb *b, size_t start, size_t *end_out);

static int mbtsc_jsx_try(mbtsc_Ctx *c, size_t start, size_t *end_out, mbtsc_Jb *b)
{
    const char *s = c->src;
    size_t len = c->len, i = start + 1, ns, ne;
    size_t an[32], ane[32], av[32], ave[32];
    int nattr = 0, selfclose = 0, first = 1;

    if (i >= len || !mbtsc_is_ident_start((unsigned char)s[i])) return 0;
    ns = i;
    i = mbtsc_scan_ident_end(s, len, i);
    while (i < len && s[i] == '.') {
        i++;
        if (i >= len || !mbtsc_is_ident_start((unsigned char)s[i])) return 0;
        i = mbtsc_scan_ident_end(s, len, i);
    }
    ne = i;

    while (i < len) {
        while (i < len && mbtsc_is_ws((unsigned char)s[i])) i++;
        if (i >= len) return 0;
        if (s[i] == '>') { i++; break; }
        if (s[i] == '/' && i + 1 < len && s[i + 1] == '>') {
            i += 2;
            selfclose = 1;
            break;
        }
        if (s[i] == '{') {
            int ok = 0;
            size_t e = mbtsc_match_brace(s, len, i, &ok);
            if (!ok) return 0;
            i = e;
            continue;
        }
        if (!mbtsc_is_ident_start((unsigned char)s[i]) || nattr >= 32) return 0;
        an[nattr] = i;
        ane[nattr] = i;
        while (ane[nattr] < len &&
               (mbtsc_is_ident_char((unsigned char)s[ane[nattr]]) ||
                s[ane[nattr]] == '-' || s[ane[nattr]] == ':'))
            ane[nattr]++;
        if (ane[nattr] == i) return 0;
        i = ane[nattr];
        av[nattr] = ave[nattr] = 0;
        while (i < len && mbtsc_is_ws((unsigned char)s[i])) i++;
        if (i < len && s[i] == '=') {
            i++;
            while (i < len && mbtsc_is_ws((unsigned char)s[i])) i++;
            if (i < len && (s[i] == '"' || s[i] == '\'')) {
                av[nattr] = i;
                i = mbtsc_skip_quoted(s, len, i, s[i]);
                ave[nattr] = i;
            } else if (i < len && s[i] == '{') {
                int ok = 0;
                size_t e = mbtsc_match_brace(s, len, i, &ok);
                if (!ok) return 0;
                av[nattr] = i + 1;
                ave[nattr] = e - 1;
                i = e;
            } else {
                return 0;
            }
        }
        nattr++;
    }

    mbtsc_jb_puts(b, "({t:");
    mbtsc_jb_str(b, s + ns, ne - ns);
    mbtsc_jb_puts(b, ",p:{");
    {
        int k;
        for (k = 0; k < nattr; k++) {
            if (k) mbtsc_jb_putc(b, ',');
            mbtsc_jb_str(b, s + an[k], ane[k] - an[k]);
            mbtsc_jb_putc(b, ':');
            if (av[k]) {
                if (s[av[k] - 1] == '{') mbtsc_jb_put_expr(b, s, av[k], ave[k]);
                else mbtsc_jb_putn(b, s + av[k], ave[k] - av[k]);
            } else mbtsc_jb_putc(b, '1');
        }
    }
    mbtsc_jb_putc(b, '}');
    if (selfclose) {
        mbtsc_jb_puts(b, ",c:[]})");
        *end_out = i;
        return 1;
    }

    mbtsc_jb_puts(b, ",c:[");
    while (i < len) {
        if (s[i] == '<') {
            if (i + 1 < len && s[i + 1] == '/') {
                size_t j = i + 2, cs, ce;
                while (j < len && mbtsc_is_ws((unsigned char)s[j])) j++;
                cs = j;
                if (j >= len || !mbtsc_is_ident_start((unsigned char)s[j])) return 0;
                j = mbtsc_scan_ident_end(s, len, j);
                while (j < len && s[j] == '.') {
                    j++;
                    if (j >= len || !mbtsc_is_ident_start((unsigned char)s[j])) return 0;
                    j = mbtsc_scan_ident_end(s, len, j);
                }
                ce = j;
                while (j < len && mbtsc_is_ws((unsigned char)s[j])) j++;
                if (j >= len || s[j] != '>') return 0;
                if (ce - cs != ne - ns || memcmp(s + cs, s + ns, ne - ns) != 0) return 0;
                i = j + 1;
                mbtsc_jb_puts(b, "]})");
                *end_out = i;
                return 1;
            } else {
                size_t child_end = 0;
                if (!mbtsc_jsx_element(c, b, i, &child_end)) return 0;
                if (!first) mbtsc_jb_putc(b, ',');
                first = 0;
                i = child_end;
                continue;
            }
        }
        if (s[i] == '{') {
            int ok = 0;
            size_t e = mbtsc_match_brace(s, len, i, &ok);
            if (!ok) return 0;
            if (!first) mbtsc_jb_putc(b, ',');
            first = 0;
            mbtsc_jb_put_expr(b, s, i + 1, e - 1);
            i = e;
            continue;
        }
        {
            size_t t = i, te;
            while (i < len && s[i] != '<' && s[i] != '{') i++;
            te = i;
            while (t < te && mbtsc_is_ws((unsigned char)s[t])) t++;
            while (te > t && mbtsc_is_ws((unsigned char)s[te - 1])) te--;
            if (te > t) {
                if (!first) mbtsc_jb_putc(b, ',');
                first = 0;
                mbtsc_jb_str(b, s + t, te - t);
            }
        }
    }
    return 0;
}

static int mbtsc_jsx_element(mbtsc_Ctx *c, mbtsc_Jb *b, size_t start, size_t *end_out)
{
    mbtsc_Jb tmp = {0};
    size_t out_n = b->len;
    int ok = mbtsc_jsx_try(c, start, end_out, &tmp);
    if (ok && !tmp.fail) {
        mbtsc_jb_putn(b, tmp.p, tmp.len);
        free(tmp.p);
        return 1;
    }
    free(tmp.p);
    b->len = out_n;
    if (b->len) b->p[b->len] = '\0';
    b->fail = 0;
    return 0;
}

static int mbtsc_scan(mbtsc_Ctx *c)
{
    const char *s = c->src;
    size_t len = c->len, i = 0;
    int prev_was_mod = 0;

    c->n = 1;
    memset(&c->stk[0], 0, sizeof(c->stk[0]));
    c->stk[0].kind = 'c';        /* root brace (statement level) */
    c->stk[0].is_object = 0;
    c->prev_sig = 0;
    c->prev_expr = 0;
    c->at_stmt = 1;

    while (i < len) {
        mbtsc_Frame *t = mbtsc_top(c);
        unsigned char ch = (unsigned char)s[i];

        /* ----- template text mode ----- */
        if (t->kind == 'T') {
            if (ch == '\\') { i += 2; continue; }
            if (ch == '`') { mbtsc_pop(c); i++; continue; }
            if (ch == '$' && i + 1 < len && s[i + 1] == '{') {
                mbtsc_push(c, 'S');
                i += 2;
                continue;
            }
            i++;
            continue;
        }
        /* ----- template substitution mode: code, closed by '}' ----- */
        if (t->kind == 'S') {
            if (ch == '}') {
                mbtsc_pop(c);
                i++;
                continue;
            }
            /* fall through to code handling */
        }

        /* ----- whitespace ----- */
        if (mbtsc_is_ws(ch)) {
            if (ch == '\n')
                c->at_stmt = 1;
            i++;
            continue;
        }
        /* ----- comments (copy) ----- */
        if (ch == '/' && i + 1 < len && (s[i + 1] == '/' || s[i + 1] == '*')) {
            i = mbtsc_skip_comment(s, len, i);
            continue;
        }
        /* ----- string literal (copy) ----- */
        if (ch == '"' || ch == '\'') {
            i = mbtsc_skip_quoted(s, len, i, ch);
            c->prev_sig = '"';
            c->prev_expr = 1;
            c->at_stmt = 0;
            prev_was_mod = 0;
            continue;
        }
        /* ----- template literal ----- */
        if (ch == '`') {
            mbtsc_push(c, 'T');
            i++;
            continue;
        }
        /* ----- regex vs division ----- */
        if (ch == '/' && !c->prev_expr) {
            size_t e = mbtsc_skip_regex(s, len, i);
            if (e > i) {
                i = e;
                c->prev_sig = '/';
                c->prev_expr = 1;
                c->at_stmt = 0;
                prev_was_mod = 0;
                continue;
            }
        }
        /* ----- number ----- */
        if (ch >= '0' && ch <= '9') {
            i = mbtsc_skip_number(s, len, i);
            c->prev_sig = '0';
            c->prev_expr = 1;
            c->at_stmt = 0;
            prev_was_mod = 0;
            continue;
        }
        /* ----- identifier / keyword ----- */
        if (mbtsc_is_ident_start(ch)) {
            size_t a = i, b = mbtsc_scan_ident_end(s, len, i);
            size_t n = b - a;
            int is_kw = 0;

            /* a pending decorator attaches to the next class member name */
            if (c->ndec > 0 && c->n > 1 && mbtsc_top(c)->is_class &&
                !c->class_hdr && !mbtsc_is_modifier(s, a, b) &&
                !((n == 6 && memcmp(s + a, "static", 6) == 0) ||
                  (n == 5 && memcmp(s + a, "async", 5) == 0)) &&
                c->nmemdec < 16) {
                size_t q = c->nmemdec, k;
                c->memname_s[q] = a;
                c->memname_e[q] = b;
                c->ndec_for_mem[q] = 0;
                for (k = 0; k < (size_t)c->ndec && c->ndec_for_mem[q] < 4; k++) {
                    c->memdec_s[q][c->ndec_for_mem[q]] = c->dec_s[k];
                    c->memdec_e[q][c->ndec_for_mem[q]] = c->dec_e[k];
                    c->ndec_for_mem[q]++;
                }
                c->ndec = 0;
                c->nmemdec++;
            }

            /* parameter modifiers are type-only: `f(const x: T)` -> `f(x)` */
            if (mbtsc_top(c)->kind == 'p' && mbtsc_top(c)->is_params &&
                ((n == 5 && memcmp(s + a, "const", 5) == 0) ||
                 (n == 8 && memcmp(s + a, "readonly", 8) == 0))) {
                size_t r = mbtsc_skip_ws(s, len, b);
                if (r < len && mbtsc_is_ident_start((unsigned char)s[r])) {
                    mbtsc_erase(c, a, b);
                    i = b;
                    prev_was_mod = 0;
                    continue;
                }
            }

            /* `this` parameter is type-only: `f(this: T, x)` -> `f(x)` */
            if (n == 4 && memcmp(s + a, "this", 4) == 0 &&
                mbtsc_top(c)->kind == 'p' && mbtsc_top(c)->is_params) {
                size_t r = mbtsc_skip_ws(s, len, b);
                if (r < len && s[r] == ':') {
                    size_t e = r + 1;
                    int angle = 0, par = 0, brk = 0, brc = 0;
                    while (e < len) {
                        char t = s[e];
                        if (t == '"' || t == '\'') { e = mbtsc_skip_quoted(s, len, e, t); continue; }
                        if (t == '`') { e = mbtsc_skip_template(s, len, e); continue; }
                        if (t == '/' && e + 1 < len && (s[e + 1] == '/' || s[e + 1] == '*')) {
                            e = mbtsc_skip_comment(s, len, e);
                            continue;
                        }
                        if (t == '<') { angle++; e++; continue; }
                        if (t == '>') { if (angle > 0) angle--; e++; continue; }
                        if (t == '(') { par++; e++; continue; }
                        if (t == ')') { if (par > 0) par--; else break; }
                        if (t == '[') { brk++; e++; continue; }
                        if (t == ']') { if (brk > 0) brk--; e++; continue; }
                        if (t == '{') { brc++; e++; continue; }
                        if (t == '}') { if (brc > 0) brc--; e++; continue; }
                        if (t == ',' && !angle && !par && !brk && !brc) { e++; break; }
                        e++;
                    }
                    mbtsc_erase(c, a, e);
                    i = e;
                    c->prev_sig = '(';
                    c->prev_expr = 0;
                    c->at_stmt = 0;
                    prev_was_mod = 0;
                    continue;
                }
            }

            /* `as` / `satisfies` type assertions */
            if (((n == 2 && memcmp(s + a, "as", 2) == 0) ||
                 (n == 9 && memcmp(s + a, "satisfies", 9) == 0)) &&
                c->prev_expr) {
                size_t ae = mbtsc_erase_as(c, a, b);
                i = (ae > a) ? ae : b;   /* nothing type-like: just skip kw */
                c->prev_sig = 'a';
                c->prev_expr = 1;
                c->at_stmt = 0;
                prev_was_mod = 0;
                continue;
            }

            /* declaration keywords */
            if (c->at_stmt &&
                ((n == 3 && memcmp(s + a, "let", 3) == 0) ||
                 (n == 3 && memcmp(s + a, "var", 3) == 0) ||
                 (n == 5 && memcmp(s + a, "const", 5) == 0))) {
                /* const enum -> lower it (drop the `const`) */
                if (n == 5) {
                    size_t r = mbtsc_skip_ws(s, len, b);
                    if (r + 4 <= len && memcmp(s + r, "enum", 4) == 0 &&
                        (r + 4 >= len || !mbtsc_is_ident_char((unsigned char)s[r + 4]))) {
                        size_t ei = 0;
                        if (mbtsc_lower_enum(c, r, &ei)) {
                            mbtsc_erase(c, a, r);   /* swallow the `const` */
                            i = ei;
                            prev_was_mod = 0;
                            continue;
                        }
                        return mbtsc_refuse(c, "enum needs a transpiler, use tsc", r);
                    }
                }
                mbtsc_top(c)->expect_var = 1;
                c->prev_sig = 'v';
                c->prev_expr = 0;
                c->at_stmt = 0;
                prev_was_mod = 0;
                continue;
            }

            if (c->at_stmt && n == 6 && memcmp(s + a, "export", 6) == 0) {
                size_t oi = 0;
                if (!mbtsc_scan_export(c, a, &oi))
                    return 0;
                i = oi;
                c->prev_sig = 'e';
                c->prev_expr = 0;
                c->at_stmt = 1;
                prev_was_mod = 0;
                continue;
            }
            if (c->at_stmt && n == 6 && memcmp(s + a, "import", 6) == 0) {
                size_t oi = 0;
                if (!mbtsc_scan_import(c, a, &oi))
                    return 0;
                i = oi;
                c->prev_sig = 'i';
                c->prev_expr = 0;
                c->at_stmt = 1;
                prev_was_mod = 0;
                continue;
            }

            /* whole-statement type declarations */
            if (c->at_stmt && n == 9 && memcmp(s + a, "interface", 9) == 0) {
                size_t e = mbtsc_stmt_end(s, len, a);
                mbtsc_erase(c, a, e);
                i = e;
                c->prev_sig = ';';
                c->prev_expr = 0;
                c->at_stmt = 1;
                prev_was_mod = 0;
                continue;
            }
            if (c->at_stmt && n == 4 && memcmp(s + a, "type", 4) == 0) {
                size_t r = mbtsc_skip_ws(s, len, b);
                if (r < len && mbtsc_is_ident_start((unsigned char)s[r])) {
                    size_t e = mbtsc_type_alias_end(s, len, a);
                    mbtsc_erase(c, a, e);
                    i = e;
                    c->prev_sig = ';';
                    c->prev_expr = 0;
                    c->at_stmt = 1;
                    prev_was_mod = 0;
                    continue;
                }
            }
            if (c->at_stmt && n == 7 && memcmp(s + a, "declare", 7) == 0) {
                size_t e = mbtsc_stmt_end(s, len, a);
                mbtsc_erase(c, a, e);
                i = e;
                c->prev_sig = ';';
                c->prev_expr = 0;
                c->at_stmt = 1;
                prev_was_mod = 0;
                continue;
            }
            if (c->at_stmt && n == 4 && memcmp(s + a, "enum", 4) == 0) {
                size_t ei = 0;
                if (mbtsc_lower_enum(c, a, &ei)) {
                    i = ei;
                    prev_was_mod = 0;
                    continue;
                }
                return mbtsc_refuse(c, "enum needs a transpiler, use tsc", a);
            }
            if (c->at_stmt && n == 9 && memcmp(s + a, "namespace", 9) == 0)
                ; /* handled below by mbtsc_lower_namespace */
            if (c->at_stmt && n == 6 && memcmp(s + a, "module", 6) == 0) {
                size_t r = mbtsc_skip_ws(s, len, b);
                if (r < len && (s[r] == '"' || s[r] == '\'')) {
                    size_t e = mbtsc_stmt_end(s, len, a);
                    mbtsc_erase(c, a, e);
                    i = e;
                    c->prev_sig = ';';
                    c->prev_expr = 0;
                    c->at_stmt = 1;
                    prev_was_mod = 0;
                    continue;
                }
                return mbtsc_refuse(c, "namespace needs a transpiler, use tsc", a);
            }

            /* `static` is real JS (keep it) but it opens a member, so the
               type-only modifiers after it (`static readonly`, `static
               accessor`, `static override`) must still be recognised. */
            if (n == 6 && memcmp(s + a, "static", 6) == 0 &&
                mbtsc_at_class_member(c, prev_was_mod)) {
                c->prev_sig = ';';
                c->prev_expr = 0;
                c->at_stmt = 1;
                prev_was_mod = 1;
                i = b;
                continue;
            }
            /* `accessor` field modifier (TS 4.9): erase it only when a
               property name follows, so a member literally named `accessor`
               is left alone. */
            if (n == 8 && memcmp(s + a, "accessor", 8) == 0 &&
                mbtsc_at_class_member(c, prev_was_mod)) {
                size_t r = mbtsc_skip_ws(s, len, b);
                char nc = (r < len) ? s[r] : 0;
                if (nc == '#' || mbtsc_is_ident_start((unsigned char)nc) ||
                    nc == '[') {
                    mbtsc_erase_kw(c, a, b);
                    c->prev_sig = ';';
                    c->prev_expr = 0;
                    c->at_stmt = 1;
                    prev_was_mod = 1;
                    i = b;
                    continue;
                }
            }

            /* access modifiers */
            if (mbtsc_is_modifier(s, a, b)) {
                mbtsc_Frame *tp = mbtsc_top(c);
                if (tp->kind == 'p' && tp->is_ctor) {
                    /* constructor parameter property: MOD NAME [: type] [= dflt] */
                    size_t ps = mbtsc_skip_ws(s, len, b);
                    size_t pe = mbtsc_scan_ident_end(s, len, ps);
                    size_t af = mbtsc_skip_ws(s, len, pe);
                    int is_prop =
                        (n == 6 && memcmp(s + a, "public", 6) == 0) ||
                        (n == 7 && memcmp(s + a, "private", 7) == 0) ||
                        (n == 9 && memcmp(s + a, "protected", 9) == 0) ||
                        (n == 8 && memcmp(s + a, "readonly", 8) == 0);
                    if (is_prop && pe > ps && af < len &&
                        (s[af] == ':' || s[af] == '?' || s[af] == ',' ||
                         s[af] == ')' || s[af] == '=')) {
                        if (c->ncprop < 32) {
                            c->cprop_s[c->ncprop] = ps;
                            c->cprop_e[c->ncprop] = pe;
                            c->ncprop++;
                        }
                        mbtsc_erase_kw(c, a, b);
                        c->prev_sig = ';';
                        c->prev_expr = 0;
                        c->at_stmt = 0;
                        prev_was_mod = 0;
                        i = b;
                        continue;
                    }
                    if (is_prop && pe > ps && mbtsc_is_modifier(s, ps, pe)) {
                        mbtsc_erase_kw(c, a, b);
                        c->prev_sig = ';';
                        c->prev_expr = 0;
                        c->at_stmt = 0;
                        prev_was_mod = 0;
                        i = b;
                        continue;
                    }
                    return mbtsc_refuse(c,
                        "constructor parameter properties need a transpiler, use tsc", a);
                }
                if (mbtsc_at_class_member(c, prev_was_mod) ||
                    (c->at_stmt && n == 8 && memcmp(s + a, "abstract", 8) == 0)) {
                    size_t r = mbtsc_skip_ws(s, len, b);
                    if (n == 8 && memcmp(s + a, "abstract", 8) == 0 && r < len) {
                        size_t pe = mbtsc_scan_ident_end(s, len, r);
                        size_t af = mbtsc_skip_ws(s, len, pe);
                        if (pe > r && af < len && s[af] == '(') {
                            size_t e = mbtsc_stmt_end(s, len, a);
                            mbtsc_erase(c, a, e);
                            c->prev_sig = ';';
                            c->prev_expr = 0;
                            c->at_stmt = 1;
                            prev_was_mod = 0;
                            i = e;
                            continue;
                        }
                    }
                    if (r < len && s[r] == 'c') { /* abstract class */
                        mbtsc_erase_kw(c, a, b);
                        c->prev_sig = ';';
                        c->prev_expr = 0;
                        c->at_stmt = 1;
                        prev_was_mod = 1;
                        i = b;
                        continue;
                    }
                    mbtsc_erase_kw(c, a, b);
                    c->prev_sig = ';';
                    c->prev_expr = 0;
                    c->at_stmt = 1;
                    prev_was_mod = 1;
                    i = b;
                    continue;
                }
            }

            /* namespace / module -> lower */
            if (c->at_stmt && n == 9 && memcmp(s + a, "namespace", 9) == 0) {
                size_t oi = 0;
                if (!mbtsc_lower_namespace(c, a, &oi))
                    return mbtsc_refuse(c, "namespace needs a transpiler, use tsc", a);
                c->ns_depth++;
                c->prev_sig = ';';
                c->prev_expr = 0;
                c->at_stmt = 0;
                prev_was_mod = 0;
                i = oi;              /* continue at the namespace body '{' */
                continue;
            }

            /* class / function / constructor */
            if (n == 5 && memcmp(s + a, "class", 5) == 0) {
                if (!c->dec_has_cls) {
                    size_t q = mbtsc_skip_ws(s, len, b);
                    if (q < len && mbtsc_is_ident_start((unsigned char)s[q])) {
                        c->dec_cls_s = q;
                        c->dec_cls_e = mbtsc_scan_ident_end(s, len, q);
                        c->dec_has_cls = 1;
                    }
                }
                if (c->ndec > 0) {
                    int k;
                    for (k = 0; k < c->ndec && c->nclsdec < 8; k++) {
                        c->clsdec_s[c->nclsdec] = c->dec_s[k];
                        c->clsdec_e[c->nclsdec] = c->dec_e[k];
                        c->nclsdec++;
                    }
                    c->ndec = 0;
                }
                c->pending_class = 1;
                c->class_hdr = 1;
                c->class_heritage = 0;
                c->class_extends = 0;
                c->prev_sig = 'c';
                c->prev_expr = 0;
                c->at_stmt = 0;
                prev_was_mod = 0;
                i = b;
                continue;
            }
            if (n == 8 && memcmp(s + a, "function", 8) == 0) {
                if (c->at_stmt && mbtsc_is_fn_signature(s, len, b)) {
                    size_t e = mbtsc_stmt_end(s, len, a);
                    mbtsc_erase(c, a, e);
                    i = e;
                    c->prev_sig = ';';
                    c->prev_expr = 0;
                    c->at_stmt = 1;
                    prev_was_mod = 0;
                    continue;
                }
                c->prev_sig = 'f';
                c->prev_expr = 0;
                c->at_stmt = 0;
                prev_was_mod = 0;
                i = b;
                continue;
            }
            if (n == 11 && memcmp(s + a, "constructor", 11) == 0) {
                if (mbtsc_at_class_member(c, prev_was_mod)) {
                    c->ctor_pending = 1;
                    c->prev_sig = 'n';
                    c->prev_expr = 0;
                    c->at_stmt = 0;
                    prev_was_mod = 0;
                } else {
                    c->prev_sig = 'n';
                    c->prev_expr = 0;
                    c->at_stmt = 0;
                    prev_was_mod = 0;
                }
                i = b;
                continue;
            }

            /* class heritage: keep the extends base, erase implements types */
            if (c->class_hdr &&
                ((n == 7 && memcmp(s + a, "extends", 7) == 0) ||
                 (n == 10 && memcmp(s + a, "implements", 10) == 0))) {
                int is_extends = (n == 7 && memcmp(s + a, "extends", 7) == 0);
                size_t brace = mbtsc_erase_class_types(c, a, is_extends);
                c->class_heritage = 1;
                c->class_extends = is_extends;
                if (is_extends) {
                    i = b;
                    c->prev_sig = (char)s[b - 1];
                    c->prev_expr = 1;
                    c->at_stmt = 0;
                } else {
                    i = brace;
                    c->prev_sig = '{';
                    c->prev_expr = 0;
                    c->at_stmt = 1;
                }
                prev_was_mod = 0;
                continue;
            }

            /* value keywords */
            if ((n == 4 && memcmp(s + a, "this", 4) == 0) ||
                (n == 4 && memcmp(s + a, "null", 4) == 0) ||
                (n == 4 && memcmp(s + a, "true", 4) == 0) ||
                (n == 5 && memcmp(s + a, "false", 5) == 0) ||
                (n == 5 && memcmp(s + a, "super", 5) == 0) ||
                (n == 7 && memcmp(s + a, "typeof", 7) == 0) ||
                (n == 3 && memcmp(s + a, "new", 3) == 0)) {
                is_kw = 1;
            }

            c->prev_sig = (char)s[b - 1];
            c->prev_expr = is_kw ? 0 : 1;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i = b;
            continue;
        }

        /* ----- punctuation ----- */
        /* JSX/TSX element -> plain JS object (no React dependency) */
        if (ch == '<' && i + 1 < len && mbtsc_is_ident_start((unsigned char)s[i + 1])) {
            mbtsc_Jb jb = {0};
            size_t end = 0;
            if (mbtsc_jsx_element(c, &jb, i, &end)) {
                if (jb.fail) {
                    free(jb.p);
                    return mbtsc_refuse(c, "out of memory", i);
                }
                if (mbtsc_splice(c, i, end, jb.p, jb.len) != 0) {
                    free(jb.p);
                    return mbtsc_refuse(c, "JSX lowering failed", i);
                }
                free(jb.p);
                mbtsc_erase(c, i, end);
                i = end;
                c->prev_sig = ')';
                c->prev_expr = 1;
                c->at_stmt = 0;
                prev_was_mod = 0;
                continue;
            }
            free(jb.p);
        }
        /* angle-bracket type assertion: `<T>expr` -> `expr` */
        if (ch == '<' && !c->class_hdr && !c->prev_expr && i + 1 < len &&
            mbtsc_is_ident_start((unsigned char)s[i + 1])) {
            int ok = 0;
            size_t e = mbtsc_angle_end(s, len, i, &ok);
            if (ok) {
                mbtsc_erase(c, i, e);
                i = e;
                c->prev_sig = '>';
                c->prev_expr = 0;
                prev_was_mod = 0;
                continue;
            }
        }
        /* generic call arguments: `foo<T>(x)` -> `foo(x)` */
        if (ch == '<' && !c->class_hdr && i > 0 &&
            !mbtsc_is_ws((unsigned char)s[i - 1]) &&
            (mbtsc_is_ident_char((unsigned char)s[i - 1]) ||
             s[i - 1] == ')' || s[i - 1] == ']') &&
            i + 1 < len &&
            (mbtsc_is_ident_start((unsigned char)s[i + 1]) || s[i + 1] == '<')) {
            int ok = 0;
            size_t e = mbtsc_angle_end(s, len, i, &ok);
            if (ok) {
                size_t j = mbtsc_skip_ws(s, len, e);
                if (j < len && s[j] == '(') {
                    mbtsc_erase(c, i, e);
                    i = e;
                    c->prev_expr = 1;
                    prev_was_mod = 0;
                    continue;
                }
            }
        }
        /* class type parameters: `class Box<T>` -> `class Box` */
        if (ch == '<' && c->class_hdr && !c->class_heritage) {
            i = mbtsc_erase_angle(c, i);
            c->prev_sig = '>';
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            continue;
        }
        if (ch == '(') {
            mbtsc_Frame *f;
            int def = 0;
            int is_params = mbtsc_paren_is_params(s, len, i, c->at_stmt,
                                                  0, c->prev_sig, &def);
            size_t sig = mbtsc_erase_bodiless_member(c, i);
            if (sig > 0) {
                i = sig;
                mbtsc_top(c)->ternary = 0;
                c->prev_sig = ';';
                c->prev_expr = 0;
                c->at_stmt = 1;
                prev_was_mod = 0;
                continue;
            }
            mbtsc_push(c, 'p');
            f = mbtsc_top(c);
            f->is_params = is_params;
            f->is_params_def = def;
            f->is_ctor = (c->ctor_pending != 0);
            /* a pending '?' (ternary) at the enclosing level applies to this
               paren group too: `m ? f() : y` — the ':' after `f()` is the
               ternary separator, not a return-type annotation. */
            if (c->n > 1)
                f->ternary = c->stk[c->n - 2].ternary;
            c->ctor_pending = 0;
            c->prev_sig = '(';
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == ')') {
            mbtsc_Frame *popped;
            mbtsc_pop(c);
            popped = &c->stk[c->n];
            if (popped->kind == 'p' && popped->is_ctor && c->ncprop > 0) {
                /* constructor param props collected: inject this.X=X; */
                if (!mbtsc_lower_ctor_cprops(c, s, len, i + 1))
                    return 0;
            }
            if (popped->kind == 'p' && popped->is_params) {
                size_t j = mbtsc_skip_ws(s, len, i + 1);
                if (j < len && s[j] == ':') {
                    /* A ':' after a paren group is a return-type annotation
                       unless the group is a call inside a pending ternary
                       (`m ? f() : y`): there the ':' is the ternary
                       separator.  A *definite* parameter list (function /
                       arrow / method) is a real return type either way. */
                    if (!((popped->ternary || mbtsc_top(c)->ternary) &&
                          !popped->is_params_def))
                        c->rettype = 1;
                }
#ifdef MBTS_TRACE
                fprintf(stderr, "[rparen] is_params=%d def=%d ternary=%d rettype=%d at=%zu\n",
                        popped->is_params, popped->is_params_def, popped->ternary,
                        c->rettype, (size_t)i);
#endif
            }
            c->prev_sig = ')';
            c->prev_expr = 1;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '[') {
            mbtsc_push(c, 'b');
            c->prev_sig = '[';
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == ']') {
            mbtsc_pop(c);
            c->prev_sig = ']';
            c->prev_expr = 1;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '{') {
            int is_class = c->pending_class != 0;
            int is_object = 0;
            mbtsc_Frame *f;
            if (!is_class) {
                if (c->prev_sig == '=' || c->prev_sig == '(' || c->prev_sig == ',' ||
                    c->prev_sig == ':' || c->prev_sig == '?' || c->prev_sig == '!' ||
                    c->prev_sig == '&' || c->prev_sig == '|' || c->prev_sig == '+' ||
                    c->prev_sig == '-' || c->prev_sig == '*' || c->prev_sig == '/' ||
                    c->prev_sig == '%' || c->prev_sig == '<' || c->prev_sig == '>' ||
                    c->prev_sig == '[' || c->prev_sig == '^' || c->prev_sig == '~' ||
                    c->prev_sig == '=')
                    is_object = 1;
                else if (c->prev_sig == 'v' && c->prev_expr == 0)
                    is_object = 0;   /* destructuring pattern */
                else if (c->prev_sig == 'a' || c->prev_sig == 'n' ||
                         c->prev_sig == 'c' || c->prev_sig == 'f')
                    is_object = 0;   /* after as/class/function keyword */
            }
            mbtsc_push(c, 'c');
            f = mbtsc_top(c);
            f->is_class = is_class;
            f->is_object = is_object;
            if (c->pending_ns) {
                f->is_ns = 1;
                f->ns_s = c->ns_name_s;
                f->ns_e = c->ns_name_e;
                f->ns_flat = c->pending_ns_flat;
                f->ns_full_s = c->pending_ns_full_s;
                f->ns_full_e = c->pending_ns_full_e;
                f->ns_export_parent = c->pending_ns_export_parent;
                c->pending_ns = 0;
                c->pending_ns_flat = 0;
                c->pending_ns_export_parent = 0;
            }
            c->pending_class = 0;
            c->class_hdr = 0;
            c->class_heritage = 0;
            c->prev_sig = '{';
            c->prev_expr = 0;
            c->at_stmt = is_class ? 1 : (is_object ? 0 : 1);
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '}') {
            mbtsc_Frame *popped;
            mbtsc_pop(c);
            popped = &c->stk[c->n];
            if (popped->is_class && c->dec_has_cls &&
                (c->nclsdec > 0 || c->nmemdec > 0)) {
                mbtsc_Jb jb = {0};
                int k, j;
                for (k = 0; k < c->nclsdec; k++) {
                    mbtsc_jb_put_expr(&jb, s, c->clsdec_s[k], c->clsdec_e[k]);
                    mbtsc_jb_putc(&jb, '(');
                    mbtsc_jb_putn(&jb, s + c->dec_cls_s, c->dec_cls_e - c->dec_cls_s);
                    mbtsc_jb_puts(&jb, ");");
                }
                for (k = 0; k < c->nmemdec; k++) {
                    for (j = 0; j < c->ndec_for_mem[k]; j++) {
                        size_t ms = c->memname_s[k], me = c->memname_e[k];
                        size_t q = mbtsc_skip_ws(s, len, me);
                        int is_method = 0;
                        if (q < len && s[q] == '<') {
                            int aok = 0;
                            size_t ge = mbtsc_match_angle(s, len, q, &aok);
                            if (aok) q = mbtsc_skip_ws(s, len, ge);
                        }
                        if (q < len && s[q] == '(')
                            is_method = 1;
                        if (is_method) {
                            /* method decorator: pass and apply the property
                               descriptor (tsc-style). */
                            mbtsc_jb_puts(&jb, "(function(d){var r=");
                            mbtsc_jb_put_expr(&jb, s, c->memdec_s[k][j], c->memdec_e[k][j]);
                            mbtsc_jb_puts(&jb, "(");
                            mbtsc_jb_putn(&jb, s + c->dec_cls_s, c->dec_cls_e - c->dec_cls_s);
                            mbtsc_jb_puts(&jb, ".prototype,\"");
                            mbtsc_jb_putn(&jb, s + ms, me - ms);
                            mbtsc_jb_puts(&jb, "\",d);Object.defineProperty(");
                            mbtsc_jb_putn(&jb, s + c->dec_cls_s, c->dec_cls_e - c->dec_cls_s);
                            mbtsc_jb_puts(&jb, ".prototype,\"");
                            mbtsc_jb_putn(&jb, s + ms, me - ms);
                            mbtsc_jb_puts(&jb, "\",r||d);})(Object.getOwnPropertyDescriptor(");
                            mbtsc_jb_putn(&jb, s + c->dec_cls_s, c->dec_cls_e - c->dec_cls_s);
                            mbtsc_jb_puts(&jb, ".prototype,\"");
                            mbtsc_jb_putn(&jb, s + ms, me - ms);
                            mbtsc_jb_puts(&jb, "\"));");
                        } else {
                            mbtsc_jb_put_expr(&jb, s, c->memdec_s[k][j], c->memdec_e[k][j]);
                            mbtsc_jb_puts(&jb, "(");
                            mbtsc_jb_putn(&jb, s + c->dec_cls_s, c->dec_cls_e - c->dec_cls_s);
                            mbtsc_jb_puts(&jb, ".prototype, \"");
                            mbtsc_jb_putn(&jb, s + ms, me - ms);
                            mbtsc_jb_puts(&jb, "\");");
                        }
                    }
                }
                if (!jb.fail && mbtsc_splice(c, i + 1, i + 1, jb.p, jb.len) != 0)
                    jb.fail = 1;
                if (jb.fail) {
                    free(jb.p);
                    return mbtsc_refuse(c, "out of memory", i);
                }
                free(jb.p);
                c->nclsdec = 0;
                c->nmemdec = 0;
                c->dec_has_cls = 0;
            }
            if (popped->is_ns) {
                size_t ps = 0, pe = 0;
                if (popped->ns_export_parent && mbtsc_ns_name(c, &ps, &pe)) {
                    /* nested `export namespace B` inside `namespace A`:
                       close with `})(B = A.B || (A.B = {}));` so the inner
                       namespace object is merged into the parent. */
                    size_t nm = popped->ns_e - popped->ns_s;
                    size_t pn = pe - ps;
                    size_t cl = 3 + nm + 3 + pn + 1 + nm + 5 + pn + 1 + nm + 8;
                    char  *h = (char *)malloc(cl + 1);
                    if (!h)
                        return mbtsc_refuse(c, "out of memory", i);
                    {
                        size_t q = 0;
                        memcpy(h + q, "})(", 3); q += 3;
                        memcpy(h + q, s + popped->ns_s, nm); q += nm;   /* B */
                        memcpy(h + q, " = ", 3); q += 3;
                        memcpy(h + q, s + ps, pn); q += pn;             /* A */
                        h[q++] = '.';
                        memcpy(h + q, s + popped->ns_s, nm); q += nm;   /* B */
                        memcpy(h + q, " || (", 5); q += 5;
                        memcpy(h + q, s + ps, pn); q += pn;
                        h[q++] = '.';
                        memcpy(h + q, s + popped->ns_s, nm); q += nm;
                        memcpy(h + q, " = {}));", 8); q += 8;
                        h[q] = '\0';
                        if (mbtsc_splice(c, i, i + 1, h, q) != 0) {
                            free(h);
                            return mbtsc_refuse(c, "out of memory", i);
                        }
                    }
                    free(h);
                } else if (popped->ns_flat) {
                    /* flattened `A.B.C` namespace: close with `})(A.B.C);` */
                    size_t nm = popped->ns_full_e - popped->ns_full_s;
                    size_t cl = 3 + nm + 2;
                    char  *h = (char *)malloc(cl + 1);
                    if (!h)
                        return mbtsc_refuse(c, "out of memory", i);
                    {
                        size_t q = 0;
                        memcpy(h + q, "})(", 3); q += 3;
                        memcpy(h + q, s + popped->ns_full_s, nm); q += nm;
                        memcpy(h + q, ");", 2); q += 2;
                        h[q] = '\0';
                        if (mbtsc_splice(c, i, i + 1, h, q) != 0) {
                            free(h);
                            return mbtsc_refuse(c, "out of memory", i);
                        }
                    }
                    free(h);
                } else {
                    /* namespace body close -> `})(NAME || (NAME = {}));` */
                    size_t nm = popped->ns_e - popped->ns_s;
                    size_t cl = 3 + nm + (sizeof(" || (") - 1) + nm + (sizeof(" = {}));") - 1);
                    char  *h = (char *)malloc(cl + 1);
                    if (!h)
                        return mbtsc_refuse(c, "out of memory", i);
                    {
                        size_t q = 0;
                        memcpy(h + q, "})(", sizeof("})(") - 1);   q += sizeof("})(") - 1;
                        memcpy(h + q, s + popped->ns_s, nm); q += nm;
                        memcpy(h + q, " || (", sizeof(" || (") - 1); q += sizeof(" || (") - 1;
                        memcpy(h + q, s + popped->ns_s, nm); q += nm;
                        memcpy(h + q, " = {}));", sizeof(" = {}));") - 1); q += sizeof(" = {}));") - 1;
                        h[q] = '\0';
                        if (mbtsc_splice(c, i, i + 1, h, q) != 0) {
                            free(h);
                            return mbtsc_refuse(c, "out of memory", i);
                        }
                    }
                    free(h);
                }
                c->ns_depth--;
            }
            c->prev_sig = '}';
            c->prev_expr = 1;
            c->at_stmt = 1;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == ':') {
            if (mbtsc_is_type_pos(c, i)) {
                size_t tend = mbtsc_scan_type(s, len, i + 1, c->rettype ? 1 : 0);
                c->rettype = 0;
                if (tend != 0) {
                    /* an empty type span ('const a: = 1') is NOT a type:
                       copy the ':' through so the JS parser reports the
                       real syntax error instead of silently erasing it */
                    if (mbtsc_skip_ws(s, len, i + 1) >= tend) {
                        c->prev_sig = ':';
                        c->prev_expr = 0;
                        c->at_stmt = 1;
                        prev_was_mod = 0;
                        i++;
                        continue;
                    }
                    mbtsc_erase(c, i, tend);
                    c->prev_sig = ';';
                    c->prev_expr = 0;
                    c->at_stmt = 0;
                    prev_was_mod = 0;
                    i = tend;
                    continue;
                }
                /* not actually a type: copy the ':' through */
                c->prev_sig = ':';
                c->prev_expr = 0;
                c->at_stmt = 1;
                prev_was_mod = 0;
                i++;
                continue;
            }
            c->prev_sig = ':';
            c->prev_expr = 0;
            c->at_stmt = 1;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '?') {
            if (i + 1 < len && s[i + 1] == ':') {
                /* optional marker x?: T - erase '?' then let the ':' handler
                   scan+erase the following type (is_type_pos sees prev_sig='?') */
                mbtsc_erase(c, i, i + 1);
                c->prev_sig = '?';
                c->prev_expr = 0;
                c->at_stmt = 0;
                prev_was_mod = 0;
                i += 1;
                continue;
            }
            if (i + 1 < len && s[i + 1] == '.') {
                c->prev_sig = '.';
                c->prev_expr = 0;
                c->at_stmt = 0;
                prev_was_mod = 0;
                i += 2;
                continue;
            }
            if (i + 1 < len && s[i + 1] == '?') {
                c->prev_sig = '?';
                c->prev_expr = 0;
                c->at_stmt = 0;
                prev_was_mod = 0;
                i += 2;
                continue;
            }
            /* optional member marker `m?()` / `m?() {}` (not a ternary) */
            if (mbtsc_is_member_optional_q(c, i)) {
                mbtsc_erase(c, i, i + 1);
                c->prev_sig = '?';
                c->prev_expr = 0;
                c->at_stmt = 0;
                prev_was_mod = 0;
                i += 1;
                continue;
            }
            /* ternary ? */
            mbtsc_top(c)->ternary = 1;
            c->prev_sig = '?';
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '!') {
            if (i + 1 < len && s[i + 1] == '=') {
                c->prev_sig = '!';
                c->prev_expr = 0;
                c->at_stmt = 0;
                prev_was_mod = 0;
                i += 2;
                continue;
            }
            /* definite assignment / non-null assertion: erase '!'; when the
               next char is ':' leave the ':' for its own handler so the
               following type still gets scanned (x!: number). */
            {
                size_t n = i + 1;
                while (n < len && mbtsc_is_ws((unsigned char)s[n]))
                    n++;
                char nc = (n < len) ? s[n] : '\0';
                int is_postfix =
                    (nc == '\0' || nc == '(' || nc == '`' || nc == '.' ||
                     nc == ';' || nc == ',' || nc == ')' || nc == ']' ||
                     nc == '}' || nc == ':' || nc == '[' || nc == '=' ||
                     nc == '+' || nc == '-' || nc == '*' || nc == '/' ||
                     nc == '%' || nc == '&' || nc == '|' || nc == '^' ||
                     nc == '?' || nc == '<' || nc == '>' ||
                     nc == '~');
                if ((c->prev_expr && is_postfix) ||
                    (i + 1 < len && (s[i + 1] == '.' || s[i + 1] == ';' ||
                                     s[i + 1] == ',' || s[i + 1] == ')' ||
                                     s[i + 1] == ']' || s[i + 1] == '}' ||
                                     s[i + 1] == ':'))) {
                    mbtsc_erase(c, i, i + 1);
                    c->prev_sig = '!';
                    c->prev_expr = 0;
                    c->at_stmt = 0;
                    prev_was_mod = 0;
                    i += 1;
                    continue;
                }
            }
            c->prev_sig = '!';
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '<') {
                        /* call/expression generics: f<T>(...) / f<T>; / f<T>, / f<T>) */
                        if (mbtsc_is_ident_char((unsigned char)c->prev_sig)) {
                            int ok = 0;
                            size_t e = mbtsc_match_angle(s, len, i, &ok);
                            if (ok && e < len) {
                                size_t w = mbtsc_skip_ws(s, len, e);
                                char nc = w < len ? s[w] : 0;
                                size_t content = i + 1;
                                if ((nc == '(' || nc == ';' || nc == ',' || nc == ')' ||
                                     (nc == '{' && c->class_hdr)) &&
                                    mbtsc_is_type_look(s, content, e - 1)) {
                                    mbtsc_erase(c, i, e);
                                    i = e;
                                    c->prev_sig = '>';
                                    c->prev_expr = 1;
                                    c->at_stmt = 0;
                                    prev_was_mod = 0;
                                    continue;
                                }
                            }
                        }
            /* arrow generic <T,>(x: T) => x at expression start */
            if (c->prev_expr == 0) {
                int ok = 0;
                size_t e = mbtsc_match_angle(s, len, i, &ok);
                if (ok && e < len && s[e] == '(' &&
                    mbtsc_is_type_look(s, i + 1, e - 1)) {
                    mbtsc_erase(c, i, e);
                    i = e;
                    c->prev_sig = '>';
                    c->prev_expr = 1;
                    c->at_stmt = 0;
                    prev_was_mod = 0;
                    continue;
                }
            }
            c->prev_sig = '<';
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '>') {
            c->prev_sig = '>';
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '=' && i + 1 < len && s[i + 1] == '>') {
            c->prev_sig = '>';
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i += 2;
            continue;
        }
        if (ch == ';') {
            mbtsc_top(c)->expect_var = 0;
            mbtsc_top(c)->ternary = 0;
            c->prev_sig = ';';
            c->prev_expr = 0;
            c->at_stmt = 1;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == ',') {
            mbtsc_Frame *f = mbtsc_top(c);
            if (f->kind == 'c' && !f->is_object && f->expect_var)
                f->expect_var = 1;   /* continue a var declaration */
            else if (f->kind == 'c' && !f->is_object)
                f->expect_var = 0;
            f->ternary = 0;
            c->prev_sig = ',';
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '.' || ch == '=' ) {
            c->prev_sig = (char)ch;
            c->prev_expr = 0;
            c->at_stmt = 0;
            prev_was_mod = 0;
            i++;
            continue;
        }
        if (ch == '@') {
            size_t ds = i + 1;
            size_t de = mbtsc_dec_expr_end(s, len, ds);
            if (de > ds && c->ndec < 8) {
                c->dec_s[c->ndec] = ds;
                c->dec_e[c->ndec] = de;
                c->ndec++;
            }
            mbtsc_erase(c, i, de);
            i = de;
            c->prev_sig = ';';
            c->prev_expr = 0;
            c->at_stmt = 1;
            prev_was_mod = 0;
            continue;
        }
        /* other operators: copy */
        c->prev_sig = (char)ch;
        c->prev_expr = 0;
        c->at_stmt = 0;
        prev_was_mod = 0;
        i++;
    }
    return 1;
}
/* Order splices by source position so the rebuild can walk left-to-right even
   when a splice was recorded eagerly (e.g. a namespace export computed before
   the scanner reaches the member body). */
static int mbtsc_splice_cmp(const void *pa, const void *pb)
{
    const struct mbtsc_splice *a = (const struct mbtsc_splice *)pa;
    const struct mbtsc_splice *b = (const struct mbtsc_splice *)pb;
    if (a->start != b->start)
        return a->start < b->start ? -1 : 1;
    if (a->end != b->end)
        return a->end < b->end ? -1 : 1;
    return 0;
}

/* Record a splice: source span [start,end) is replaced by `code`. */
static int mbtsc_splice(mbtsc_Ctx *c, size_t start, size_t end,
                        const char *code, size_t code_len)
{
    struct mbtsc_splice *ns;
    char *cp;
    if (c->nsplices == c->splice_cap) {
        int nc = c->splice_cap ? c->splice_cap * 2 : 4;
        ns = (struct mbtsc_splice *)realloc(c->splices, (size_t)nc * sizeof(*ns));
        if (!ns)
            return -1;
        c->splices = ns;
        c->splice_cap = nc;
    }
    cp = (char *)malloc(code_len + 1);
    if (!cp)
        return -1;
    if (code_len)
        memcpy(cp, code, code_len);
    cp[code_len] = '\0';
    c->splices[c->nsplices].start = start;
    c->splices[c->nsplices].end   = end;
    c->splices[c->nsplices].code  = cp;
    c->splices[c->nsplices].code_len = code_len;
    c->nsplices++;
    return 0;
}

/* Growable code builder for lowering. */
typedef struct mbtsc_Cb {
    char  *p;
    size_t len, cap;
} mbtsc_Cb;

static int mbtsc_cb_putn(mbtsc_Cb *cb, const char *s, size_t n)
{
    if (cb->len + n + 1 > cb->cap) {
        size_t nc = cb->cap ? cb->cap : 64;
        char  *np;
        while (nc < cb->len + n + 1)
            nc *= 2;
        np = (char *)realloc(cb->p, nc);
        if (!np)
            return -1;
        cb->p = np;
        cb->cap = nc;
    }
    if (n)
        memcpy(cb->p + cb->len, s, n);
    cb->len += n;
    cb->p[cb->len] = '\0';
    return 0;
}

static int mbtsc_cb_puts(mbtsc_Cb *cb, const char *s)
{
    return mbtsc_cb_putn(cb, s, strlen(s));
}

static int mbtsc_cb_putc(mbtsc_Cb *cb, char ch)
{
    return mbtsc_cb_putn(cb, &ch, 1);
}

/* Skip a comma-separated enum member list between [start,end), emitting the
   tsc-style IIFE body into cb.  Returns 0 on success, -1 on refusal. */
 static void mbtsc_enum_emit_expr(mbtsc_Cb *cb, const char *s, size_t a, size_t b,
                                  const char *name, size_t nl,
                                  size_t *ms, size_t *me, int nmem)
{
    size_t i = a;
    char prev_sig = 0;
    while (i < b) {
        unsigned char ch = (unsigned char)s[i];
        if (mbtsc_is_ident_start(ch)) {
            size_t e = mbtsc_scan_ident_end(s, b, i);
            size_t n = e - i;
            int k, match = 0;
            if (prev_sig != '.') {
                for (k = 0; k < nmem; k++) {
                    if (me[k] - ms[k] == n && memcmp(s + ms[k], s + i, n) == 0) {
                        match = 1;
                        break;
                    }
                }
            }
            if (match) {
                mbtsc_cb_putn(cb, name, nl);
                mbtsc_cb_puts(cb, ".");
            }
            mbtsc_cb_putn(cb, s + i, n);
            prev_sig = 'x';
            i = e;
            continue;
        }
        mbtsc_cb_putc(cb, s[i]);
        if (!mbtsc_is_ws(ch)) prev_sig = (char)ch;
        i++;
    }
}

 static int mbtsc_enum_body(mbtsc_Ctx *c, const char *s, size_t len,
                            size_t start, size_t end, const char *name,
                            mbtsc_Cb *cb)
{
    size_t ms[64], me[64];
    int nmem = 0;
    size_t i = start;
    size_t nl = strlen(name);    /* enum name length */
    double prev = -1.0;          /* previous numeric value (for auto-inc)  */
    int    prev_known = 1;       /* prev is a statically-known number      */
    int    saw_string = 0;       /* enum has a string member               */
    int    first = 1;
    size_t prev_name_s = 0, prev_name_e = 0;  /* previous member name span */
    int    prev_numeric_expr = 0; /* prev value is a (numeric) expression  */

    {
        size_t k = start;
        int par = 0, brk = 0, brc = 0;
        while (k < end && nmem < 64) {
            unsigned char ch = (unsigned char)s[k];
            if (ch == '"' || ch == '\'') { k = mbtsc_skip_quoted(s, len, k, (char)ch); continue; }
            if (ch == '`') { k = mbtsc_skip_template(s, len, k); continue; }
            if (ch == '/' && k + 1 < len && (s[k + 1] == '/' || s[k + 1] == '*')) {
                k = mbtsc_skip_comment(s, len, k);
                continue;
            }
            if (mbtsc_is_ident_start(ch)) {
                size_t e = mbtsc_scan_ident_end(s, end, k);
                size_t q = mbtsc_skip_ws(s, end, e);
                if (!par && !brk && !brc && q < end && (s[q] == '=' || s[q] == ',')) {
                    ms[nmem] = k;
                    me[nmem] = e;
                    nmem++;
                }
                k = e;
                continue;
            }
            if (ch == '(') par++;
            else if (ch == ')' && par > 0) par--;
            else if (ch == '[') brk++;
            else if (ch == ']' && brk > 0) brk--;
            else if (ch == '{') brc++;
            else if (ch == '}' && brc > 0) brc--;
            k++;
        }
    }

    while (i < end) {
        size_t name_s, name_e, val_s, val_e;
        while (i < end && mbtsc_is_ws((unsigned char)s[i])) i++;
        if (i >= end) break;
        /* member name: identifier or string literal */
        name_s = i;
        if (s[i] == '\'' || s[i] == '"') {
            i = mbtsc_skip_quoted(s, len, i, s[i]);
            name_e = i;
        } else if (mbtsc_is_ident_start((unsigned char)s[i])) {
            i = mbtsc_scan_ident_end(s, len, i);
            name_e = i;
        } else {
            return -1;
        }
        while (i < end && mbtsc_is_ws((unsigned char)s[i])) i++;
        /* optional `= value` */
        val_s = val_e = 0;
        if (i < end && s[i] == '=') {
            i++;
            while (i < end && mbtsc_is_ws((unsigned char)s[i])) i++;
            val_s = i;
            /* scan to ',' or end at depth 0 */
            {
                int par = 0, brk = 0, brc = 0;
                while (i < end) {
                    char ch = s[i];
                    if (ch == '(') par++;
                    else if (ch == ')') { if (par) par--; }
                    else if (ch == '[') brk++;
                    else if (ch == ']') { if (brk) brk--; }
                    else if (ch == '{') brc++;
                    else if (ch == '}') { if (brc) brc--; }
                    else if (ch == ',' && !par && !brk && !brc) break;
                    else if (ch == ';' && !par && !brk && !brc) break;
                    i++;
                }
            }
            val_e = i;
            /* trim trailing whitespace from the value */
            while (val_e > val_s && mbtsc_is_ws((unsigned char)s[val_e - 1])) val_e--;
        }
        while (i < end && mbtsc_is_ws((unsigned char)s[i])) i++;
        if (i < end && s[i] == ',') i++;

        /* determine member style */
        if (!first)
            mbtsc_cb_puts(cb, "; ");
        first = 0;

        if (val_s && val_e > val_s) {
            /* explicit value */
            char v0 = s[val_s];
            if ((v0 == '\'' || v0 == '"') &&
                val_e == mbtsc_skip_quoted(s, len, val_s, v0)) {
                /* string literal member -> string enum */
                mbtsc_cb_putn(cb, name, nl);
                mbtsc_cb_puts(cb, "[\"");
                mbtsc_cb_putn(cb, s + name_s, name_e - name_s);
                mbtsc_cb_puts(cb, "\"] = ");
                mbtsc_cb_putn(cb, s + val_s, val_e - val_s);
                saw_string = 1;
                prev_known = 0;
                prev_numeric_expr = 0;
                prev_name_s = name_s; prev_name_e = name_e;
            } else {
                /* numeric / computed member */
                mbtsc_cb_putn(cb, name, nl);
                mbtsc_cb_puts(cb, "[");
                mbtsc_cb_putn(cb, name, nl);
                mbtsc_cb_puts(cb, "[\"");
                mbtsc_cb_putn(cb, s + name_s, name_e - name_s);
                mbtsc_cb_puts(cb, "\"] = ");
                mbtsc_enum_emit_expr(cb, s, val_s, val_e, name, nl, ms, me, nmem);
                mbtsc_cb_puts(cb, "] = \"");
                mbtsc_cb_putn(cb, s + name_s, name_e - name_s);
                mbtsc_cb_puts(cb, "\"");
                /* try to statically track the value for auto-inc */
                {
                    double dv = 0;
                    int    is_num = 1;
                    size_t k = val_s;
                    while (k < val_e && mbtsc_is_ws((unsigned char)s[k])) k++;
                    if (k < val_e && (s[k] == '-' || s[k] == '+' || (s[k] >= '0' && s[k] <= '9'))) {
                        char tmp[64]; size_t m = 0;
                        while (k < val_e && m + 1 < sizeof(tmp) &&
                               (mbtsc_is_ident_char((unsigned char)s[k]) || s[k] == '.' || s[k] == '-' || s[k] == '+' || s[k] == 'e' || s[k] == 'E'))
                            tmp[m++] = s[k++];
                        tmp[m] = '\0';
                        dv = strtod(tmp, NULL);
                        is_num = (m > 0);
                    } else {
                        is_num = 0;
                    }
                    if (is_num) { prev = dv; prev_known = 1; prev_numeric_expr = 0; }
                    else { prev_known = 0; prev_numeric_expr = 1; }
                    prev_name_s = name_s; prev_name_e = name_e;
                }
            }
        } else {
            /* auto-increment */
            if (!prev_known) {
                if (!prev_numeric_expr || prev_name_e <= prev_name_s)
                    return -1;      /* string enum: auto-inc is invalid */
                /* previous value was a computed expression: derive the
                   runtime value like tsc, `Name[Name["X"] = Name["Prev"] +
                   1] = "X"` (keeps the reverse map correct). */
                mbtsc_cb_putn(cb, name, nl);
                mbtsc_cb_puts(cb, "[");
                mbtsc_cb_putn(cb, name, nl);
                mbtsc_cb_puts(cb, "[\"");
                mbtsc_cb_putn(cb, s + name_s, name_e - name_s);
                mbtsc_cb_puts(cb, "\"] = ");
                mbtsc_cb_putn(cb, name, nl);
                mbtsc_cb_puts(cb, "[\"");
                mbtsc_cb_putn(cb, s + prev_name_s, prev_name_e - prev_name_s);
                mbtsc_cb_puts(cb, "\"] + 1] = \"");
                mbtsc_cb_putn(cb, s + name_s, name_e - name_s);
                mbtsc_cb_puts(cb, "\"");
            } else {
                prev = prev + 1;
                mbtsc_cb_putn(cb, name, nl);
                mbtsc_cb_puts(cb, "[");
                mbtsc_cb_putn(cb, name, nl);
                mbtsc_cb_puts(cb, "[\"");
                mbtsc_cb_putn(cb, s + name_s, name_e - name_s);
                mbtsc_cb_puts(cb, "\"] = ");
                {
                    char num[32];
                    int n = snprintf(num, sizeof(num), "%.15g", prev);
                    mbtsc_cb_putn(cb, num, (size_t)n);
                }
                mbtsc_cb_puts(cb, "] = \"");
                mbtsc_cb_putn(cb, s + name_s, name_e - name_s);
                mbtsc_cb_puts(cb, "\"");
                prev_numeric_expr = 0;
            }
            prev_name_s = name_s; prev_name_e = name_e;
        }
    }
    return 0;
}

/* Lower an `enum`/`const enum` statement starting at `a`.  On success sets
   *pi past the statement.  Returns 1 on success, 0 on refusal. */
static int mbtsc_lower_enum(mbtsc_Ctx *c, size_t a, size_t *pi)
{
    const char *s = c->src;
    size_t len = c->len, i, name_s, name_e, body, close, stmt_end;
    int ok = 0;
    char *nm = NULL;
    size_t nm_len = 0;
    mbtsc_Cb cb;
    int nlines = 0;

    i = mbtsc_skip_ws(s, len, a + 4);   /* past "enum" */
    if (i >= len || !mbtsc_is_ident_start((unsigned char)s[i]))
        return 0;
    name_s = i;
    i = mbtsc_scan_ident_end(s, len, i);
    name_e = i;
    i = mbtsc_skip_ws(s, len, i);
    if (i >= len || s[i] != '{')
        return 0;
    body = i;
    close = mbtsc_match_brace(s, len, body, &ok);
    if (!ok)
        return 0;

    /* count newlines in the statement span for line preservation */
    {
        size_t k = a;
        for (; k <= close; k++)
            if (k < len && s[k] == '\n') nlines++;
    }

    nm_len = name_e - name_s;
    nm = (char *)malloc(nm_len + 1);
    if (!nm)
        return 0;
    memcpy(nm, s + name_s, nm_len);
    nm[nm_len] = '\0';

    memset(&cb, 0, sizeof(cb));
    mbtsc_cb_puts(&cb, "var ");
    mbtsc_cb_putn(&cb, nm, nm_len);
    mbtsc_cb_puts(&cb, "; (function (");
    mbtsc_cb_putn(&cb, nm, nm_len);
    mbtsc_cb_puts(&cb, ") { ");
    if (mbtsc_enum_body(c, s, len, body + 1, close - 1, nm, &cb) != 0) {
        free(nm); free(cb.p); free(c->splices);
        c->splices = NULL; c->nsplices = 0; c->splice_cap = 0;
        return 0;
    }
    mbtsc_cb_puts(&cb, "; })(");
    mbtsc_cb_putn(&cb, nm, nm_len);
    mbtsc_cb_puts(&cb, " || (");
    mbtsc_cb_putn(&cb, nm, nm_len);
    mbtsc_cb_puts(&cb, " = {}));");

    /* statement end: past the closing '}', then optional ';' and ws */
    stmt_end = close + 1;
    while (stmt_end < len && mbtsc_is_ws((unsigned char)s[stmt_end]) &&
           s[stmt_end] != '\n')
        stmt_end++;
    if (stmt_end < len && s[stmt_end] == ';')
        stmt_end++;

    /* pad to the original newline count (line numbers stay valid) */
    {
        int cnew = 0;
        size_t k;
        for (k = 0; k < cb.len; k++)
            if (cb.p[k] == '\n') cnew++;
        while (cnew < nlines) {
            mbtsc_cb_putc(&cb, '\n');
            cnew++;
        }
    }

    if (mbtsc_splice(c, a, stmt_end, cb.p, cb.len) != 0) {
        free(nm); free(cb.p);
        return 0;
    }
    /* erase the source span in place (preserve newlines) */
    mbtsc_erase(c, a, stmt_end);

    free(nm);
    free(cb.p);
    *pi = stmt_end;
    c->prev_sig = ';';
    c->prev_expr = 0;
    c->at_stmt = 1;
    return 1;
}

/* Lower constructor parameter properties: inject `this.X = X;` at the top of
   the constructor body.  `after_paren` = offset just past the ')'.
   Returns 1 on success, 0 if it had to refuse. */
static int mbtsc_lower_ctor_cprops(mbtsc_Ctx *c, const char *s, size_t len,
                                   size_t after_paren)
{
    size_t j = mbtsc_skip_ws(s, len, after_paren);
    size_t brace, need = 0, pos = 0;
    int    k;
    char  *code;

    if (c->ncprop <= 0)
        return 1;
    /* optional return type annotation between ')' and the body */
    if (j < len && s[j] == ':') {
        size_t tend = mbtsc_scan_type(s, len, j + 1, 1);
        if (tend)
            j = tend;
    }
    j = mbtsc_skip_ws(s, len, j);
    if (j >= len || s[j] != '{') {
        mbtsc_refuse(c, "constructor parameter properties need a transpiler, use tsc",
                     after_paren);
        c->ncprop = 0;
        return 0;
    }
    brace = j;
    for (k = 0; k < c->ncprop; k++)
        need += 11 + (c->cprop_e[k] - c->cprop_s[k]) * 2;
    code = (char *)malloc(need + 1);
    if (!code) { c->ncprop = 0; return 0; }
    code[pos++] = ' ';
    for (k = 0; k < c->ncprop; k++) {
        size_t nl = c->cprop_e[k] - c->cprop_s[k];
        memcpy(code + pos, "this.", 5);      pos += 5;
        memcpy(code + pos, s + c->cprop_s[k], nl); pos += nl;
        memcpy(code + pos, " = ", 3);        pos += 3;
        memcpy(code + pos, s + c->cprop_s[k], nl); pos += nl;
        memcpy(code + pos, "; ", 2);         pos += 2;
    }
    code[pos] = '\0';
    {
        size_t insert_at = brace + 1;
        if (c->class_extends) {
            int ok = 0;
            size_t body_end = mbtsc_match_brace(s, len, brace, &ok);
            size_t p = brace + 1;
            int depth = 0;
            if (ok) {
                while (p < body_end) {
                    unsigned char ch = (unsigned char)s[p];
                    if (ch == '"' || ch == '\'') {
                        p = mbtsc_skip_quoted(s, len, p, ch);
                        continue;
                    }
                    if (ch == '`') {
                        p = mbtsc_skip_template(s, len, p);
                        continue;
                    }
                    if (ch == '/' && p + 1 < len &&
                        (s[p + 1] == '/' || s[p + 1] == '*')) {
                        p = mbtsc_skip_comment(s, len, p);
                        continue;
                    }
                    if (ch == '{') {
                        depth++;
                        p++;
                        continue;
                    }
                    if (ch == '}') {
                        if (depth > 0)
                            depth--;
                        p++;
                        continue;
                    }
                    if (depth == 0 && mbtsc_word_at(s, len, p, "super")) {
                        size_t q = mbtsc_skip_ws(s, len, p + 5);
                        if (q < len && s[q] == '(') {
                            int pok = 0;
                            size_t pe = mbtsc_match_paren(s, len, q, &pok);
                            if (pok) {
                                size_t w = mbtsc_skip_ws(s, len, pe);
                                insert_at = (w < len && s[w] == ';') ? w + 1 : pe;
                                break;
                            }
                        }
                    }
                    p++;
                }
            }
        }
        mbtsc_splice(c, insert_at, insert_at, code, pos);
    }
    free(code);
    c->ncprop = 0;
    return 1;
}

/* Validate that a namespace statement is plain (bare name + brace body with
   member statements), then set up `pending_ns` so the main loop erases the
   `namespace NAME` keyword and strips types inside the body.  Returns 1. */
/* Lower `namespace NAME {` into a TS-style IIFE header:
       namespace NAME {   ->   var NAME; (function (NAME) {
   The matching '}' is replaced later (when the body frame is popped) with
   `})(NAME || (NAME = {}));`.  Returns 1 on success, 0 on refusal. */
static int mbtsc_lower_namespace(mbtsc_Ctx *c, size_t a, size_t *pi)
{
    const char *s = c->src;
    size_t len = c->len;
    size_t p = mbtsc_skip_ws(s, len, a + 9);   /* past "namespace" */
    size_t seg_s[8], seg_e[8];
    int nseg = 0, k;
    size_t brace, path_s, path_e;

    if (p >= len || !mbtsc_is_ident_start((unsigned char)s[p]))
        return 0;
    path_s = p;
    seg_s[0] = p;
    seg_e[0] = mbtsc_scan_ident_end(s, len, p);
    nseg = 1;
    p = mbtsc_skip_ws(s, len, seg_e[0]);
    while (p < len && s[p] == '.' && nseg < 8) {
        size_t q = mbtsc_skip_ws(s, len, p + 1);
        if (q >= len || !mbtsc_is_ident_start((unsigned char)s[q]))
            break;
        seg_s[nseg] = q;
        seg_e[nseg] = mbtsc_scan_ident_end(s, len, q);
        nseg++;
        p = mbtsc_skip_ws(s, len, seg_e[nseg - 1]);
    }
    path_e = seg_e[nseg - 1];
    if (p >= len || s[p] != '{')
        return 0;
    brace = p;

    if (nseg == 1) {
        size_t nm = seg_e[0] - seg_s[0];
        size_t hl = 4 + nm + (sizeof("; (function (") - 1) + nm + (sizeof(") {") - 1);
        char  *h = (char *)malloc(hl + 1);
        size_t p2 = 0;
        if (!h)
            return 0;
        memcpy(h + p2, "var ", sizeof("var ") - 1);            p2 += sizeof("var ") - 1;
        memcpy(h + p2, s + seg_s[0], nm);                      p2 += nm;
        memcpy(h + p2, "; (function (", sizeof("; (function (") - 1); p2 += sizeof("; (function (") - 1;
        memcpy(h + p2, s + seg_s[0], nm);                      p2 += nm;
        memcpy(h + p2, ") {", sizeof(") {") - 1);              p2 += sizeof(") {") - 1;
        h[p2] = '\0';
        if (mbtsc_splice(c, a, brace + 1, h, p2) != 0) {
            free(h);
            return 0;
        }
        free(h);
        c->ns_name_s = seg_s[0];
        c->ns_name_e = seg_e[0];
        c->pending_ns = 1;
        c->pending_ns_flat = 0;
        *pi = brace;
        return 1;
    }

    /* Dotted namespace `A.B.C`: flatten to
       `var A = A || {}; A.B = A.B || {}; A.B.C = A.B.C || {};
        (function (C) { ... })(A.B.C);`
       The body's exports become `C.X = X` (innermost name), and the closing
       '}' handler emits the `})(A.B.C);` tail for ns_flat frames. */
    {
        mbtsc_Cb cb;
        memset(&cb, 0, sizeof(cb));
        for (k = 0; k < nseg; k++) {
            if (k == 0)
                mbtsc_cb_puts(&cb, "var ");
            mbtsc_cb_putn(&cb, s + path_s, seg_e[k] - path_s);
            mbtsc_cb_puts(&cb, " = ");
            mbtsc_cb_putn(&cb, s + path_s, seg_e[k] - path_s);
            mbtsc_cb_puts(&cb, " || {}; ");
        }
        mbtsc_cb_puts(&cb, "(function (");
        mbtsc_cb_putn(&cb, s + seg_s[nseg - 1], seg_e[nseg - 1] - seg_s[nseg - 1]);
        mbtsc_cb_puts(&cb, ") {");
        if (!cb.p)
            return 0;
        if (mbtsc_splice(c, a, brace + 1, cb.p, cb.len) != 0) {
            free(cb.p);
            return 0;
        }
        free(cb.p);
        c->ns_name_s = seg_s[nseg - 1];
        c->ns_name_e = seg_e[nseg - 1];
        c->pending_ns = 1;
        c->pending_ns_flat = 1;
        c->pending_ns_full_s = path_s;
        c->pending_ns_full_e = path_e;
        *pi = brace;
        return 1;
    }
}

MBTSStatus mbts_strip(const char *src, size_t len, int is_tsx,
                      const char **diag_msg, int *diag_line, int *diag_col,
                      char **out, size_t *out_len)
{
    mbtsc_Ctx c;
    char *buf;
    int ok;

    (void)is_tsx;
    if (out) *out = NULL;
    if (out_len) *out_len = 0;

    buf = (char *)malloc(len ? len + 1 : 1);
    if (!buf) {
        if (diag_msg) *diag_msg = "out of memory";
        if (diag_line) *diag_line = 0;
        if (diag_col) *diag_col = 0;
        return MBTS_OOM;
    }
    if (len)
        memcpy(buf, src, len);
    buf[len] = '\0';

    memset(&c, 0, sizeof(c));
    c.src = src;
    c.len = len;
    c.out = buf;
    c.n = 1;
    c.is_module = mbtsc_detect_module(src, len);

    ok = mbtsc_scan(&c);
    if (!ok) {
        int sp;
        for (sp = 0; sp < c.nsplices; sp++) free(c.splices[sp].code);
        free(c.splices);
        free(buf);
        if (diag_msg) *diag_msg = c.msg ? c.msg : "unsupported TypeScript";
        if (diag_line) *diag_line = 0;
        if (diag_col) *diag_col = 0;
        if (c.at < len || c.at) mbtsc_pos(src, len, c.at, diag_line, diag_col);
        return MBTS_DIAG;
    }

    if (c.nsplices > 0) {
        /* rebuild output, splicing in lowered constructs (enum/...) */
        size_t extra = 0, k;
        size_t out_n;
        int sp;
        char *nb, *dst;
        /* splices may have been recorded out of source order (a namespace
           export is computed eagerly, before the scanner reaches the member
           body) -> sort so the walk below is strictly left-to-right */
        if (c.nsplices > 1)
            qsort(c.splices, (size_t)c.nsplices, sizeof(*c.splices),
                  mbtsc_splice_cmp);
        for (sp = 0; sp < c.nsplices; sp++)
            extra += c.splices[sp].code_len;
        nb = (char *)malloc(len + extra + 1);
        if (!nb) {
            for (sp = 0; sp < c.nsplices; sp++) free(c.splices[sp].code);
            free(c.splices);
            free(buf);
            if (diag_msg) *diag_msg = "out of memory";
            if (diag_line) *diag_line = 0;
            if (diag_col) *diag_col = 0;
            return MBTS_OOM;
        }
        dst = nb;
        k = 0;
        for (sp = 0; sp < c.nsplices; sp++) {
            size_t st = c.splices[sp].start, en = c.splices[sp].end;
            if (en <= k)
                continue;             /* inside a prior span: already emitted */
            if (k < st) { memcpy(dst, buf + k, st - k); dst += st - k; }
            memcpy(dst, c.splices[sp].code, c.splices[sp].code_len);
            dst += c.splices[sp].code_len;
            k = en;
        }
        if (k < len) { memcpy(dst, buf + k, len - k); dst += len - k; }
        *dst = '\0';
        out_n = (size_t)(dst - nb);
        for (sp = 0; sp < c.nsplices; sp++) free(c.splices[sp].code);
        free(c.splices);
        c.splices = NULL; c.nsplices = 0; c.splice_cap = 0;
        free(buf);
        buf = nb;
        if (out) *out = buf;
        if (out_len) *out_len = out_n;
        return MBTS_OK;
    }

    if (out) *out = buf;
    if (out_len) *out_len = len;
    return MBTS_OK;
}
