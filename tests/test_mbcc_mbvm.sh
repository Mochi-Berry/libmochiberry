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
# native runners get .exe only on Windows hosts
NATIVE_EXE=""
case "$(uname -s 2>/dev/null)" in MINGW*|MSYS*|CYGWIN*) NATIVE_EXE=".exe";; esac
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
function addf(x) { return x + 1.5; }
print('acc=' + acc(1000000), 'fib=' + fib(10), 'f=' + addf(2));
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
grep -q "mbcc.stats" "$tmp/sample.mbcc" || fail_msg ".mbcc has no stats record"
grep -q "fnv1a32" "$tmp/sample.mbcc" || fail_msg ".mbcc has no image fnv1a fingerprint"
grep -q "closures = " "$tmp/sample.mbcc" || fail_msg ".mbcc per-function record lacks closures"
grep -q "mbcc.func @acc" "$tmp/sample.mbcc" || fail_msg ".mbcc does not label functions with JS names (@acc)"
grep -q "symbol = mbcc_fn_acc" "$tmp/sample.mbcc" || fail_msg ".mbcc has no mbcc_fn_acc symbol"
grep -q "mbcc.func @fib" "$tmp/sample.mbcc" || fail_msg ".mbcc does not label @fib"
grep -q "mbcc.ops    : " "$tmp/sample.mbcc" || fail_msg ".mbcc has no MochiLLI opcode histogram"
grep -q "checked_add x" "$tmp/sample.mbcc" || fail_msg ".mbcc opcode histogram lacks checked_add"
ok_msg ".mbcc emitted (banner, JS names @acc/@fib, MochiLLI lowering, ops histogram, image)"
# decoded bytecode listing for the non-lowered functions
if grep -q "1.5" "$tmp/sample.mbcc"; then
    ok_msg ".mbcc bytecode listing decodes constant-pool values (1.5)"
else
    fail_msg ".mbcc bytecode listing does not decode constant-pool values (no 1.5)"
fi
if grep -q -- "-> [0-9]" "$tmp/sample.mbcc"; then
    ok_msg ".mbcc bytecode listing resolves branch targets (-> target)"
else
    fail_msg ".mbcc bytecode listing has no resolved branch targets"
fi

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
[ "$out" = "acc=256782 fib=55 f=3.5" ] || fail_msg "mbvm .mbc output '$out' (want 'acc=256782 fib=55 f=3.5')"
ok_msg "mbvm r(.mbc) = $out"

# ── 3b. mbvm --info / --emit-mbcc / --version / --verbose ────────────────
info=$("$MBVM" --info "$tmp/sample.mbc" 2>&1)
echo "$info" | grep -q "MochiLLI-native" || fail_msg "mbvm --info has no MochiLLI-native count: $info"
echo "$info" | grep -q "fnv1a32" || fail_msg "mbvm --info has no fnv1a32"
echo "$info" | grep -q "native-mlli" || fail_msg "mbvm --info does not mark native-mlli functions"
echo "$info" | grep -q "@acc" || fail_msg "mbvm --info does not show the JS name @acc"
ok_msg "mbvm --info reports the module without running it"

"$MBVM" --emit-mbcc "$tmp/from_mbc.mbcc" "$tmp/sample.mbc" 2>"$tmp/emit.err" \
    || fail_msg "mbvm --emit-mbcc failed: $(cat "$tmp/emit.err")"
grep -q "MochiBerry Compiled Code (MBCC1)" "$tmp/from_mbc.mbcc" || fail_msg "--emit-mbcc output has no banner"
grep -q "MBCC_OP_checked_add()" "$tmp/from_mbc.mbcc" || fail_msg "--emit-mbcc output has no MochiLLI lowering"
grep -q "mbcc.func @acc" "$tmp/from_mbc.mbcc" || fail_msg "--emit-mbcc output lost the JS function name @acc"
if command -v gcc >/dev/null 2>&1; then
    gcc -x c -DMBCC_MAIN -O2 "$tmp/from_mbc.mbcc" -o "$tmp/from_mbc.exe" 2>"$tmp/from_mbc.err" \
        || { fail_msg "gcc failed on --emit-mbcc output"; head -5 "$tmp/from_mbc.err"; }
    v=$("$tmp/from_mbc.exe" 1 1000000 2>&1)
    [ "$v" = "256782" ] || fail_msg "--emit-mbcc -> native acc(1000000) = '$v' (want 256782)"
