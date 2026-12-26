# berry4 NOTES — Apple multiplatform (prep, no push, runtime UNTESTED)

## Toolchain reality on this Linux VM (checked 2026-12-27)
- `zig 0.17.1` (workspace berrycrp copy) `zig cc -target aarch64-macos /
  x86_64-macos`: WORKS — ships Darwin libc headers + libSystem stubs,
  links Mach-O dylib/exe. This is the berry4 route.
- Plain `clang 23 --target=arm64-apple-darwin`: codegen works
  (`-nostdinc` object OK) but NO SDK headers (falls back to glibc, fails).
- osxcross / Xcode SDK: not installed. VPS: not checked — Berry does not
  hold the current VPS password (Sensei changed it 2026-12-26), so no SSH.
- iOS (`aarch64-ios`, simulator, tvOS): zig has NO iOS libc headers
  (`stdio.h`/`fcntl.h` not found, proven). Needs Xcode SDK / osxcross SDK
  pack / macOS CI runner. Object-only hack with macOS headers failed too.
- `zig objdump` Mach-O: "TODO dump macho file"; GNU nm/objdump reject
  Mach-O. Evidence via `file` + `macho_info.py` (load cmds, exports).

## What compiled (see out/evidence.txt)
- `mochinode_net_{arm64,x86_64}.dylib`: fully linked, only libSystem,
  exports `_mbjs_init_module`, install_name `@rpath/...`.
- `mochitls_{arm64,x86_64}.dylib`: linked against VENDORED static
  OpenSSL 3.0.13 (below), NOUNDEFS, only libSystem in load commands.
  ~4.5 MB unstripped/no-asm/full-OpenSSL; symtab still lists ~7.5k
  OpenSSL symbols (dyld exports trie present via exported_symbols_list;
  `strip -x` on a Mac / hidden-visibility OpenSSL build would shrink).
  zig ld rejects `-exported_symbol`, accepts `-exported_symbols_list`.
- `mochiossil`: source NOT in workspace (only on VPS uploads) — not
  compiled here. It is OpenSSL-EVP only, so same recipe as mochitls
  (-lcrypto) should apply; unproven until source is in hand.

## Berry1 source portability gaps found (shimmed, sources untouched)
`apple_compat.h` force-include fixes, for __APPLE__ only:
- `SOCK_CLOEXEC`/`SOCK_NONBLOCK`/`accept4()`/`MSG_NOSIGNAL`: Linux-only.
  Shim: private flag bits + fcntl FD_CLOEXEC/O_NONBLOCK after
  socket()/accept() (tiny fork/exec race vs atomic flags, noted);
  MSG_NOSIGNAL->0 relying on existing SIGPIPE ignore (SO_NOSIGPIPE TODO).
- `_POSIX_C_SOURCE` (mochitls) hides `RTLD_DEFAULT` on Darwin;
  `_DARWIN_C_SOURCE` must be defined first. (mochinode_net's _GNU_SOURCE
  accidentally worked.)
- `mbjs_runtime.h` copies differ: dynalib copy is Windows-only
  (HMODULE unconditional); sevm copy has the POSIX dlopen branch and was
  used here. Canonical header should be the berry0-patched one.
- OpenSSL headers must be isolated: `-I/usr/include` drags glibc
  (features.h/gnu/stubs-32.h fail). Vendored include/ avoids this.

## Vendored OpenSSL
`build-openssl-apple.sh`: 3.0.13 tarball sha256-verified, zig cc,
`darwin64-{arm64,x86_64}-cc no-shared no-asm no-tests` -> static
libssl.a/libcrypto.a + headers in `out/openssl-macos-<arch>/`
(configuration.h correctly OPENSSL_SYS_MACOSX). no-asm = slower crypto;
asm via perlasm+zig untested. Size trim options: no-legacy/no-deprecated,
hidden visibility, strip.
XCFramework: needs iOS slices + `xcodebuild -create-xcframework` (Mac).
Manual bundle layout (Info.plist + per-slice dirs) is possible but
unvalidated — do not ship hand-rolled XCFramework without Xcode check.

## Host / loader requirements (from berry1/berry2, still apply)
- Host mbjs: default visibility MBJS_* + `-Wl,-export_dynamic` (berry2
  build-system change; Apple runtime still UNTESTED).
- Loader: darwin/ios extension `.dylib` (berry0), arch suffix naming
  here `_<arch>.dylib` matches the .so convention.
- macOS distribution: codesign + notarize dylibs/host, hardened runtime;
  dlopen of unsigned dylib will be blocked for notarized apps.
- iOS: no loose dlopen (App Store) -> static link modules or signed
  .framework/XCFramework; fixed `mbjs_init_module` name collides when
  several modules link statically (rename per module / registry table);
  JIT unavailable (W^X) -> interpreter-only build.

## Next steps (after berry3 lands, Sensei decides)
1. Real Mac/CI macos runner: run host + dylibs, TLS/net runtime tests.
2. iOS SDK route (Xcode/osxcross/CI) + OpenSSL ios slices + XCFramework.
3. mochiossil/mochiws sources into repo, same build-apple.sh treatment.
4. Patch berry1 sources in-tree with __APPLE__ guards (drop shim),
   SO_NOSIGPIPE, canonical mbjs_runtime.h.
5. Universal (fat) dylib via lipo on Mac/CI; codesign/notarize pipeline.

## SubQ review (6.028 token) — applied / noted
- Deployment target pinned: default zig minos was macOS 15.0 (would refuse
  older Macs); now aarch64-macos.11.0 / x86_64-macos.10.13 in both scripts,
  OpenSSL rebuilt pinned. Verify LC_BUILD_VERSION after each build.
- arm64 macOS dyld requires at least ad-hoc codesign (`codesign -s -`) even
  locally; zig output is unsigned. Notarized host + foreign-team dylib also
  needs disable-library-validation entitlement. (SubQ; standard Apple rule.)
- dlopen default RTLD_LOCAL: host MBJS_* must be in the host export trie
  (-Wl,-export_dynamic is a real ld64 flag; berry2) and not dead-stripped
  (-Wl,-u,_MBJS_... if needed). Verify on Mac with dyld_info -exports.
- SIGPIPE global ignore leaks into host: replace with per-socket
  SO_NOSIGPIPE when sources are patched in-tree.
- OpenSSL 3.0.13 is behind later 3.0.x security fixes; bump vendored
  version before shipping (kept 3.0.13 here to match berry1 Linux proof).
- Shim fcntl failure should close(fd)+errno (currently best-effort).
