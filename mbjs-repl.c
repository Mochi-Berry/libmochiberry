/*
 * mbjs-repl.c — Native C REPL for MochiBerry
 *
 * Replaces the JS-bytecode REPL (gen/repl.c, from repl.js) with a direct
 * C implementation. Implements the formal state machine from
 * E:/bcf/docs/repl-design.md (rev 2, per Nonamey's live feedback):
 *
 *   mbjs >  --/begin or incomplete (--autoline)-->  mbjs |
 *           <--/break or Ctrl+C--------------------+
 *   mbjs |  --/run (ok)-------->  mbjs >   (buffer always cleared)
 *           --/run (error)------>  mbjs >   (error shown, buffer cleared)
 *           --/clear------------>  mbjs |   (buffer empty, mode active)
 *           --/break------------>  mbjs >   (buffer discarded)
 *
 * IMPORTANT (rev 2): /run is a ONE-SHOT paste target. After it runs — on
 * SUCCESS or on ERROR — the buffer is cleared and the prompt returns to
 * "mbjs >". The global scope is NOT reset: variables/functions defined by
 * a pasted block remain available to later blocks (kontinual). Use .reset
 * to get a completely clean scope (e.g. before re-pasting a file that
 * starts with "const results = ...").
 *
 * Command split per spec:
 *   "/"  — multi-line buffer control, only active in multi-line mode.
 *   "."  — meta / engine control, valid at any prompt.
 *
 * Session vars (spec §4): `_` (last result), `_error` (last error).
 *
 * 0.0.4_alpha: --typestricty=0..3 / .typestricty <n> adds hard strictness
 * levels (default/sandbox/hardened/lockwall), enforced at compile time in
 * repl_eval before any side effects; banner reports mode + strict level;
 * UTF-8 console output (em-dash etc. no longer mojibake).
 *
 * Copyright (c) 2026 Nonamey / MochiBerry project. MIT.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdarg.h>
#include <inttypes.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

#include "mbjs.h"
#include "mbjs-libc.h"
#include "mbts.h"

/* context factory provided by mbjs-cli.c (used by .reset) */
MBJSContext *MBJS_NewCustomContext(MBJSRuntime *rt);

/* ── repl options ─────────────────────────────────────────────────────── */
static const char *strict_name(int lvl);
static void repl_track_names(const char *src);
static bool repl_dump_file(MBJSContext *ctx, const char *path);
static bool repl_restore_file(MBJSContext *ctx, const char *path);
typedef struct {
    bool autoline;      /* --autoline: no /begin needed, auto-detect incomplete */
    bool autoclean;     /* --autoclean: rebuild fresh context after each /run   */
    bool hex_mode;      /* .x / .dec      */
    bool strict;        /* .strict        */
    bool show_time;     /* .time          */
    bool show_hidden;   /* .hidden        */
    bool show_colors;   /* .color         */
    int  depth;         /* .depth         */
    int  theme;         /* 0=dark 1=light */
    int  typestricty;   /* --typestricty / .typestricty: 0 default, 1 sandbox,
                           2 hardened (compile-time checks), 3 lockwall */
} ReplOpt;

/* ANSI colors (theme-aware). Kept minimal and honest. */
#define COL_NONE   "\x1b[0m"
#define COL_RED    "\x1b[31m"
#define COL_GREEN  "\x1b[32m"
#define COL_YELLOW "\x1b[33m"
#define COL_BLUE   "\x1b[34m"
#define COL_CYAN   "\x1b[36m"
#define COL_BOLD   "\x1b[1m"

/* ── dynamic string buffer ────────────────────────────────────────────── */
typedef struct {
    char  *ptr;
    size_t len;
    size_t cap;
} DBuf;

static void dbuf_init(DBuf *b) { b->ptr = NULL; b->len = 0; b->cap = 0; }
static void dbuf_free(DBuf *b) { free(b->ptr); b->ptr = NULL; b->len = b->cap = 0; }
static void dbuf_clear(DBuf *b) { if (b->ptr) b->ptr[0] = '\0'; b->len = 0; }

static int dbuf_append(DBuf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 256;
        while (b->len + n + 1 > ncap) ncap *= 2;
        char *np = (char *)realloc(b->ptr, ncap);
        if (!np) return -1;
        b->ptr = np;
        b->cap = ncap;
    }
    memcpy(b->ptr + b->len, s, n);
    b->len += n;
    b->ptr[b->len] = '\0';
    return 0;
}
static int dbuf_append_str(DBuf *b, const char *s) { return dbuf_append(b, s, strlen(s)); }
static int dbuf_append_char(DBuf *b, char c) { return dbuf_append(b, &c, 1); }

/* ── signal / interrupt ───────────────────────────────────────────────── */
static volatile sig_atomic_t g_interrupt = 0;
static void repl_sigint(int sig) { (void)sig; g_interrupt = 1; }

/* true when stdin is an interactive terminal (for Ctrl+D == /run rule) */
static int is_a_tty(void)
{
#ifdef _WIN32
    return _isatty(0) != 0;
#else
    return isatty(0) != 0;
#endif
}

/* ── incomplete-input scanner (autoline) ──────────────────────────────── */
/* Returns 1 if the source is syntactically incomplete and more lines are
   needed. Handles strings, template literals, line/block comments, and
   bracket depth. Regex literals are approximated (rarely the first thing
   in a paste); the engine's own parse error covers the residual cases. */
static bool scan_incomplete(const char *s)
{
    int depth = 0;
    int in_line_comment = 0, in_block_comment = 0;
    int in_str = 0;            /* ' or " */
    int in_tmpl = 0;
    size_t len = strlen(s);
    for (size_t i = 0; i < len; i++) {
        char c = s[i], n = (i + 1 < len) ? s[i + 1] : 0;
        if (in_line_comment) {
            if (c == '\n') in_line_comment = 0;
            continue;
        }
        if (in_block_comment) {
            if (c == '*' && n == '/') { in_block_comment = 0; i++; }
            continue;
        }
        if (in_str) {
            if (c == '\\') { i++; continue; }
            if (c == in_str) in_str = 0;
            continue;
        }
        if (in_tmpl) {
            if (c == '\\') { i++; continue; }
            if (c == '`') in_tmpl = 0;
            continue;
        }
        if (c == '/' && n == '/') { in_line_comment = 1; i++; continue; }
        if (c == '/' && n == '*') { in_block_comment = 1; i++; continue; }
        if (c == '\'') { in_str = '\''; continue; }
        if (c == '"')  { in_str = '"';  continue; }
        if (c == '`')  { in_tmpl = 1;   continue; }
        if (c == '{' || c == '(' || c == '[') depth++;
        else if (c == '}' || c == ')' || c == ']') { if (depth > 0) depth--; }
    }
    if (in_str || in_tmpl || in_block_comment || depth > 0)
        return true;
    /* trailing backslash continuation */
    size_t end = len;
    while (end > 0 && (s[end - 1] == ' ' || s[end - 1] == '\t')) end--;
    if (end > 0 && s[end - 1] == '\\') return true;
    return false;
}

