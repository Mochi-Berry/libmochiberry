#!/usr/bin/env bash
set -eu
REPO_ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO_ROOT"
windres -i mbjs.rc -o build_manual/mbjs-icon.o
windres -i mbjsc.rc -o build_manual/mbjsc-icon.o
gcc -o build_manual/mbjs.exe build_manual/mbjs-cli.o build_manual/mbjs-repl.o build_manual/standalone.o build_manual/mbjs-icon.o \
  -Wl,--whole-archive build_manual/libmbjs.a -Wl,--no-whole-archive \
  -Wl,--export-all-symbols -lm -lpthread
gcc -O2 -o build_manual/mbjsc.exe build/codegen/mbjsc.o build/codegen/mbjsc-namelist.o build/codegen/mbjsc-emit.o \
  build/codegen/mbjsc-pseudo.o build/codegen/mbjsc-module.o build/codegen/mbjsc-compile.o \
  build/codegen/mbjs-opt.o build/codegen/mbjs.o build/codegen/mbjs-mem.o \
  build/codegen/mbjs-mulch.o build/codegen/mbjs-superset.o build/codegen/mbjs-inline.o \
  build/codegen/mbjs-llvm.o build/codegen/mbjs-libc.o build/codegen/libregexp.o \
  build/codegen/libunicode.o build/codegen/dtoa.o build_manual/mbjsc-icon.o -lm -lpthread
ls -l build_manual/mbjs.exe build_manual/mbjsc.exe
