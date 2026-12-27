"""Split MochiBerry's monolithic mbjs.c into per-feature translation units.

Method (structural; verified by the compiler afterwards):
  * File-scope definitions are recognised by column-0 position (this codebase is
    consistently formatted: every file-scope declaration starts at column 0,
    function-local code is always indented).
  * Brace depth uses a state-aware scanner that skips line comments, block
    comments, string literals and character constants, so lines such as `'{'`
    inside the parser/JSON code cannot fool the split.
  * Parameter lists are matched with a paren counter, so one-line definitions
    like `static double f(double d) { return fabs(d); }` yield a clean prototype
    instead of swallowing the body.
  * Module boundaries are snapped to a "safe" line: the start of a file-scope
    definition or of a preprocessor conditional, never inside one. The parser
    lives inside big `#ifndef MBJS_DISABLE_PARSER` blocks, so those stay whole.
  * File-scope type definitions (typedef / struct / union / enum bodies) and
    file-scope macros are MOVED into mbjs-internal.h, because the prototypes in
    the header need them and in the monolith they were scattered down the file.
  * File-scope `static` symbols are promoted to external linkage and their
    prototypes moved into mbjs-internal.h, because the modules reference each
    other. `static inline` becomes a plain external function (an `inline`
    definition without `extern` emits no out-of-line copy).
  * Everything inside a conditional keeps its guard in the header, so a
    declaration and its definition are always visible together.

Usage: python scripts/split_mbjs.py
"""
import io, os, re, json, collections

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "mbjs.c")
BAK = r"E:\tmp\es2027-backup"

PLAN = [
    ("bignum",      12700,    "arbitrary precision integers"),
    ("runtime",     14500,    "objects, async functions, operators"),
    ("parser",      22900,    "parser + bytecode compiler"),
    ("bytecode",    38600,    "bytecode reader/writer"),
    ("builtin-obj", 41500,    "Object/Function/Error/Array/Iterator builtins"),
    ("builtin-num", 46900,    "Number/String/Math builtins"),
    ("builtin-re",  49850,    "RegExp/JSON builtins"),
    ("builtin-refl",52500,    "Reflect/Proxy/Symbol builtins"),
    ("builtin-map", 54150,    "Map/Set/DisposableStack builtins"),
    ("builtin-prom",56365,    "Promise/async builtins"),
    ("builtin-date",58345,    "Date/BigInt builtins"),
    ("builtin-ta",  59700,    "ArrayBuffer/TypedArray/DataView/Atomics builtins"),
    ("builtin-misc",63660,    "WeakRef/FinalizationRegistry/CallSite/DOMException/Uint8Array"),
]

FUNC_RE = re.compile(r"^(static\s+)?((?:[A-Za-z_][A-Za-z0-9_]*\s+|\*\s*|"
                     r"[A-Za-z_][A-Za-z0-9_]*\s*\*\s*)+)"
                     r"(?:[A-Za-z_][A-Za-z0-9_]*\s*\([^)]*\)\s*)*"
                     r"([A-Za-z_][A-Za-z0-9_]*)\s*\(")

# Attribute-macro names that must not be mistaken for a function name: a line
# like `static MBJSValue MBJS_PRINTF_FORMAT_ATTR(4, 0)` ends with an attribute
# call, and the regex's optional attribute group can match zero times, leaving
# the ATTRIBUTE name as the "function name" (which then swallows the real
# function's body on the next line). Reject such a match.
ATTR_LIKE = {"MBJS_PRINTF_FORMAT_ATTR", "no_inline", "always_inline",
             "__exception", "__extension__", "unused", "warn_unused_result",
             "deprecated", "noreturn", "const"}


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//.*", " ", text)
    return re.sub(r"\s+", " ", text).strip()


def read_lines():
    return io.open(SRC, encoding="utf-8", errors="surrogateescape").read().split("\n")


def brace_scanner(lines):
    res, depth = [], 0
    in_blk = in_str = in_chr = False
    for ln in lines:
        sd = depth
        i, n = 0, len(ln)
        while i < n:
            ch, nxt = ln[i], (ln[i + 1] if i + 1 < n else "")
            if in_blk:
                if ch == "*" and nxt == "/":
                    in_blk = False; i += 1
                i += 1; continue
            if in_str:
                if ch == "\\" and nxt: i += 2; continue
                if ch == '"': in_str = False
                i += 1; continue
            if in_chr:
                if ch == "\\" and nxt: i += 2; continue
                if ch == "'": in_chr = False
                i += 1; continue
            if ch == "/" and nxt == "*": in_blk = True; i += 2; continue
            if ch == "/" and nxt == "/": break
            if ch == '"': in_str = True; i += 1; continue
            if ch == "'": in_chr = True; i += 1; continue
            if ch == "{": depth += 1
            elif ch == "}": depth -= 1
            i += 1
        res.append((sd, depth))
    return res