/* ── error message extraction ─────────────────────────────────────────── */
static void get_exc_msg(MBJSContext *ctx, MBJSValue exc, char *out, size_t outsz)
{
    out[0] = '\0';
    MBJSValue msg = MBJS_GetPropertyStr(ctx, exc, "message");
    if (MBJS_IsString(msg)) {
        const char *cs = MBJS_ToCString(ctx, msg);
        if (cs) {
            snprintf(out, outsz, "%s", cs);
            MBJS_FreeCString(ctx, cs);
        }
    }
    MBJS_FreeValue(ctx, msg);
}

/* Is this parse error an "incomplete input" (need more lines)? */
static bool msg_is_incomplete(const char *msg)
{
    return strstr(msg, "unexpected end of input") != NULL ||
           strstr(msg, "unterminated") != NULL ||
           strstr(msg, "unexpected token '}'") != NULL ||
           strstr(msg, "expected '}'") != NULL ||
           strstr(msg, "expected ')'") != NULL ||
           strstr(msg, "expected ']'") != NULL ||
           strstr(msg, "expected ','") != NULL;
}

/* ── value inspection (REPL output) ───────────────────────────────────── */
static void repl_print_string_lit(MBJSContext *ctx, MBJSValue v, int colors)
{
    const char *cs = MBJS_ToCString(ctx, v);
    if (!cs) { fputs("(string conversion failed)", stdout); return; }
    if (colors) fputs(COL_GREEN, stdout);
    putchar('\'');
    for (const char *p = cs; *p; p++) {
        unsigned char c = (unsigned char)*p;
        switch (c) {
            case '\\': fputs("\\\\", stdout); break;
            case '\'': fputs("\\'", stdout);  break;
            case '\n': fputs("\\n", stdout);  break;
            case '\t': fputs("\\t", stdout);  break;
            case '\r': fputs("\\r", stdout);  break;
            default:
                if (c < 0x20) printf("\\x%02x", c);
                else putchar(c);
        }
    }
    putchar('\'');
    if (colors) fputs(COL_NONE, stdout);
    MBJS_FreeCString(ctx, cs);
}

static void repl_print_number(MBJSContext *ctx, MBJSValue v, const ReplOpt *o)
{
    if (o->hex_mode) {
        int32_t i32;
        if (MBJS_ToInt32(ctx, &i32, v) == 0) {
            printf("0x%x", (unsigned)i32);
            return;
        }
    }
    const char *cs = MBJS_ToCString(ctx, v);
    if (cs) { fputs(cs, stdout); MBJS_FreeCString(ctx, cs); }
    else fputs("NaN", stdout);
}

static void repl_print_value(MBJSContext *ctx, MBJSValue v, const ReplOpt *o, int depth);

static void repl_print_object(MBJSContext *ctx, MBJSValue v, const ReplOpt *o, int depth)
{
    bool is_arr = MBJS_IsArray(v);
    if (depth >= o->depth) { fputs(is_arr ? "[ ... ]" : "{ ... }", stdout); return; }

    if (is_arr) {
        int64_t len = 0;
        MBJS_GetLength(ctx, v, &len);
        if (len == 0) { fputs("[]", stdout); return; }
        putchar('[');
        for (int64_t i = 0; i < len; i++) {
            if (i > 0) fputs(", ", stdout);
            MBJSValue e = MBJS_GetPropertyUint32(ctx, v, (uint32_t)i);
            if (MBJS_IsException(e)) { fputs("<exception>", stdout); MBJS_FreeValue(ctx, e); break; }
            repl_print_value(ctx, e, o, depth + 1);
            MBJS_FreeValue(ctx, e);
        }
        putchar(']');
        return;
    }

    if (MBJS_IsFunction(ctx, v)) {
        MBJSValue name = MBJS_GetPropertyStr(ctx, v, "name");
        const char *cs = MBJS_IsString(name) ? MBJS_ToCString(ctx, name) : NULL;
        if (cs && cs[0]) printf("[Function: %s]", cs);
        else fputs("[Function (anonymous)]", stdout);
        if (cs) MBJS_FreeCString(ctx, cs);
        MBJS_FreeValue(ctx, name);
        return;
    }

    /* plain object: enumerate own enumerable properties */
    MBJSPropertyEnum *tab = NULL;
    uint32_t n = 0;
    int flags = MBJS_GPN_ENUM_ONLY;
    if (o->show_hidden) flags = 0;
    if (MBJS_GetOwnPropertyNames(ctx, &tab, &n, v, flags) < 0) {
        fputs("{}", stdout);
        return;
    }
    if (n == 0) { fputs("{}", stdout); MBJS_FreePropertyEnum(ctx, tab, n); return; }
    putchar('{');
    for (uint32_t i = 0; i < n; i++) {
        if (i > 0) fputs(", ", stdout);
        MBJSValue key = MBJS_AtomToString(ctx, tab[i].atom);
        const char *kcs = MBJS_ToCString(ctx, key);
        if (o->show_colors) fputs(COL_CYAN, stdout);
        printf("%s: ", kcs ? kcs : "?");
        if (o->show_colors) fputs(COL_NONE, stdout);
        if (kcs) MBJS_FreeCString(ctx, kcs);
        MBJS_FreeValue(ctx, key);
        MBJSValue pv = MBJS_GetProperty(ctx, v, tab[i].atom);
        if (MBJS_IsException(pv)) { fputs("<exception>", stdout); MBJS_FreeValue(ctx, pv); continue; }
        repl_print_value(ctx, pv, o, depth + 1);
        MBJS_FreeValue(ctx, pv);
    }
    putchar('}');
    MBJS_FreePropertyEnum(ctx, tab, n);
}

static void repl_print_value(MBJSContext *ctx, MBJSValue v, const ReplOpt *o, int depth)
{
    if (MBJS_IsUndefined(v)) { fputs("undefined", stdout); return; }
    if (MBJS_IsNull(v))      { fputs("null", stdout);      return; }
    if (MBJS_IsBool(v))      { fputs(MBJS_ToBool(ctx, v) ? "true" : "false", stdout); return; }
    if (MBJS_IsNumber(v))    { repl_print_number(ctx, v, o); return; }
    if (MBJS_IsString(v))    { repl_print_string_lit(ctx, v, o->show_colors); return; }
    /* Errors have no enumerable properties: the object printer would show
       "{}". Print the stack + cause chain instead, like console.log. */
    if (MBJS_IsError(v)) {
        char *es = mbjs_error_to_cstring(ctx, v);
        if (es) { fputs(es, stdout); mbjs_free(ctx, es); return; }
    }
    if (MBJS_IsObject(v))    { repl_print_object(ctx, v, o, depth); return; }
    /* fallback */
    const char *cs = MBJS_ToCString(ctx, v);
    if (cs) { fputs(cs, stdout); MBJS_FreeCString(ctx, cs); }
}

