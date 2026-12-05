#!/bin/bash
# build_delta.sh — rebuild mbjs.exe from the CURRENT sources of the changed
# translation units only (mbjs-repl.c, mbjs-cli.c, mbjs.c), linking against
# the frozen object archive in build/ (the same objects the production
# build_manual/mbjs.exe was linked from). Keeps the engine state identical
# to the shipped binary while shipping the REPL/strictness/version delta.
#
# usage: ./build_delta.sh [outdir]
set -euo pipefail
cd "$(dirname "$0")"

OUT=${1:-build_delta}
GCC=/c/Users/Administrator/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs.MCF.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe/mingw64/bin/gcc.exe
WLDIR=/c/Users/Administrator/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs.MCF.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe/mingw64/bin
export PATH="$WLDIR:$PATH"
export TMPDIR=E:/tmp/mochiberry_tmp TEMP=E:/tmp/mochiberry_tmp TMP=E:/tmp/mochiberry_tmp
mkdir -p /e/tmp/mochiberry_tmp "$OUT"

CFLAGS="-O2 -g -std=gnu11 -D_GNU_SOURCE -I."

pids=()
# Always delete the target .o first: a failed compile must never leave a
# stale object that silently links into the new binary (that is how a bad
# patch shipped with an unchanged binary size).
for f in mbjs-repl mbjs-cli; do
    echo "[i] rebuild $f.c"
    rm -f "$OUT/$f.o"
    "$GCC" $CFLAGS -c "$f.c" -o "$OUT/$f.o" &
    pids+=($!)
done
for f in mbjs mbjs-libc; do
    if [ ! -f "$OUT/$f.o" ] || [ "$f.c" -nt "$OUT/$f.o" ] || [ builtin-bootprelude.h -nt "$OUT/$f.o" ] || [ mbts.h -nt "$OUT/$f.o" ] || [ mbjs.h -nt "$OUT/$f.o" ] || [ mbjs-version.h -nt "$OUT/$f.o" ]; then
        echo "[i] rebuild $f.c (slow TU)"
        rm -f "$OUT/$f.o"
        "$GCC" $CFLAGS -c "$f.c" -o "$OUT/$f.o" &
        pids+=($!)
    fi
done
# Engine TUs whose objects live in the prebuilt build/ archive (the mbts
# stripper umbrella: mbts.c #includes mbts_strip.c; the --superset flag
# handler). Without this block, source edits there NEVER reach the binary --
# the stale build/*.o silently links in.
for f in mbts; do
    if [ ! -f "build/$f.o" ] || [ "$f.c" -nt "build/$f.o" ] || [ mbts.h -nt "build/$f.o" ] || [ mbjs.h -nt "build/$f.o" ]; then
        echo "[i] rebuild $f.c (archive TU)"
        rm -f "build/$f.o"
        "$GCC" $CFLAGS -c "$f.c" -o "build/$f.o" &
        pids+=($!)
    fi
done

"$GCC" $CFLAGS -c gen/standalone.c -o "$OUT/standalone.o" &
pids+=($!)
for p in "${pids[@]}"; do
    wait "$p" || { echo "[FAIL] compile exited non-zero (see warnings above)"; exit 1; }
done

# archive: frozen engine objects from build/, plus the rebuilt mbjs.o/mbjs-libc.o
LIBSRC="dtoa libregexp libunicode mbjs mbjs-libc mbjs-mem mbts mbjs-superset mbjs-inline mbjs-jit mbjs-llvm mbjs-mulch mbjs-opt mbjs-routine mbvm"
rm -f "$OUT/libmbjs.a"
ar rcs "$OUT/libmbjs.a" $(for f in $LIBSRC; do case "$f" in mbjs|mbjs-libc) echo "$OUT/$f.o";; *) echo "build/$f.o";; esac; done)

"$GCC" -o "$OUT/mbjs.exe" "$OUT/mbjs-cli.o" "$OUT/mbjs-repl.o" "$OUT/standalone.o" build/mbjs-jit.o "$OUT/libmbjs.a" -lm -lpthread -Wl,--export-all-symbols

echo "[OK] $OUT/mbjs.exe  $(stat -c%s "$OUT/mbjs.exe") bytes"