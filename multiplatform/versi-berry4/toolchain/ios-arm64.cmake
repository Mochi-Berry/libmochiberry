# berry4: iOS arm64 — NOT usable on this VM yet (honest blocker).
# zig cc -target aarch64-ios has no iOS libc headers (stdio.h not found,
# proven 2026-12-27); plain clang --target=arm64-apple-ios likewise has no
# SDK. Needs one of: real Xcode on a Mac, osxcross + iPhoneOS SDK pack, or
# a CI macos runner. This file is the shape to use once an SDK exists.
# iOS rules that change the design vs macOS:
#  - No free dlopen of loose .dylib in App Store apps: ship native modules
#    as static libs linked into the host, or as signed .framework bundles
#    inside the .app (XCFramework). mbjs_init_module must be registered
#    statically (per-module renamed symbols if several link together —
#    the fixed name collides), or one framework per module.
#  - OpenSSL: static libssl.a/libcrypto.a per slice (ios-arm64,
#    ios-arm64-simulator, ios-x86_64-simulator) inside an XCFramework;
#    xcodebuild -create-xcframework needs a Mac (manual Info.plist layout
#    is possible but unvalidated here).
#  - JIT (mbjs-jit/turboj) is effectively unavailable under App Store rules
#    (W^X, no MAP_JIT entitlement for third parties) -> interpreter only.
set(CMAKE_SYSTEM_NAME iOS)
set(CMAKE_SYSTEM_PROCESSOR arm64)
set(CMAKE_OSX_ARCHITECTURES arm64)
set(CMAKE_OSX_SYSROOT iphoneos)
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
# With osxcross: set CMAKE_C_COMPILER to e.g. arm64-apple-ios*-clang and
# CMAKE_FIND_ROOT_PATH to the SDK; with Xcode, let CMake find the SDK.