/* ── directives ───────────────────────────────────────────────────────── */
static void print_help(const ReplOpt *o)
{
    const char *sel = "(on)", *sel2 = "(off)";
    printf(
        "MochiBerry REPL — Type .help for this list\n"
        "\n"
        "Info:     .help .version .quit .exit .reset\n"
        "I/O:      .load <file>\n"
        "Session:  .dump <file.json>  save session vars\n"
        "          .restore <file.json>  load session vars\n"
        "Buffer:   /begin /run /clear /break   (.break == /break)\n"
        "          /run is one-shot: buffer always clears. .autoclean toggles\n"
        "          fresh-context-after-run. .reset clears scope (stays in |).\n"
        "Inspect:  .depth <n> %s .hidden %s .x %s .dec %s\n"
        "          .time %s .strict %s .color %s .dark .light\n"
        "Strict:   .typestricty <0..3>  level: %s\n"
        "          (0 default | 1 sandbox | 2 hardened | 3 lockwall)\n"
        "Engine:   --autoline flag (no /begin needed), --typestricty=N\n"
        "          --superset=typescript (mode: TypeScript)\n",
        o->show_hidden ? "(on)" : "(off)", o->show_hidden ? "(off)" : "(on)",
        o->hex_mode ? "(on)" : "(off)",     o->hex_mode ? "(off)" : "(on)",
        o->show_time ? "(on)" : "(off)",    o->strict ? "(on)" : "(off)",
        o->show_colors ? "(on)" : "(off)",  strict_name(o->typestricty));
    (void)sel; (void)sel2;
}

static void print_version(void)
{
    const char *v  = MBJS_GetVersion();
    const char *bv = MBJS_GetBaseVersion();
    const char *bd = MBJS_GetBaseDate();
    printf("MochiBerry %s (base: %s, taken %s)\n", v, bv, bd);
}

/* ── session globals: _ and _error ────────────────────────────────────── */
static void repl_set_underscore(MBJSContext *ctx, MBJSValue val)
{
    MBJSValue g = MBJS_GetGlobalObject(ctx);
    MBJS_SetPropertyStr(ctx, g, "_", MBJS_DupValue(ctx, val));
    MBJS_SetPropertyStr(ctx, g, "_error", MBJS_NULL);
    MBJS_FreeValue(ctx, g);
}
static void repl_set_error(MBJSContext *ctx, MBJSValue exc)
{
    MBJSValue g = MBJS_GetGlobalObject(ctx);
    MBJS_SetPropertyStr(ctx, g, "_error", exc); /* SetPropertyStr consumes */
    MBJS_FreeValue(ctx, g);
}

/* ── strictness levels (--typestricty=0..3 / .typestricty <n>) ────────── */
static const char *strict_name(int lvl)
{
    switch (lvl) {
    case 1: return "sandbox";
    case 2: return "hardened";
    case 3: return "lockwall";
    default: return "default";
    }
}

#define STRICT_RULE_N(a) (sizeof(a) / sizeof((a)[0]))

/* One rule in the strictness gate: the source token that is refused (matched
   at identifier boundaries, see strict_token_match) plus the text the user is
   shown. Keeping the message next to the token is what makes a block message
   impossible to half-write: there is no way to add a token without giving it
   real text. */
typedef struct StrictRule {
    const char *tok;     /* banned token, matched at identifier boundaries    */
    const char *id;      /* stable, greppable rule id: MB-<area>-<what>       */
    const char *reason;  /* one line: what is refused                        */
    const char *why;     /* one line: why it matters (NULL: line omitted)     */
    const char *hint;    /* one line: what to do instead (NULL: omitted)      */
} StrictRule;

/* JS identifiers may contain '$' and '_' as well as [A-Za-z0-9]. */
static int strict_ident_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '$';
}

/* Whole-token match: `tok` counts only at an identifier boundary, so "fs"
   hits `fs.readFile` but not `offset` / `myfs`, and "os" hits `os.platform`
   but not `close` / `cost`. A side that is not itself an identifier char (the
   '(' of "import(", the ' ' of "new Function(") already provides the
   boundary, so only identifier-edged sides are checked. Comments and strings
   are still scanned exactly as before: this changes the boundary rule only. */
static int strict_token_match(const char *src, const char *tok)
{
    size_t len = strlen(tok);
    const char *p = src;

    if (!len)
        return 0;
    while ((p = strstr(p, tok)) != NULL) {
        int before_ok = !strict_ident_char(tok[0]) || p == src ||
                        !strict_ident_char(p[-1]);
        int after_ok = !strict_ident_char(tok[len - 1]) ||
                       !strict_ident_char(p[len]);
        if (before_ok && after_ok)
            return 1;
        p++;
    }
    return 0;
}

/* Longest matching token wins (so `child_process` reports its own rule instead
   of the shorter `process`, and `mochifs` instead of `fs`); ties fall back to
   table order. */
static const StrictRule *strict_first_match(const char *src,
                                            const StrictRule *rules, size_t n)
{
    const StrictRule *best = NULL;
    size_t best_len = 0;

    for (size_t i = 0; i < n; i++) {
        size_t len = strlen(rules[i].tok);
        if (len <= best_len)
            continue;
        if (strict_token_match(src, rules[i].tok)) {
            best = &rules[i];
            best_len = len;
        }
    }
    return best;
}

/* The ONLY formatter for a strictness verdict - blocks and warnings alike, so
 * a message cannot drift out of shape again:
 *
 *   <level>: di blokir [<rule-id>] <reason> di level <n>      (is_block = 1)
 *   <level>: peringatan [<rule-id>] <reason>                  (is_block = 0)
 *     kenapa : <why>
 *     ganti  : <hint>
 *
 * The "kenapa"/"ganti" lines appear only when the rule supplies them, so a
 * rule without a real suggestion prints the reason line alone instead of an
 * invented hint. No trailing newline: the caller prints the message. */
static const char *format_block(int level, const char *rule_id,
                                const char *reason, const char *why,
                                const char *hint, int is_block,
                                char *buf, size_t bufsz)
{
    int n;
    if (!buf || !bufsz)
        return "strict: di blokir";
    if (is_block)
        n = snprintf(buf, bufsz, "%s: di blokir [%s] %s di level %d",
                     strict_name(level),
                     rule_id ? rule_id : "MB-UNKNOWN",
                     reason ? reason : "aturan ini menolak kode tersebut", level);
    else
        n = snprintf(buf, bufsz, "%s: peringatan [%s] %s",
                     strict_name(level),
                     rule_id ? rule_id : "MB-UNKNOWN",
                     reason ? reason : "aturan ini akan diblokir nanti");
    if (n < 0 || n >= (int)bufsz)
        return buf;
    if (why)
        n += snprintf(buf + n, bufsz - (size_t)n, "\n  kenapa : %s", why);
    if (hint && n >= 0 && n < (int)bufsz)
        snprintf(buf + n, bufsz - (size_t)n, "\n  ganti  : %s", hint);
    return buf;
}