fi
ok_msg "mbvm --emit-mbcc assembles .mbc -> compilable .mbcc with working native acc"

# one-shot pipeline: --emit-mbcc + --native / --obj (+ --cc)
if command -v gcc >/dev/null 2>&1; then
    "$MBVM" --emit-mbcc "$tmp/pipe.mbcc" --native "$tmp/sample.mbc" >"$tmp/pipe.out" 2>"$tmp/pipe.err" \
        || { fail_msg "mbvm --emit-mbcc --native failed"; tail -5 "$tmp/pipe.err"; }
    test -s "$tmp/pipe.mbcc" || fail_msg "--native pipeline produced no .mbcc"
    test -x "$tmp/pipe$NATIVE_EXE" || fail_msg "--native pipeline produced no runner .exe"
    v=$("$tmp/pipe$NATIVE_EXE" 1 1000000 2>&1)
    [ "$v" = "256782" ] || fail_msg "--native runner acc(1000000) = '$v' (want 256782)"
    ok_msg "mbvm --emit-mbcc --native builds a working standalone MochiLLI runner"
    # second --native run must hit the cache and still produce a working runner
    "$MBVM" --emit-mbcc "$tmp/pipe.mbcc" --native "$tmp/sample.mbc" >/dev/null 2>"$tmp/pipe2.err" \
        || { fail_msg "--native cache-hit run failed"; tail -5 "$tmp/pipe2.err"; }
    grep -q -- "--native cache hit" "$tmp/pipe2.err" || fail_msg "second --native run did not hit cache: $(cat "$tmp/pipe2.err")"
    v=$("$tmp/pipe$NATIVE_EXE" 1 1000000 2>&1)
    [ "$v" = "256782" ] || fail_msg "cached --native runner acc(1000000) = '$v'"
    # --no-cache must bypass the cache
    "$MBVM" --no-cache --emit-mbcc "$tmp/pipe.mbcc" --native "$tmp/sample.mbc" >/dev/null 2>"$tmp/pipe3.err" \
        || { fail_msg "--native --no-cache failed"; tail -5 "$tmp/pipe3.err"; }
    grep -q -- "cache hit" "$tmp/pipe3.err" && fail_msg "--native --no-cache still hit cache"
    ok_msg "mbvm --native cache hit + --no-cache bypass"

    "$MBVM" --emit-mbcc "$tmp/pobj.mbcc" --obj --cc gcc "$tmp/sample.mbc" >/dev/null 2>"$tmp/pobj.err" \
        || { fail_msg "mbvm --emit-mbcc --obj --cc gcc failed"; tail -5 "$tmp/pobj.err"; }
    test -s "$tmp/pobj.o" || fail_msg "--obj --cc gcc produced no object"
    "$MBVM" --emit-mbcc "$tmp/pobj.mbcc" --obj --cc gcc "$tmp/sample.mbc" >/dev/null 2>"$tmp/pobj2.err" \
        || { fail_msg "--obj cache-hit run failed"; tail -5 "$tmp/pobj2.err"; }
    grep -q -- "--obj cache hit" "$tmp/pobj2.err" || fail_msg "second --obj run did not hit cache: $(cat "$tmp/pobj2.err")"
    "$MBVM" --no-cache --emit-mbcc "$tmp/pobj.mbcc" --obj --cc gcc "$tmp/sample.mbc" >/dev/null 2>"$tmp/pobj3.err" \
        || { fail_msg "--obj --no-cache failed"; tail -5 "$tmp/pobj3.err"; }
    grep -q -- "cache hit" "$tmp/pobj3.err" && fail_msg "--obj --no-cache still hit cache"
    ok_msg "mbvm --emit-mbcc --obj --cc gcc (+ cache hit, --no-cache)"
fi
if [ -x /e/mochicc/mcc.exe ]; then
    "$MBVM" --emit-mbcc "$tmp/pmcc.mbcc" --obj --cc mcc "$tmp/sample.mbc" >/dev/null 2>"$tmp/pmcc.err" \
        || { fail_msg "mbvm --emit-mbcc --obj --cc mcc failed"; tail -5 "$tmp/pmcc.err"; }
    test -s "$tmp/pmcc.o" || fail_msg "--obj --cc mcc produced no object"
    ok_msg "mbvm --emit-mbcc --obj --cc mcc"
    cp "$tmp/sample.mbcc" "$tmp/mcc_native.mbcc"
    "$MBVM" --native --cc mcc "$tmp/mcc_native.mbcc" >/dev/null 2>"$tmp/mcc_native.err" \
        || { fail_msg "mbvm --native --cc mcc failed"; tail -5 "$tmp/mcc_native.err"; }
    v=$("$tmp/mcc_native.exe" 1 1000000 2>&1)
    [ "$v" = "256782" ] || fail_msg "mcc native runner acc(1000000) = '$v'"
    ok_msg "mbvm --native --cc mcc builds and runs a native runner"
