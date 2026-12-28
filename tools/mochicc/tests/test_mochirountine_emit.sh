#!/bin/sh
# Parity emit MochiRountine: mcc (default+aot) -> C99 -> fiber native
# lawan twin C native langsung (API libMochiRountine) + expected.
set -eu
cd "$(dirname "$0")/.."
ROOT=$(cd ../.. && pwd)
MR="$ROOT/modules/@mochi/mochirountine/native"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

cat > "$tmp/expected.txt" <<'EOF'
yield 30 done=0
yield 20 done=0
yield 10 done=0
yield 63 done=1
worker 10 s=10
worker 100 s=100
worker 10 s=20
worker 100 s=200
worker 10 s=30
worker 100 s=300
join a=30 b=300
EOF

# Twin native C: skenario sama persis, API mr_* langsung.
cat > "$tmp/twin.c" <<'EOF'
#include <stdio.h>
#include "mochirountine_intrinsic.h"
static double deep(double n) {
    if (n == 0) return 0;
    double sent = mr_yield_num(n * 10);
    return sent + deep(n - 1);
}
static void *deep_tramp(void *a) {
    return (void *)(intptr_t)(long long)deep((double)(intptr_t)a);
}
static double worker(double id) {
    double s = 0;
    for (int i = 0; i < 3; i++) {
        s += id; mr_yield_num(s);
        printf("worker %g s=%g\n", id, s);
    }
    mr_sleep_ms(1);
    return s;
}
static void *worker_tramp(void *a) {
    return (void *)(intptr_t)(long long)worker((double)(intptr_t)a);
}
int main(void) {
    double f = mr_fiber_create_num(deep_tramp, 3), send = 0;
    while (mr_fiber_done_num(f) == 0) {
        double v = mr_resume_num(f, send);
        printf("yield %g done=%g\n", v, mr_fiber_done_num(f));
        send = v + 1;
    }
    double a = mr_go_num(worker_tramp, 10);
    double b = mr_go_num(worker_tramp, 100);
    mr_run_num();
    printf("join a=%g b=%g\n", mr_join_num(a), mr_join_num(b));
    return 0;
}
EOF
gcc -std=c99 -Wall -Wextra -I "$MR" "$tmp/twin.c" "$MR/mochirountine.c" \
  -o "$tmp/twin" -pthread
"$tmp/twin" > "$tmp/twin.txt"
diff -u "$tmp/expected.txt" "$tmp/twin.txt"
echo "ok twin-native == expected"

for mode in "" "--aot"; do
  node bin/mcc.js $mode tests/examples/mochirountine.js --emit-c \
    > "$tmp/out.c" 2> "$tmp/emit.log"
  grep -q 'mochirountine_intrinsic.h' "$tmp/out.c"
  grep -q 'mr_yield_num' "$tmp/out.c"
  grep -q '__mr_tramp_deep' "$tmp/out.c"
  grep -q 'mr_go_num(__mr_tramp_worker' "$tmp/out.c"
  gcc -std=c99 -Wall -Wextra -I lib/default/runtime -I "$MR" \
    "$tmp/out.c" "$MR/mochirountine.c" -o "$tmp/out" -lm -pthread
  "$tmp/out" > "$tmp/out.txt"
  diff -u "$tmp/expected.txt" "$tmp/out.txt"
  diff -u "$tmp/twin.txt" "$tmp/out.txt"
  echo "ok mcc emit $mode == native == expected"
done
echo "MOCHIROUNTINE EMIT PARITY PASS"