/* Compile-time checks, run BEFORE the engine evaluates anything (no side
   effects on failure). Returns a hard-error message (formatted into blkbuf),
   or NULL when the code is accepted. Warnings go into warnbuf when non-NULL.
   The token lists and their order are unchanged: this is a message fix only. */
static const char *repl_strict_check(const char *src, int level,
                                     char *warnbuf, size_t warnsz,
                                     char *blkbuf, size_t blksz)
{
    /* host-escape tokens: rejected at level >= 1 (sandbox) */
    static const StrictRule sandbox_rules[] = {
        { "globalThis", "MB-SBX-GLOBALTHIS", "globalThis tidak diizinkan",
          "globalThis membuka objek global host, jadi sandbox bisa diakali",
          "pakai variabel lokal; kalau memang perlu globalThis, turunkan ke .typestricty 0" },
        { "process", "MB-SBX-PROCESS", "process tidak diizinkan",
          "process membocorkan env, PID, dan platform host ke dalam sandbox",
          "minta nilainya di-inject dari host, jangan baca process di sandbox" },
        { "require(", "MB-SBX-REQUIRE", "require() tidak diizinkan",
          "require() memuat modul host (fs, net, os) ke dalam sandbox saat runtime",
          "pakai nilai yang sudah disiapkan host, atau turunkan ke .typestricty 0" },
        { "import(", "MB-DYN-IMPORT", "dynamic import() tidak diizinkan",
          "import() memuat kode luar saat runtime, melanggar isolasi sandbox",
          "pakai impor statis di mode modul (mbjs -m app.mjs): import x from 'modul', atau turunkan ke .typestricty 0" },
        { "fs", "MB-SBX-FS", "modul fs tidak diizinkan",
          "fs memberi akses berkas host: baca, tulis, dan hapus",
          "berkas harus disiapkan host sebelum sandbox dijalankan" },
        { "mochifs", "MB-SBX-FS", "modul mochifs tidak diizinkan",
          "mochifs adalah binding berkas native yang menembus ke host",
          "berkas harus disiapkan host sebelum sandbox dijalankan" },
        { "os", "MB-SBX-OS", "modul os tidak diizinkan",
          "os membocorkan jumlah CPU, memori, dan lingkungan host",
          "minta nilainya di-inject dari host" },
        { "worker_threads", "MB-SBX-WORKER", "worker_threads tidak diizinkan",
          "worker menjalankan kode di thread host sehingga isolasi sandbox bocor",
          "pakai satu thread di dalam sandbox" },
        { "child_process", "MB-SBX-PROCESS", "child_process tidak diizinkan",
          "child_process menjalankan program host di luar sandbox",
          NULL },
        { "execSync", "MB-SBX-EXECSYNC", "execSync() tidak diizinkan",
          "execSync menjalankan perintah shell host secara sinkron",
          NULL },
        { "WebAssembly", "MB-SBX-WASM", "WebAssembly tidak diizinkan",
          "WASM menjalankan bytecode biner di luar pemeriksaan gate ini",
          "pakai JavaScript biasa, atau turunkan ke .typestricty 0" },
    };
    /* deprecated/sloppy patterns: warning at 2, hard error at 3 (lockwall) */
    static const StrictRule lockwall_rules[] = {
        { "eval(", "MB-LW-EVAL", "eval() tidak diizinkan",
          "eval() menjalankan string sebagai kode dan melewati pemeriksaan gate ini",
          "tulis kodenya langsung, atau turunkan ke .typestricty 2 (hanya peringatan)" },
        { "new Function(", "MB-LW-FUNCTION", "new Function() tidak diizinkan",
          "new Function() membangun kode dari string saat runtime",
          "definisikan fungsi biasa, atau turunkan ke .typestricty 2" },
        { "arguments.callee", "MB-LW-CALLEE", "arguments.callee tidak diizinkan",
          "arguments.callee ilegal di mode strict dan mematikan optimasi",
          "pakai nama fungsi atau arrow function" },
        { "with(", "MB-LW-WITH", "with() tidak diizinkan",
          "with() mengaburkan resolusi nama dan ilegal di mode strict",
          "pakai destrukturisasi atau variabel lokal" },
        { "debugger", "MB-LW-DEBUGGER", "debugger tidak diizinkan",
          "statement debugger menghentikan eksekusi dan tidak boleh ada di kode produksi",
          "hapus statement debugger" },
    };

    const StrictRule *hit;

    if (warnbuf && warnsz) warnbuf[0] = '\0';
    if (level < 1 || !src) return NULL;

    /* host-escape tokens: same list and levels as before, longest token wins
       (the old level>=3 sandbox re-check is folded in: same outcome, because
       every branch formats with the current level). */
    hit = strict_first_match(src, sandbox_rules, STRICT_RULE_N(sandbox_rules));
    if (hit)
        return format_block(level, hit->id, hit->reason, hit->why, hit->hint, 1,
                            blkbuf, blksz);
    if (level >= 2) {
        hit = strict_first_match(src, lockwall_rules, STRICT_RULE_N(lockwall_rules));
        if (hit) {
            if (level >= 3)
                return format_block(level, hit->id, hit->reason, hit->why,
                                    hit->hint, 1, blkbuf, blksz);
            if (warnbuf && warnsz) {
                char reason[192];
                snprintf(reason, sizeof(reason),
                         "%s dipakai di level %d, akan diblokir di level 3",
                         hit->tok, level);
                format_block(level, hit->id, reason, hit->why,
                             "hapus sebelum naik ke .typestricty 3", 0,
                             warnbuf, warnsz);
            }
        }
    }
    return NULL;
}

/* ── eval + print ─────────────────────────────────────────────────────── */
typedef enum { EVAL_OK, EVAL_INCOMPLETE, EVAL_ERROR } EvalStatus;