fi
if [ -x /e/mochicc/mochicc.exe ]; then
    "$MBVM" --emit-mbcc "$tmp/pmochicc.mbcc" --obj --cc mochicc "$tmp/sample.mbc" >/dev/null 2>"$tmp/pmochicc.err" \
        || { fail_msg "mbvm --emit-mbcc --obj --cc mochicc failed"; tail -5 "$tmp/pmochicc.err"; }
    test -s "$tmp/pmochicc.o" || fail_msg "--obj --cc mochicc produced no object"
    ok_msg "mbvm --emit-mbcc --obj --cc mochicc"
    cp "$tmp/sample.mbcc" "$tmp/mochicc_native.mbcc"
    "$MBVM" --native --cc mochicc "$tmp/mochicc_native.mbcc" >/dev/null 2>"$tmp/mochicc_native.err" \
        || { fail_msg "mbvm --native --cc mochicc failed"; tail -5 "$tmp/mochicc_native.err"; }
    v=$("$tmp/mochicc_native.exe" 1 1000000 2>&1)
    [ "$v" = "256782" ] || fail_msg "mochicc native runner acc(1000000) = '$v'"
    ok_msg "mbvm --native --cc mochicc builds and runs a native runner"
fi
# --native without --emit-mbcc: default out path <name>.mbcc next to the .mbc
if command -v gcc >/dev/null 2>&1; then
    cp "$tmp/sample.mbc" "$tmp/auto.mbc"
    "$MBVM" --native "$tmp/auto.mbc" >/dev/null 2>"$tmp/auto.err" \
        || { fail_msg "mbvm --native default-path failed"; tail -5 "$tmp/auto.err"; }
    test -s "$tmp/auto.mbcc" || fail_msg "--native default path produced no .mbcc"
    test -x "$tmp/auto$NATIVE_EXE" || fail_msg "--native default path produced no runner"
    v=$("$tmp/auto$NATIVE_EXE" 1 1000000 2>&1)
    [ "$v" = "256782" ] || fail_msg "auto runner acc(1000000) = '$v' (want 256782)"
    ok_msg "mbvm --native defaults to <name>.mbcc + <name>.exe"
fi
# engine AOT binary: slow (compiles the engine sources), opt-in
if [ "${MBCC_TEST_ENGINE:-0}" = "1" ] && command -v gcc >/dev/null 2>&1; then
    "$MBVM" --emit-mbcc "$tmp/aot.mbcc" --engine --run "$tmp/sample.mbc" >"$tmp/aot.out" 2>"$tmp/aot.err" \
        || { fail_msg "mbvm --emit-mbcc --engine --run failed"; tail -5 "$tmp/aot.err"; }
    test -x "$tmp/aot-engine.exe" || fail_msg "--engine produced no binary"
    eout=$(cat "$tmp/aot.out")
    [ "$eout" = "acc=256782 fib=55 f=3.5" ] || fail_msg "engine AOT --run output '$eout' (want 'acc=256782 fib=55 f=3.5')"
    ok_msg "mbvm --emit-mbcc --engine --run builds + runs the engine AOT binary"
    # second run must hit the engine cache (no recompile) and still execute
    "$MBVM" --emit-mbcc "$tmp/aot.mbcc" --engine --run "$tmp/sample.mbc" >"$tmp/aot2.out" 2>"$tmp/aot2.err" \
        || { fail_msg "engine cache-hit run failed"; tail -5 "$tmp/aot2.err"; }
    grep -q "cache hit" "$tmp/aot2.err" || fail_msg "second --engine run did not hit the cache: $(cat "$tmp/aot2.err")"
    eout2=$(cat "$tmp/aot2.out")
    [ "$eout2" = "$eout" ] || fail_msg "cached engine run output '$eout2' differs"
    ok_msg "mbvm --engine cache hit skips recompiling and still runs"
    # --no-cache forces a rebuild marker path (checked via verbose command echo)
    if "$MBVM" --verbose --no-cache --engine --emit-mbcc "$tmp/aot.mbcc" "$tmp/sample.mbc" >/dev/null 2>"$tmp/aot3.err"; then
        grep -q "cache hit" "$tmp/aot3.err" && fail_msg "--no-cache still reported a cache hit"
        ok_msg "mbvm --engine --no-cache forces a rebuild"
    else
        fail_msg "mbvm --engine --no-cache failed: $(tail -3 "$tmp/aot3.err")"
    fi
