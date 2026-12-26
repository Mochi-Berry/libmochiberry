#!/bin/sh
# build-openssl-apple.sh — vendored OpenSSL static for macOS via zig cc.
# Proven 2026-12-27: 3.0.13 (sha256 88525753...dae313, matches openssl.org
# .sha256) darwin64-arm64-cc + darwin64-x86_64-cc, no-shared no-asm no-tests.
# no-asm = portable C only (slower crypto; enabling asm needs perlasm with
# zig cc as assembler driver — untested here, TODO on real Mac/CI).
# iOS slices (ios64-xcrun etc.) need Xcode SDK: NOT built here.
# Usage: sh build-openssl-apple.sh [arm64|x86_64]  (default both)
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ZIG="${ZIG:-$HOME/workspace/berrycrp/zig-x86_64-linux-0.17.1/zig}"
VER=3.0.13
WORK="$HERE/vendor-build"; mkdir -p "$WORK"
cd "$WORK"
[ -f "openssl-$VER.tar.gz" ] || curl -sL -o "openssl-$VER.tar.gz" \
  "https://www.openssl.org/source/openssl-$VER.tar.gz"
echo "88525753f79d3bec27d2fa7c66aa0b92b3aa9498dafd93d7cfa4b3780cdae313  openssl-$VER.tar.gz" | sha256sum -c -
build_one() { # arch zig-target configure-target
  a="$1"; t="$2"; ct="$3"
  rm -rf "build-$a"; tar xzf "openssl-$VER.tar.gz"; mv "openssl-$VER" "build-$a"
  ( cd "build-$a" && \
    CC="$ZIG cc -target $t" AR="$ZIG ar" RANLIB="$ZIG ranlib" \
    ./Configure "$ct" no-shared no-asm no-tests --prefix="$WORK/prefix-$a" \
      > "../conf-$a.log" 2>&1 && \
    make -j4 build_libs > "../make-$a.log" 2>&1 )
  mkdir -p "$HERE/out/openssl-macos-$a/include"
  cp "build-$a/libssl.a" "build-$a/libcrypto.a" "$HERE/out/openssl-macos-$a/"
  cp -r "build-$a/include/openssl" "$HERE/out/openssl-macos-$a/include/"
  echo "OK openssl-macos-$a: $(wc -c < "$HERE/out/openssl-macos-$a/libssl.a") B libssl.a, $(wc -c < "$HERE/out/openssl-macos-$a/libcrypto.a") B libcrypto.a"
}
case "${1:-both}" in
  arm64)  build_one arm64  aarch64-macos.11.0 darwin64-arm64-cc ;;
  x86_64) build_one x86_64 x86_64-macos.10.13  darwin64-x86_64-cc ;;
  both)   build_one arm64  aarch64-macos.11.0 darwin64-arm64-cc
          build_one x86_64 x86_64-macos.10.13  darwin64-x86_64-cc ;;
esac
