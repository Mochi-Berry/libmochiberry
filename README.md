# Dedup uploads Fase A — eksekusi karantina

Basis engine: **tostring** (superset atomics; atomics vs tostring beda hanya
mbjs.c, mbjs-jit.c, mbjs-repl.c, results_full4.err per cek Berry Chan).

## Hasil eksekusi (2026-12-26)
- **214 file** ` (1)` Fase A-regular dipindah ke
  `/home/ubuntu/quarantine-uploads-dedup-20261226/<path-relatif-sama>`
- Total **7.079.683 byte**, **0 skip**
- Pengaman: re-verifikasi ukuran+SHA-256 dup & counterpart tepat sebelum
  pindah, tolak symlink, pindah no-replace (hardlink lalu unlink sumber),
  re-hash sesudah pindah — semua cocok
- Manifest: `MANIFEST-FASE-A.json` + `ROLLBACK-FASE-A.txt` di root karantina
- Verifikasi: karantina 216 file (214 + manifest + rollback), 7,6 MB
- Rincian per folder: mochiberry_atomics 142, libwasmyberry 39,
  mochiasync_hooks 11, express 10, fs 10, include 2
- **Tidak ada file dihapus permanen.** Retensi karantina ≥30 hari.

## Sisa di uploads
67 file ` (1)`: Fase B cache/build 46 (47,78 MB), Fase C `.git` 20
(0,95 MB, tahan sampai fsck disetujui), 1 file berbeda (KEEP).

## Semua folder (53 folder uploads)
Urutan lanjut: konsolidasi mbjs_runtime.h → loader pakai resolver
@mochi/platform → net/ws ABI mochi_net → fs/crypto/zlib/sqlite POSIX →
tls OpenSSL verify+SNI → sandbox/shm/sevm terakhir. Shim v2
(mbplat+mochi_net) sudah terpush branch archana/shim-v2.
Review SubQ: docs/subq-review.txt (catatan: saran Fase C SubQ tidak
dijalankan; .git tetap tahan per review sebelumnya sampai fsck).