else
    echo "skip: mbvm --engine AOT build (set MBCC_TEST_ENGINE=1 to run)"
fi

# --emit-mbcc - writes the listing to stdout
"$MBVM" --emit-mbcc - "$tmp/sample.mbc" >"$tmp/stdout.mbcc" 2>"$tmp/stdout.err" \
    || fail_msg "mbvm --emit-mbcc - failed: $(cat "$tmp/stdout.err")"
grep -q "MochiBerry Compiled Code (MBCC1)" "$tmp/stdout.mbcc" || fail_msg "--emit-mbcc - did not write .mbcc to stdout"
ok_msg "mbvm --emit-mbcc - writes the .mbcc to stdout"

# ── 3c. .mbcc as a first-class input: run, -> .mbc, -> native/.S/ELF ─────
grep -q "mbcc.opt" "$tmp/sample.mbcc" || fail_msg ".mbcc has no mbcc.opt optimizer record"
grep -q "mbcc.tiers" "$tmp/sample.mbcc" || fail_msg ".mbcc has no mbcc.tiers record"
o=$("$MBVM" "$tmp/sample.mbcc" 2>&1)
[ "$o" = "$out" ] || fail_msg "mbvm .mbcc output '$o' (want '$out')"
ok_msg "mbvm runs a .mbcc directly through its embedded image"

"$MBVM" --emit-mbc "$tmp/from_mbcc.mbc" "$tmp/sample.mbcc" >/dev/null 2>"$tmp/emb.err" \
    || { fail_msg "mbvm --emit-mbc failed"; cat "$tmp/emb.err"; }
cmp -s "$tmp/sample.mbc" "$tmp/from_mbcc.mbc" || fail_msg "--emit-mbc image differs from original .mbc"
ok_msg "mbvm --emit-mbc extracts the exact bytecode image from .mbcc"
if command -v gcc >/dev/null 2>&1; then
    rm -f "$tmp/combo.mbc" "$tmp/named.mbcc" "$tmp/named$NATIVE_EXE"
    cp "$tmp/sample.mbcc" "$tmp/named.mbcc"
    "$MBVM" --emit-mbc "$tmp/combo.mbc" --native "$tmp/named.mbcc" >/dev/null 2>"$tmp/combo.err" \
        || { fail_msg "combined --emit-mbc --native failed"; tail -5 "$tmp/combo.err"; }
    test -s "$tmp/combo.mbc" || fail_msg "combined pipeline produced no .mbc"
    test -x "$tmp/named$NATIVE_EXE" || fail_msg "combined pipeline produced no native exe"
    v=$("$tmp/named$NATIVE_EXE" 1 1000000 2>&1)
    [ "$v" = "256782" ] || fail_msg "combined native runner acc(1000000) = '$v'"
    ok_msg "one mbvm call emits both .mbc and native runner from .mbcc"
fi

"$MBVM" --info "$tmp/sample.mbcc" 2>&1 | grep -q "MochiLLI-native" \
    || fail_msg "mbvm --info does not accept .mbcc"
ok_msg "mbvm --info accepts .mbcc"

# module program: import source/defer + text/bytes attributes must survive
# bytecode serialization and run through mbvm.
mkdir -p "$tmp/modattr"
printf 'export const s = 1;\n' > "$tmp/modattr/mod_source.mjs"
printf 'export const v = 99;\n' > "$tmp/modattr/mod_defer.mjs"
printf 'hello\n' > "$tmp/modattr/mod_text.txt"
printf '\000\001\377' > "$tmp/modattr/mod_bytes.bin"
cat > "$tmp/modattr/mod_main.mjs" <<'EOF'
import source src from "./mod_source.mjs";
import defer * as dns from "./mod_defer.mjs";
import txt from "./mod_text.txt" with { type: "text" };
import bytes from "./mod_bytes.bin" with { type: "bytes" };
print(txt.trim() + "|" + Array.from(bytes).join(",") + "|" + dns.v + "|" + Object.prototype.toString.call(src));
EOF
"$MBJSC" -b -m -o "$tmp/modattr/mod_main.mbc" "$tmp/modattr/mod_main.mjs" \
    || fail_msg "mbjsc -b -m failed on module with attributes"
