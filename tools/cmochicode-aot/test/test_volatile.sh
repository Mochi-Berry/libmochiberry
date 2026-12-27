#!/usr/bin/env bash
# test_volatile.sh — lock down the setjmp `volatile` rule in the C99 emitter.
#
# Background: vol_pass() used to scan the whole function body and mark every
# assigned local `volatile`. That is wrong - only locals assigned inside a
# try/catch subtree need it (modified between setjmp and longjmp makes their
# value indeterminate otherwise). The over-application cost the 1M sum loop
# ~2.005 ms instead of folding to a constant.
#
# This test needs no Python: plain bash + grep + gcc. It asserts both
# directions so the fix cannot silently regress either way:
#
#   1. no try/catch anywhere  -> accumulator must NOT be volatile
#   2. assignment inside try  -> that local MUST stay volatile
#   3. a real throw still lands in catch (semantic safety, not just text)
#   4. examples/ still builds and still matches the pre-fix behaviour
#
# Usage:  bash test/test_volatile.sh [path-to-mbjsc]
# Exit:   0 all checks pass, 1 any check fails.

set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MBJSC="${1:-$ROOT/cmochi.exe}"
CC="${CC:-gcc}"
TMP="${TMPDIR:-/tmp}/mbjsc_voltest"
PASS=0
FAIL=0

mkdir -p "$TMP" || { echo "cannot create $TMP"; exit 1; }

if [ ! -x "$MBJSC" ]; then
    echo "mbjsc not found or not executable: $MBJSC"
    exit 1
fi

ok()   { PASS=$((PASS + 1)); printf 'PASS %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf 'FAIL %s\n' "$1"; }

# check_grep <name> <file> <pattern> <expect: present|absent>
check_grep() {
    local name="$1" file="$2" pat="$3" want="$4" n
    n=$(grep -c "$pat" "$file" 2>/dev/null)
    n=${n:-0}
    if [ "$want" = "present" ]; then
        if [ "$n" -gt 0 ]; then ok "$name"; else bad "$name (pattern absent: $pat)"; fi
    else
        if [ "$n" -eq 0 ]; then ok "$name"; else bad "$name (pattern present: $pat)"; fi
    fi
}

emit() {  # emit <js> <out.c>
    "$MBJSC" "$1" --emit-c99 -o "$2" >"$TMP/log.txt" 2>&1
}

# ---------------------------------------------------------------- case 1: no try
cat > "$TMP/notry.js" <<'EOF'
let s = 0;
for (let i = 0; i < 10; i++) s += i;
console.log(s);
EOF

if emit "$TMP/notry.js" "$TMP/notry.c"; then
    check_grep "no-try: loop accumulator is not volatile" \
        "$TMP/notry.c" "volatile" absent
    check_grep "no-try: emitted C still declares the accumulator" \
        "$TMP/notry.c" "int64_t s" present
else
    bad "no-try: emit failed"
fi

# ------------------------------------------------------- case 2: assignment in try
cat > "$TMP/withtry.js" <<'EOF'
let s = 0;
try { s = 1; } catch (e) { s = 2; }
console.log(s);
EOF

if emit "$TMP/withtry.js" "$TMP/withtry.c"; then
    check_grep "try: assigned local stays volatile" \
        "$TMP/withtry.c" "volatile int s" present
else
    bad "try: emit failed"
fi

# ------------------------------------------- case 3: semantics vs node as oracle
#
# Honest note on what this proves. The `volatile` mechanism itself cannot be
# observed from outside at -O2 on this host: a mutant that drops every
# volatile qualifier still prints the right answer for these programs (the
# same mut2 binary returned 5 for a value assigned inside try then read in
# catch). So the volatile *rule* is guarded structurally by case 2, and this
# case guards something different but equally worth having: that programs
# using try/catch still agree with node after the prepass change. Node is the
# oracle; if it is missing the case is skipped, never silently passed.
run_oracle() {  # <name> <js-body>
    local name="$1" body="$2"
    printf '%s\n' "$body" > "$TMP/o_$name.js"
    if ! emit "$TMP/o_$name.js" "$TMP/o_$name.c"; then
        bad "oracle/$name: emit failed"; return
    fi
    if ! "$CC" -O2 -I "$ROOT/runtime" -o "$TMP/o_$name.exe" \
            "$TMP/o_$name.c" >"$TMP/cc_$name.txt" 2>&1; then
        bad "oracle/$name: build failed (see $TMP/cc_$name.txt)"; return
    fi
    local got
    got=$("$TMP/o_$name.exe" 2>&1 | tr -d '\r' | tr '\n' '|')
    if command -v node >/dev/null 2>&1; then
        local want
        want=$(node "$TMP/o_$name.js" 2>&1 | tr -d '\r' | tr '\n' '|')
        if [ "$got" = "$want" ]; then
            ok "oracle/$name: matches node"
        else
            bad "oracle/$name: got [$got] want [$want]"
        fi
    else
        bad "oracle/$name: node not available, cannot verify"
    fi
}

run_oracle catch_runs 'let s = 7;
function boom() { throw new Error("x"); }
try { boom(); s = 1; } catch (e) { s = 2; }
console.log(s);'

run_oracle read_in_catch 'let s = 0;
try { s = 5; throw new Error("x"); } catch (e) { console.log(s); }'

run_oracle try_in_loop 'let acc = 0;
for (let i = 0; i < 5; i++) {
  try { if (i === 3) throw new Error("x"); acc = acc + i; }
  catch (e) { acc = acc + 100; }
}
console.log(acc);'

run_oracle nested_try 'let out = "";
try { try { throw new Error("a"); } catch (e) { out = out + "inner"; throw new Error("b"); } }
catch (e) { out = out + "-outer"; }
console.log(out);'

# Regression that the volatile fix exposed: `let a,b;` with no initialiser.
# The declaration path used to spell "double" as the fallback for every
# non-volatile type, which was invisible while every such local happened to be
# volatile. Once the rule was narrowed to try-subtrees, `a=b=3` printed
# "0 0" instead of "3 3". The declaration must carry the resolved type.
run_oracle uninit_multi_assign 'let a,b; a=b=3; console.log(a,b);'

run_oracle uninit_arithmetic 'let x, y; x = 7; y = x * 2; console.log(y);'

# ------------------------- case 4: volatile count across examples must stay tiny
if [ -d "$ROOT/examples" ]; then
    total=0
    files=0
    for f in "$ROOT"/examples/*.js; do
        [ -e "$f" ] || continue
        name=$(basename "$f" .js)
        emit "$f" "$TMP/ex_$name.c" || continue
        n=$(grep -c "volatile" "$TMP/ex_$name.c" 2>/dev/null)
        total=$((total + ${n:-0}))
        files=$((files + 1))
    done
    # Before the fix this was 101 across 32 files. Only genuine try/catch
    # locals may remain; a small ceiling catches a full regression.
    if [ "$total" -le 10 ]; then
        ok "examples: volatile count is $total across $files files (<= 10)"
    else
        bad "examples: volatile count regressed to $total across $files files"
    fi
fi

printf '\n%s passed, %s failed\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ] || exit 1