static EvalStatus repl_eval(MBJSContext *ctx, const char *src, const ReplOpt *o,
                            char *errmsg, size_t errsz)
{
    /* strip a leading shebang line (#!...): it is not JS, and pasted
       scripts often begin with one. */
    if (src && src[0] == '#' && src[1] == '!') {
        const char *nl = strchr(src, '\n');
        src = nl ? nl + 1 : "";
    }

    /* --superset=typescript: strip type syntax before the engine sees it.
       Keeps line numbers in errors pointing at the .ts source. */
    char *ts_free = NULL;
    if (mbts_superset && src && src[0]) {
        char *js = NULL; size_t jslen = 0;
        const char *diag = NULL; int dline = 0, dcol = 0;
        MBTSStatus st = mbts_strip(src, strlen(src), 0, &diag, &dline, &dcol, &js, &jslen);
        if (st == MBTS_DIAG) {
            if (o->show_colors) fputs(COL_RED, stdout);
            fprintf(stdout, "TS: %s (line %d)\n", diag ? diag : "unsupported syntax", dline);
            if (o->show_colors) fputs(COL_NONE, stdout);
            return EVAL_ERROR;
        }
        if (st == MBTS_OK && js) { src = js; ts_free = js; }
    }

    /* compile-time strictness gate: nothing is executed if it fails */
    if (src && src[0]) {
        char warnbuf[512], blkbuf[512];
        const char *blk = repl_strict_check(src, o->typestricty, warnbuf, sizeof(warnbuf),
                                            blkbuf, sizeof(blkbuf));
        if (blk) {
            if (o->show_colors) fputs(COL_RED, stdout);
            fputs(blk, stdout);
            putchar('\n');
            if (o->show_colors) fputs(COL_NONE, stdout);
            free(ts_free);
            return EVAL_ERROR;
        }
        if (warnbuf[0]) {
            if (o->show_colors) fputs(COL_YELLOW, stdout);
            fputs(warnbuf, stdout);
            putchar('\n');
            if (o->show_colors) fputs(COL_NONE, stdout);
        }
    }

    uint64_t t0 = 0;
    if (o->show_time) t0 = (uint64_t)clock() * 1000 / CLOCKS_PER_SEC;

    /* strict level >= 1 (sandbox) also forces the engine's own strict
       mode (no sloppy semantics, no silent global leaks) — engine-native,
       not just a source scan. */
    int eval_flags = (o->typestricty >= 1) ? MBJS_EVAL_FLAG_STRICT : 0;
    MBJSValue val = MBJS_Eval(ctx, src, strlen(src), "<repl>", eval_flags);
    if (MBJS_IsException(val)) {
        MBJSValue exc = MBJS_GetException(ctx);
        get_exc_msg(ctx, exc, errmsg, errsz);
        bool incomplete = msg_is_incomplete(errmsg);
        repl_set_error(ctx, exc);   /* consumes exc */
        if (incomplete) {
            free(ts_free);
            return EVAL_INCOMPLETE;
        }
        /* print the error */
        if (o->show_colors) fputs(COL_RED, stdout);
        fputs(errmsg[0] ? errmsg : "SyntaxError", stdout);
        putchar('\n');
        if (o->show_colors) fputs(COL_NONE, stdout);
        free(ts_free);
        return EVAL_ERROR;
    }

    if (MBJS_IsPromise(val)) {
        val = mbjs_std_await(ctx, val);   /* consumes val, runs jobs */
        if (MBJS_IsException(val)) {
            MBJSValue exc = MBJS_GetException(ctx);
            get_exc_msg(ctx, exc, errmsg, errsz);
            repl_set_error(ctx, exc);
            if (o->show_colors) fputs(COL_RED, stdout);
            fputs(errmsg[0] ? errmsg : "Error", stdout);
            putchar('\n');
            if (o->show_colors) fputs(COL_NONE, stdout);
            free(ts_free);
            return EVAL_ERROR;
        }
    }

    repl_track_names(src);
    repl_set_underscore(ctx, val);
    if (o->show_time) {
        uint64_t t1 = (uint64_t)clock() * 1000 / CLOCKS_PER_SEC;
        printf("(%.1fms) ", (double)(t1 - t0));
    }
    repl_print_value(ctx, val, o, 0);
    putchar('\n');
    MBJS_FreeValue(ctx, val);
    free(ts_free);
    return EVAL_OK;
}

/* ── session-var tracking (.dump / .restore) ──────────────────────────── *
 * Lets a REPL session survive process boundaries: `.dump f.json` writes
 * the session vars declared so far, `.restore f.json` loads them back.
 * Cross-message shell state (BerryBot `mt>>`) is built on this pair, so a
 * fresh engine process per message still sees the previous variables.
 * Conservative by design: only tracked declaration names are dumped, and
 * only JSON-round-trippable values (BigInt/function/class are skipped).   */
static const char *g_repl_vars[128];
static int g_repl_var_n = 0;

static bool repl_ident_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '$';
}

static void repl_track_var(const char *name, size_t len)
{
    int cap = (int)(sizeof(g_repl_vars) / sizeof(g_repl_vars[0]));
    if (g_repl_var_n >= cap || len == 0) return;
    for (int i = 0; i < g_repl_var_n; i++)
        if (strlen(g_repl_vars[i]) == len && !memcmp(g_repl_vars[i], name, len))
            return;
    char *s = (char *)malloc(len + 1);
    if (!s) return;
    memcpy(s, name, len);
    s[len] = '\0';
    g_repl_vars[g_repl_var_n++] = s;
}

static void repl_track_names(const char *src)
{
    static const char *const kw[] = { "var", "let", "const", "function", "class", "async" };
    size_t i = 0, len;
    if (!src) return;
    len = strlen(src);
    while (i < len) {
        bool at_boundary = (i == 0 || !repl_ident_char(src[i - 1]));
        if (at_boundary) {
            int match_kw = -1;
            for (int k = 0; k < 6; k++) {
                size_t kl = strlen(kw[k]);
                if (i + kl > len || memcmp(src + i, kw[k], kl) != 0) continue;
                if (repl_ident_char(src[i + kl])) continue;   /* identifier, not keyword */
                match_kw = k;
                i += kl;
                break;
            }
            if (match_kw >= 0) {
                if (match_kw == 5) continue;   /* async: keep scanning, "function" follows */
                while (i < len && (src[i] == ' ' || src[i] == '\t')) i++;
                size_t s = i;
                if (i < len && (src[i] >= 'a' && src[i] <= 'z') ||
                    (i < len && (src[i] >= 'A' && src[i] <= 'Z')) ||
                    (i < len && (src[i] == '_' || src[i] == '$'))) {
                    while (i < len && repl_ident_char(src[i])) i++;
                    repl_track_var(src + s, i - s);
                }
                continue;
            }
        }
        i++;
    }
}

/* Write file content as a JS string literal (escaped) into buf. */
static void dbuf_append_js_literal(DBuf *b, const char *s)
{
    dbuf_append_char(b, '"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') { dbuf_append_char(b, '\\'); dbuf_append_char(b, (char)c); }
        else if (c < 0x20 || c == 0x7f) {
            char tmp[8];
            snprintf(tmp, sizeof(tmp), "\\u%04x", c);
            dbuf_append_str(b, tmp);
        } else {
            dbuf_append_char(b, (char)c);
        }
    }
    dbuf_append_char(b, '"');
}

