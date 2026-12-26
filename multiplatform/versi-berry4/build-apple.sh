#!/bin/sh
# build-apple.sh — berry4 Apple cross-compile prep (NO push; runtime UNTESTED).
# Toolchain: zig cc (ships Darwin/macOS libc headers + libSystem stubs).
# Plain clang --target=arm64-apple-darwin has no SDK headers on this VM;
# osxcross/Xcode SDK not present. iOS: zig has NO iOS libc headers
# (stdio.h not found) -> iOS needs a real Xcode SDK / osxcross SDK pack.
#
# Env:
#   ZIG                    zig binary (default: workspace berrycrp copy, else PATH)
#   MBJS_INCLUDE           dir with mbjs.h          (default: ../versi-berry0-repo)
#   MBJS_RUNTIME_INCLUDE   dir with POSIX mbjs_runtime.h (dlopen branch)
#                          (default: ~/workspace/mochi-vs-porffor/sevm/native)
#   OPENSSL_INCLUDE        isolated dir containing openssl/*.h for the TARGET.
#                          Unset: stage a copy of system /usr/include/openssl
#                          (+ configuration.h/opensslconf.h) into out/ossl-inc.
#                          WARNING: that configuration.h is linux-x86_64
#                          generated — compile-proof only. A real vendored
#                          build must regenerate it per target (see NOTES).
#   OPENSSL_LIB            dir with target libssl.a/libcrypto.a (vendored).
#                          Unset: mochitls links -undefined dynamic_lookup
#                          (symbols resolved at load; NOT a shippable dylib).
#   OUT                    output dir (default: ./out next to this script)
set -u
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SRC1="$HERE/../versi-berry1"
OUT="${OUT:-$HERE/out}"
ZIG="${ZIG:-$HOME/workspace/berrycrp/zig-x86_64-linux-0.17.1/zig}"
[ -x "$ZIG" ] || ZIG=$(command -v zig || true)
MBJS_INCLUDE="${MBJS_INCLUDE:-$HERE/../versi-berry0-repo}"
MBJS_RUNTIME_INCLUDE="${MBJS_RUNTIME_INCLUDE:-$HOME/workspace/mochi-vs-porffor/sevm/native}"
mkdir -p "$OUT"
LOG="$OUT/evidence.txt"; : > "$LOG"
say() { echo "$@" | tee -a "$LOG"; }
[ -n "$ZIG" ] && [ -x "$ZIG" ] || { say "FAIL: zig not found (set ZIG=)"; exit 1; }
say "zig: $($ZIG version)  ($ZIG)"
say "mbjs.h: $MBJS_INCLUDE  mbjs_runtime.h: $MBJS_RUNTIME_INCLUDE"

# --- OpenSSL headers (isolated; system /usr/include drags in glibc) ---
if [ -z "${OPENSSL_INCLUDE:-}" ]; then
  OPENSSL_INCLUDE="$OUT/ossl-inc"
  rm -rf "$OPENSSL_INCLUDE"; mkdir -p "$OPENSSL_INCLUDE"
  cp -r /usr/include/openssl "$OPENSSL_INCLUDE/"
  cp /usr/include/x86_64-linux-gnu/openssl/configuration.h \
     /usr/include/x86_64-linux-gnu/openssl/opensslconf.h \
     "$OPENSSL_INCLUDE/openssl/" 2>/dev/null || true
  say "openssl headers: staged system copy -> $OPENSSL_INCLUDE (linux-x86_64 configuration.h, compile-proof only)"
fi

