#!/bin/sh
# .mbcc (MochiBerry Compiled Code) + mbvm (MochiVM) checks.
#
#   mbjsc --mbcc  -> .mbcc C99 listing (gcc/clang/mcc/mochicc compilable)
#   mbvm          -> .mbc-only runner: --jit / --aot, --isolated / --no-isolated
#
# Run from the repository root:   sh tests/test_mbcc_mbvm.sh
set -u
EXE=""
[ -f mbjsc.exe ] && EXE=".exe"
MBJSC=${MBJSC:-./mbjsc$EXE}
MBVM=${MBVM:-./mbvm$EXE}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
fail=0

fail_msg() { echo "FAIL: $*"; fail=1; }
ok_msg()   { echo "ok: $*"; }

# ── fixture: acc(n) is in the MochiLLI subset, fib(n) is not (recursion) ──
cat >"$tmp/sample.js" <<'EOF'
function acc(n) { let s = 0; for (let i = 0; i < n; i++) { s = (s * 31 + i) % 1000003; } return s; }
function fib(n) { if (n < 2) return n; return fib(n - 1) + fib(n - 2); }
print('acc=' + acc(1000000), 'fib=' + fib(10));
EOF

"$MBJSC" -b -o "$tmp/sample.mbc" "$tmp/sample.js" || fail_msg "mbjsc -b failed"
test -s "$tmp/sample.mbc" || fail_msg "no .mbc produced"

# ── 1. .mbcc emission ────────────────────────────────────────────────────
"$MBJSC" --mbcc -o "$tmp/sample.mbcc" "$tmp/sample.js" || fail_msg "mbjsc --mbcc failed"
test -s "$tmp/sample.mbcc" || fail_msg "no .mbcc produced"
grep -q "MochiBerry Compiled Code (MBCC1)" "$tmp/sample.mbcc" || fail_msg ".mbcc banner missing"
grep -q "MBCC_OP_checked_add()" "$tmp/sample.mbcc" || fail_msg ".mbcc has no MochiLLI lowering (MBCC_OP_checked_add)"
grep -q "MBCC_OP_get_loc_check" "$tmp/sample.mbcc" || fail_msg ".mbcc has no MochiLLI lowering (get_loc_check)"
grep -q "mbcc_image\[" "$tmp/sample.mbcc" || fail_msg ".mbcc has no embedded bytecode image"
grep -q "mbcc.module @" "$tmp/sample.mbcc" || fail_msg ".mbcc has no MLIR-ish module record"
ok_msg ".mbcc emitted (banner, MochiLLI lowering, image, module record)"

# lowered count must be >= 1 (acc); fib/top-level stay bytecode-image
grep -q "lowered to native C" "$tmp/sample.mbcc" || fail_msg ".mbcc summary missing"
# the standalone runner must list acc as native-mlli
# ── 2. compile the .mbcc with the installed C compilers ──────────────────
if command -v gcc >/dev/null 2>&1; then
    gcc -x c -c "$tmp/sample.mbcc" -o "$tmp/sample_gcc.o" 2>"$tmp/gcc.err" \
        || { fail_msg "gcc -c .mbcc failed"; head -5 "$tmp/gcc.err"; }
    gcc -x c -DMBCC_MAIN -O2 "$tmp/sample.mbcc" -o "$tmp/sample_gcc.exe" 2>"$tmp/gcc2.err" \
        || { fail_msg "gcc -DMBCC_MAIN .mbcc failed"; head -5 "$tmp/gcc2.err"; }
    if [ -x "$tmp/sample_gcc.exe" ]; then
        out=$("$tmp/sample_gcc.exe" 1 1000000 2>&1)
        [ "$out" = "256782" ] || fail_msg "gcc-built .mbcc acc(1000000) = '$out' (want 256782)"
        out=$("$tmp/sample_gcc.exe" 1 10 2>&1)
        [ "$out" = "364560" ] || fail_msg "gcc-built .mbcc acc(10) = '$out' (want 364560)"
        "$tmp/sample_gcc.exe" | grep -q "native-mlli" || fail_msg "standalone .mbcc runner has no native-mlli entry"
        ok_msg "gcc: .mbcc -> object + standalone native runner (acc(1000000)=256782)"
    fi
else
    echo "skip: gcc not found"
fi

if [ -x "/c/Program Files/LLVM/bin/clang.exe" ] || command -v clang >/dev/null 2>&1; then
    CLANG=$(command -v clang 2>/dev/null || echo "/c/Program Files/LLVM/bin/clang.exe")
    MINGW="/c/Users/Administrator/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs.MCF.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe/mingw64"
    if "$CLANG" --target=x86_64-w64-mingw32 -isystem "$MINGW/include" -L"$MINGW/lib" \
        -x c -c "$tmp/sample.mbcc" -o "$tmp/sample_clang.o" >"$tmp/clang.log" 2>&1; then
        ok_msg "clang: .mbcc -> object"
    else
        fail_msg "clang -c .mbcc failed"; head -5 "$tmp/clang.log"
    fi
fi

