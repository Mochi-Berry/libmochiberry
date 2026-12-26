# Laporan versi-berry6 — lebur folder *2 + karantina (2026-12-27)

Sensei: "Lebur jadi satu kerjakan sama ambil di yang dikarantina", "Jangan dibersihkan",
"Kamu cek dulu diff nya mana saja", "Terus pusj".
**Tidak ada file dihapus/dibersihkan.** Original *2 dan karantina utuh tidak diubah.

## Diff dulu (lengkap: multiplatform/versi-berry6/DIFF-folder-2.md, 7757 baris)
Excl .git/node_modules/build/.gradle/.kotlin, sha256:
- MochiLara2 vs quarantine/mochilara: sama 16, beda 24 **semua CRLF-only**, hanya-*2 74, hanya-karantina 0.
- mochijsnative2 vs quarantine/mochijsnative: sama 6, beda 24 CRLF-only, hanya-*2 1 (.gitattributes), hanya-karantina 0.
- mochimetal2 vs quarantine/mochimetal: sama 0, beda 15 CRLF-only, hanya-*2 2, hanya-karantina 0.
- mochiide2 vs ~/mochiide: sama 96, beda 1 (gradlew.bat CRLF), hanya-*2 6826, hanya-original 757.

Jadi 3 folder pertama: *2 = superset LF dari karantina, lebur = ambil *2 utuh.
Mochiide: union, 757 file original (ide/docs/extensions) diambil masuk.

## Lebur jadi satu di VPS (folder tanpa angka 2, union hardlink, .git copy nyata)
- `~/uploads/mochilara` ← MochiLara2 (210 file) + karantina (0 tambahan)
- `~/uploads/mochijsnative` ← mochijsnative2 (152) + karantina (0)
- `~/uploads/mochimetal` ← mochimetal2 (26) + karantina (0)
- `~/uploads/mochiide` ← mochiide2 (7362) + ~/mochiide (**1126 file ditambah**, incl 757 source/docs)
- Tiap folder ada `LEBUR-berry6.json`. Disk VPS 8.6G free sesudahnya.

## Patch Winsock mochilara (di folder lebur saja, original tidak berubah)
`multiplatform/versi-berry6/mochilara-native/`:
- mochilara.c + mochilara_features.c: guard `_WIN32` Winsock2/BCrypt vs POSIX
  (sys/socket, fcntl nonblocking, errno/EWOULDBLOCK, SIGPIPE ignore,
  /dev/urandom CSPRNG, timeval timeout, strncasecmp, SO_REUSEADDR).
- SQLite dlopen candidates: libsqlite3.so.0/.so/.dylib.
- CMakeLists: arch arm64/x86_64 detect, link dl di POSIX, ws2_32 di Windows.
- manifest: binaries linux .so + macos .dylib ditambah.

## Build/test nyata Linux VPS x86_64
- `gcc -shared mochilara.c mochilara_features.c` → `lib/mochilara_x86_64.so` 49.248 B, BUILD_OK,
  export `mbjs_init_module`, dlopen OK.
- ctypes: sha256("abc") = ba7816bf…20015ad cocok vektor, randomHex 16B keluar,
  httpRequest GET lokal → status 200 body "halo-berry6".
- mochimetal: test path `E:/mochimetal/...` → relatif (9 file), smoke **5 PASS 9 FAIL**
  (require/root/compiler/nasm tidak ada di runtime ini — pre-existing, ditandai).
- mochijsnative: syntax JS ok; C belum compile, `mbjs_runtime.h`/`dynalib.h` tidak ada di foldernya (MOCHI_INC eksternal).

## Ditandai BELUM
- Apple macOS/iOS runtime mochilara untested (baru guard POSIX + manifest).
- mochimetal smoke 9 fail di atas; mochijsnative build native belum.
- mochiide lebur belum build/test gradle (union saja, branch mochi/agent-multi dirty warisan *2).
- Folder *2 lama masih ada berdampingan (sesuai "jangan dibersihkan"), belum di-rename fisik.
