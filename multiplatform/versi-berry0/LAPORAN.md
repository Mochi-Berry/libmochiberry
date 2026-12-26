# versi-berry0 — multiplatform/dedup upload VPS (2026-12-27)

Branch terpisah versi-nama sesuai perintah Sensei: `versi-berry0`.
Tidak campur main, tidak sentuh diff Archana tak tercommit di VPS `~/libmochiberry`.

## Dikerjakan di VPS `~/uploads` (53 folder lama; folder `*2`/`mochiide2` yang lagi diupload tidak disentuh)
- Dedup karantina (bukan hapus): 46 file ` (1)` identik sha256 -> `~/uploads-quarantine-20261227/` (47.779.635 byte), manifest `manifest-dedup.json`. 1 beda ditinggal (`libwasmyberry/.zig-cache/z/... (1)`), 20 file `.git/` dilewati. Archana sebelumnya sudah karantina sebagian di `~/quarantine-uploads-dedup-20261226` + `~/quarantine-uploads-ujung2-20261227`.
- Merge atomics->tostring basis tostring: `mbjs-jit.c` + `mbjs-repl.c` versi atomics masuk tostring (md5 cocok `cafc7c87...` / `c1b607c7...`), `mbjs.c` tostring dipertahankan (RegExp.escape ES2025 `mbjs.c:49767`), `results_full4.err` -> karantina merge-backup. Backup versi tostring lama di `uploads-quarantine-20261227/merge-backup/`.
- `mbjs_runtime.h`: 14 salinan identik dipatch guard POSIX `dlopen(NULL,RTLD_NOW|RTLD_GLOBAL)`/`dlsym` (Windows tetap GetModuleHandleA/GetProcAddress). sevm/shm sudah guarded, mochiyuva/native sudah portable.
- Shim JS: 65 hardcode `loadNative('x.dll')` -> `loadNative('x')` di 65 file. Backup semua file terpatch di `uploads-quarantine-20261227/prepatch-backup/`.
- Loader mochinode: ext per platform (win32 .dll, darwin/ios .dylib, linux .so), tidak coba .dll duluan di POSIX.
- Default POSIX: mochios platform/type/tmpdir/homedir/machine, mochipath sep/delimiter, mochiprocess platform/execPath + kernel32 hanya win32 (POSIX os.getpid bila ada).
- mochifs readdir: cabang POSIX opendir/readdir, Windows FindFirstFileA tetap.
- Resolver alias baru `mochi-alias/`: `@mochi:<nama>`, `@mochi/<nama>`, `node:<nama>` -> path kanonik sama (singleton), colon bukan folder, nativeFileName per platform/arch.

## Bukti tes nyata (Linux VPS + lokal)
- `node --test` mochi-alias: 14 pass, 0 fail.
- `gcc -fsyntax-only` (include takegawa/include): mochizlib PASS, mochiyuva PASS, mochifs PASS sesudah patch readdir, mbjs-jit.c PASS, mbjs-repl.c PASS.
- `gcc -shared -fPIC`: `/tmp/mochizlib_x86_64.so` 25080 B, `/tmp/mochifs_x86_64.so` 22224 B.
- RegExp.escape probe mbjs: `\x61\+b`.
- SubQ helper dipakai review (1891 token): risiko dlopen(NULL) butuh host -rdynamic/-export_dynamic, loader harus sediakan padanan .dll Windows.

## Belum terbukti / belum dikerjakan
- mochiossil + mochiws_portable: syntax FAIL `openssl/evp.h`/`openssl/ssl.h` tidak ada di VPS (perlu OpenSSL dev/vendored). mochitls Schannel, mochicrypto BCrypt, mochinode_net Winsock: backend POSIX/OpenSSL belum ditulis.
- Apple macOS/iOS: tidak ada toolchain di VPS, runtime UNTESTED. iOS perlu static/XCFramework, bukan dlopen bebas.
- Engine tostring full build belum dijalankan (syntax-only 2 file merge saja).
- Folder atomics belum dipensiunkan fisik (basis tostring sudah merge; pensiun = keputusan Sensei/Archana, file masih ada).
- Canonical shim fisik per folder (pindah node_modules/src -> src) belum; resolver alias yang jadi jembatan.
