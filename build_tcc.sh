#!/bin/bash
# build_tcc.sh - build MochiBerry + mbjsc with TinyCC only (no gcc/clang).
#
# TinyCC cannot read the GCC-built objects in libmbjs.a, so everything is
# rebuilt from source with TinyCC itself. `ar` is optional: without it only
# libmbjs_tcc.a is skipped, the executables are still linked from the .o files.
#
#   usage: ./build_tcc.sh [outdir]
#   env:   TCC=/path/to/tcc.exe   (default: E:/mochicc/third_party/tinycc/dist)
set -eu
cd "$(dirname "$0")"

TCC=${TCC:-E:/mochicc/third_party/tinycc/dist/tcc.exe}
TCCDIR=${TCCDIR:-$(dirname "$TCC")}
OUT=${1:-build_manual/tcc_runtime}
TC="$TCC -B $TCCDIR -I $TCCDIR/include -I platform/tcc/include"

# Runtime subset the engine and the mbjsc driver need.
LIBSRC="dtoa libregexp libunicode mbjs mbjs-superset mbjs-libc mbts mbjs-turboj mbjs-jit mbjs-llvm"
CLI_SRC="mbjs-cli mbjs-repl"
MBJSC_SRC="mbjsc mbjs-opt mbjsc-compile mbjsc-module mbjsc-namelist mbjsc-emit mbjsc-pseudo"

mkdir -p "$OUT"
for f in $LIBSRC $CLI_SRC $MBJSC_SRC; do
  [ -f "$f.c" ] || continue
  $TC -O2 -I. -c "$f.c" -o "$OUT/$f.o"
done
$TC -O2 -I. -c gen/standalone.c -o "$OUT/standalone.o"

LIB=""
if command -v ar >/dev/null 2>&1; then
  for f in $LIBSRC; do [ -f "$OUT/$f.o" ] && LIB="$LIB $OUT/$f.o"; done
  ar rcs build_manual/libmbjs_tcc.a $LIB
  LIB=build_manual/libmbjs_tcc.a
  echo "[OK] build_manual/libmbjs_tcc.a"
else
  for f in $LIBSRC; do [ -f "$OUT/$f.o" ] && LIB="$LIB $OUT/$f.o"; done
fi

$TC "$OUT/mbjs-cli.o" "$OUT/mbjs-repl.o" "$OUT/standalone.o" "$OUT/mbjs-jit.o" $LIB platform/tcc/kernel32-atomics.def -Wl,-stack=268435456 -o "$OUT/mbjs_tcc.exe"
$TC "$OUT/mbjsc.o" "$OUT/mbjs-opt.o" "$OUT/mbjsc-compile.o" "$OUT/mbjsc-module.o" \
    "$OUT/mbjsc-namelist.o" "$OUT/mbjsc-emit.o" "$OUT/mbjsc-pseudo.o" $LIB platform/tcc/kernel32-atomics.def -Wl,-stack=268435456 -o "$OUT/mbjsc_tcc.exe"
echo "[OK] $OUT/mbjs_tcc.exe"
echo "[OK] $OUT/mbjsc_tcc.exe"
