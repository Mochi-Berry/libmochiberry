#!/usr/bin/env bash
# tests/bench.sh — pick the mochi_val representation on measured numbers, then
# report the array-specialization speedups.
#
#   bash tests/bench.sh val        # 8 vs 16 vs 32 bytes, median of 5 at -O2/-O3
#   bash tests/bench.sh arr        # specialized vs dynamic array samples
set -u
cd "$(dirname "$0")/.." || exit 1
CC=${CC:-gcc}
mkdir -p build/bench

median5() { sort -n | sed -n '3p'; }

if [ "${1:-val}" = "val" ]; then
    for opt in -O2 -O3; do
        $CC -std=c99 $opt -o build/bench/val$opt.exe tests/bench/val.c -lm || exit 1
        echo "== $opt (ms, median of 5)"
        for w in 0 1 2; do
            name=$(build/bench/val$opt.exe $w | head -1 | cut -f1)
            med=$(build/bench/val$opt.exe $w | cut -f2 | median5)
            printf '  %-6s %6s ms\n' "$name" "$med"
        done
    done
    exit 0
fi

# array samples: run each twice (specialized build, then the same program with
# MB_NO_SPEC to force the dynamic path) and report both
echo "== array samples (ms, median of 5, -O2 and -O3)"
for f in tests/samples/arr_*.js; do
    [ -f "$f" ] || continue
    base=$(basename "$f" .js)
    ./cmochi.exe "$f" -o "build/bench/$base.c" >/dev/null 2>&1 || { echo "  $base: TRANSPILE-FAIL"; continue; }
    for opt in -O2 -O3; do
        $CC -std=c99 -s $opt -I runtime "build/bench/$base.c" -o "build/bench/$base$opt.exe" -lm || continue
        $CC -std=c99 -s $opt -DMB_NO_SPEC -I runtime "build/bench/$base.c" -o "build/bench/$base$opt.dyn.exe" -lm || continue
        spec=$( { for i in 1 2 3 4 5; do t0=$(date +%s%N); build/bench/$base$opt.exe >/dev/null; t1=$(date +%s%N); echo $(( (t1-t0)/1000000 )); done; } | median5 )
        dyn=$( { for i in 1 2 3 4 5; do t0=$(date +%s%N); build/bench/$base$opt.dyn.exe >/dev/null; t1=$(date +%s%N); echo $(( (t1-t0)/1000000 )); done; } | median5 )
        awk -v b="$base" -v o="$opt" -v s="$spec" -v d="$dyn" 'BEGIN{ printf "  %-14s %-4s spec %5d ms   dyn %5d ms   %.2fx\n", b, o, s, d, (s>0? d/s : 0) }'
    done
done
