# Laporan tes ES mendalam — MochiBerry/mbjs

Tanggal: 2026-12-27. Engine: `~/workspace/mbjs` = MochiBerry 0.0.4_alpha (base quickjs-ng 0.18.0).
Probe: `probe-es.js` (buatan Berry, 81 cek fitur per stage, eval terisolasi) + cek file terpisah.
SubQ helper dipakai review risiko klaim (1.788 token).

## BELUM: test262 penuh belum dijalankan
Repo tc39/test262 ter-clone shallow (54.406 file test, HEAD 2026-12-20) tapi kena
execution-risk check: menjalankan isi repo itu butuh gas plain Sensei khusus:
"Gas proses repo test262, run test di dalamnya di mbjs".
Begitu gas turun: runner per area (language/built-ins/annexB/intl402/staging),
angka pass/fail per area, bukan klaim umum. Push branch versi-berry-test262
juga belum, main tidak disentuh.

## Hasil probe mbjs: 77 pass / 4 fail dari 81
| Stage | Lolos |
|---|---|
| ES2015 | 16/16 |
| ES2016 | 2/2 |
| ES2017 | 4/4 |
| ES2018 | 6/6 |
| ES2019 | 5/5 |
| ES2020 | 6/6 |
| ES2021 | 5/5 |
| ES2022 | 6/6 |
| ES2023 | 3/3 |
| ES2024 | 5/5 |
| ES2025 | 6/6 |
| ES2026+ proposal | 9/10 |
| ES2027+ proposal | 4/7 |

Pembanding Node di mesin sama: 70/81 (mbjs di depan, terutama ES2026+: Temporal
parsial `Temporal.Now`, Iterator.zip, Math.sumPrecise, Map.getOrInsert, decorator).

Cek file terpisah: `using` explicit resource management PASS (dispose jalan),
decorator syntax PASS, static import PASS, dynamic import file PASS,
dynamic import `data:` URL FAIL (could not load module).

## Gagal (ditandai)
- ES2026+ AsyncIterator helpers: `AsyncIterator` tidak ada.
- ES2027+ ShadowRealm: tidak ada.
- ES2027+ Records/Tuples: tidak ada (stage 2, jangan klaim).
- ES2027+ Pipeline operator: tidak ada (stage 2).
- Temporal baru parsial: hanya `Temporal.Now`, bukan Temporal penuh.

## Batas klaim (SubQ review)
Probe fitur != compliance test262. Klaim aman: sebut stage + daftar fitur eksplisit
+ angka test262 setelah jalan. Prioritas test262: Proxy/Reflect, class private,
RegExp v/d/lookbehind, Iterator helpers ES2025, async iterator, using, Intl, Temporal.
