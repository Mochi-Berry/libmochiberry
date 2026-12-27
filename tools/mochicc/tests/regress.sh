#!/bin/sh
# Regresi MochiCC satu codegen: contoh JS beragam, mode default + aot.
# Butuh acorn terpasang (npm i) atau NODE_PATH menunjuk node_modules berisi acorn.
set -u
cd "$(dirname "$0")/.."
fail=0; pass=0
for s in lib/default/examples/hello.js lib/default/examples/math.js \
  lib/default/examples/closure.js lib/default/examples/classes.js \
  lib/default/examples/strings.js lib/default/examples/forin.js \
  lib/default/examples/spread.js lib/default/examples/array_api.js \
  lib/default/examples/object_api.js lib/default/examples/equality.js \
  lib/default/examples/dynamic_typing.js \
  lib/default/examples/ecma2020.js \
  tests/examples/class_extends.js tests/examples/async_await.js \
  tests/examples/destructuring.js tests/examples/template.js \
  tests/examples/array_methods.js; do
  for mode in "" "--aot"; do
    if node bin/mcc.js $mode "$s" --emit-c >/dev/null 2>&1; then
      pass=$((pass+1)); echo "ok   $s $mode"
    else
      fail=$((fail+1)); echo "FAIL $s $mode"
    fi
  done
done
echo "pass=$pass fail=$fail"
[ "$fail" -eq 0 ]
