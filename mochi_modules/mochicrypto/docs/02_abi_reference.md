# 02 — ABI Reference (mochicrypto)

- Native entry point: `mbjs_init_module()`
- ABI version: `MBC1`
- Header ABI:
- `include/mochicrypto.h`
- `include/mochicrypto_abi.h`

## Runtime exports (16 — from manifest.json)

- `aesCbcDecryptHex`
- `aesCbcEncryptHex`
- `aesCtrCryptHex`
- `aesGcmDecryptHex`
- `aesGcmEncryptHex`
- `hmacSha1Hex`
- `hmacSha256Hex`
- `hmacSha512Hex`
- `md5Hex`
- `pbkdf2Hex`
- `randomHex`
- `sha1Hex`
- `sha256Hex`
- `sha384Hex`
- `sha512Hex`
- `timingSafeEqual`

Symbols above are exposed by `mochi_modules/src/mochicrypto.c` through
`MBJS_AddModuleExportList()` inside `mbjs_init_module()`; the values are
recorded by `MBJS_SetModuleExportList()` in the module init func.

## Build variables (no absolute host paths)

- `ENGINE_INC`: directory holding `mbjs.h` + `mbjs_runtime.h` (default
  `../libmochiberry`; override at build time).
- Windows link libs: bcrypt, winhttp.