MCC=/e/mochicc/mcc.exe
if [ -x "$MCC" ]; then
    cp "$tmp/sample.mbcc" "$tmp/sample_mcc.c"
    if "$MCC" "$tmp/sample_mcc.c" -ofmt obj -o "$tmp/sample_mcc.o" >"$tmp/mcc.log" 2>&1 \
        && [ -s "$tmp/sample_mcc.o" ]; then
        ok_msg "mcc: .mbcc -> object"
    else
        fail_msg "mcc .mbcc object failed"; head -5 "$tmp/mcc.log"
    fi
fi

MOCHICC=/e/mochicc/mochicc.exe
if [ -x "$MOCHICC" ]; then
    cp "$tmp/sample.mbcc" "$tmp/sample_mochicc.c"
    if "$MOCHICC" cc "$tmp/sample_mochicc.c" -o "$tmp/sample_mochicc.o" -c >"$tmp/mochicc.log" 2>&1 \
        && [ -s "$tmp/sample_mochicc.o" ]; then
        ok_msg "mochicc: .mbcc -> object"
    else
        fail_msg "mochicc .mbcc object failed"; head -5 "$tmp/mochicc.log"
    fi
fi

# ── 3. mbvm reads .mbc only ──────────────────────────────────────────────
if "$MBVM" "$tmp/sample.js" >"$tmp/js.out" 2>&1; then
    fail_msg "mbvm accepted a .js source file"
else
    grep -q "not a .mbc bytecode file" "$tmp/js.out" || fail_msg "mbvm rejection message missing"
    ok_msg "mbvm rejects non-.mbc input"
fi

out=$("$MBVM" "$tmp/sample.mbc" 2>&1)
[ "$out" = "acc=256782 fib=55" ] || fail_msg "mbvm .mbc output '$out' (want 'acc=256782 fib=55')"
ok_msg "mbvm r(.mbc) = $out"

# ── 4. --aot and --jit produce identical results ─────────────────────────
out_aot=$("$MBVM" --aot "$tmp/sample.mbc" 2>&1)
out_jit=$("$MBVM" --jit "$tmp/sample.mbc" 2>&1)
[ "$out_aot" = "$out" ] || fail_msg "mbvm --aot output '$out_aot' differs"
[ "$out_jit" = "$out" ] || fail_msg "mbvm --jit output '$out_jit' differs"
ok_msg "mbvm --aot and --jit agree with the image run"

# ── 5. --mochilli modes agree ────────────────────────────────────────────
for m in full off auto; do
    o=$("$MBVM" --mochilli=$m "$tmp/sample.mbc" 2>&1)
    [ "$o" = "$out" ] || fail_msg "mbvm --mochilli=$m output '$o' differs"
done
ok_msg "mbvm --mochilli=full|off|auto agree"

# ── 6. isolated vs non-isolated ──────────────────────────────────────────
cat >"$tmp/iso_a.js" <<'EOF'
globalThis.shared = 41; print("a set shared");
EOF
cat >"$tmp/iso_b.js" <<'EOF'
print("b sees: " + (typeof globalThis.shared === "undefined" ? "nothing" : globalThis.shared));
EOF
"$MBJSC" -b -o "$tmp/iso_a.mbc" "$tmp/iso_a.js" || fail_msg "compile iso_a"
"$MBJSC" -b -o "$tmp/iso_b.mbc" "$tmp/iso_b.js" || fail_msg "compile iso_b"
share=$("$MBVM" "$tmp/iso_a.mbc" "$tmp/iso_b.mbc" 2>&1)
echo "$share" | grep -q "b sees: 41" || fail_msg "non-isolated run does not share globals: $share"
ok_msg "mbvm --no-isolated (default) shares globals across .mbc inputs"
iso=$("$MBVM" --isolated "$tmp/iso_a.mbc" "$tmp/iso_b.mbc" 2>&1)
echo "$iso" | grep -q "b sees: nothing" || fail_msg "isolated run leaked globals: $iso"
ok_msg "mbvm --isolated gives every .mbc its own runtime/arena/context"
# both modes must still run the first module
echo "$iso" | grep -q "a set shared" || fail_msg "isolated run did not execute first module"

# ── 7. help mentions the new surface ────────────────────────────────────
"$MBVM" --help 2>&1 | grep -q -- "--jit" || fail_msg "mbvm --help has no --jit"
"$MBVM" --help 2>&1 | grep -q -- "--aot" || fail_msg "mbvm --help has no --aot"
"$MBVM" --help 2>&1 | grep -q -- "--isolated" || fail_msg "mbvm --help has no --isolated"
"$MBVM" --help 2>&1 | grep -q -- "--no-isolated" || fail_msg "mbvm --help has no --no-isolated"
"$MBJSC" --help 2>&1 | grep -q -- "--mbcc" || fail_msg "mbjsc --help has no --mbcc"

if [ "$fail" = 0 ]; then
    echo "ALL MBCC/MBVM TESTS PASSED"
else
    echo "MBCC/MBVM TESTS FAILED"
fi
exit $fail