static bool repl_dump_file(MBJSContext *ctx, const char *path)
{
    DBuf sb;
    dbuf_init(&sb);
    dbuf_append_str(&sb, "(function(){const o={};for(const n of [");
    for (int i = 0; i < g_repl_var_n; i++) {
        if (i) dbuf_append_char(&sb, ',');
        dbuf_append_js_literal(&sb, g_repl_vars[i]);
    }
    dbuf_append_str(&sb, "]){try{const v=eval(n);"
                         "if(typeof v==='function'){o['#fn:'+n]=String(v);}"
                         "else{const s=JSON.stringify(v);"
                         "if(s!==undefined)o[n]=JSON.parse(s);}}catch(e){}}"
                         "return JSON.stringify(o);})()");
    MBJSValue val = MBJS_Eval(ctx, sb.ptr ? sb.ptr : "", sb.len, "<repl-dump>", 0);
    dbuf_free(&sb);
    if (MBJS_IsException(val)) {
        MBJSValue exc = MBJS_GetException(ctx);
        MBJSValue m = MBJS_GetPropertyStr(ctx, exc, "message");
        const char *ms = MBJS_IsString(m) ? MBJS_ToCString(ctx, m) : NULL;
        printf("  .dump: %s\n", ms ? ms : "dump failed");
        if (ms) MBJS_FreeCString(ctx, ms);
        MBJS_FreeValue(ctx, m);
        MBJS_FreeValue(ctx, exc);
        return false;
    }
    const char *s = MBJS_IsString(val) ? MBJS_ToCString(ctx, val) : NULL;
    MBJS_FreeValue(ctx, val);
    if (!s) { fputs("  .dump: cannot stringify\n", stdout); return false; }
    FILE *fp = fopen(path, "wb");
    bool ok = false;
    if (fp) {
        ok = fwrite(s, 1, strlen(s), fp) == strlen(s);
        fclose(fp);
    }
    int n = g_repl_var_n;
    MBJS_FreeCString(ctx, s);
    if (ok) printf("  dumped %d session vars -> %s\n", n, path);
    else   fputs("  .dump: cannot write file\n", stdout);
    return ok;
}

static bool repl_restore_file(MBJSContext *ctx, const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) { printf("  .restore: cannot open: %s\n", path); return false; }
    DBuf fb;
    dbuf_init(&fb);
    char tmp[4096];
    size_t r;
    while ((r = fread(tmp, 1, sizeof(tmp), fp)) > 0)
        dbuf_append(&fb, tmp, r);
    fclose(fp);
    DBuf sb;
    dbuf_init(&sb);
    dbuf_append_str(&sb, "(function(){const o=JSON.parse(");
    dbuf_append_js_literal(&sb, fb.ptr ? fb.ptr : "");
    dbuf_append_str(&sb, ");const ks=Object.keys(o);for(const k of ks){"
                         "const isFn=(k.indexOf('#fn:')===0),"
                         "n=isFn?k.slice(4):k,v=o[k];"
                         "if(isFn){globalThis[n]=eval('('+v+')');}"
                         "else{globalThis[n]=v;}}"
                         "return ks.map(k=>k.indexOf('#fn:')===0?k.slice(4):k).join(\",\");})()");
    dbuf_free(&fb);
    MBJSValue val = MBJS_Eval(ctx, sb.ptr ? sb.ptr : "", sb.len, "<repl-restore>", 0);
    dbuf_free(&sb);
    if (MBJS_IsException(val)) {
        MBJSValue exc = MBJS_GetException(ctx);
        MBJSValue m = MBJS_GetPropertyStr(ctx, exc, "message");
        const char *ms = MBJS_IsString(m) ? MBJS_ToCString(ctx, m) : NULL;
        printf("  .restore: %s\n", ms ? ms : "restore failed");
        if (ms) MBJS_FreeCString(ctx, ms);
        MBJS_FreeValue(ctx, m);
        MBJS_FreeValue(ctx, exc);
        return false;
    }
    const char *keys = MBJS_IsString(val) ? MBJS_ToCString(ctx, val) : NULL;
    MBJS_FreeValue(ctx, val);
    int n = 0;
    if (keys && keys[0]) {
        const char *p = keys;
        while (*p) {
            const char *c = strchr(p, ',');
            size_t l = c ? (size_t)(c - p) : strlen(p);
            repl_track_var(p, l);
            n++;
            if (!c) break;
            p = c + 1;
        }
    }
    if (keys) MBJS_FreeCString(ctx, keys);
    printf("  restored %d session vars <- %s\n", n, path);
    return true;
}

/* ── line reader ──────────────────────────────────────────────────────── */
/* Returns 1 = line read, 0 = EOF, -1 = interrupt. */
static int repl_read_line(const char *prompt, char *line, size_t cap)
{
    fputs(prompt, stdout);
    fflush(stdout);
    if (g_interrupt) {
        g_interrupt = 0;
        return -1;
    }
    if (!fgets(line, (int)cap, stdin))
        return g_interrupt ? -1 : 0;
    /* strip CRLF / LF */
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
        line[--n] = '\0';
    /* Ctrl+D (EOT, 0x04): on a Windows PTY it arrives as a byte, not as
       fgets()==NULL. Treat a line that is just EOT as EOF so the caller's
       Ctrl+D handling (== /run at '|') fires. */
    if (line[0] == '\004')
        return 0;
    return 1;
}

/* ── rebuild the global scope (used by .reset and --autoclean) ────────── */
/* Frees the old context and installs a fresh one (with the globals the CLI
   set up at startup) into the pointer *ctxp. Returns true on success. */
static bool rebuild_context(MBJSContext **ctxp)
{
    MBJSRuntime *rt = MBJS_GetRuntime(*ctxp);
    if (!rt) return false;
    MBJSContext *fresh = MBJS_NewCustomContext(rt);
    if (!fresh) return false;
    /* MBJS_NewCustomContext installs std/os/bjson + argv + navigator, but NOT
       console/print/scriptArgs — those come from mbjs_std_add_helpers. Without
       this call the rebuilt scope has no console.log and every REPL block
       dies with "console is not defined". */
    mbjs_std_add_helpers(fresh, -1, NULL);
    /* re-install feature patches (Temporal, V8 shims, ES2025/2026) so a
       rebuilt context is feature-identical to the original boot context */
    mbjs_load_patches(fresh, NULL);
    MBJS_FreeContext(*ctxp);
    *ctxp = fresh;
    return true;
}

/* ── /run or Ctrl+D: evaluate the multi-line buffer ──────────────────── */
/* Rev 3 (Nonamey):
   - autoclean ON  : /run executes, then the WHOLE context is rebuilt —
                     no globals survive, exactly like a restart.
   - autoclean OFF : /run executes and the global scope persists
                     (functions/vars stay; a later block can call them).
   - buffer is ALWAYS emptied after /run (one-shot paste target).
   ctxp points at the main loop's local context pointer; on autoclean the
   context is swapped in place. */
