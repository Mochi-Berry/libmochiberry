# Laporan test262 penuh — mbjs

Tanggal: 2026-12-27. Engine: `~/workspace/mbjs` MochiBerry 0.0.4_alpha (quickjs-ng 0.18.0).
test262 HEAD `3bdf15a6` (2026-12-20). Runner: `run-test262.py` (harness sta+assert+includes,
$262 stub minimal, negative/async/module/raw/onlyStrict ditangani, 1 mode per test,
timeout 10s, paralel 8). Fixture `_FIXTURE` dikecualikan: 54.111 test dijalankan.

## Hasil: 49.595 pass / 4.516 fail = 91,65%

| Area | Pass | Fail | Total | % |
|---|---:|---:|---:|---:|
| language | 23.698 | 289 | 23.987 | 98,8 |
| built-ins | 22.635 | 1.373 | 24.008 | 94,3 |
| annexB | 1.037 | 37 | 1.074 | 96,6 |
| harness | 117 | 2 | 119 | 98,3 |
| staging | 1.176 | 311 | 1.487 | 79,1 |
| intl402 | 932 | 2.504 | 3.436 | 27,1 |

Tanpa intl402: 48.663/50.675 = 96,0%. Intl/Temporal-locale lubang terbesar:
intl402/Temporal 100/2.071 (4,8%), built-ins/Temporal 3.804/4.628 (82,2%).

## Per fitur/stage (tag test262)
ES2015-2024 inti kuat: class 4.896/4.916, async-iteration 5.000/5.008,
destructuring-binding 6.673/6.679, BigInt 1.407/1.508, dynamic-import 921/1.011,
top-level-await 270/278.
ES2025: iterator-helpers 434/451, set-methods 193/193, RegExp.escape 20/21,
explicit-resource-management (`using`) 479/488, Array.fromAsync 96/99.
ES2026+ proposal: import-defer 247/252, joint-iteration 82/82, iterator-chunking
82/82, upsert 72/72, uint8array-base64 71/71, decorators 27/31,
source-phase-imports 188/253, Temporal 3.918/6.780 (57,8%, intl-nya jeblok).
ES2027+ proposal: ShadowRealm 0/64, await-dictionary 2/89, cross-realm 2/203
(host $262.createRealm tidak ada — sebagian artefak host, bukan murni engine).

## Gagal terbesar (ditandai)
- intl402/Temporal 1.971 fail, built-ins/Temporal 824, staging/sm 304,
  language/expressions 143, Atomics 142 (waitAsync 43/101, $262.agent tidak ada),
  intl402 NumberFormat/DateTimeFormat/DurationFormat ~46% masing-masing,
  Promise 112, module-code 106, ShadowRealm 64.
- Crash: 35 segfault (rc=-11), semua tail-call-optimization 0/35 — TCO belum ada
  dan rekursi dalam crash, bukan RangeError rapi. Timeout 1.
- Probe fitur sebelumnya 77/81 tetap berlaku sebagai cek fitur, angka di atas
  yang jadi klaim compliance.

## Batas runner (jujur)
- $262 stub: createRealm/agent/gc tidak nyata → cross-realm, Atomics agent,
  sebagian staging fail karena host, bukan engine.
- 1 mode strict/sloppy per test (bukan dua-duanya), jadi angka optimistis
  sedikit dibanding runner resmi.
- Module/dynamic-import rerun dengan cwd folder test (artefak /tmp diperbaiki,
  language naik 96,5→98,8%).

Raw: `results.json` (54.111 baris), `run-full.log`.
