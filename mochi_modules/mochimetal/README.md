# mochimetal

JS/TS → C99 / x86-64 assembly compile framework for the **MochiBerry `mbjs` engine**.

`mbjs.xxx()` sudah ada dari lama; `mochimetal` adalah yang menyuplai surface itu
(beta engine `mbjs` **tidak** punya `globalThis.mbjs`) dan mengembangkannya jadi
framework driver dua layer:

```
node_modules/mochimetal/   layer 1 — pure JS: parser, codegen, driver, container writer
mochi_modules/mmtool/      layer 2 — native: toolchain discovery (root policy)
```

Import apa pun ikut memasang `globalThis.mbjs`, jadi `mbjs.compile(...)` langsung
bisa dipakai.

## API

```js
import 'mochimetal';   // atau require/import dari node_modules/mochimetal

mbjs.compile('ts', `
  function add(a: number, b: number): number { return a + b; }
  console.log(add(21, 21));
`, { format: 'exe' });
```

| entry | optimizer | catatan |
|---|---|---|
| `mbjs.compile(lang, src, opts)` | `-O2` | jalur teroptimasi |
| `mbjs.compilen(lang, src, opts)` | **tanpa** optimizer (`-O0 -fno-inline`) | untuk observability/debug |
| `mbjs.asm(src, opts)` | nasm tak punya optimizer | bukan "flag mati" — memang tidak ada |
| `mbjs.asmn(src, opts)` | — | alias, supaya penamaan tetap seragam |

`install(opts)` memasang semua itu ke `globalThis.mbjs`; idempoten, dan **tidak**
menimpa `mbjs` milik modul lain kecuali `opts.force`.

### Bahasa

`c` `c99` `c11` `c17` `lowlevel` `freestanding` `js` `javascript` `ts`
`typescript` `asm` `assembly` `nasm` `rust` `zig`

JS dan TS lewat `cmochicode` jadi C99 dulu, lalu **jalur C yang sama** — jadi
setiap bahasa JS/TS otomatis dapat optimizer, semua format, dan inline-asm.

### Format keluaran

`exe` `mz` `pe` `dll` `obj` (compiler host) · `flat` `elf` `firmware` `hex`

| format | cara | verifikasi |
|---|---|---|
| `exe`/`mz`/`pe`/`dll`/`obj` | compiler host | file ada, size > 0, magic `MZ` |
| `flat` | `-nostdlib -nostartfiles -static` + `objcopy -O binary` | byte pertama bukan `MZ`/`\x7fELF` |
| `elf` | cross compiler kalau ada, kalau tidak `formats.elf64()` membungkus payload flat | `readElf64()` ok, `machine`, `entry` |
| `firmware` | kontainer MMFW | `readFirmware()` + **CRC32 harus cocok** |
| `hex` | Intel HEX | baris pertama diawali `:`, terakhir `:00000001FF` |

`elf` hasil fallback **bare-metal** (tanpa interpreter, tanpa libc) dan hasilnya
membawa `elfKind` (`baremetal`/`hosted`) supaya pemanggil bisa tahu.

## Inline asm dalam JS/TS

`` asm`...`(a, b) `` diekstrak **sebelum** JS dioper ke cmochicode (codegen
JS→C tidak punya representasi untuk asm), jadi object terpisah, lalu dilink
bersama C:

```js
const v = asm`
  section .text
  mt_asm_block_0:
    mov rax, rcx
    add rax, rdx
    ret
`(19, 23);
```

Blok jadi symbol global `mt_asm_block_N`. **ABI-nya integer x64** (rcx, rdx, r8,
r9; arg ke-5+ di `[rsp+20h+8*i]`; hasil di rax): jangan berasumsi `double` datang
di register integer — MS ABI mengirim dua float pertama di xmm0/xmm1 dan kembalinya
keliru (terukur: 40, bukan 42).

Teks blok boleh tetap mendefinisikan sendiri `section`/`global`/label — copies
preamble-nya dibuang supaya label tidak terdefinisi dua kali.

## Dua dialek interpolasi

Keduanya hidup bersamaan di setiap sumber string yang diberikan ke
`compile`/`compilen`/`asm`:

- **`${expr}`** — ekspresi JS/TS, dievaluasi terhadap scope. Sama seperti template literal.
- **`%` ala printf** — `%d %s %i %u %x %X %o %f %e %g %c %p %ld %lu %lld %llu %zu %%`
  plus width/precision/flags (`%08x`, `%016lx`, `%.4f`, `%+d`, `%-5s`) dan
  positional `%1$d`.

Bonus asm: `%N` tanpa huruf konversi berarti "argumen N apa adanya" — `%1` jadi
`4` untuk `args: [4]`. Hanya aktif kalau memang ada args, supaya macro nasm
mentah (`%1`, `%define`, `%if`) tetap berarti polos kalau tidak ada.
`expand()` tidak pernah dijalankan dua kali atas teks yang sama.

## Freestanding