static bool run_buffer(MBJSContext **ctxp, DBuf *buf, int *in_multi,
                       ReplOpt *o)
{
    MBJSContext *ctx = *ctxp;
    if (buf->len == 0) {
        *in_multi = 0;
        return true;      /* empty buffer / empty line: just leave */
    }
    char ebuf[512];
    EvalStatus st = repl_eval(ctx, buf->ptr, o, ebuf, sizeof(ebuf));
    if (st == EVAL_INCOMPLETE || st == EVAL_ERROR) {
        /* EVAL_INCOMPLETE is NOT printed by repl_eval (it returns before
           the print), so print it here; EVAL_ERROR is already printed. */
        if (st == EVAL_INCOMPLETE && ebuf[0]) printf("%s\n", ebuf);
        fputs("  buffer cleared (one-shot).", stdout);
        if (o->autoclean)
            fputs(" context rebuilt (autoclean).", stdout);
        else
            fputs(" scope persists; use .reset for isolation.", stdout);
        fputs("\n", stdout);
        dbuf_clear(buf);
        *in_multi = 0;
        if (o->autoclean)
            rebuild_context(ctxp);
        return true;
    }
    dbuf_clear(buf);
    *in_multi = 0;
    if (o->autoclean) {
        if (rebuild_context(ctxp))
            fputs("  context rebuilt (autoclean). scope is fresh.\n", stdout);
    }
    return true;
}

