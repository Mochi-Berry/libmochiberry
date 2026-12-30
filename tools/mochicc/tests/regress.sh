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
  tests/examples/array_methods.js tests/examples/array_methods_typed.js \
  tests/examples/async_microtask.js tests/examples/async_nested.js \
  tests/examples/promise_chain.js tests/examples/async_try.js \
  tests/examples/capture_ref.js tests/examples/async_finally.js \
  tests/examples/promise_allsettled.js tests/examples/await_loop_test.js \
  tests/examples/unhandled_rejection.js \
  tests/examples/promise_self_late.js tests/examples/closure_counter.js \
  tests/examples/await_switch.js tests/examples/allsettled_iterable.js \
  tests/examples/unhandled_stack.js tests/examples/generator_lazy.js \
  tests/examples/set_map_delete.js tests/examples/foreign_thenable.js \
  tests/examples/double_accum.js \
  tests/examples/double_destructuring.js \
  tests/examples/member_double.js \
  tests/examples/pattern_default_rest.js \
  tests/examples/pattern_rest_assign.js \
  tests/examples/pattern_rest_dynamic.js \
  tests/examples/pattern_spread_object.js; do
  for mode in "" "--aot"; do
    if node bin/mcc.js $mode "$s" --emit-c >/dev/null 2>&1; then
      pass=$((pass+1)); echo "ok   $s $mode"
    else
      fail=$((fail+1)); echo "FAIL $s $mode"
    fi
  done
done
echo "pass=$pass fail=$fail"
# gcc+run lawan Node untuk contoh perilaku (array bertipe + microtask)
if command -v gcc >/dev/null && command -v node >/dev/null; then
  tmp=$(mktemp -d)
  for s in lib/default/examples/closure.js tests/examples/array_methods.js tests/examples/array_methods_typed.js \
    tests/examples/async_await.js tests/examples/async_microtask.js \
    tests/examples/async_nested.js tests/examples/promise_chain.js tests/examples/async_try.js \
    tests/examples/capture_ref.js tests/examples/async_finally.js \
    tests/examples/promise_allsettled.js tests/examples/await_loop_test.js \
    tests/examples/promise_self_late.js tests/examples/closure_counter.js \
    tests/examples/await_switch.js tests/examples/allsettled_iterable.js tests/examples/generator_lazy.js \
    tests/examples/foreign_thenable.js \
    tests/examples/double_accum.js \
    tests/examples/double_destructuring.js \
    tests/examples/member_double.js \
  tests/examples/pattern_default_rest.js \
  tests/examples/pattern_rest_assign.js \
  tests/examples/pattern_rest_dynamic.js \
  tests/examples/pattern_spread_object.js; do
    for mode in "" "--aot"; do
      if node bin/mcc.js $mode "$s" --emit-c > "$tmp/out.c" 2>/dev/null &&
         gcc -I lib/default/runtime "$tmp/out.c" -o "$tmp/out" -lm 2>/dev/null &&
         [ "$(node "$s")" = "$(timeout 10 "$tmp/out")" ]; then
        pass=$((pass+1)); echo "run-ok   $s $mode"
      else
        fail=$((fail+1)); echo "RUN-FAIL $s $mode"
      fi
    done
  done
  # Unhandled rejection: stdout tetap jalan, stderr lapor, exit 1.
  # Promise tertangani (promise_chain): exit 0, tanpa laporan.
  for mode in "" "--aot"; do
    if node bin/mcc.js $mode tests/examples/unhandled_rejection.js --emit-c > "$tmp/out.c" 2>/dev/null &&
       gcc -I lib/default/runtime "$tmp/out.c" -o "$tmp/out" -lm 2>/dev/null; then
      timeout 10 "$tmp/out" > "$tmp/stdout.txt" 2> "$tmp/stderr.txt"; rc=$?
      if [ "$rc" -eq 1 ] && grep -q "micro jalan" "$tmp/stdout.txt" &&
         grep -q "UnhandledPromiseRejection: tidak tertangani" "$tmp/stderr.txt"; then
        pass=$((pass+1)); echo "unhandled-ok   $mode"
      else
        fail=$((fail+1)); echo "UNHANDLED-FAIL $mode rc=$rc"
      fi
    else
      fail=$((fail+1)); echo "UNHANDLED-FAIL $mode emit/gcc"
    fi
    if node bin/mcc.js $mode tests/examples/promise_chain.js --emit-c > "$tmp/out.c" 2>/dev/null &&
       gcc -I lib/default/runtime "$tmp/out.c" -o "$tmp/out" -lm 2>/dev/null; then
      timeout 10 "$tmp/out" > "$tmp/stdout.txt" 2> "$tmp/stderr.txt"; rc=$?
      if [ "$rc" -eq 0 ] && ! grep -q "UnhandledPromiseRejection" "$tmp/stderr.txt"; then
        pass=$((pass+1)); echo "handled-ok   $mode"
      else
        fail=$((fail+1)); echo "HANDLED-FAIL $mode rc=$rc"
      fi
    else
      fail=$((fail+1)); echo "HANDLED-FAIL $mode emit/gcc"
    fi
  done
  for mode in "" "--aot"; do
    if node bin/mcc.js $mode tests/examples/unhandled_stack.js --emit-c > "$tmp/out.c" 2>/dev/null &&
       gcc -I lib/default/runtime "$tmp/out.c" -o "$tmp/out" -lm 2>/dev/null; then
      timeout 10 "$tmp/out" > "$tmp/stdout.txt" 2> "$tmp/stderr.txt"; rc=$?
      if [ "$rc" -eq 1 ] && grep -q "sync" "$tmp/stdout.txt" &&
         grep -q "UnhandledPromiseRejection: Error: meledak" "$tmp/stderr.txt" &&
         grep -q "at boom (tests/examples/unhandled_stack.js:1:" "$tmp/stderr.txt"; then
        pass=$((pass+1)); echo "unhandled-stack-ok   $mode"
      else
        fail=$((fail+1)); echo "UNHANDLED-STACK-FAIL $mode rc=$rc"
      fi
    else
      fail=$((fail+1)); echo "UNHANDLED-STACK-FAIL $mode emit/gcc"
    fi
  done
  rm -rf "$tmp"
  echo "total pass=$pass fail=$fail"
fi
[ "$fail" -eq 0 ]
