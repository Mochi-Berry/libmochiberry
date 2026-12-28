#!/bin/sh
# Extreme .mbcc/.mbc checks: constants, strings, labels, jumps, functions,
# corrupt/truncated images, roundtrip. Run from repo root after building
# mbjsc + mbvm:  sh tests/test_mbcc_extreme.sh
set -u
EXE=""; [ -f mbjsc.exe ] && EXE=".exe"
MBJSC=${MBJSC:-./mbjsc$EXE}; MBVM=${MBVM:-./mbvm$EXE}
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT; fail=0
ok() { echo "ok: $*"; }; bad() { echo "FAIL: $*"; fail=1; }

cat >"$tmp/big.js" <<'EOF'
function f0(x){return x+0} function f1(x){return f0(x)+1}
let s="halo \"kutip\" \\ \n\t"; let a=[1,2.5,-3,1e10,0xFF,0b101];
let o={k:"v",n:42}; let t=0;
for(let i=0;i<100;i++){ if(i%3===0) continue; if(i>90) break; t+=i; }
outer: for(let i=0;i<3;i++){ for(let j=0;j<3;j++){ if(j===1) continue outer; t+=100; } }
try{ throw new Error("x"); }catch(e){ t+=1; } finally { t+=2; }
print(s, a.join(","), o.k, o.n, t, f1(40));
EOF
"$MBJSC" -b -o "$tmp/big.mbc" "$tmp/big.js" || bad "mbjsc -b"
out=$("$MBVM" "$tmp/big.mbc" 2>&1)
echo "$out" | grep -q "1,2.5,-3,10000000000,255,5 v 42 3003 41" \
  && ok "roundtrip constants/strings/labels/jumps/functions" || bad "roundtrip output: $out"
"$MBJSC" --mbcc -o "$tmp/big.mbcc" "$tmp/big.js" || bad "mbjsc --mbcc"
grep -q "mbcc_image\[" "$tmp/big.mbcc" && ok ".mbcc embeds bytecode image" || bad ".mbcc image missing"
if command -v gcc >/dev/null 2>&1; then
  gcc -x c -DMBCC_MAIN -O2 "$tmp/big.mbcc" -o "$tmp/runner" 2>"$tmp/gcc.err" \
    && ok ".mbcc compiles with gcc" || { bad "gcc .mbcc"; head -5 "$tmp/gcc.err"; }
fi
# determinism: same source twice -> byte-identical .mbc (SubQ suggestion)
"$MBJSC" -b -o "$tmp/big2.mbc" "$tmp/big.js" || bad "mbjsc -b again"
cmp -s "$tmp/big.mbc" "$tmp/big2.mbc" && ok "deterministic .mbc" || bad ".mbc not deterministic"
printf '' > "$tmp/empty.js"
"$MBJSC" -b -o "$tmp/emptyprog.mbc" "$tmp/empty.js" && "$MBVM" "$tmp/emptyprog.mbc" >/dev/null 2>&1 \
  && ok "empty program roundtrip" || bad "empty program"
# corrupt / truncated / empty images must be rejected, never crash
head -c 20 "$tmp/big.mbc" > "$tmp/trunc.mbc"
"$MBVM" "$tmp/trunc.mbc" >/dev/null 2>&1 && bad "truncated accepted" || ok "truncated rejected"
printf 'XXXXgarbage' > "$tmp/bad.mbc"
"$MBVM" "$tmp/bad.mbc" >/dev/null 2>&1 && bad "garbage accepted" || ok "garbage rejected"
: > "$tmp/empty.mbc"
"$MBVM" "$tmp/empty.mbc" >/dev/null 2>&1 && bad "empty accepted" || ok "empty rejected"
# deterministic mutation fuzz: no crash/timeout allowed
if command -v python3 >/dev/null 2>&1; then
MBVM="$MBVM" MBC="$tmp/big.mbc" python3 - <<'PY' && ok "fuzz300 no crash" || bad "fuzz crash"
import subprocess, random, os, sys
data=open(os.environ['MBC'],'rb').read(); random.seed(27); crash=0
for i in range(300):
    b=bytearray(data)
    for _ in range(random.randint(1,8)): b[random.randrange(len(b))]=random.randrange(256)
    if i%3==0: b=b[:random.randrange(len(b))]
    open('/tmp/mbcc_fuzz.mbc','wb').write(b)
    try:
        r=subprocess.run([os.environ['MBVM'],'/tmp/mbcc_fuzz.mbc'],capture_output=True,timeout=5)
        if r.returncode<0: crash+=1
    except subprocess.TimeoutExpired: crash+=1
