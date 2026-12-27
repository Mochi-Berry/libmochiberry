#!/usr/bin/env bash
# syntax/compile check every translation unit of the MochiBerry tree
set -u

cd "$(dirname "$0")/.."

CC="${CC:-gcc}"
OUT=build/syntax
mkdir -p "$OUT"
CFLAGS="-O1 -std=gnu11 -D_GNU_SOURCE -I. -fsyntax-only"

FILES="mbjs mbjs-libc mbjs-mem mbjs-mulch mbjs-superset mbjs-inline mbjs-jit mbjs-turboj mbjs-llvm
       mbjs-cli mbjs-repl mbjs-opt mbjs-routine mbts mbvm
       mbjsc mbjsc-namelist mbjsc-emit mbjsc-pseudo mbjsc-module mbjsc-compile
       tests/run-test262 tests/api-test tests/ctest"

fail=0
for f in $FILES; do
  [ -f "$f.c" ] || { echo "SKIP  $f.c (tidak ada)"; continue; }
  mkdir -p "$OUT/$(dirname "$f")"
  if "$CC" $CFLAGS "$f.c" > "$OUT/$f.out" 2>&1; then
    echo "OK    $f.c"
  elif [ "$f" = "mbjs-turboj" ] && grep -q "mochijitty" "$OUT/$f.out"; then
    echo "SKIP  $f.c (external mochijitty repo tidak ada)"
  else
    echo "FAIL  $f.c"
    head -8 "$OUT/$f.out"
    fail=1
  fi
done

echo "== marker konflik yang tertinggal =="
if grep -rlE '^(<<<<<<<|>>>>>>>|=======)$' --include='*.c' --include='*.h' --include='*.js' . \
  --exclude-dir=.git --exclude-dir=build --exclude-dir=node_modules --exclude-dir=vendor 2>/dev/null | head -20 | grep -q .; then
  grep -rlE '^(<<<<<<<|>>>>>>>|=======)$' --include='*.c' --include='*.h' --include='*.js' . \
    --exclude-dir=.git --exclude-dir=build --exclude-dir=node_modules --exclude-dir=vendor 2>/dev/null | head -20
  fail=1
else
  echo "   bersih (tidak ada marker konflik)"
fi

if [ "$#" -gt 0 ]; then
  MBJSC=""
  for c in build/mbjsc ./mbjsc build/mbjsc.exe ./mbjsc.exe; do
    [ -x "$c" ] && { MBJSC="$c"; break; }
  done
  if [ -n "$MBJSC" ]; then
    echo "== JS syntax check (mbjsc) =="
    for js in "$@"; do
      case "$js" in
        *.js|*.mjs)
          [ -f "$js" ] || continue
          if "$MBJSC" -b -o /dev/null "$js" > /dev/null 2>&1; then
            echo "OK    $js"
          else
            echo "FAIL  $js"
            "$MBJSC" -b -o /dev/null "$js" 2>&1 | head -8
            fail=1
          fi
          ;;
      esac
    done
  else
    echo "SKIP  JS syntax check (build/mbjsc belum di-build)"
  fi
fi

echo "EXIT=$fail"
exit $fail
