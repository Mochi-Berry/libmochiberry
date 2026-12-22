#!/usr/bin/env sh
#
# mbcc.sh — MochiBerry Compiled Code (.mbcc) driver.
#
# Assembles a JS entry into a .mbcc C99 listing with `mbjsc --mbcc`, and can
# immediately hand it to a C compiler (gcc / clang / mcc / mochicc) as an
# object or as the standalone MochiLLI-native runner.
#
# Usage:
#   sh scripts/mbcc.sh <app.js> [options]
#
# Options:
#   --out FILE       output .mbcc path (default: dist/<app>.mbcc)
#   --obj            also compile the .mbcc to an object file
#   --native         also build the standalone native runner (-DMBCC_MAIN)
#   --cc NAME        compiler for --obj/--native: gcc (default), clang, mcc,
#                    mochicc (mcc/mochicc are looked up in /e/mochicc)
#   --verbose        echo the compiler command lines
#
set -u

cd "$(dirname "$0")/.."

APP="${1:-examples/app_mochiberry.js}"
[ $# -gt 0 ] && shift
OUT=""
DO_OBJ=0
DO_NATIVE=0
CC_NAME="gcc"
VERBOSE=0

while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --obj) DO_OBJ=1; shift ;;
        --native) DO_NATIVE=1; shift ;;
        --cc) CC_NAME="$2"; shift 2 ;;
        --verbose) VERBOSE=1; shift ;;
        -*) echo "mbcc: unknown option: $1" >&2; exit 2 ;;
        *) echo "mbcc: unexpected argument: $1" >&2; exit 2 ;;
    esac
done

find_mbjsc() {
    for c in "${MBJSC:-}" ./mbjsc.exe ./mbjsc build/mbjsc.exe build/mbjsc; do
        [ -n "$c" ] && [ -x "$c" ] && { echo "$c"; return 0; }
    done
    return 1
}

MBJSC_BIN="$(find_mbjsc)" || {
    echo "mbcc: mbjsc not found; run 'make mbjsc' first" >&2
    exit 1
}

if [ -z "$OUT" ]; then
    BASE="$(basename "$APP")"
    BASE="${BASE%.*}"
    OUT="dist/${BASE}.mbcc"
fi
mkdir -p "$(dirname "$OUT")"

echo "== .mbcc assembly (MochiBerry Compiled Code): $APP -> $OUT =="
"$MBJSC_BIN" --mbcc -o "$OUT" "$APP" || exit 1
ls -la "$OUT"

compile_obj() {
    src="$1"
    out="$2"
    tmpc="$(mktemp -d)"
    case "$CC_NAME" in
        gcc)
            set -- gcc -x c -O2 -c "$src" -o "$out"
            ;;
        clang)
            set -- clang -x c -O2 -c "$src" -o "$out"
            ;;
        mcc)
            cp "$src" "$tmpc/mbcc_unit.c"
            set -- "${MCC:-/e/mochicc/mcc.exe}" "$tmpc/mbcc_unit.c" -ofmt obj -o "$out"
            ;;
        mochicc)
            cp "$src" "$tmpc/mbcc_unit.c"
            set -- "${MOCHICC:-/e/mochicc/mochicc.exe}" cc "$tmpc/mbcc_unit.c" -o "$out" -c
            ;;
        *)
            echo "mbcc: unknown compiler '$CC_NAME'" >&2
            rm -rf "$tmpc"
            return 1
            ;;
    esac
    [ "$VERBOSE" -eq 1 ] && echo "  $*"
    rc=0
    "$@" || rc=$?
    rm -rf "$tmpc"
    return $rc
}

BASE_OUT="${OUT%.mbcc}"

if [ "$DO_OBJ" -eq 1 ]; then
    echo "  compiling object with $CC_NAME..."
    compile_obj "$OUT" "$BASE_OUT.o" || exit 1
    ls -la "$BASE_OUT.o"
fi

if [ "$DO_NATIVE" -eq 1 ]; then
    SUF=""
    case "$(uname -s 2>/dev/null)" in *MINGW*|*MSYS*|*CYGWIN*) SUF=".exe" ;; esac
    NATIVE_OUT="$BASE_OUT$SUF"
    echo "  building standalone MochiLLI-native runner with gcc..."
    gcc -x c -DMBCC_MAIN -O2 "$OUT" -o "$NATIVE_OUT" || exit 1
    ls -la "$NATIVE_OUT"
    echo "  run: $NATIVE_OUT            (function list)"
    echo "       $NATIVE_OUT <fn> [args]"
fi

echo "done."