def scan_blocks(lines):
    stack, blocks, guard = [], [], []
    for i, ln in enumerate(lines):
        guard.append(tuple(g for _, _, g in stack))
        s = ln.lstrip()
        if s.startswith("#"):
            if re.match(r"#\s*(if|ifdef|ifndef)\b", s):
                stack.append((i, i, s.strip()))
            elif re.match(r"#\s*endif\b", s):
                if stack:
                    a, _, g = stack.pop()
                    blocks.append((a, i, g))
    return blocks, guard


def match_paren(lines, i, open_col, n):
    """return (line_idx, col_idx) of the ')' matching the '(' at (i, open_col)."""
    depth = 0
    j = i
    while j < n:
        line = lines[j]
        start = open_col if j == i else 0
        k = start
        while k < len(line):
            c = line[k]
            if c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
                if depth == 0:
                    return j, k
            k += 1
        j += 1
    return None, None


def find_defs(lines, guard, depths):
    defs, i, n = [], 0, len(lines)
    while i < n:
        ln = lines[i]
        sd = depths[i][0]
        if sd != 0 or ln[:1] in (" ", "\t", "#", "/", "*", "}") or not ln.strip():
            i += 1; continue
        g = guard[i]
        m = FUNC_RE.match(ln)
        if m and m.group(3) in ATTR_LIKE:
            m = None  # attribute macro mistaken for a name; real name is next line
        if m:
            name = m.group(3)
            op = ln.find("(", m.start(3))
            if op < 0:
                i += 1; continue
            j, c = match_paren(lines, i, op, n)
            if j is None:
                i += 1; continue
            # body: first '{' after the parameter list
            k, kc = j, c + 1
            while k < n:
                line = lines[k]
                start = kc if k == j else 0
                pos = line.find("{", start)
                if pos >= 0:
                    kc = pos
                    break
                if ";" in line[start:]:
                    k = None
                    break
                k += 1
            if k is None:
                i = j + 1; continue
            # end of definition: brace depth returns to sd
            x = k
            while x < n and depths[x][1] > sd:
                x += 1
            defs.append(dict(kind="fn", name=name, s0=i, s1=j, endcol=c, end=x, guard=g))
            i = x + 1
            continue
        vm = re.match(r"^(static\s+)?((?:const\s+)?(?:[A-Za-z_][A-Za-z0-9_]*\s+|\*\s*)+)([A-Za-z_][A-Za-z0-9_]*)\s*(\[[^\]]*\])?\s*(=|;)", ln)
        if vm:
            j = i
            while j < n and ";" not in lines[j]:
                j += 1
            defs.append(dict(kind="var", name=vm.group(3), s0=i, s1=j, end=j, guard=g))
            i = j + 1
            continue
        # function whose return type sits on the previous line:
        #   __exception int
        #   MBJS_ThrowError2(MBJSContext *ctx, ...)
        sm = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)\s*\(", ln)
        if sm and i > 0:
            prev = lines[i - 1].rstrip()
            prev_s = prev.strip()
            ok = (prev_s and prev_s[-1] not in ";,{}:" and not prev_s.startswith("#")
                  and not prev_s.startswith("//") and not prev_s.startswith("*")
                  and depths[i - 1][1] == 0 and depths[i - 1][0] == 0
                  and re.match(r"^(static\s+)?((?:[A-Za-z_][A-Za-z0-9_]*\s+|\*\s*|"
                               r"[A-Za-z_][A-Za-z0-9_]*\s*\*\s*)+)"
                               r"(?:[A-Za-z_][A-Za-z0-9_]*\s*\([^)]*\)\s*)*$", prev_s))
            if ok:
                name = sm.group(1)
                op = ln.find("(", 0)
                j, c = match_paren(lines, i, op, n)
                if j is not None:
                    k, kc = j, c + 1
                    while k < n:
                        line = lines[k]
                        start = kc if k == j else 0
                        pos = line.find("{", start)
                        if pos >= 0:
                            kc = pos
                            break
                        if ";" in line[start:]:
                            k = None
                            break
                        k += 1
                    if k is not None:
                        x = k
                        while x < n and depths[x][1] > sd:
                            x += 1
                        defs.append(dict(kind="fn", name=name, s0=i - 1, s1=j, endcol=c,
                                         end=x, guard=g))
                        i = x + 1
                        continue
        i += 1
    return defs


def find_macro_regions(lines, guard):
    regions, i, n = [], 0, len(lines)
    while i < n:
        ln = lines[i]
        if re.match(r"^#\s*(define|undef)\b", ln):
            j = i
            while j < n and lines[j].rstrip().endswith("\\"):
                j += 1
            regions.append((i, j, guard[i]))
            i = j + 1
            continue
        i += 1
    return regions


def find_type_regions(lines, guard, depths):
    regions, i, n = [], 0, len(lines)
    while i < n:
        ln = lines[i]
        sd = depths[i][0]
        if sd != 0 or ln[:1] in (" ", "\t", "#"):
            i += 1; continue
        s = ln.strip()
        is_td = s.startswith("typedef")
        is_tag = re.match(r"^(struct|union|enum)\b", s) and not re.match(r"^(struct|union|enum)\s+[A-Za-z_][A-Za-z0-9_]*\s*;", s)
        if is_td or is_tag:
            if "{" in s:
                x = i
                while x < n and depths[x][1] > sd:
                    x += 1
                regions.append((i, x, guard[i]))
                i = x + 1
                continue
            j = i
            while j < n and ";" not in lines[j]:
                j += 1
            regions.append((i, j, guard[i]))
            i = j + 1
            continue
        i += 1
    return regions


def macro_copy_lines(lines, blocks, guard, ma, mb):
    """Lines to copy for macro [ma, mb], plus the OUTER guards to wrap them.

    A macro that sits inside a conditional block is copied WITH the whole
    block (all #if/#else branches), because copying just the `#define` line
    of one branch loses the sibling branches. Example::

        #if defined(_MSC_VER)
        #define MALLOC_OVERHEAD 0
        #else
        #define MALLOC_OVERHEAD 8
        #endif

    Copying only the `#define MALLOC_OVERHEAD 0` line would hard-code the
    value. Copy the whole block only when it is pure preprocessor (no code
    between the directives); otherwise fall back to the bare definition.
    Returns (copy_lines, outer_guards) — outer_guards is the guard stack
    (tuple of `#if...` strings) that must wrap the copied lines, or None if
    the copy is already self-contained at top level.
    """
    cands = [(a, i) for (a, i, g) in blocks if a <= ma and i >= mb]
    if cands:
        a, i = min(cands, key=lambda t: t[1] - t[0])
        pure = all(l.lstrip().startswith("#") or l.rstrip().endswith("\\")
                   for l in lines[a:i + 1])
        if pure:
            # the block carries its own #if/#endif; wrap only the OUTER guards
            outer = guard[ma][:-1] if guard[ma] else ()
            return lines[a:i + 1], tuple(outer)
    # Fallback: bare `#define`. It may sit inside a conditional block whose
    # OTHER branch contains code (so the block is not "pure" and the whole
    # block cannot be copied). Preserve the branch polarity: a `#define`
    # placed after `#else` is active when the condition is FALSE, so it must
    # be wrapped in the NEGATED condition, not the bare condition.
    if guard[ma]:
        cands = [(a, i) for (a, i, g) in blocks if a <= ma and i >= mb]
        if cands:
            a, i = min(cands, key=lambda t: t[1] - t[0])
            branch = None
            for k in range(ma - 1, a - 1, -1):
                s = lines[k].strip()
                if s.startswith("#"):
                    branch = s
                    break
            if branch:
                head = branch.split()[0].lstrip("#")
                cond = guard[ma][0].strip()
                toks = cond.split(None, 1)
                inner = toks[1].strip() if len(toks) > 1 else ""
                if head == "else":
                    if cond.startswith("#ifdef"):
                        neg = "#ifndef " + inner
                    elif cond.startswith("#ifndef"):
                        neg = "#ifdef " + inner
                    else:
                        neg = "#if !(" + inner + ")"
                    return [neg + "\n", lines[ma], "#endif\n"], tuple(guard[ma][:-1])
    return lines[ma:mb + 1], None


def main():
    lines = read_lines()
    blocks, guard = scan_blocks(lines)
    depths = brace_scanner(lines)
    defs = find_defs(lines, guard, depths)
    types = find_type_regions(lines, guard, depths)
    macros = find_macro_regions(lines, guard)
    print("definisi file-scope: %d (fungsi %d, var %d); blok tipe: %d; makro: %d" %
          (len(defs), sum(1 for d in defs if d["kind"] == "fn"),
           sum(1 for d in defs if d["kind"] == "var"), len(types), len(macros)))
    print("kedalaman brace akhir:", depths[-1][1], "(harus 0)")

    block_starts = set(b[0] for b in blocks)
    def_starts = set(d["s0"] for d in defs)
    type_starts = set(t[0] for t in types)
    safe = sorted(block_starts | def_starts | type_starts)

    bounds = []
    for name, target, desc in PLAN:
        cand = [s for s in safe if s >= target]
        if not cand:
            raise SystemExit("tidak ada batas aman untuk %s" % name)
        b = cand[0]
        if bounds and b <= bounds[-1][1]:
            b = next((s for s in safe if s > bounds[-1][1]), None)
            if b is None:
                raise SystemExit("batas tak bisa dipisah: %s" % name)
        bounds.append((name, b, desc))
    bounds.append(("END", len(lines), ""))

    # module line ranges (for cross-module analysis)
    mod_ranges = [(bounds[0][1], bounds[1][1], "core")]
    mod_ranges = []
    for i in range(len(bounds) - 1):
        mod_ranges.append((bounds[i][1], bounds[i + 1][1], bounds[i][0]))

    def mod_of(line):
        for a, b, n in mod_ranges:
            if a <= line <= b:
                return n
        return "?"

    # Arrays whose countof()/sizeof() is evaluated in a DIFFERENT module than
    # their definition: those modules see only an incomplete `extern T name[]`
    # and sizeof/countof fails. For those the FULL `static const` definition is
    # moved into the shared header (all arrays are const, so a per-TU static
    # copy is safe and there is no shared mutable state).
    cross_countof = set()
    arr_defs = {d["name"]: d for d in defs if d["kind"] == "var" and
                "[" in "".join(lines[d["s0"]:d["s1"] + 1])}
    for i, ln in enumerate(lines):
        for mm in re.finditer(r"\b(countof|sizeof)\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)", ln):
            nm = mm.group(2)
            d = arr_defs.get(nm)
            if d and mod_of(i) != mod_of(d["s0"]):
                cross_countof.add(nm)
    # Fixpoint: an array moved into the header (so its countof works from other
    # modules) may itself countof OTHER arrays inside its initializer (e.g.
    # mbjs_std_class_def uses MBJS_OBJECT_DEF("Math", mbjs_math_funcs,
    # countof(mbjs_math_funcs), ...)). Those referenced arrays must also be
    # complete in the header, or countof on them fails.
    changed = True
    while changed:
        changed = False
        for nm in list(cross_countof):
            d = arr_defs[nm]
            for i in range(d["s0"], d["s1"] + 1):
                for mm in re.finditer(r"\b(countof|sizeof)\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)", lines[i]):
                    inner = mm.group(2)
                    if inner in arr_defs and inner not in cross_countof:
                        cross_countof.add(inner)
                        changed = True
    if cross_countof:
        print("array di-countof lintas modul (fixpoint): %d" % len(cross_countof))

    print("\n=== batas modul ===")
    for name, b, desc in bounds[:-1]:
        print("  %-13s mulai baris %6d  (%s)" % (name, b + 1, desc))

    first_def = min(d["s0"] for d in defs)
    header_lines = set(range(0, first_def))
    for a, b, g in types:
        header_lines.update(range(a, b + 1))
    # Macros stay FILE-LOCAL: the monolith defines several macros whose names
    # collide with the public headers (e.g. DEF(name, str) in mbjs-atom.h vs
    # DEF(id, size, n_pop, n_push, f) in mbjs.c). Moving them into the shared
    # header broke mbjs-atom.h/mbjs-opcode.h with 400+ cascading errors.
    # Instead every macro keeps its own module, and modules that use a macro
    # defined elsewhere get a copy of that definition.
    macro_regions = list(macros)
    macro_line_set = set()
    for a, b, g in macro_regions:
        macro_line_set.update(range(a, b + 1))
    macro_defs = []          # (name, a, b, guard)
    for a, b, g in macro_regions:
        m = re.match(r"^#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)", lines[a])
        if m:
            macro_defs.append((m.group(1), a, b, g))

    type_regions_by_guard = collections.OrderedDict()
    for a, b, g in types:
        type_regions_by_guard.setdefault(g, []).append((a, b))

    promo_fns, promo_vars = [], []
    macro_names = set(m[0] for m in macro_defs)
    hdr_arrays = {}          # name -> full `static const T name[] = {...};` def lines
    for d in defs:
        is_static = lines[d["s0"]].startswith("static")
        if d["kind"] == "fn":
            # komentar dibuang: menggabung baris membuat '//' memakan sisa
            # parameter list (dan parameter list jadi tak pernah tertutup)
            # strip komentar PER BARIS dulu, lalu gabung: komentar di
            # tengah daftar parameter (mis. '// tri-state') akan memakan
            # parameter yang ada di baris lain kalau digabung lebih dulu.
            # Baris terakhir dipotong di posisi ')' pada teks mentah.
            segs = [lines[k] for k in range(d["s0"], d["s1"] + 1)]
            segs[-1] = segs[-1][: d["endcol"] + 1]
            sig = re.sub(r"\s+", " ", " ".join(strip_comments(s) for s in segs)).strip()
            # Every file-scope function gets a prototype in the header:
            #  * static ones are promoted to external linkage (the module body
            #    strips `static` via strip_static), so the prototype must not
            #    keep `static` — a `static` declaration gives internal linkage
            #    in every including TU and conflicts with the extern definition.
            #  * non-static internal helpers (e.g. MBJS_DefinePropertyValueValue,
            #    not declared in mbjs.h) need a prototype so other modules can
            #    call them.
            if is_static:
                sig = sig[len("static "):]
            # `static inline` definitions become plain external functions: a
            # non-static `inline` definition under C99 rules does not emit an
            # out-of-line copy, so cross-module callers would get an undefined
            # reference. Dropping `inline` keeps the definition external.
            if sig.startswith("inline "):
                sig = sig[len("inline "):]
            proto = sig + ";"
            promo_fns.append((d["name"], proto, d["guard"]))
        else:
            decl = re.sub(r"\s+", " ", " ".join(l.strip() for l in lines[d["s0"]:d["s1"] + 1])).strip()
            decl = decl.split("=")[0].strip()
            if not decl.endswith(";"):
                decl += ";"
            if "[" in decl:
                if d["name"] in cross_countof:
                    # countof()/sizeof() from other modules needs the COMPLETE
                    # type: move the whole `static const T name[] = {...};`
                    # definition into the shared header. Every module gets its
                    # own static copy (safe: all arrays are const).
                    hdr_arrays[d["name"]] = list(range(d["s0"], d["s1"] + 1))
                    continue
                # array: `extern const T name[];` is an incomplete type, so
                # countof()/sizeof() on it from another TU fails. But the
                # defining module keeps the full definition (strip_static), so
                # only OTHER modules see the incomplete extern — and they only
                # index into it (name[i]), which works. Declare it incomplete.
                # A name that is ALSO a macro (e.g. typed_array_size_log2 is a
                # function-like macro AND the array behind it) is fine: the
                # macro is function-like, so it takes precedence on `name(`.
                if is_static:
                    if decl[len("static "):].startswith("const "):
                        decl = "extern const " + decl[len("static const "):] if decl.startswith("static const ") else "extern " + decl[len("static "):]
                    else:
                        decl = "extern " + decl[len("static "):]
                promo_vars.append((d["name"], decl, d["guard"]))
                continue
            if is_static:
                decl = "extern " + decl[len("static "):]
            promo_vars.append((d["name"], decl, d["guard"]))

    # A name with several file-scope definitions (tentative definitions that
    # merge into one in the single-TU monolith) becomes MULTIPLE definitions
    # once the file is split. Keep exactly one real definition — preferring
    # one that carries an initializer — and strip the rest from the module
    # bodies; the header already declares it `extern`.
    var_by_name = collections.OrderedDict()
    for d in defs:
        if d["kind"] == "var":
            var_by_name.setdefault(d["name"], []).append(d)
    dup_var_lines = set()
    for _vname, _vdefs in var_by_name.items():
        if len(_vdefs) < 2:
            continue
        _init = [v for v in _vdefs
                 if any("=" in lines[k] for k in range(v["s0"], v["s1"] + 1))]
        _keep = (_init or _vdefs)[0]
        for v in _vdefs:
            if v is _keep:
                continue
            dup_var_lines.update(range(v["s0"], v["s1"] + 1))
    if dup_var_lines:
        print("var terduplikasi (tentatif): %d nama, %d baris di-strip" %
              (sum(1 for v in var_by_name.values() if len(v) > 1),
               len(dup_var_lines)))
    print("\ndipromote: %d fungsi, %d variabel" % (len(promo_fns), len(promo_vars)))

    os.makedirs(BAK, exist_ok=True)
    orig = os.path.join(BAK, "mbjs.c.orig")
    if not os.path.exists(orig):
        io.open(orig, "w", encoding="utf-8", errors="surrogateescape").write("\n".join(lines))

    hdr = []
    hdr.append("/* mbjs-internal.h — shared internals of the MochiBerry engine.")
    hdr.append(" *")
    hdr.append(" * Generated by scripts/split_mbjs.py from the former monolithic mbjs.c.")
    hdr.append(" * Every translation unit includes this header. It holds the file's")
    hdr.append(" * types and macros plus the file-scope prototypes that were `static`")
    hdr.append(" * in the monolith and are now shared between the per-feature modules.")
    hdr.append(" * Declarations keep the preprocessor guard of their definition.")
    hdr.append(" */")
    hdr.append("#ifndef MBJS_INTERNAL_H")
    hdr.append("#define MBJS_INTERNAL_H")
    hdr.append("")
    for idx in range(0, first_def):
        if idx not in macro_line_set:
            hdr.append(lines[idx])
    hdr.append("")

    def emit_guarded(items, get_text):
        by_guard = collections.OrderedDict()
        for it in items:
            by_guard.setdefault(it[2], []).append(it)
        for g, group in by_guard.items():
            if g:
                for gd in g:
                    hdr.append(gd)
            for it in group:
                hdr.append(get_text(it))
            if g:
                for gd in reversed(g):
                    hdr.append("#endif")

    idx_types = len(hdr)
    hdr.append("/* ---- shared types (moved here from the monolith, in file order) ---- */")
    shared = [(a, b, g) for a, b, g in types]
    shared.sort()
    shared_by_guard = collections.OrderedDict()
    for a, b, g in shared:
        shared_by_guard.setdefault(g, []).append((a, b))
    for g, regs in shared_by_guard.items():
        if g:
            for gd in g:
                hdr.append(gd)
        for a, b in regs:
            hdr.extend(lines[a:b + 1])
            hdr.append("")
        if g:
            for gd in reversed(g):
                hdr.append("#endif")

    hdr.append("/* ---- shared file-scope prototypes (were static in the monolith) ---- */")
    emit_guarded(promo_fns, lambda it: it[1])
    emit_guarded(promo_vars, lambda it: it[1])

    # The declarations further down (types + prototypes) use macros that live in
    # the file body, and macros are file-local now. So copy the ones the header
    # itself needs back in, right before the type section that needs them.
    #
    # Only macros that are genuinely USED (not just re-`#define`d) by the type /
    # prototype text are copied, and a blacklist keeps out the contextual
    # X-macros (DEF/FMT/def build atom/opcode tables with different arities per
    # usage site — copying them stacks redefinitions) and the memory redefines
    # (`#define free(p) free_is_forbidden(p)` would break every TU that includes
    # the header).
    macro_blacklist = {"DEF", "def", "FMT", "free", "malloc", "realloc", "calloc"}
    hdr_text = "\n".join(hdr[idx_types:])
    # the shared static const arrays (appended at the end of the header) also
    # use file-local macros (e.g. GEN_MAGIC_*, special_*) in their initializers;
    # those must be copied too.
    for name, rng in hdr_arrays.items():
        hdr_text += "\n" + "\n".join(lines[rng[0]:rng[-1] + 1])
    # usages: the macro name appearing anywhere in the type/prototype text that
    # is NOT a `#define` line for that same macro.
    def macro_used(name, text):
        pat = r"(?<![A-Za-z0-9_])" + re.escape(name) + r"(?![A-Za-z0-9_])"
        for ln in text.split("\n"):
            if re.match(r"^\s*#\s*define\s+" + re.escape(name) + r"\b", ln):
                continue
            if re.search(pat, ln):
                return True
        return False
    need, seen = [], set()
    for mname, ma, mb, mg in macro_defs:
        if mname in macro_blacklist or mname in seen:
            continue
        if macro_used(mname, hdr_text):
            need.append((mname, ma, mb, mg))
            seen.add(mname)
    block = []
    for mname, ma, mb, mg in need:
        cl, outer = macro_copy_lines(lines, blocks, guard, ma, mb)
        if outer is None:
            outer = mg
        if outer:
            block.extend(outer)
        block.extend(cl)
        if outer:
            block.extend("#endif" for _ in outer)
    if block:
        block = ["/* macros required by the declarations below (kept local to this header) */"] + block + [""]
        hdr[idx_types:idx_types] = block
    print("makro dibutuhkan header:", len(need), [t[0] for t in need][:12])
    if hdr_arrays:
        hdr.append("")
        hdr.append("/* ---- shared static const arrays (moved here so countof()/")
        hdr.append(" * sizeof() works in every translation unit; all are const, so a")
        hdr.append(" * per-TU copy carries no shared mutable state) ---- */")
        hdr.append("")
        for name, rng in hdr_arrays.items():
            hdr.extend(lines[rng[0]:rng[-1] + 1])
            hdr.append("")
    hdr.append("")
    hdr.append("#endif /* MBJS_INTERNAL_H */")
    hdr_path = os.path.join(ROOT, "mbjs-internal.h")
    io.open(hdr_path, "w", encoding="utf-8", newline="\n").write("\n".join(hdr))
    print("\nheader:", os.path.getsize(hdr_path), "bytes")

    modules = [("core", first_def, bounds[0][1])] + [(n, b, bounds[i + 1][1]) for i, (n, b, _) in enumerate(bounds[:-1])]
    descs = dict((n, d) for n, _, d in PLAN)
    descs["core"] = "runtime core: atoms, shapes, GC, objects"

    def strip_static(text):
        out = []
        for ln in text.split("\n"):
            if ln.startswith("static ") and not ln.startswith("  "):
                ln = ln[len("static "):]
                # `static inline` -> plain external definition (a non-static
                # `inline` definition under C99 emits no out-of-line copy).
                if ln.startswith("inline "):
                    ln = ln[len("inline "):]
                out.append(ln)
            else:
                out.append(ln)
        return "\n".join(out)

    for name, a, b in modules:
        hdr_array_lines = set()
        for rng in hdr_arrays.values():
            hdr_array_lines.update(rng)
        kept = [lines[idx] for idx in range(a, b)
                if idx not in header_lines and idx not in hdr_array_lines
                and idx not in dup_var_lines]
        body_text = "\n".join(kept)
        # macros this module uses but does not define itself -> copy the
        # definition in (macros are file-local by definition)
        copies = []
        for mname, ma, mb, mg in macro_defs:
            if ma >= a and mb < b:
                continue
            pat = r"(?<![A-Za-z0-9_])" + re.escape(mname) + r"(?![A-Za-z0-9_])"
            if not re.search(pat, body_text):
                continue
            cl, outer = macro_copy_lines(lines, blocks, guard, ma, mb)
            if outer is None:
                outer = mg
            if outer:
                copies.extend(outer)
            copies.extend(cl)
            if outer:
                copies.extend("#endif" for _ in outer)
        body = strip_static(body_text)
        top = ("/* mbjs-%s.c — %s\n *\n * Part of the split of the former monolithic mbjs.c.\n"
               " * Generated by scripts/split_mbjs.py.\n */\n#include \"mbjs-internal.h\"\n\n"
               % (name, descs.get(name, "")))
        if copies:
            top += "/* macros used by this module (copied from the monolith) */\n"
            top += "\n".join(copies) + "\n\n"
        path = os.path.join(ROOT, "mbjs-%s.c" % name)
        io.open(path, "w", encoding="utf-8", newline="\n").write(top + body + "\n")
        print("  modul %-13s %6d-%-6d (%5d baris, %d makro disalin)"
              % (name, a + 1, b, len(kept), len(copies)))

    json.dump({"bounds": bounds, "first_def": first_def,
               "promoted": len(promo_fns) + len(promo_vars), "types": len(types)},
              open(os.path.join(BAK, "split_info.json"), "w"), indent=1)


if __name__ == "__main__":
    main()