sys.exit(1 if crash else 0)
PY
fi

# string penutup komentar + tabrakan nama fungsi + INT_MIN%-1 + unicode:
# .mbcc hasil generate harus tetap C valid dan runner-nya jalan benar.
cat >"$tmp/evil.js" <<'EOF'
function a_2(x){return x+2}
function a(x){return x+1}
let s="*/ int evil; /*";
let u="emoji \u{1F600} akhir";
print(s, u, a_2(40), a(41), (-2147483648) % -1);
EOF
"$MBJSC" --mbcc -o "$tmp/evil.mbcc" "$tmp/evil.js" || bad "mbjsc evil --mbcc"
if command -v gcc >/dev/null 2>&1; then
  if gcc -x c -DMBCC_MAIN -O2 "$tmp/evil.mbcc" -o "$tmp/evil_runner" 2>"$tmp/evil_gcc.err"; then
    out=$("$tmp/evil_runner" 2>&1)
    echo "$out" | grep -q "evil" && ok ".mbcc comment-break string safe" || bad "evil runner output: $out"
  else bad "gcc evil .mbcc"; head -5 "$tmp/evil_gcc.err"; fi
fi
"$MBJSC" -b -o "$tmp/evil.mbc" "$tmp/evil.js" || bad "mbjsc evil -b"
out=$("$MBVM" "$tmp/evil.mbc" 2>&1)
echo "$out" | grep -q "42 42" && ok "evil roundtrip mbvm" || bad "evil mbvm output: $out"
# MochiRountine escape prefix 0xFC (versi-berry36): intrinsic mr_*(arg)
# stack-only, shadow user tidak kena intrinsic, absen = TypeError bersih.
cat >"$tmp/mr.js" <<'EOF'
globalThis.mr_yield = function(v){ return v*10+1; };
globalThis.mr_sleep = function(ms){ return ms+5; };
print(mr_yield(4), mr_sleep(37));
function shadow(){ let mr_yield = function(v){ return v+100; }; return mr_yield(1); }
print(shadow());
EOF
"$MBJSC" -b -o "$tmp/mr.mbc" "$tmp/mr.js" || bad "mbjsc mr -b"
out=$(timeout 5 "$MBVM" "$tmp/mr.mbc" 2>&1)
echo "$out" | grep -q "41 42" && echo "$out" | grep -q "101" \
  && ok "mr_escape 0xFC dispatch + shadow" || bad "mr_escape output: $out"
cat >"$tmp/mr_absent.js" <<'EOF'
print(mr_join(7));
EOF
"$MBJSC" -b -o "$tmp/mr_absent.mbc" "$tmp/mr_absent.js" || bad "mbjsc mr_absent -b"
out=$(timeout 5 "$MBVM" "$tmp/mr_absent.mbc" 2>&1); rc=$?
[ "$rc" = 1 ] && echo "$out" | grep -q "mr_join intrinsic not installed" \
  && ok "mr_escape absent intrinsic clean TypeError" || bad "mr_absent rc=$rc out: $out"
[ "$fail" = 0 ] && echo "ALL MBCC EXTREME TESTS PASSED" || echo "MBCC EXTREME TESTS FAILED"
exit $fail
