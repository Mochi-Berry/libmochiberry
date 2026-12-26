# versi-berry4 — DRAFT persiapan Apple multiplatform (2026-12-27, BELUM push, menunggu berry3)

Persiapan saja di `~/workspace/multiplatform/versi-berry4/`. Main tidak
disentuh, diff Archana tidak disentuh, folder `*2`/`mochiide2` tidak
disentuh, tidak ada commit/push. Runtime Apple **UNTESTED** (tidak ada
Mac/iPhone; Mach-O tidak bisa jalan di VM Linux ini).

## Toolchain Apple cross di VM (dicek nyata)
- **zig 0.17.1** (salinan berrycrp di workspace) `zig cc -target
  aarch64-macos.11.0 / x86_64-macos.10.13`: JALAN — header libc Darwin +
  stub libSystem bawaan, link Mach-O dylib/exe. Ini jalur berry4.
- clang 23 `--target=arm64-apple-darwin`: codegen bisa (`-nostdinc`),
  tapi tidak ada header SDK (jatuh ke glibc, FAIL).
- osxcross/Xcode SDK: tidak terpasang. VPS tidak dicek: Berry tidak
  memegang password VPS terkini (diganti Sensei 2026-12-26), tanpa SSH.
- iOS (`aarch64-ios`/simulator/tvOS): zig TIDAK punya header libc iOS
  (`stdio.h`/`fcntl.h` not found, terbukti). Perlu Xcode SDK / osxcross
  SDK pack / CI runner macOS. XCFramework juga perlu `xcodebuild` (Mac).
- `zig objdump` Mach-O masih "TODO", GNU nm/objdump menolak Mach-O;
  bukti pakai `file` + `versi-berry4/macho_info.py`.

## Hasil cross-compile nyata (file berry1, sumber tidak diubah)
Shim `apple_compat.h` di-force-include; `build-apple.sh` bisa diulang,
log di `versi-berry4/out/evidence.txt`:
- `mochinode_net_arm64.dylib` 53.128 B + `mochinode_net_x86_64.dylib`
  23.392 B: Mach-O dylib, NOUNDEFS, load hanya `/usr/lib/libSystem.B.dylib`,
  export `_mbjs_init_module`, install_name `@rpath/...`, minos 11.0/10.13.
- `mochitls_arm64.dylib` 4.589.144 B + `mochitls_x86_64.dylib`
  4.311.868 B: sama, terlink **vendored OpenSSL static** (di bawah).
  Besar karena no-asm + OpenSSL penuh + belum strip; symtab masih
  ~7.5k simbol OpenSSL (exports trie ada via `exported_symbols_list`;
  zig ld menolak `-exported_symbol`).
- iOS: FAIL sesuai dugaan di atas (probe di script, bukan diam-diam skip).
- `mochiossil`: source tidak ada di workspace (hanya di uploads VPS) —
  TIDAK dicompile di sini. Resep sama seperti mochitls (-lcrypto),
  belum terbukti sampai source di tangan.
- CMake toolchain terbukti: `toolchain/macos-{arm64,x86_64}-zig.cmake`
  (+ wrapper zig-*.sh karena CMAKE_AR tak terima argumen) membangun
  mochinode_net arm64 dylib via CMake; `toolchain/ios-arm64.cmake`
  bentuknya saja + blocker jujur.

## Vendored OpenSSL static (nyata, bukan rencana)
`build-openssl-apple.sh`: OpenSSL 3.0.13 tarball sha256 cocok resmi
(`88525753...dae313`), zig cc, `darwin64-{arm64,x86_64}-cc no-shared
no-asm no-tests`, deployment target dipin (default zig minos 15.0
terlalu baru). Hasil `out/openssl-macos-{arm64,x86_64}/`:
libssl.a ~3,7 MB, libcrypto.a ~20,9 MB + header (configuration.h benar
OPENSSL_SYS_MACOSX). no-asm = kripto C portabel, lebih lambat; asm
perlasm+zig belum dites. 3.0.13 tertinggal security fix 3.0.x
berikutnya — naikkan versi sebelum rilis (di sini disamakan berry1).

## Celah portabilitas berry1 yang ketemu (detail NOTES-apple.md)
- `SOCK_CLOEXEC`/`SOCK_NONBLOCK`/`accept4()`/`MSG_NOSIGNAL` Linux-only
  -> shim fcntl sesudah socket/accept (race fork/exec kecil, dicatat),
  MSG_NOSIGNAL->0 + SIGPIPE ignore (SO_NOSIGPIPE TODO in-tree).
- `_POSIX_C_SOURCE` menyembunyikan `RTLD_DEFAULT` di Darwin; perlu
  `_DARWIN_C_SOURCE` duluan.
- Salinan `mbjs_runtime.h` beda-beda: salinan dynalib Windows-only,
  salinan sevm punya cabang POSIX dlopen (dipakai di sini). Header
  kanonik harus yang sudah dipatch berry0.
- Header OpenSSL sistem tak bisa `-I/usr/include` (narik glibc);
  header vendored terisolasi yang benar.

## Review SubQ
Dipakai (6.028 token): codesign ad-hoc wajib arm64 macOS (hasil zig
unsigned), RTLD_LOCAL/export trie host, SO_NOSIGPIPE, pin deployment
target (diterapkan + OpenSSL rebuild), CVE OpenSSL, CI macos runner.
Catatan: klaim SubQ "-export_dynamic ELF-only" tidak diikuti —
`-Wl,-export_dynamic` flag ld64 asli (sudah di berry2).

## Belum terbukti / langkah berikut (setelah berry3, keputusan Sensei)
- Runtime macOS/iOS UNTESTED: perlu Mac/CI macos (dlopen, init, TLS/net).
- iOS: SDK + slice OpenSSL iOS + XCFramework + static-link modul
  (dlopen bebas dilarang App Store; nama `mbjs_init_module` tabrakan
  bila statis; JIT W^X -> interpreter-only).
- mochiossil/mochiws source masuk repo, perlakuan build-apple.sh sama.
- Patch sumber berry1 in-tree `__APPLE__` (buang shim), universal/fat
  dylib via lipo, codesign/notarize.