Format `flat`/`firmware`/`hex`/`elf` melink `-nostdlib -nostartfiles -static` plus
entry symbol (`_start` kalau sumbernya mendefinisikannya, kalau tidak `main`).
MinGW's crt0 menyuntikkan referensi ke `__main` ke fungsi **bernama `main`** —
karena itu driver melakukan dua tahap: rename main (`-Dmain=mt_user_main`),
compile jadi object sendiri, dan link dengan crt0 yang di-generate
(`_start` → `mt_user_main()` → `cli; hlt` loop). Tanpa itu link gagal dengan
`undefined reference to '__main'`.

## Controller / board (cross) builds

A controller build is a *cross* build with its own memory map and its own
flash image. It is never a host link dressed up differently:

```js
mbjs.compile('c', `
  typedef unsigned char u8;
  static volatile u8 *PORT_B = (u8 *)0x25;   /* ATmega328P PORTB */
  void main(void) {
    for (;;) { *PORT_B ^= 0x20; for (volatile unsigned long i = 0; i < 30000; i++) {} }
  }
`, { target: 'uno', format: 'controller' });
```

`opts.target` (or `opts.board`/`opts.mcu`) is a board preset; `format:
'controller'` returns the ELF at `r.path` and the burnable image at
`r.flashPath` (Intel HEX for AVR, raw binary for ARM). The board is real:
the ELF is checked as `ELF32/ET_EXEC` and, for AVR, `e_machine = 83`.

| board | mcu | isa | flash image |
|---|---|---|---|
| `uno` `nano` `atmega328p` | ATmega328P | avr (avr5) | `.hex` (ihex) |
| `mega2560` | ATmega2560 | avr (avr6) | `.hex` |
| `attiny85` | ATtiny85 | avr (avr25) | `.hex` |
| `bluepill` `stm32f103c8` | STM32F103C8 | arm cortex-m3 | `.bin` |
| `stm32f407` | STM32F407 | arm cortex-m4 | `.bin` |
| `pico` `rp2040` | RP2040 | arm cortex-m0+ | `.bin` |
| `esp32c3` | ESP32-C3 | riscv | `.hex` |
| `esp32s3` | ESP32-S3 | xtensa | `.bin` |

AVR uses the toolchain's own **device linker script** (a hand-written one
orphans the `.init8` startup and the link fails); ARM/RISC-V boards get a
generated `MEMORY/SECTIONS` script from `src/targets.js`.

The optimizer flag is real: measured 279 bytes `-Os` vs 439 bytes `-O0` on
the blink example above.

**Honesty rule:** if the cross compiler for a board is not installed, the
error names the exact prefix it wanted (e.g. `no cross compiler for avr
(board atmega328p) ... wanted one of: avr-gcc`) — it never silently falls
back to the host toolchain (that produced a Windows `WinMain` link error
and called it a controller build). The AVR toolchain is discovered only
after the native layer declares its root:

```js
import * as MMT from './mochi_modules/mmtool/index.js';
MMT.crossTools();          // registers the AVR root, then reports prefixes
```

## Menjalankan

```sh
mbjs.exe --std -m test/smoke.mjs      # 14 assertions
mbjs.exe --std -m test/formats.mjs    # 20 assertions, tiap format jadi artefak nyata
mbjs.exe --std -m test/mmtool.mjs     # layer-2 plugin
mbjs.exe --std -m test/controller.mjs # 28 assertions, AVR cross build end-to-end
mbjs.exe --std -m test/gap.mjs        # matriks 59 fitur JS/TS/JSX, semuanya harus L3
mbjs.exe --std -m test/jsx.mjs        # 13 kasus JSX/TSX terfokus (elemen React & Fragment)
```

Status terakhir: **62/62 hijau** (14 + 20 + 28) + mmtool lolos (semua path
tool absolute, `objcopy`, `nasm`, `gcc` hadir) dengan avr-gcc 16.1.0;
gap harness **59/59** L3, JSX suite **13/13**.

## Kontrak engine yang penting

- `os.read(fd, buf, offset, len)` — 4 argumen, buf `ArrayBuffer` (3 argumen mengembalikan 0).
- `os.stat` → `[obj, errno]`, dan **folder juga errno 2** (tak bisa bedakan dir/file; pakai `os.readdir`).
- `os.mkdir` **tidak rekursif** (`-2` kalau parent hilang).
- `std.popen(cmd, "r")` → File; baca dengan `f.readAsString()`, bukan `f.read()`.
- `DataView` mbjs **tidak punya `setUint64`** — tulis 64-bit sebagai dua `setUint32`.
- exit code di balik cmd.exe/Popen tidak bisa diandalkan → keberhasilan adalah
  **artefak di disk**, bukan exit code.
- cmd.exe di mbjs PATH-nya kekurangan System32 dan bin compiler → semua tool dipanggil
  dengan path absolut yang sudah diverifikasi lewat `--version`.
- `Date.now()` ada, `os.getpid` tidak → scratch dir dibedakan pakai timestamp,
  kalau tidak dua proses mbjs berbagi dir build yang sama dan compile gagal bisa
  terlihat sukses karena artefak basi.

## Lisensi

MIT.