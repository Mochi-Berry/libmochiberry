# mochiossil / mochicrypto / @mochi/crypto — connected

One OpenSSL EVP backend, one JS shim, three names (the uploads tree had two
drifting shim copies and no copy in this tree at all):

- Native: `mochi_modules/src/mochiossil.c`, fused into the engine as
  `mbjs:mochiossil` + `mbjs:mochicrypto` when OpenSSL is found at build time
  (CMake `MBJS_WITH_MOCHIOSSL`, Makefile `pkg-config libcrypto`); without
  OpenSSL the engine builds as before and the shim reports unavailable.
  Also buildable as a loadNative plugin (`mbjs_init_module`).
- Shim: `../mochicrypto/src/index.js`; `mochiossil/src/index.js`,
  `node_modules/mochicrypto` (so `crypto`/`node:crypto` resolve) and
  `node_modules/@mochi/{crypto,mochicrypto}` re-export it.

## Audit findings fixed (uploads shim/native)

1. `subtle` only did raw importKey + PBKDF2 deriveBits + digest. Now:
   digest/importKey(raw,jwk,pkcs8,spki)/exportKey/generateKey/encrypt/
   decrypt/sign/verify/deriveBits/deriveKey/wrapKey/unwrapKey for
   AES-GCM/CBC/CTR, HMAC, X25519, Ed25519, ECDH/ECDSA P-256/P-384,
   RSA-OAEP/PSS/RSASSA, PBKDF2, HKDF.
2. Node surface had no sign/verify/createSign/createVerify/
   generateKeyPair(Sync)/diffieHellman/hkdf/scrypt/publicEncrypt/
   privateDecrypt/getHashes/getCiphers. All connected now.
3. `sha224` silently mapped to sha256 in the shim. Real SHA-224/HMAC-SHA224/
   HMAC-SHA384 native exports added.
4. Native `pbkdf2Hex` used the hex *string* as password (every other input
   was hex-decoded), so it failed its own selftest vector. Password is
   hex-decoded now; shim uses the native KDF instead of a JS reimplementation.
5. Native AES accepted any key length (non-16/24 fell through to AES-256:
   out-of-bounds key read), CBC/CTR IVs longer than 16 were truncated, GCM
   tag length unchecked. All validated; shim also checks bits vs key length.
6. GCM decrypt returned `""` on auth failure, indistinguishable from empty
   plaintext. `aesGcmDecryptHex2` returns `{"ok":0|1,"data":hex}`; shim and
   subtle use it (old export kept for compat).
7. `setAutoPadding` was a no-op; `aesCbcCryptHex(key,iv,data,decrypt,padding)`
   makes it real. `getRandomValues` only handled byte arrays; now all integer
   views + the 65536-byte WebCrypto limit. `timingSafeEqual` length mismatch
   now throws like Node.

## Native hex ABI (41 exports)

Legacy 16: randomHex, md5/sha1/sha256/sha384/sha512Hex,
hmacSha1/256/512Hex, pbkdf2Hex, aesGcmEncrypt/DecryptHex, aesCtrCryptHex,
aesCbcEncrypt/DecryptHex, timingSafeEqual.
New: sha224Hex, hmacSha224/384Hex, hkdfHex, scryptHex, aesGcmDecryptHex2,
aesCbcCryptHex, x25519{Generate,Public,Derive}Hex,
ed25519{Generate,Public,Sign,Verify}Hex, ec{Generate,Public,Derive}Hex,
ecdsa{Sign,Verify}Hex, rsa{Generate,Sign,Verify,Encrypt,Decrypt}Hex,
opensslVersion. Digest codes: 1 sha1, 2/0 sha256, 3 sha384, 4 sha512,
5 md5, 6 sha224. X25519 derive rejects all-zero (small-order) secrets.

## Tests

- `tests/test_crypto_shim.js` — every shim API vs RFC/NIST/Node vectors + tamper.
- `selftest/mochiossil_xcheck.js` — native subset (source + mbjsc bytecode parity).