/* ── main REPL loop ───────────────────────────────────────────────────── */
int mbjs_repl_run(MBJSContext **pctx, int autoline, int autoclean, int typestricty)
{
    MBJSContext *ctx = *pctx;
    ReplOpt o;
    memset(&o, 0, sizeof(o));
    o.autoline  = autoline != 0;
    o.autoclean = autoclean != 0;
    o.depth     = 3;
    o.theme     = 0;
    o.show_colors = false; /* off by default; .color toggles */
    o.typestricty = (typestricty >= 0 && typestricty <= 3) ? typestricty : 0;

#ifdef _WIN32
    /* UTF-8 console: banner/help/diag contain UTF-8 (e.g. the em-dash in
       print_help). Without this the bytes land as ANSI mojibake. */
    SetConsoleOutputCP(CP_UTF8);
#endif

    /* register SIGINT for Ctrl+C handling */
    signal(SIGINT, repl_sigint);

    static char line[65536];
    DBuf buf;
    dbuf_init(&buf);       /* multi-line buffer */
    int in_multi = 0;
    int interrupted_once = 0;

    printf("MochiBerry %s, mode: %s, strict: %s\n",
           MBJS_GetVersion(),
           mbts_superset ? "TypeScript" : "JavaScript (default)",
           strict_name(o.typestricty));
    printf("base: %s, taken %s\n", MBJS_GetBaseVersion(), MBJS_GetBaseDate());
    printf("Type .help for commands. %s\n",
           o.autoline ? "autoline mode: no /begin needed." : "multi-line: /begin ... /run");
    if (o.autoclean)
        printf("autoclean ON: context is rebuilt after every evaluation.\n");
    printf("\n");

    for (;;) {
        const char *prompt = in_multi ? "mbjs | " : "mbjs > ";
        int rc = repl_read_line(prompt, line, sizeof(line));
        if (rc == 0) {
            /* EOF / Ctrl+D */
            if (in_multi && buf.len > 0 && is_a_tty()) {
                /* Ctrl+D at '|' == /run (Python-style), interactive only */
                run_buffer(&ctx, &buf, &in_multi, &o);
                continue;
            }
            break;
        }
        if (rc == -1) {
            /* interrupt */
            putchar('\n');
            if (in_multi) {
                fputs("(buffer discarded)\n", stdout);
                dbuf_clear(&buf);
                in_multi = 0;
                interrupted_once = 0;
            } else if (interrupted_once) {
                break; /* Ctrl+C twice at '>' -> exit */
            } else {
                fputs("Press Ctrl+C again to exit\n", stdout);
                interrupted_once = 1;
            }
            continue;
        }
        interrupted_once = 0;

        if (line[0] == '\0') {
            /* empty line: at '>' just re-prompt. At '|' HOLD the buffer —
               never auto-run. Only /run or Ctrl+D executes. (User: paste
               with /begin must hold; blank lines inside a block must not
               trigger evaluation.) */
            continue;
        }

        /* ── / commands (multi-line buffer control) ── */
        if (line[0] == '/' && strncmp(line, "/", 1) == 0 && !(line[1] == '/' )) {
            if (strcmp(line, "/begin") == 0) {
                if (in_multi) {
                    fputs("  already in multi-line mode. Use /clear or /break.\n", stdout);
                } else {
                    dbuf_clear(&buf);
                    in_multi = 1;
                }
                continue;
            }
            if (strcmp(line, "/run") == 0) {
                if (!in_multi) {
                    fputs("Error: /run requires an active multi-line buffer.\n"
                          "  start one with /begin\n", stdout);
                    continue;
                }
                run_buffer(&ctx, &buf, &in_multi, &o);
                continue;
            }
            if (strcmp(line, "/clear") == 0) {
                if (!in_multi) {
                    fputs("Error: /clear requires an active multi-line buffer.\n"
                          "  start one with /begin\n", stdout);
                    continue;
                }
                dbuf_clear(&buf);
                fputs("  buffer cleared. still in multi-line mode.\n", stdout);
                continue;
            }
            if (strcmp(line, "/break") == 0 || strcmp(line, ".break") == 0) {
                if (!in_multi) {
                    fputs("Error: /break requires an active multi-line buffer.\n"
                          "  start one with /begin\n", stdout);
                    continue;
                }
                dbuf_clear(&buf);
                in_multi = 0;
                continue;
            }
            /* unknown / command: let it fall through to JS eval (safe) */
        }

        /* ── . directives (meta) ── */
        if (line[0] == '.') {
            char cmd[64] = {0};
            const char *arg = line + 1;
            int ci = 0;
            while (*arg && *arg != ' ' && ci < 63) cmd[ci++] = *arg++;
            cmd[ci] = '\0';
            while (*arg == ' ') arg++;

            if (strcmp(cmd, "help") == 0)        { print_help(&o); continue; }
            if (strcmp(cmd, "version") == 0)     { print_version(); continue; }
            if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0) break;
            if (strcmp(cmd, "break") == 0) {
                if (!in_multi) {
                    fputs("Error: .break requires an active multi-line buffer.\n", stdout);
                } else {
                    dbuf_clear(&buf);
                    in_multi = 0;
                }
                continue;
            }
            if (strcmp(cmd, "reset") == 0) {
                /* rebuild a fresh global scope (clean slate) — stays in multi-line if we were in it */
                if (rebuild_context(&ctx)) {
                    fputs("  REPL context reset (fresh scope).", stdout);
                    if (in_multi)
                        fputs(" still in multi-line mode.", stdout);
                    fputs("\n", stdout);
                } else {
                    fputs("  reset failed: could not rebuild context.\n", stdout);
                }
                dbuf_clear(&buf);
                continue;
            }
            if (strcmp(cmd, "autoclean") == 0) {
                /* toggle --autoclean mode at runtime */
                o.autoclean = !o.autoclean;
                if (o.autoclean)
                    fputs("  autoclean ON: /run will rebuild context after each execution.\n", stdout);
                else
                    fputs("  autoclean OFF: scope persists across /run.\n", stdout);
                continue;
            }
            if (strcmp(cmd, "clear") == 0) {
                fputs("\x1b[2J\x1b[H", stdout); fflush(stdout);
                continue;
            }
            if (strcmp(cmd, "typestricty") == 0 || strcmp(cmd, "mode") == 0) {
                if (*arg) {
                    int l = atoi(arg);
                    if (l >= 0 && l <= 3) {
                        o.typestricty = l;
                        printf("  strict: %s (%d)\n", strict_name(l), l);
                    } else fputs("  typestricty must be 0..3\n", stdout);
                } else {
                    printf("  strict: %s (%d) - mode: %s\n",
                           strict_name(o.typestricty), o.typestricty,
                           mbts_superset ? "TypeScript" : "JavaScript (default)");
                }
                continue;
            }
            if (strcmp(cmd, "x") == 0)      { o.hex_mode = true;  continue; }
            if (strcmp(cmd, "dec") == 0)    { o.hex_mode = false; continue; }
            if (strcmp(cmd, "strict") == 0) { o.strict = !o.strict; continue; }
            if (strcmp(cmd, "time") == 0)   { o.show_time = !o.show_time; continue; }
            if (strcmp(cmd, "hidden") == 0) { o.show_hidden = !o.show_hidden; continue; }
            if (strcmp(cmd, "color") == 0)  { o.show_colors = !o.show_colors; continue; }
            if (strcmp(cmd, "dark") == 0)   { o.theme = 0; continue; }
            if (strcmp(cmd, "light") == 0)  { o.theme = 1; continue; }
            if (strcmp(cmd, "depth") == 0) {
                if (*arg) {
                    int d = atoi(arg);
                    if (d >= 0 && d <= 16) o.depth = d;
                    else fputs("  depth must be 0..16\n", stdout);
                } else {
                    printf("  depth = %d\n", o.depth);
                }
                continue;
            }
            if (strcmp(cmd, "load") == 0) {
                if (!*arg) {
                    fputs("  usage: .load <file.js>\n", stdout);
                    continue;
                }
                FILE *fp = fopen(arg, "rb");
                if (!fp) { printf("  cannot open: %s\n", arg); continue; }
                DBuf fb; dbuf_init(&fb);
                char tmp[4096];
                size_t r;
                while ((r = fread(tmp, 1, sizeof(tmp), fp)) > 0)
                    dbuf_append(&fb, tmp, r);
                fclose(fp);
                char ebuf[512];
                EvalStatus st = repl_eval(ctx, fb.ptr ? fb.ptr : "", &o, ebuf, sizeof(ebuf));
                dbuf_free(&fb);
                (void)st;
                continue;
            }
            if (strcmp(cmd, "dump") == 0) {
                if (!*arg) {
                    fputs("  usage: .dump <file.json>\n", stdout);
                    continue;
                }
                repl_dump_file(ctx, arg);
                continue;
            }
            if (strcmp(cmd, "restore") == 0) {
                if (!*arg) {
                    fputs("  usage: .restore <file.json>\n", stdout);
                    continue;
                }
                repl_restore_file(ctx, arg);
                continue;
            }
            /* unknown . : clear message rather than silent no-op */
            printf("  unknown directive: .%s\n", cmd);
            continue;
        }

        /* ── plain JS input ── */
        if (in_multi) {
            /* accumulate into buffer (explicit /begin, or autoline continuation) */
            /* only add the separator when the buffer already has content, so a
               leading shebang line stays at buf[0] for repl_eval to strip. */
            if (buf.len > 0 && dbuf_append_char(&buf, '\n') < 0) {
                fputs("  buffer overflow.\n", stdout);
                dbuf_clear(&buf);
                in_multi = 0;
                continue;
            }
            if (dbuf_append_str(&buf, line) < 0) {
                fputs("  buffer overflow.\n", stdout);
                dbuf_clear(&buf);
                in_multi = 0;
                continue;
            }
            /* --autoline: auto-run once the buffer is syntactically complete */
            if (o.autoline && !scan_incomplete(buf.ptr ? buf.ptr : "")) {
                char ebuf[512];
                EvalStatus st = repl_eval(ctx, buf.ptr ? buf.ptr : "", &o, ebuf, sizeof(ebuf));
                if (st != EVAL_INCOMPLETE) {
                    dbuf_clear(&buf);
                    in_multi = 0;
                    if (o.autoclean) {
                        if (rebuild_context(&ctx))
                            fputs("  context rebuilt (autoclean). scope is fresh.\n", stdout);
                    }
                }
            }
            continue;
        }

        if (o.autoline) {
            /* fresh single line: buffer if incomplete, else evaluate now */
            if (scan_incomplete(line)) {
                dbuf_clear(&buf);
                dbuf_append_str(&buf, line);
                in_multi = 1;
                continue;
            }
            char ebuf[512];
            EvalStatus st = repl_eval(ctx, line, &o, ebuf, sizeof(ebuf));
            if (st == EVAL_INCOMPLETE) {
                /* scanner missed it but the parser caught it: buffer + enter | */
                dbuf_clear(&buf);
                dbuf_append_str(&buf, line);
                in_multi = 1;
                continue;
            }
            if (o.autoclean && rebuild_context(&ctx))
                fputs("  context rebuilt (autoclean). scope is fresh.\n", stdout);
            continue;
        }

        /* default mode: eval directly; incomplete -> clean SyntaxError */
        {
            char ebuf[512];
            EvalStatus st = repl_eval(ctx, line, &o, ebuf, sizeof(ebuf));
            if (st == EVAL_INCOMPLETE) {
                /* clean error, no continuation (user requirement: paste must /begin) */
                if (o.show_colors) fputs(COL_RED, stdout);
                fputs(ebuf, stdout);
                putchar('\n');
                if (o.show_colors) fputs(COL_NONE, stdout);
            }
            if (o.autoclean && rebuild_context(&ctx))
                fputs("  context rebuilt (autoclean). scope is fresh.\n", stdout);
        }
    }

    *pctx = ctx;            /* hand the (possibly rebuilt) ctx back to the CLI */
    dbuf_free(&buf);
    signal(SIGINT, SIG_DFL);
    return 0;
}
