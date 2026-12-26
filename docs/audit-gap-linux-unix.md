# Audit gap Linux/Unix port MochiBerry (2026-12-26, review SubQ savant-latest)

Sumber: inventaris read-only `~/uploads` VPS (53 folder) + review SubQ via
ai.takashii.cv (key secure entry, tidak di repo).

## Gap ditemukan
1. **Loader hardcode .dll** — manifest/script `loadNative('x.dll')`, core
   `./mochi_modules/lib/<m>_x86_64.dll`. POSIX mati sebelum modul apa pun.
2. **14 modul native DLL-only** tanpa `.so`/`.dylib`: mochicrypto, mochifs,
   mochinode, mochinode_dynalib, mochinode_net, mochinode_sqlite, mochiossil,
   mochisandbox, mochitls, mochiwasmy, mochiws, mochiyuva, mochizlib,
   cmochicode (2 dll).
3. **mochitls Schannel+Winsock2** — tidak ada backend POSIX/Apple; verify
   sertifikat harus tetap on (jangan SSL_VERIFY_NONE) + SNI/hostname.
4. **mbjs_runtime.h drift** — 14 salinan identik + 3 varian beda
   (sevm/native, mochiyuva/native, mochilara). Audit diff sebelum konsolidasi.
5. **WinAPI berat**: sevm 34 file, shm 30 file; cmochicode 7, tostring 12,
   atomics 9. POSIX refs jauh lebih sedikit.
6. **JS os/process/timers/path** cek win32 eksklusif; path separator,
   case-sensitivity filesystem (Foo.js vs foo.js lolos Windows, gagal Linux).
7. **dynalib.c sudah dlopen POSIX** (RTLD_NOW|LOCAL) — pemanggil/manifest yang salah.
8. Event loop: epoll Linux vs kqueue Apple/BSD, jangan select fallback diam-diam.

## Ditutup hari ini (repo ini)
- `include/mbplat.h` shim C99 header-only: platform/arch, nama file native
  `<name>_<arch>.so/.dylib/.dll`, basename dari specifier `.dll` lama,
  dlopen/dlsym/dlclose/dlerror, clock monotonik, random OS
  (getrandom/urandom, BCrypt Windows), file size.
- `mochi_modules/@mochi/platform` resolver JS kandidat loadNative per platform.
- Tes Linux lulus (lihat README). Belum uji Windows/macOS/iOS.

## Urutan porting berikut (SubQ + audit)
1. Konsolidasi mbjs_runtime.h satu sumber setelah diff 3 varian.
2. Loader engine pakai resolver mbplat/@mochi/platform (satu tempat).
3. net/ws pakai ABI mochi_net v1 + shim socket yang sudah teruji.
4. fs/crypto/zlib POSIX+libc/OpenSSL sistem; sqlite libsqlite3 sistem.
5. tls backend OpenSSL/mbedTLS verify+SNI; sandbox seccomp/landlock;
   shm /dev/shm+mmap; ossil/yuva/wasmy/cmochicode/sevm terakhir per-file.