mout=$("$MBVM" "$tmp/modattr/mod_main.mbc" 2>&1)
[ "$mout" = "hello|0,1,255|99|[object ModuleSource]" ] \
    || fail_msg "mbvm module output '$mout' (want text|bytes|defer|source)"
ok_msg "mbvm runs module bytecode (import source/defer + text/bytes attributes)"

if command -v gcc >/dev/null 2>&1; then
    cp "$tmp/sample.mbcc" "$tmp/native_in.mbcc"
    "$MBVM" --native "$tmp/native_in.mbcc" >/dev/null 2>"$tmp/nat2.err" \
        || { fail_msg "mbvm --native .mbcc failed"; tail -5 "$tmp/nat2.err"; }
    v=$("$tmp/native_in$NATIVE_EXE" 1 1000000 2>&1)
    [ "$v" = "256782" ] || fail_msg "mbvm --native .mbcc acc(1000000) = '$v'"
    ok_msg "mbvm --native builds a host runner from .mbcc"
    "$MBVM" --asm "$tmp/native_in.mbcc" >/dev/null 2>"$tmp/asm.err" \
        || { fail_msg "mbvm --asm failed"; tail -5 "$tmp/asm.err"; }
    test -s "$tmp/native_in.S" || fail_msg "mbvm --asm produced no .S"
    gcc -c "$tmp/native_in.S" -o "$tmp/native_in_asm.o" 2>"$tmp/asmcc.err" \
        || { fail_msg "gcc cannot assemble the emitted .S"; head -5 "$tmp/asmcc.err"; }
    ok_msg "mbvm --asm emits .S that gcc can assemble"
    if "$MBVM" --llvm "$tmp/native_in.mbcc" >/dev/null 2>"$tmp/llvm.err"; then
        test -s "$tmp/native_in.ll" || fail_msg "mbvm --llvm produced no .ll"
        grep -q "define.*@main" "$tmp/native_in.ll" || fail_msg "LLVM IR lacks @main"
        ok_msg "mbvm --llvm emits LLVM IR"
    else
        grep -q "needs clang" "$tmp/llvm.err" && echo "skip: mbvm --llvm (no clang)" \
            || { fail_msg "mbvm --llvm failed"; tail -5 "$tmp/llvm.err"; }
    fi
else
    echo "skip: mbvm --native/--asm .mbcc (no gcc)"
fi

"$MBVM" --target x86_64-linux --native "$tmp/sample.mbcc" >/dev/null 2>"$tmp/lin.err"
if [ $? -eq 0 ]; then
    magic=$(head -c 4 "$tmp/sample" | od -An -tx1 | tr -d ' \n')
    [ "$magic" = "7f454c46" ] || fail_msg "cross native is not ELF (magic=$magic)"
    ok_msg "mbvm --target x86_64-linux --native app.mbcc emits an ELF executable"
else
    grep -q "needs zig" "$tmp/lin.err" && echo "skip: cross ELF from .mbcc (no zig)" \
        || { fail_msg "cross ELF from .mbcc failed"; tail -5 "$tmp/lin.err"; }
fi

"$MBVM" --version 2>&1 | grep -q "MochiVM (mbvm) version" || fail_msg "mbvm --version missing"
"$MBVM" --verbose "$tmp/sample.mbc" 2>"$tmp/vb.err" >/dev/null
 grep -q "mode=image" "$tmp/vb.err" || fail_msg "mbvm --verbose has no mode line: $(cat "$tmp/vb.err")"
"$MBVM" --verbose --jit --isolated "$tmp/sample.mbc" 2>"$tmp/vb2.err" >/dev/null
 grep -q "mode=jit runtime=isolated" "$tmp/vb2.err" || fail_msg "mbvm --verbose --jit --isolated mode line wrong: $(cat "$tmp/vb2.err")"