build_macos() { # zig-target arch-label
  t="$1"; a="$2"
  say "== $t"
  # net: no OpenSSL -> fully linked dylib
  if "$ZIG" cc -target "$t" -O2 -fPIC -shared -Wall \
       -include "$HERE/apple_compat.h" \
       -I"$MBJS_RUNTIME_INCLUDE" -I"$MBJS_INCLUDE" \
       "$SRC1/mochinode_net_posix.c" -Wl,-install_name,@rpath/mochinode_net_${a}.dylib -Wl,-exported_symbols_list,$HERE/exported.txt -Wl,-dead_strip -o "$OUT/mochinode_net_${a}.dylib" >>"$LOG" 2>&1; then
    say "OK   mochinode_net_${a}.dylib $(wc -c < "$OUT/mochinode_net_${a}.dylib") B"
  else say "FAIL mochinode_net $t (see log)"; fi
  # per-arch vendored OpenSSL (out/openssl-macos-<arch>) wins over env
  OSSL_INC="$OPENSSL_INCLUDE"; OSSL_LIB="${OPENSSL_LIB:-}"
  if [ -f "$OUT/openssl-macos-$a/libssl.a" ]; then
    OSSL_INC="$OUT/openssl-macos-$a/include"; OSSL_LIB="$OUT/openssl-macos-$a"
    say "openssl $a: vendored static $OSSL_LIB"
  fi
  # tls: object always; dylib only shippable with vendored OPENSSL_LIB
  if "$ZIG" cc -target "$t" -O2 -fPIC -Wall \
       -include "$HERE/apple_compat.h" \
       -I"$MBJS_RUNTIME_INCLUDE" -I"$MBJS_INCLUDE" -I"$OSSL_INC" \
       -c "$SRC1/mochitls_posix.c" -o "$OUT/mochitls_${a}.o" >>"$LOG" 2>&1; then
    say "OK   mochitls_${a}.o $(wc -c < "$OUT/mochitls_${a}.o") B"
  else say "FAIL mochitls.o $t (see log)"; return; fi
  if [ -n "$OSSL_LIB" ]; then
    "$ZIG" cc -target "$t" -shared "$OUT/mochitls_${a}.o" \
      -L"$OSSL_LIB" -lssl -lcrypto -Wl,-install_name,@rpath/mochitls_${a}.dylib -Wl,-exported_symbols_list,$HERE/exported.txt -Wl,-dead_strip -o "$OUT/mochitls_${a}.dylib" >>"$LOG" 2>&1 \
      && say "OK   mochitls_${a}.dylib (vendored OpenSSL static)" \
      || say "FAIL mochitls dylib link $t"
  else
    "$ZIG" cc -target "$t" -shared -Wl,-undefined,dynamic_lookup \
      "$OUT/mochitls_${a}.o" -Wl,-install_name,@rpath/mochitls_${a}.dylib -Wl,-exported_symbols_list,$HERE/exported.txt -Wl,-dead_strip -o "$OUT/mochitls_${a}.dylib" >>"$LOG" 2>&1 \
      && say "OK*  mochitls_${a}.dylib (-undefined dynamic_lookup, OpenSSL symbols UNRESOLVED - not shippable)" \
      || say "FAIL mochitls dylib link $t"
  fi
}
build_macos aarch64-macos.11.0 arm64
build_macos x86_64-macos.10.13 x86_64

# --- iOS: expected to fail here (no iOS SDK headers in zig) ---
say "== aarch64-ios (probe)"
if "$ZIG" cc -target aarch64-ios -O2 -fPIC -include "$HERE/apple_compat.h" \
     -I"$MBJS_RUNTIME_INCLUDE" -I"$MBJS_INCLUDE" \
     -c "$SRC1/mochinode_net_posix.c" -o "$OUT/mochinode_net_ios-arm64.o" >>"$LOG" 2>&1; then
  say "OK   mochinode_net_ios-arm64.o"
else
  rm -f "$OUT/mochinode_net_ios-arm64.o"; say "FAIL iOS as expected without Xcode SDK (stdio.h not found in zig iOS sysroot)"
fi

say "== file evidence"
for f in "$OUT"/*.dylib "$OUT"/*.o; do [ -f "$f" ] && say "$(file "$f")"; done
python3 "$HERE/macho_info.py" "$OUT"/*.dylib >>"$LOG" 2>&1; tail -n 20 "$LOG" | head -n 12
say "runtime: UNTESTED (no Mac/iPhone; Mach-O cannot run on this Linux VM)"
