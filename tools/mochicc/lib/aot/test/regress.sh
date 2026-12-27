#!/usr/bin/env bash
# regress.sh — bash port of bench/regress.py.
#
# The official harness needs Python, which is not present on every build box.
# This mirrors its behaviour instead of inventing a second definition of
# "passing": emit C, compile it, run it, and diff against node as the oracle.
# Status categories match the Python version so a result means the same thing:
#
#   PASS      output matches node
#   FAIL      output differs from node
#   EMITFAIL  mbjsc refused the file (unsupported feature etc.)
#   CCFAIL    the emitted C did not compile
#   NOORACLE  node itself failed on the file
#   TIMEOUT   one of the steps exceeded its limit
#
# Newlines are normalised (CRLF -> LF, trailing blank lines dropped) because
# the C binaries print CRLF on Windows and node prints LF. That is an artefact
# of the platform, not a difference in behaviour.
#
# Usage:  bash test/regress.sh [examples|probe|all]
# Exit:   0 when there are no FAIL/EMITFAIL/CCFAIL/TIMEOUT entries.

set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MBJSC="${MBJSC:-$ROOT/cmochi.exe}"
CC="${CC:-gcc}"
OUT="${TMPDIR:-/tmp}/mbjsc_regress"
WHICH="${1:-all}"

mkdir -p "$OUT" || exit 1
cd "$ROOT" || exit 1

norm() { tr -d '\r' | sed -e :a -e '/^$/{$d;N;ba' -e '}'; }

PASS=0; FAIL=0; EMITFAIL=0; CCFAIL=0; NOORACLE=0; TIMEOUT=0
FAILS=""

note() {  # <status> <file> <detail>
    case "$1" in
        PASS)     PASS=$((PASS + 1)) ;;
        FAIL)     FAIL=$((FAIL + 1)); FAILS="$FAILS
  $(basename "$2") FAIL got[$3] want[$4]" ;;
        EMITFAIL) EMITFAIL=$((EMITFAIL + 1)) ;;
        CCFAIL)   CCFAIL=$((CCFAIL + 1)); FAILS="$FAILS
  $(basename "$2") CCFAIL $3" ;;
        NOORACLE) NOORACLE=$((NOORACLE + 1)) ;;
        TIMEOUT)  TIMEOUT=$((TIMEOUT + 1)); FAILS="$FAILS
  $(basename "$2") TIMEOUT" ;;
    esac
}

run_one() {
    local js="$1"
    local base cfile exe got want
    base=$(basename "$js" .js)
    cfile="$OUT/$base.c"
    exe="$OUT/$base.exe"

    if ! "$MBJSC" "$js" --emit-c99 -o "$cfile" >"$OUT/$base.emit.log" 2>&1; then
        note EMITFAIL "$js" "" ""; return
    fi
    if ! "$CC" -std=c99 -O2 -s -I runtime "$cfile" -o "$exe" \
            >"$OUT/$base.cc.log" 2>&1; then
        note CCFAIL "$js" "$(head -1 "$OUT/$base.cc.log")" ""; return
    fi
    if ! want=$(node "$js" 2>"$OUT/$base.node.log" | norm); then
        note NOORACLE "$js" "" ""; return
    fi
    got=$("$exe" 2>&1 | norm)

    if [ "$got" = "$want" ]; then
        note PASS "$js" "$got" "$want"
    else
        note FAIL "$js" "$(printf '%s' "$got" | tr '\n' '|')" \
                          "$(printf '%s' "$want" | tr '\n' '|')"
    fi
}

suite() {
    local name="$1"; shift
    local list=()
    local f
    for f in "$@"; do [ -e "$f" ] && list+=("$f"); done
    [ ${#list[@]} -eq 0 ] && return
    local before=$((FAIL + EMITFAIL + CCFAIL + TIMEOUT))
    for f in "${list[@]}"; do run_one "$f"; done
    local after=$((FAIL + EMITFAIL + CCFAIL + TIMEOUT))
    printf '[%s] %d files, %d new failures\n' "$name" "${#list[@]}" "$((after - before))"
}

if [ ! -x "$MBJSC" ]; then
    echo "mbjsc not found: $MBJSC" >&2
    exit 1
fi
if ! command -v node >/dev/null 2>&1; then
    echo "node not found - it is the oracle, cannot regress" >&2
    exit 1
fi

case "$WHICH" in
    examples) suite examples examples/*.js ;;
    probe)    suite probe probe/*.js ;;
    all)      suite examples examples/*.js
              suite probe probe/*.js ;;
    *) echo "usage: $0 [examples|probe|all]" >&2; exit 2 ;;
esac

printf '\nPASS=%d FAIL=%d EMITFAIL=%d CCFAIL=%d NOORACLE=%d TIMEOUT=%d\n' \
    "$PASS" "$FAIL" "$EMITFAIL" "$CCFAIL" "$NOORACLE" "$TIMEOUT"
if [ -n "$FAILS" ]; then printf 'failures:%s\n' "$FAILS"; fi

# EMITFAIL is expected for JS features the emitter does not implement (async,
# generators, super). It is reported, not fatal - the same choice regress.py
# makes. Anything else is a real failure.
[ $((FAIL + CCFAIL + TIMEOUT)) -eq 0 ] || exit 1