ok_msg "mbvm --version and --verbose report mode/runtime"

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
"$MBVM" --help 2>&1 | grep -q -- "--obj" || fail_msg "mbvm --help has no --obj"
"$MBVM" --help 2>&1 | grep -q -- "--native" || fail_msg "mbvm --help has no --native"
"$MBVM" --help 2>&1 | grep -q -- "--cc" || fail_msg "mbvm --help has no --cc"
"$MBVM" --help 2>&1 | grep -q -- "--engine" || fail_msg "mbvm --help has no --engine"
"$MBVM" --help 2>&1 | grep -q -- "--run" || fail_msg "mbvm --help has no --run"
"$MBVM" --help 2>&1 | grep -q -- "--no-cache" || fail_msg "mbvm --help has no --no-cache"
"$MBVM" --help 2>&1 | grep -q -- "--emit-mbc" || fail_msg "mbvm --help has no --emit-mbc"
"$MBVM" --help 2>&1 | grep -q -- "--asm" || fail_msg "mbvm --help has no --asm"
"$MBVM" --help 2>&1 | grep -q -- "--target" || fail_msg "mbvm --help has no --target"
if "$MBVM" --run "$tmp/sample.mbc" >"$tmp/runbad.out" 2>&1; then
    fail_msg "--run without --native/--engine was accepted"
else
    grep -q -- "--run needs --native or --engine" "$tmp/runbad.out" || fail_msg "--run validation message missing"
    ok_msg "mbvm --run requires --native or --engine"
fi
"$MBJSC" --help 2>&1 | grep -q -- "--mbcc" || fail_msg "mbjsc --help has no --mbcc"

# ── 7b. MBC1 container: magic, legacy raw, damaged rejection ─────────────
head -c 4 "$tmp/sample.mbc" | grep -q "MBC1" || fail_msg ".mbc has no MBC1 container magic"
"$MBVM" --info "$tmp/sample.mbc" 2>&1 | grep -q "container: MBC1 sectioned" \
    || fail_msg "mbvm --info does not report MBC1 container"
# legacy raw payload = container minus 48-byte prefix; must still run
dd if="$tmp/sample.mbc" of="$tmp/legacy.mbc" bs=1 skip=48 2>/dev/null
out=$("$MBVM" "$tmp/legacy.mbc" 2>&1)
[ "$out" = "acc=256782 fib=55 f=3.5" ] || fail_msg "legacy raw .mbc output '$out'"
"$MBVM" --emit-mbc "$tmp/upgraded.mbc" "$tmp/legacy.mbc" 2>/dev/null \
    || fail_msg "--emit-mbc legacy upgrade failed"
cmp -s "$tmp/sample.mbc" "$tmp/upgraded.mbc" || fail_msg "legacy upgrade != original MBC1 container"
# damaged containers are rejected before execution
cp "$tmp/sample.mbc" "$tmp/corrupt.mbc"; printf '\377' | dd of="$tmp/corrupt.mbc" bs=1 seek=60 conv=notrunc 2>/dev/null
if "$MBVM" "$tmp/corrupt.mbc" >"$tmp/corrupt.out" 2>&1; then
    fail_msg "mbvm ran CRC-corrupt MBC1 container"
else
    grep -q "invalid MBC1 container" "$tmp/corrupt.out" || fail_msg "corrupt MBC1 error message missing"
fi
cp "$tmp/sample.mbc" "$tmp/trailing.mbc"; printf 'X' >>"$tmp/trailing.mbc"
if "$MBVM" "$tmp/trailing.mbc" >"$tmp/trailing.out" 2>&1; then
    fail_msg "mbvm ran MBC1 container with trailing bytes"
fi
ok_msg "MBC1 container: magic+info, legacy raw runs, upgrade identical, corrupt/trailing rejected"

# ── 8. scripts/mbcc.sh driver ───────────────────────────────────────────
if [ -f scripts/mbcc.sh ] && command -v gcc >/dev/null 2>&1; then
    MBJSC="$MBJSC" sh scripts/mbcc.sh "$tmp/sample.js" --out "$tmp/drv.mbcc" --obj >"$tmp/drv.log" 2>&1 \
        || { fail_msg "scripts/mbcc.sh failed"; tail -5 "$tmp/drv.log"; }
    test -s "$tmp/drv.mbcc" || fail_msg "scripts/mbcc.sh produced no .mbcc"
    test -s "$tmp/drv.o" || fail_msg "scripts/mbcc.sh --obj produced no object"
    ok_msg "scripts/mbcc.sh emits .mbcc and compiles the object"
else
    echo "skip: scripts/mbcc.sh (no gcc)"
fi

if [ "$fail" = 0 ]; then
    echo "ALL MBCC/MBVM TESTS PASSED"
else
    echo "MBCC/MBVM TESTS FAILED"
fi
exit $fail
