#!/usr/bin/env bash
# tests/run.sh — the JS-equivalence gate for cmochicode.
#
# For every sample:
#   1. transpile JS -> C            (cmochi.exe)
#   2. compile at -O2 and at -O3    (gcc -std=c99)
#   3. run both binaries, capture stdout + exit status
#   4. run the sample under node, capture stdout + exit status
#   5. diff  (a difference is a blocker: the optimization is not shipped)
#
# The C programs write CRLF on Windows (text-mode stdout); lone CRs are
# stripped before comparing, so the comparison is about semantics, not the
# platform's line ending.
#
# Reported per sample: PASS/FAIL at each -O level, generated C line count, ms.
#
#   bash tests/run.sh
#   SAMPLES="tests/samples/a.js" bash tests/run.sh
#
# Exit status: 0 when every sample matches node at both -O levels.
set -u
cd "$(dirname "$0")/.." || exit 1

CC=${CC:-gcc}
BUILD=${BUILD:-build/tests}
OPTS=${OPTS:-"-O2 -O3"}
CFLAGS=${CFLAGS:-"-std=c99 -s -I runtime"}
mkdir -p "$BUILD"

if [ ! -x ./cmochi.exe ]; then
    echo "tests: build the compiler first: make cmochi" >&2
    exit 2
fi
if ! command -v node >/dev/null 2>&1; then
    echo "tests: node is required as the reference implementation" >&2
    exit 2
fi

now_ns() {
    local t
    t=$(date +%s%N 2>/dev/null) || t=""
    case "$t" in ''|*[!0-9]*) echo 0 ;; *) echo "$t" ;; esac
}

# strip CR so Windows text-mode output compares equal to node's LF
norm() { tr -d '\r' < "$1" > "$2"; }

SAMPLES=${SAMPLES:-"examples/*.js tests/samples/*.js"}
pass=0; fail=0; total=0; failed_list=""

printf '%-30s %-4s %-4s %6s %7s %7s\n' SAMPLE O2 O3 LINES MS_O2 MS_O3
printf '%-30s %-4s %-4s %6s %7s %7s\n' ------------------------------ -- -- ------ ------- -------

for f in $SAMPLES; do
    [ -f "$f" ] || continue
    base=$(basename "$f" .js)
    total=$((total + 1))
    cfile="$BUILD/$base.c"

    if ! ./cmochi.exe "$f" -o "$cfile" >/dev/null 2>"$BUILD/$base.cmc.log"; then
        printf '%-30s %s\n' "$base" "TRANSPILE-FAIL"
        fail=$((fail + 1)); failed_list="$failed_list $base(transpile)"; continue
    fi
    lines=$(wc -l < "$cfile" | tr -d ' ')

    node "$f" >"$BUILD/$base.node.raw" 2>"$BUILD/$base.node.err"
    node_rc=$?
    norm "$BUILD/$base.node.raw" "$BUILD/$base.node.out"

    row_ok=1
    o2_res="-"; o3_res="-"; ms_o2=0; ms_o3=0
    for opt in $OPTS; do
        bin="$BUILD/$base$opt.exe"
        if ! $CC $CFLAGS "$opt" "$cfile" -o "$bin" -lm >"$BUILD/$base$opt.gcc.log" 2>&1; then
            case "$opt" in -O2) o2_res="CC-ERR";; -O3) o3_res="CC-ERR";; esac
            row_ok=0; continue
        fi
        t0=$(now_ns)
        "$bin" >"$BUILD/$base$opt.raw" 2>"$BUILD/$base$opt.err"
        rc=$?
        t1=$(now_ns)
        ms=0
        if [ "$t0" -gt 0 ] && [ "$t1" -ge "$t0" ]; then ms=$(( (t1 - t0) / 1000000 )); fi
        norm "$BUILD/$base$opt.raw" "$BUILD/$base$opt.out"
        res="ok"
        if [ "$rc" -ne "$node_rc" ]; then res="RC:$rc"; row_ok=0; fi
        if ! cmp -s "$BUILD/$base$opt.out" "$BUILD/$base.node.out"; then res="DIFF"; row_ok=0; fi
        case "$opt" in
            -O2) o2_res="$res"; ms_o2=$ms;;
            -O3) o3_res="$res"; ms_o3=$ms;;
        esac
    done

    printf '%-30s %-4s %-4s %6s %7s %7s\n' "$base" "$o2_res" "$o3_res" "$lines" "$ms_o2" "$ms_o3"
    if [ "$row_ok" -eq 1 ]; then pass=$((pass + 1));
    else fail=$((fail + 1)); failed_list="$failed_list $base"; fi
done

echo
echo "samples: $total   pass: $pass   fail: $fail"
if [ "$fail" -ne 0 ]; then
    echo "FAILED:$failed_list"
    exit 1
fi
echo "OK: every sample matches node at $OPTS"
