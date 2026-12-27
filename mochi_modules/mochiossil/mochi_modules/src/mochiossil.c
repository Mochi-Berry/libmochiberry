/*
 * mochiossil.c — OpenSSL EVP crypto backend for MochiBerry (fused + plugin).
 *
 * Hex-in/hex-out ABI, backward compatible with the uploads mochiossil
 * (16 exports) plus the previously unconnected primitives:
 *   sha224Hex, hmacSha224Hex, hmacSha384Hex, hkdfHex, scryptHex,
 *   aesGcmDecryptHex2 (auth-failure distinguishable from empty plaintext),
 *   aesCbcCryptHex (explicit decrypt/padding flags),
 *   x25519{Generate,Public,Derive}Hex,
 *   ed25519{Generate,Public,Sign,Verify}Hex,
 *   ec{Generate,Public,Derive}Hex, ecdsa{Sign,Verify}Hex  (P-256/P-384),
 *   rsa{Generate,Sign,Verify,Encrypt,Decrypt}Hex (DER keys, PKCS1/PSS/OAEP)
 *
 * Fixes vs uploads version: AES key length is validated (16/24/32) instead
 * of silently falling through to AES-256 (out-of-bounds key read), CBC/CTR
 * IV must be exactly 16 bytes, GCM tag 4..16 bytes, pbkdf2Hex password is
 * hex-decoded like every other input (was: raw hex string used as password).
 *
 * Fused into the engine when MBJS_RUNTIME_EMBEDDED (registered as
 * mbjs:mochiossil / mbjs:mochicrypto from mbjs-cli.c, only when OpenSSL was
 * found at build time); otherwise a loadNative plugin exporting
 * mbjs_init_module. Engine symbols resolve via mbjs_runtime.h either way.
 */
#include "mbjs_runtime.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/kdf.h>
#include <openssl/core_names.h>
#include <openssl/params.h>
#include <openssl/param_build.h>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/crypto.h>
#include <openssl/err.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static MBJSRuntime rt;

/* ---------- hex / JS helpers ---------- */
static char *js_cstr_len(MBJSContext *ctx, MBJSValueConst v, size_t *out_len)
{
    size_t len = 0;
    const char *p = rt.ToCStringLen(ctx, &len, v, false);
    char *out;
    if (!p) return NULL;
    out = (char *)malloc(len + 1);
    if (!out) { rt.FreeCString(ctx, p); return NULL; }
    memcpy(out, p, len); out[len] = 0;
    rt.FreeCString(ctx, p);
    if (out_len) *out_len = len;
    return out;
}
static MBJSValue js_str(MBJSContext *ctx, const char *s, size_t len)
{ return rt.NewStringLen(ctx, s ? s : "", s ? len : 0); }
static MBJSValue js_error(MBJSContext *ctx, const char *what)
{ rt.ThrowTypeError(ctx, "mochiossil: %s", what); return MBJS_EXCEPTION; }
static double js_number(MBJSContext *ctx, MBJSValueConst v)
{ double d = 0; if (rt.ToFloat64(ctx, &d, v) != 0) return 0; return d; }
static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static unsigned char *hex_bytes(MBJSContext *ctx, MBJSValueConst value, size_t *out_len)
{
    char *text = js_cstr_len(ctx, value, NULL);
    size_t len, i;
    unsigned char *out;
    if (!text) return NULL;
    len = strlen(text);
    if (len % 2 != 0) { free(text); js_error(ctx, "hex input must have even length"); return NULL; }
    out = (unsigned char *)malloc(len / 2 + 1);
    if (!out) { free(text); js_error(ctx, "out of memory"); return NULL; }
    for (i = 0; i < len / 2; i++) {
        int hi = hexval(text[i * 2]), lo = hexval(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) { free(text); free(out); js_error(ctx, "invalid hex input"); return NULL; }
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    free(text); out[len / 2] = 0;
    if (out_len) *out_len = len / 2;
    return out;
}
static char *bytes_hex(const unsigned char *data, size_t len)
{
    static const char t[] = "0123456789abcdef";
    char *out = (char *)malloc(len * 2 + 1);
    size_t i;
    if (!out) return NULL;
    for (i = 0; i < len; i++) { out[i*2] = t[data[i] >> 4]; out[i*2+1] = t[data[i] & 15]; }
    out[len * 2] = 0;
    return out;
}
static MBJSValue hex_result(MBJSContext *ctx, const unsigned char *data, size_t len)
{
    char *hex = bytes_hex(data, len);
    MBJSValue out;
    if (!hex) return js_error(ctx, "out of memory");
    out = js_str(ctx, hex, strlen(hex));
    free(hex);
    return out;
}
/* {"privateKey":"hex","publicKey":"hex"} */
static MBJSValue keypair_result(MBJSContext *ctx, const unsigned char *priv, size_t plen,
                                const unsigned char *pub, size_t publen)
{
    char *ph = bytes_hex(priv, plen), *uh = bytes_hex(pub, publen);
    char *json; MBJSValue out;
    if (!ph || !uh) { free(ph); free(uh); return js_error(ctx, "out of memory"); }
    json = (char *)malloc(strlen(ph) + strlen(uh) + 40);
    if (!json) { free(ph); free(uh); return js_error(ctx, "out of memory"); }
    sprintf(json, "{\"privateKey\":\"%s\",\"publicKey\":\"%s\"}", ph, uh);
    out = js_str(ctx, json, strlen(json));
    free(ph); free(uh); free(json);
    return out;
}
/* digest code: 0/2 sha256 (0 = legacy default), 1 sha1, 3 sha384,
   4 sha512, 5 md5, 6 sha224 */
static const EVP_MD *md_of(int code)
{
    switch (code) {
    case 1: return EVP_sha1();
    case 3: return EVP_sha384();
    case 4: return EVP_sha512();
    case 5: return EVP_md5();
    case 6: return EVP_sha224();
    default: return EVP_sha256();
    }
}

/* ---------- hash / hmac / random ---------- */
static MBJSValue hash_hex(MBJSContext *ctx, const EVP_MD *md, MBJSValueConst value)
{
    size_t n = 0; unsigned char *data = hex_bytes(ctx, value, &n);
    unsigned char digest[EVP_MAX_MD_SIZE]; unsigned int dlen = 0;
    MBJSValue out;
    if (!data) return MBJS_EXCEPTION;
    if (EVP_Digest(data, n, digest, &dlen, md, NULL) != 1) { free(data); return js_error(ctx, "digest failed"); }
    out = hex_result(ctx, digest, dlen); free(data); return out;
}
static MBJSValue hmac_hex(MBJSContext *ctx, const EVP_MD *md, MBJSValueConst kv, MBJSValueConst dv)
{
    size_t kn = 0, dn = 0;
    unsigned char *key = hex_bytes(ctx, kv, &kn), *data = hex_bytes(ctx, dv, &dn);
    unsigned char digest[EVP_MAX_MD_SIZE]; unsigned int dlen = 0;
    MBJSValue out;
    if (!key || !data) { free(key); free(data); return MBJS_EXCEPTION; }
    if (!HMAC(md, key, (int)kn, data, dn, digest, &dlen)) { free(key); free(data); return js_error(ctx, "hmac failed"); }
    out = hex_result(ctx, digest, dlen); free(key); free(data); return out;
}
static MBJSValue crypto_random(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t len; unsigned char *buf; MBJSValue out; (void)t;
    if (argc < 1) return js_error(ctx, "randomHex needs a length");
    len = (size_t)js_number(ctx, argv[0]);
    if (len == 0 || len > 1024 * 1024) return js_error(ctx, "invalid random length");
    buf = (unsigned char *)malloc(len);
    if (!buf) return js_error(ctx, "out of memory");
    if (RAND_bytes(buf, (int)len) != 1) { free(buf); return js_error(ctx, "random failed"); }
    out = hex_result(ctx, buf, len); free(buf); return out;
}
#define HASH_FN(name, md_fn) \
static MBJSValue name(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv) \
{ (void)t; if (argc < 1) return js_error(ctx, #name " needs data"); return hash_hex(ctx, md_fn(), argv[0]); }
#define HMAC_FN(name, md_fn) \
static MBJSValue name(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv) \
{ (void)t; if (argc < 2) return js_error(ctx, #name " needs key and data"); return hmac_hex(ctx, md_fn(), argv[0], argv[1]); }
HASH_FN(crypto_md5, EVP_md5)
HASH_FN(crypto_sha1, EVP_sha1)
HASH_FN(crypto_sha224, EVP_sha224)
HASH_FN(crypto_sha256, EVP_sha256)
HASH_FN(crypto_sha384, EVP_sha384)
HASH_FN(crypto_sha512, EVP_sha512)
HMAC_FN(crypto_hmac_sha1, EVP_sha1)
HMAC_FN(crypto_hmac_sha224, EVP_sha224)
HMAC_FN(crypto_hmac_sha256, EVP_sha256)
HMAC_FN(crypto_hmac_sha384, EVP_sha384)
HMAC_FN(crypto_hmac_sha512, EVP_sha512)

/* ---------- KDFs ---------- */
static MBJSValue crypto_pbkdf2(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t pn = 0, sn = 0; unsigned char *pwd, *salt, *out_buf;
    int iters, klen; MBJSValue out; (void)t;
    if (argc < 5) return js_error(ctx, "pbkdf2Hex needs password, salt, iterations, length, hashCode");
    pwd = hex_bytes(ctx, argv[0], &pn); salt = hex_bytes(ctx, argv[1], &sn);
    if (!pwd || !salt) { free(pwd); free(salt); return MBJS_EXCEPTION; }
    iters = (int)js_number(ctx, argv[2]); klen = (int)js_number(ctx, argv[3]);
    if (iters <= 0 || klen <= 0 || klen > 1024 * 1024) { free(pwd); free(salt); return js_error(ctx, "invalid pbkdf2 parameters"); }
    out_buf = (unsigned char *)malloc((size_t)klen);
    if (!out_buf) { free(pwd); free(salt); return js_error(ctx, "out of memory"); }
    if (PKCS5_PBKDF2_HMAC((const char *)pwd, (int)pn, salt, (int)sn, iters,
                          md_of((int)js_number(ctx, argv[4])), klen, out_buf) != 1) {
        free(pwd); free(salt); free(out_buf); return js_error(ctx, "pbkdf2 failed");
    }
    out = hex_result(ctx, out_buf, (size_t)klen);
    free(pwd); free(salt); free(out_buf); return out;
}
/* hkdfHex(hashCode, ikm, salt, info, length) */
static MBJSValue crypto_hkdf(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t ikn = 0, sn = 0, in_n = 0;
    unsigned char *ikm, *salt, *info, *out_buf;
    int klen, code; EVP_PKEY_CTX *pctx; MBJSValue out; (void)t;
    if (argc < 5) return js_error(ctx, "hkdfHex needs hashCode, ikm, salt, info, length");
    code = (int)js_number(ctx, argv[0]);
    ikm = hex_bytes(ctx, argv[1], &ikn); salt = hex_bytes(ctx, argv[2], &sn); info = hex_bytes(ctx, argv[3], &in_n);
    klen = (int)js_number(ctx, argv[4]);
    if (!ikm || !salt || !info) { free(ikm); free(salt); free(info); return MBJS_EXCEPTION; }
    if (klen <= 0 || klen > 255 * 64) { free(ikm); free(salt); free(info); return js_error(ctx, "invalid hkdf length"); }
    out_buf = (unsigned char *)malloc((size_t)klen);
    pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
    if (!out_buf || !pctx || EVP_PKEY_derive_init(pctx) <= 0 ||
        EVP_PKEY_CTX_set_hkdf_md(pctx, md_of(code)) <= 0 ||
        EVP_PKEY_CTX_set1_hkdf_salt(pctx, salt, (int)sn) <= 0 ||
        EVP_PKEY_CTX_set1_hkdf_key(pctx, ikm, (int)ikn) <= 0 ||
        (in_n && EVP_PKEY_CTX_add1_hkdf_info(pctx, info, (int)in_n) <= 0) ||
        EVP_PKEY_derive(pctx, out_buf, &(size_t){(size_t)klen}) <= 0) {
        EVP_PKEY_CTX_free(pctx); free(ikm); free(salt); free(info); free(out_buf);
        return js_error(ctx, "hkdf failed");
    }
    EVP_PKEY_CTX_free(pctx);
    out = hex_result(ctx, out_buf, (size_t)klen);
    free(ikm); free(salt); free(info); free(out_buf); return out;
}
/* scryptHex(password, salt, N, r, p, length) */
static MBJSValue crypto_scrypt(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t pn = 0, sn = 0; unsigned char *pwd, *salt, *out_buf;
    uint64_t N; int r, p, klen; MBJSValue out; (void)t;
    if (argc < 6) return js_error(ctx, "scryptHex needs password, salt, N, r, p, length");
    pwd = hex_bytes(ctx, argv[0], &pn); salt = hex_bytes(ctx, argv[1], &sn);
    if (!pwd || !salt) { free(pwd); free(salt); return MBJS_EXCEPTION; }
    N = (uint64_t)js_number(ctx, argv[2]); r = (int)js_number(ctx, argv[3]);
    p = (int)js_number(ctx, argv[4]); klen = (int)js_number(ctx, argv[5]);
    if (N < 2 || (N & (N - 1)) || r <= 0 || p <= 0 || klen <= 0 || klen > 1024 * 1024) {
        free(pwd); free(salt); return js_error(ctx, "invalid scrypt parameters (N must be a power of two > 1)");
    }
    out_buf = (unsigned char *)malloc((size_t)klen);
    if (!out_buf) { free(pwd); free(salt); return js_error(ctx, "out of memory"); }
    if (EVP_PBE_scrypt((const char *)pwd, pn, salt, sn, N, (uint64_t)r, (uint64_t)p,
                       128ull * 1024 * 1024, out_buf, (size_t)klen) != 1) {
        free(pwd); free(salt); free(out_buf); return js_error(ctx, "scrypt failed");
    }
    out = hex_result(ctx, out_buf, (size_t)klen);
    free(pwd); free(salt); free(out_buf); return out;
}

/* ---------- AES ---------- */
static const EVP_CIPHER *aes_cipher(size_t key_len, const char *mode)
{
    if (key_len == 16) return !strcmp(mode,"gcm") ? EVP_aes_128_gcm() : !strcmp(mode,"ctr") ? EVP_aes_128_ctr() : EVP_aes_128_cbc();
    if (key_len == 24) return !strcmp(mode,"gcm") ? EVP_aes_192_gcm() : !strcmp(mode,"ctr") ? EVP_aes_192_ctr() : EVP_aes_192_cbc();
    if (key_len == 32) return !strcmp(mode,"gcm") ? EVP_aes_256_gcm() : !strcmp(mode,"ctr") ? EVP_aes_256_ctr() : EVP_aes_256_cbc();
    return NULL;
}
static MBJSValue aes_gcm_encrypt(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t kn=0, ivn=0, an=0, dn=0;
    unsigned char *key,*iv,*aad,*data,*out=NULL,tag[16];
    EVP_CIPHER_CTX *c = NULL; int done=0, fl=0; MBJSValue r; (void)t;
    if (argc < 4) return js_error(ctx, "aesGcmEncryptHex needs key, iv, aad, data");
    key=hex_bytes(ctx,argv[0],&kn); iv=hex_bytes(ctx,argv[1],&ivn);
    aad=hex_bytes(ctx,argv[2],&an); data=hex_bytes(ctx,argv[3],&dn);
    if (!key||!iv||!aad||!data) goto fail;
    if (!aes_cipher(kn,"gcm")) { r=js_error(ctx,"invalid AES key length (16/24/32)"); goto cleanup; }
    if (ivn == 0) { r=js_error(ctx,"invalid GCM iv length"); goto cleanup; }
    c = EVP_CIPHER_CTX_new(); out = (unsigned char*)malloc(dn + 16);
    if (!c || !out) goto fail;
    if (EVP_EncryptInit_ex(c, aes_cipher(kn,"gcm"), NULL, NULL, NULL)!=1) goto fail;
    if (EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, (int)ivn, NULL)!=1) goto fail;
    if (EVP_EncryptInit_ex(c, NULL, NULL, key, iv)!=1) goto fail;
    if (an && EVP_EncryptUpdate(c, NULL, &done, aad, (int)an)!=1) goto fail;
    if (EVP_EncryptUpdate(c, out, &done, data, (int)dn)!=1) goto fail;
    if (EVP_EncryptFinal_ex(c, out+done, &fl)!=1) goto fail;
    done += fl;
    if (EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, 16, tag)!=1) goto fail;
    { char *dh=bytes_hex(out,(size_t)done), *th=bytes_hex(tag,16), *json;
      if (!dh||!th){free(dh);free(th);goto fail;}
      json=(char*)malloc(strlen(dh)+strlen(th)+24);
      sprintf(json,"{\"data\":\"%s\",\"tag\":\"%s\"}",dh,th);
      r=js_str(ctx,json,strlen(json)); free(dh);free(th);free(json); }
    goto cleanup;
fail: r = js_error(ctx, "aes-gcm encrypt failed");
cleanup:
    EVP_CIPHER_CTX_free(c); free(out); free(key);free(iv);free(aad);free(data); return r;
}
/* shared decrypt; v2 returns {"ok":1,"data":hex} / {"ok":0,"data":""} so an
   empty plaintext is distinguishable from an authentication failure. */
static MBJSValue aes_gcm_decrypt_impl(MBJSContext *ctx, int argc, MBJSValueConst *argv, int v2)
{
    size_t kn=0, ivn=0, an=0, dn=0, tn=0;
    unsigned char *key,*iv,*aad,*data,*tag,*out=NULL;
    EVP_CIPHER_CTX *c = NULL; int done=0, fl=0; MBJSValue r;
    if (argc < 5) return js_error(ctx, "aesGcmDecryptHex needs key, iv, aad, data, tag");
    key=hex_bytes(ctx,argv[0],&kn); iv=hex_bytes(ctx,argv[1],&ivn);
    aad=hex_bytes(ctx,argv[2],&an); data=hex_bytes(ctx,argv[3],&dn); tag=hex_bytes(ctx,argv[4],&tn);
    if (!key||!iv||!aad||!data||!tag) goto fail;
    if (!aes_cipher(kn,"gcm")) { r=js_error(ctx,"invalid AES key length (16/24/32)"); goto cleanup; }
    if (ivn == 0) { r=js_error(ctx,"invalid GCM iv length"); goto cleanup; }
    if (tn < 4 || tn > 16) { r=js_error(ctx,"invalid GCM tag length (4..16)"); goto cleanup; }
    c = EVP_CIPHER_CTX_new(); out = (unsigned char*)malloc(dn + 16);
    if (!c || !out) goto fail;
    if (EVP_DecryptInit_ex(c, aes_cipher(kn,"gcm"), NULL, NULL, NULL)!=1) goto fail;
    if (EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, (int)ivn, NULL)!=1) goto fail;
    if (EVP_DecryptInit_ex(c, NULL, NULL, key, iv)!=1) goto fail;
    if (an && EVP_DecryptUpdate(c, NULL, &done, aad, (int)an)!=1) goto fail;
    if (EVP_DecryptUpdate(c, out, &done, data, (int)dn)!=1) goto fail;
    if (EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, (int)tn, tag)!=1) goto fail;
    if (EVP_DecryptFinal_ex(c, out+done, &fl)!=1) {
        r = v2 ? js_str(ctx, "{\"ok\":0,\"data\":\"\"}", 18) : js_str(ctx, "", 0);
        goto cleanup;
    }
    done += fl;
    if (v2) { char *dh=bytes_hex(out,(size_t)done), *json;
        if (!dh) goto fail;
        json=(char*)malloc(strlen(dh)+24);
        sprintf(json,"{\"ok\":1,\"data\":\"%s\"}",dh);
        r=js_str(ctx,json,strlen(json)); free(dh); free(json);
    } else r = hex_result(ctx, out, (size_t)done);
    goto cleanup;
fail: r = js_error(ctx, "aes-gcm decrypt failed");
cleanup:
    EVP_CIPHER_CTX_free(c); free(out); free(key);free(iv);free(aad);free(data);free(tag); return r;
}
static MBJSValue aes_gcm_decrypt(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ (void)t; return aes_gcm_decrypt_impl(ctx, argc, argv, 0); }
static MBJSValue aes_gcm_decrypt2(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ (void)t; return aes_gcm_decrypt_impl(ctx, argc, argv, 1); }

/* aesCbcCryptHex(key, iv, data, decrypt, padding) */
static MBJSValue aes_cbc_crypt(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t kn=0, ivn=0, dn=0; unsigned char *key,*iv,*data,*out=NULL;
    EVP_CIPHER_CTX *c=NULL; int done=0, fl=0, decrypt, padding; MBJSValue r; (void)t;
    if (argc < 3) return js_error(ctx, "aesCbcCryptHex needs key, iv, data[, decrypt, padding]");
    decrypt = argc > 3 && js_number(ctx, argv[3]) != 0;
    padding = argc <= 4 || js_number(ctx, argv[4]) != 0;
    key=hex_bytes(ctx,argv[0],&kn); iv=hex_bytes(ctx,argv[1],&ivn); data=hex_bytes(ctx,argv[2],&dn);
    if (!key||!iv||!data) goto fail;
    if (!aes_cipher(kn,"cbc")) { r=js_error(ctx,"invalid AES key length (16/24/32)"); goto cleanup; }
    if (ivn != 16) { r=js_error(ctx,"invalid CBC iv length (16)"); goto cleanup; }
    if (!padding && dn % 16 != 0) { r=js_error(ctx,"data length must be a multiple of 16 without padding"); goto cleanup; }
    c=EVP_CIPHER_CTX_new(); out=(unsigned char*)malloc(dn+32);
    if (!c||!out) goto fail;
    if ((decrypt?EVP_DecryptInit_ex:EVP_EncryptInit_ex)(c, aes_cipher(kn,"cbc"), NULL, key, iv)!=1) goto fail;
    EVP_CIPHER_CTX_set_padding(c, padding);
    if ((decrypt?EVP_DecryptUpdate:EVP_EncryptUpdate)(c, out, &done, data, (int)dn)!=1) goto fail;
    if ((decrypt?EVP_DecryptFinal_ex:EVP_EncryptFinal_ex)(c, out+done, &fl)!=1) goto fail;
    done+=fl; r=hex_result(ctx,out,(size_t)done); goto cleanup;
fail: r=js_error(ctx, decrypt?"aes-cbc decrypt failed (bad padding?)":"aes-cbc encrypt failed");
cleanup: EVP_CIPHER_CTX_free(c); free(out); free(key);free(iv);free(data); return r;
}
static MBJSValue aes_cbc_encrypt(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ MBJSValueConst a[5]; int i; for(i=0;i<argc&&i<3;i++)a[i]=argv[i]; a[3]=MBJS_NewInt32(ctx,0); a[4]=MBJS_NewInt32(ctx,1);
  return aes_cbc_crypt(ctx,t,5,a); }
static MBJSValue aes_cbc_decrypt(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ MBJSValueConst a[5]; int i; for(i=0;i<argc&&i<3;i++)a[i]=argv[i]; a[3]=MBJS_NewInt32(ctx,1); a[4]=MBJS_NewInt32(ctx,1);
  return aes_cbc_crypt(ctx,t,5,a); }
static MBJSValue aes_ctr_crypt(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t kn=0, ivn=0, dn=0; unsigned char *key,*iv,*data,*out=NULL;
    EVP_CIPHER_CTX *c=NULL; int done=0, fl=0; MBJSValue r; (void)t;
    if (argc < 3) return js_error(ctx, "aesCtrCryptHex needs key, iv, data");
    key=hex_bytes(ctx,argv[0],&kn); iv=hex_bytes(ctx,argv[1],&ivn); data=hex_bytes(ctx,argv[2],&dn);
    if (!key||!iv||!data) goto fail;
    if (!aes_cipher(kn,"ctr")) { r=js_error(ctx,"invalid AES key length (16/24/32)"); goto cleanup; }
    if (ivn != 16) { r=js_error(ctx,"invalid CTR iv length (16)"); goto cleanup; }
    c=EVP_CIPHER_CTX_new(); out=(unsigned char*)malloc(dn+16);
    if (!c||!out) goto fail;
    if (EVP_EncryptInit_ex(c, aes_cipher(kn,"ctr"), NULL, key, iv)!=1) goto fail;
    if (EVP_EncryptUpdate(c, out, &done, data, (int)dn)!=1) goto fail;
    if (EVP_EncryptFinal_ex(c, out+done, &fl)!=1) goto fail;
    done+=fl; r=hex_result(ctx,out,(size_t)done); goto cleanup;
fail: r=js_error(ctx,"aes-ctr failed");
cleanup: EVP_CIPHER_CTX_free(c); free(out); free(key);free(iv);free(data); return r;
}
static MBJSValue crypto_timing_safe_equal(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t an=0, bn=0; unsigned char *a,*b; int eq; (void)t;
    if (argc < 2) return js_error(ctx, "timingSafeEqual needs two values");
    a=hex_bytes(ctx,argv[0],&an); b=hex_bytes(ctx,argv[1],&bn);
    if (!a||!b){free(a);free(b);return MBJS_EXCEPTION;}
    eq = (an==bn) && CRYPTO_memcmp(a,b,an)==0;
    free(a);free(b);
    return MBJS_NewInt32(ctx, eq);
}

/* ---------- raw-key algorithms: X25519 / Ed25519 ---------- */
static EVP_PKEY *raw_priv(int type, const unsigned char *buf, size_t n)
{ return EVP_PKEY_new_raw_private_key(type, NULL, buf, n); }
static EVP_PKEY *raw_pub(int type, const unsigned char *buf, size_t n)
{ return EVP_PKEY_new_raw_public_key(type, NULL, buf, n); }
static int raw_pub_bytes(EVP_PKEY *p, unsigned char *out, size_t *n)
{ return EVP_PKEY_get_raw_public_key(p, out, n); }

static MBJSValue curve_generate(MBJSContext *ctx, int type)
{
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(type, NULL);
    EVP_PKEY *p = NULL; unsigned char priv[32], pub[32];
    size_t pn = 32, un = 32; MBJSValue r;
    if (!c || EVP_PKEY_keygen_init(c) <= 0 || EVP_PKEY_keygen(c, &p) <= 0 ||
        EVP_PKEY_get_raw_private_key(p, priv, &pn) != 1 || raw_pub_bytes(p, pub, &un) != 1)
        r = js_error(ctx, "key generation failed");
    else r = keypair_result(ctx, priv, pn, pub, un);
    EVP_PKEY_free(p); EVP_PKEY_CTX_free(c);
    OPENSSL_cleanse(priv, sizeof(priv));
    return r;
}
static MBJSValue curve_public(MBJSContext *ctx, int type, MBJSValueConst v)
{
    size_t n=0, un=32; unsigned char *priv, pub[32]; EVP_PKEY *p; MBJSValue r;
    priv = hex_bytes(ctx, v, &n);
    if (!priv) return MBJS_EXCEPTION;
    if (n != 32) { free(priv); return js_error(ctx, "private key must be 32 bytes"); }
    p = raw_priv(type, priv, n);
    if (!p || raw_pub_bytes(p, pub, &un) != 1) r = js_error(ctx, "public key derivation failed");
    else r = hex_result(ctx, pub, un);
    EVP_PKEY_free(p); OPENSSL_cleanse(priv, n); free(priv);
    return r;
}
static MBJSValue x25519_generate(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ (void)t;(void)argc;(void)argv; return curve_generate(ctx, EVP_PKEY_X25519); }
static MBJSValue ed25519_generate(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ (void)t;(void)argc;(void)argv; return curve_generate(ctx, EVP_PKEY_ED25519); }
static MBJSValue x25519_public(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ (void)t; if(argc<1) return js_error(ctx,"x25519PublicHex needs privateKey"); return curve_public(ctx,EVP_PKEY_X25519,argv[0]); }
static MBJSValue ed25519_public(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ (void)t; if(argc<1) return js_error(ctx,"ed25519PublicHex needs privateKey(seed)"); return curve_public(ctx,EVP_PKEY_ED25519,argv[0]); }

/* derive: X25519 (type) or EC (pkey pair built by caller) */
static MBJSValue derive_result(MBJSContext *ctx, EVP_PKEY *priv, EVP_PKEY *peer)
{
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(priv, NULL);
    unsigned char *secret = NULL; size_t sn = 0; MBJSValue r;
    if (!c || EVP_PKEY_derive_init(c) <= 0 || EVP_PKEY_derive_set_peer(c, peer) <= 0 ||
        EVP_PKEY_derive(c, NULL, &sn) <= 0) { r = js_error(ctx, "derive failed"); goto done; }
    secret = (unsigned char*)malloc(sn ? sn : 1);
    if (!secret || EVP_PKEY_derive(c, secret, &sn) <= 0) { r = js_error(ctx, "derive failed"); goto done; }
    { size_t i; int allzero = 1; for (i=0;i<sn;i++) if (secret[i]) allzero=0;
      if (allzero) { r = js_error(ctx, "derive produced all-zero secret (small-order peer key)"); goto done; } }
    r = hex_result(ctx, secret, sn);
done:
    if (secret) { OPENSSL_cleanse(secret, sn); free(secret); }
    EVP_PKEY_CTX_free(c);
    return r;
}
static MBJSValue x25519_derive(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t pn=0, un=0; unsigned char *priv,*pub; EVP_PKEY *a=NULL,*b=NULL; MBJSValue r; (void)t;
    if (argc < 2) return js_error(ctx, "x25519DeriveHex needs privateKey, peerPublicKey");
    priv=hex_bytes(ctx,argv[0],&pn); pub=hex_bytes(ctx,argv[1],&un);
    if (!priv||!pub){free(priv);free(pub);return MBJS_EXCEPTION;}
    if (pn!=32||un!=32){free(priv);free(pub);return js_error(ctx,"X25519 keys must be 32 bytes");}
    a=raw_priv(EVP_PKEY_X25519,priv,pn); b=raw_pub(EVP_PKEY_X25519,pub,un);
    r = (a&&b) ? derive_result(ctx,a,b) : js_error(ctx,"invalid X25519 key");
    EVP_PKEY_free(a); EVP_PKEY_free(b); OPENSSL_cleanse(priv,pn); free(priv); free(pub);
    return r;
}
static MBJSValue ed25519_sign(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t kn=0, mn=0, sn=64; unsigned char *key,*msg,sig[64];
    EVP_PKEY *p=NULL; EVP_MD_CTX *c=NULL; MBJSValue r; (void)t;
    if (argc < 2) return js_error(ctx, "ed25519SignHex needs privateKey(seed), message");
    key=hex_bytes(ctx,argv[0],&kn); msg=hex_bytes(ctx,argv[1],&mn);
    if (!key||!msg){free(key);free(msg);return MBJS_EXCEPTION;}
    if (kn!=32){free(key);free(msg);return js_error(ctx,"Ed25519 seed must be 32 bytes");}
    p=raw_priv(EVP_PKEY_ED25519,key,kn); c=EVP_MD_CTX_new();
    if (!p||!c||EVP_DigestSignInit(c,NULL,NULL,NULL,p)!=1||
        EVP_DigestSign(c,sig,&sn,msg,mn)!=1) r=js_error(ctx,"ed25519 sign failed");
    else r=hex_result(ctx,sig,sn);
    EVP_MD_CTX_free(c); EVP_PKEY_free(p); OPENSSL_cleanse(key,kn); free(key); free(msg);
    return r;
}
static MBJSValue ed25519_verify(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    size_t kn=0, mn=0, sn=0; unsigned char *key,*msg,*sig;
    EVP_PKEY *p=NULL; EVP_MD_CTX *c=NULL; int ok; (void)t;
    if (argc < 3) return js_error(ctx, "ed25519VerifyHex needs publicKey, message, signature");
    key=hex_bytes(ctx,argv[0],&kn); msg=hex_bytes(ctx,argv[1],&mn); sig=hex_bytes(ctx,argv[2],&sn);
    if (!key||!msg||!sig){free(key);free(msg);free(sig);return MBJS_EXCEPTION;}
    if (kn!=32||sn!=64){free(key);free(msg);free(sig);return js_error(ctx,"Ed25519 publicKey/signature must be 32/64 bytes");}
    p=raw_pub(EVP_PKEY_ED25519,key,kn); c=EVP_MD_CTX_new();
    ok = p&&c&&EVP_DigestVerifyInit(c,NULL,NULL,NULL,p)==1&&EVP_DigestVerify(c,sig,sn,msg,mn)==1;
    EVP_MD_CTX_free(c); EVP_PKEY_free(p); free(key);free(msg);free(sig);
    return MBJS_NewInt32(ctx, ok?1:0);
}

/* ---------- EC P-256 / P-384 (raw scalar / uncompressed point) ---------- */
static const char *ec_group(int curve) /* 256 | 384 */
{ return curve==384 ? "secp384r1" : "prime256v1"; }
static int ec_size(int curve) { return curve==384 ? 48 : 32; }
static EVP_PKEY *ec_from_raw(int curve, const unsigned char *priv, size_t pn,
                             const unsigned char *pub, size_t un)
{
    OSSL_PARAM_BLD *b = OSSL_PARAM_BLD_new();
    OSSL_PARAM *params; EVP_PKEY_CTX *c; EVP_PKEY *p = NULL;
    BIGNUM *bn = NULL;
    if (!b) return NULL;
    OSSL_PARAM_BLD_push_utf8_string(b, OSSL_PKEY_PARAM_GROUP_NAME, ec_group(curve), 0);
    if (priv) { bn = BN_bin2bn(priv, (int)pn, NULL);
        OSSL_PARAM_BLD_push_BN(b, OSSL_PKEY_PARAM_PRIV_KEY, bn); }
    if (pub) OSSL_PARAM_BLD_push_octet_string(b, OSSL_PKEY_PARAM_PUB_KEY, pub, un);
    params = OSSL_PARAM_BLD_to_param(b);
    c = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    if (c && params && EVP_PKEY_fromdata_init(c)==1)
        EVP_PKEY_fromdata(c, &p, priv?EVP_PKEY_KEYPAIR:EVP_PKEY_PUBLIC_KEY, params);
    EVP_PKEY_CTX_free(c); OSSL_PARAM_free(params); OSSL_PARAM_BLD_free(b); BN_free(bn);
    return p;
}
static int ec_pub_bytes(EVP_PKEY *p, unsigned char *out, size_t cap, size_t *n)
{
    size_t len = cap;
    if (EVP_PKEY_get_octet_string_param(p, OSSL_PKEY_PARAM_PUB_KEY, out, cap, &len)!=1) return 0;
    *n = len; return 1;
}
static MBJSValue ec_generate(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    int curve = argc>0 ? (int)js_number(ctx,argv[0]) : 256;
    EVP_PKEY_CTX *c; EVP_PKEY *p=NULL;
    unsigned char priv[48], pub[97]; size_t un=0; BIGNUM *bn=NULL; MBJSValue r; (void)t;
    if (curve!=256&&curve!=384) return js_error(ctx,"ec curve must be 256 or 384");
    c = EVP_PKEY_CTX_new_from_name(NULL,"EC",NULL);
    if (!c||EVP_PKEY_keygen_init(c)<=0||
        EVP_PKEY_CTX_set_group_name(c,ec_group(curve))<=0||EVP_PKEY_keygen(c,&p)<=0||
        EVP_PKEY_get_bn_param(p,OSSL_PKEY_PARAM_PRIV_KEY,&bn)!=1||
        !ec_pub_bytes(p,pub,sizeof(pub),&un)) r=js_error(ctx,"ec key generation failed");
    else { int sz=ec_size(curve); memset(priv,0,sizeof(priv));
        BN_bn2binpad(bn,priv,sz); r=keypair_result(ctx,priv,(size_t)sz,pub,un); }
    BN_free(bn); EVP_PKEY_free(p); EVP_PKEY_CTX_free(c);
    OPENSSL_cleanse(priv,sizeof(priv));
    return r;
}
static MBJSValue ec_public(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    int curve; size_t pn=0, un=0; unsigned char *priv, pub[97]; MBJSValue r; (void)t;
    if (argc<2) return js_error(ctx,"ecPublicHex needs curve, privateKey");
    curve=(int)js_number(ctx,argv[0]); priv=hex_bytes(ctx,argv[1],&pn);
    if (!priv) return MBJS_EXCEPTION;
    if ((curve!=256&&curve!=384)||pn!=(size_t)ec_size(curve)){free(priv);return js_error(ctx,"invalid EC private key");}
    /* derive public via EC_POINT multiply through a temporary keypair:
       fromdata with priv only does not compute pub, so use EC_KEY-free path:
       build with priv, then read pub param (OpenSSL computes on demand in 3.x
       only if present) — fall back to manual point mul. */
    { const EC_GROUP *g = EC_GROUP_new_by_curve_name(curve==384?NID_secp384r1:NID_X9_62_prime256v1);
      EC_POINT *pt = EC_POINT_new(g); BIGNUM *bn = BN_bin2bn(priv,(int)pn,NULL);
      BN_CTX *bctx = BN_CTX_new();
      if (!g||!pt||!bn||EC_POINT_mul(g,pt,bn,NULL,NULL,bctx)!=1) r=js_error(ctx,"ec public derivation failed");
      else { un=EC_POINT_point2oct(g,pt,POINT_CONVERSION_UNCOMPRESSED,pub,sizeof(pub),bctx);
             r=hex_result(ctx,pub,un); }
      EC_POINT_free(pt); BN_free(bn); BN_CTX_free(bctx); EC_GROUP_free((EC_GROUP*)g); }
    OPENSSL_cleanse(priv,pn); free(priv);
    return r;
}
static MBJSValue ec_derive(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    int curve; size_t pn=0, un=0; unsigned char *priv,*pub;
    EVP_PKEY *a=NULL,*b=NULL; MBJSValue r; (void)t;
    if (argc<3) return js_error(ctx,"ecDeriveHex needs curve, privateKey, peerPublicKey");
    curve=(int)js_number(ctx,argv[0]);
    priv=hex_bytes(ctx,argv[1],&pn); pub=hex_bytes(ctx,argv[2],&un);
    if (!priv||!pub){free(priv);free(pub);return MBJS_EXCEPTION;}
    a=ec_from_raw(curve,priv,pn,NULL,0); b=ec_from_raw(curve,NULL,0,pub,un);
    r=(a&&b)?derive_result(ctx,a,b):js_error(ctx,"invalid EC key");
    EVP_PKEY_free(a);EVP_PKEY_free(b);OPENSSL_cleanse(priv,pn);free(priv);free(pub);
    return r;
}
/* ecdsaSignHex(curve, hashCode, privateKey, message) -> raw r||s */
static MBJSValue ecdsa_sign(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    int curve, code, sz; size_t pn=0, mn=0, sn=0;
    unsigned char *priv,*msg,*der=NULL,raw[96];
    EVP_PKEY *p=NULL; EVP_MD_CTX *c=NULL; MBJSValue r; (void)t;
    if (argc<4) return js_error(ctx,"ecdsaSignHex needs curve, hashCode, privateKey, message");
    curve=(int)js_number(ctx,argv[0]); code=(int)js_number(ctx,argv[1]); sz=ec_size(curve);
    priv=hex_bytes(ctx,argv[2],&pn); msg=hex_bytes(ctx,argv[3],&mn);
    if (!priv||!msg){free(priv);free(msg);return MBJS_EXCEPTION;}
    p=ec_from_raw(curve,priv,pn,NULL,0); c=EVP_MD_CTX_new();
    if (!p||!c||EVP_DigestSignInit(c,NULL,md_of(code),NULL,p)!=1||
        EVP_DigestSignUpdate(c,msg,mn)!=1||EVP_DigestSignFinal(c,NULL,&sn)!=1)
        r=js_error(ctx,"ecdsa sign failed");
    else { der=(unsigned char*)malloc(sn);
        if (!der||EVP_DigestSignFinal(c,der,&sn)!=1) r=js_error(ctx,"ecdsa sign failed");
        else { const unsigned char *q=der; ECDSA_SIG *sig=d2i_ECDSA_SIG(NULL,&q,(long)sn);
            if (!sig) r=js_error(ctx,"ecdsa sign failed");
            else { const BIGNUM *rb,*sb; ECDSA_SIG_get0(sig,&rb,&sb);
                memset(raw,0,sizeof(raw));
                BN_bn2binpad(rb,raw,sz); BN_bn2binpad(sb,raw+sz,sz);
                r=hex_result(ctx,raw,(size_t)sz*2); ECDSA_SIG_free(sig); } } }
    free(der); EVP_MD_CTX_free(c); EVP_PKEY_free(p);
    OPENSSL_cleanse(priv,pn); free(priv); free(msg);
    return r;
}
static MBJSValue ecdsa_verify(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    int curve, code, sz, ok=0; size_t un=0, mn=0, sn=0;
    unsigned char *pub,*msg,*sig,*der=NULL; int dern=0;
    EVP_PKEY *p=NULL; EVP_MD_CTX *c=NULL; (void)t;
    if (argc<5) return js_error(ctx,"ecdsaVerifyHex needs curve, hashCode, publicKey, message, signature");
    curve=(int)js_number(ctx,argv[0]); code=(int)js_number(ctx,argv[1]); sz=ec_size(curve);
    pub=hex_bytes(ctx,argv[2],&un); msg=hex_bytes(ctx,argv[3],&mn); sig=hex_bytes(ctx,argv[4],&sn);
    if (!pub||!msg||!sig){free(pub);free(msg);free(sig);return MBJS_EXCEPTION;}
    if (sn!=(size_t)sz*2){free(pub);free(msg);free(sig);return js_error(ctx,"ECDSA signature must be raw r||s");}
    { ECDSA_SIG *s=ECDSA_SIG_new();
      ECDSA_SIG_set0(s,BN_bin2bn(sig,sz,NULL),BN_bin2bn(sig+sz,sz,NULL));
      dern=i2d_ECDSA_SIG(s,&der); ECDSA_SIG_free(s); }
    p=ec_from_raw(curve,NULL,0,pub,un); c=EVP_MD_CTX_new();
    ok = p&&c&&dern>0&&EVP_DigestVerifyInit(c,NULL,md_of(code),NULL,p)==1&&
         EVP_DigestVerifyUpdate(c,msg,mn)==1&&EVP_DigestVerifyFinal(c,der,(size_t)dern)==1;
    free(der); EVP_MD_CTX_free(c); EVP_PKEY_free(p); free(pub);free(msg);free(sig);
    return MBJS_NewInt32(ctx, ok?1:0);
}

/* ---------- RSA (DER keys) ---------- */
static EVP_PKEY *rsa_priv_der(const unsigned char *buf, size_t n)
{ const unsigned char *q=buf; return d2i_PrivateKey(EVP_PKEY_RSA,NULL,&q,(long)n); }
static EVP_PKEY *rsa_pub_der(const unsigned char *buf, size_t n)
{ const unsigned char *q=buf; return d2i_PUBKEY(NULL,&q,(long)n); }
static MBJSValue rsa_generate(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    int bits = argc>0 ? (int)js_number(ctx,argv[0]) : 2048;
    EVP_PKEY_CTX *c; EVP_PKEY *p=NULL;
    unsigned char *priv=NULL,*pub=NULL; int pn, un; MBJSValue r; (void)t;
    if (bits<1024||bits>8192) return js_error(ctx,"rsa bits must be 1024..8192");
    c=EVP_PKEY_CTX_new_from_name(NULL,"RSA",NULL);
    if (!c||EVP_PKEY_keygen_init(c)<=0||EVP_PKEY_CTX_set_rsa_keygen_bits(c,bits)<=0||
        EVP_PKEY_keygen(c,&p)<=0) r=js_error(ctx,"rsa key generation failed");
    else { pn=i2d_PrivateKey(p,&priv); un=i2d_PUBKEY(p,&pub);
        r=(pn>0&&un>0)?keypair_result(ctx,priv,(size_t)pn,pub,(size_t)un)
                      :js_error(ctx,"rsa key export failed"); }
    OPENSSL_free(priv); OPENSSL_free(pub); EVP_PKEY_free(p); EVP_PKEY_CTX_free(c);
    return r;
}
/* rsaSignHex(hashCode, privateKeyDER, message, pss) */
static MBJSValue rsa_sign(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    int code, pss; size_t kn=0, mn=0, sn=0;
    unsigned char *key,*msg,*sig=NULL; EVP_PKEY *p=NULL; EVP_MD_CTX *c=NULL;
    EVP_PKEY_CTX *pc=NULL; MBJSValue r; (void)t;
    if (argc<3) return js_error(ctx,"rsaSignHex needs hashCode, privateKeyDER, message[, pss]");
    code=(int)js_number(ctx,argv[0]); pss=argc>3&&js_number(ctx,argv[3])!=0;
    key=hex_bytes(ctx,argv[1],&kn); msg=hex_bytes(ctx,argv[2],&mn);
    if (!key||!msg){free(key);free(msg);return MBJS_EXCEPTION;}
    p=rsa_priv_der(key,kn); c=EVP_MD_CTX_new();
    if (!p||!c||EVP_DigestSignInit(c,&pc,md_of(code),NULL,p)!=1) r=js_error(ctx,"rsa sign failed");
    else if (pss&&(EVP_PKEY_CTX_set_rsa_padding(pc,RSA_PKCS1_PSS_PADDING)<=0||
             EVP_PKEY_CTX_set_rsa_pss_saltlen(pc,-1)<=0)) r=js_error(ctx,"rsa sign failed");
    else if (EVP_DigestSignUpdate(c,msg,mn)!=1||EVP_DigestSignFinal(c,NULL,&sn)!=1)
        r=js_error(ctx,"rsa sign failed");
    else { sig=(unsigned char*)malloc(sn);
        if (!sig||EVP_DigestSignFinal(c,sig,&sn)!=1) r=js_error(ctx,"rsa sign failed");
        else r=hex_result(ctx,sig,sn); }
    free(sig); EVP_MD_CTX_free(c); EVP_PKEY_free(p);
    OPENSSL_cleanse(key,kn); free(key); free(msg);
    return r;
}
static MBJSValue rsa_verify(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{
    int code, pss, ok=0; size_t kn=0, mn=0, sn=0;
    unsigned char *key,*msg,*sig; EVP_PKEY *p=NULL; EVP_MD_CTX *c=NULL; EVP_PKEY_CTX *pc=NULL; (void)t;
    if (argc<4) return js_error(ctx,"rsaVerifyHex needs hashCode, publicKeyDER, message, signature[, pss]");
    code=(int)js_number(ctx,argv[0]); pss=argc>4&&js_number(ctx,argv[4])!=0;
    key=hex_bytes(ctx,argv[1],&kn); msg=hex_bytes(ctx,argv[2],&mn); sig=hex_bytes(ctx,argv[3],&sn);
    if (!key||!msg||!sig){free(key);free(msg);free(sig);return MBJS_EXCEPTION;}
    p=rsa_pub_der(key,kn); c=EVP_MD_CTX_new();
    if (p&&c&&EVP_DigestVerifyInit(c,&pc,md_of(code),NULL,p)==1&&
        (!pss||(EVP_PKEY_CTX_set_rsa_padding(pc,RSA_PKCS1_PSS_PADDING)>0&&
                EVP_PKEY_CTX_set_rsa_pss_saltlen(pc,-1)>0))&&
        EVP_DigestVerifyUpdate(c,msg,mn)==1)
        ok = EVP_DigestVerifyFinal(c,sig,sn)==1;
    EVP_MD_CTX_free(c); EVP_PKEY_free(p); free(key);free(msg);free(sig);
    return MBJS_NewInt32(ctx, ok?1:0);
}
/* rsaEncryptHex(hashCode, publicKeyDER, data) OAEP; rsaDecryptHex(hashCode, privateKeyDER, data) */
static MBJSValue rsa_crypt(MBJSContext *ctx, int argc, MBJSValueConst *argv, int decrypt)
{
    int code; size_t kn=0, dn=0, on=0;
    unsigned char *key,*data,*out=NULL; EVP_PKEY *p=NULL; EVP_PKEY_CTX *c=NULL; MBJSValue r;
    if (argc<3) return js_error(ctx,"rsa crypt needs hashCode, keyDER, data");
    code=(int)js_number(ctx,argv[0]);
    key=hex_bytes(ctx,argv[1],&kn); data=hex_bytes(ctx,argv[2],&dn);
    if (!key||!data){free(key);free(data);return MBJS_EXCEPTION;}
    p=decrypt?rsa_priv_der(key,kn):rsa_pub_der(key,kn);
    c=p?EVP_PKEY_CTX_new(p,NULL):NULL;
    if (!c||(decrypt?EVP_PKEY_decrypt_init(c):EVP_PKEY_encrypt_init(c))<=0||
        EVP_PKEY_CTX_set_rsa_padding(c,RSA_PKCS1_OAEP_PADDING)<=0||
        EVP_PKEY_CTX_set_rsa_oaep_md(c,md_of(code))<=0||
        (decrypt?EVP_PKEY_decrypt(c,NULL,&on,data,dn):EVP_PKEY_encrypt(c,NULL,&on,data,dn))<=0)
        r=js_error(ctx,decrypt?"rsa decrypt failed":"rsa encrypt failed");
    else { out=(unsigned char*)malloc(on);
        if (!out||(decrypt?EVP_PKEY_decrypt(c,out,&on,data,dn)
                          :EVP_PKEY_encrypt(c,out,&on,data,dn))<=0)
            r=js_error(ctx,decrypt?"rsa decrypt failed":"rsa encrypt failed");
        else r=hex_result(ctx,out,on); }
    free(out); EVP_PKEY_CTX_free(c); EVP_PKEY_free(p);
    OPENSSL_cleanse(key,kn); free(key); free(data);
    return r;
}
static MBJSValue rsa_encrypt(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ (void)t; return rsa_crypt(ctx,argc,argv,0); }
static MBJSValue rsa_decrypt(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ (void)t; return rsa_crypt(ctx,argc,argv,1); }
static MBJSValue crypto_version(MBJSContext *ctx, MBJSValueConst t, int argc, MBJSValueConst *argv)
{ (void)t;(void)argc;(void)argv; const char *v=OpenSSL_version(OPENSSL_VERSION);
  return js_str(ctx,v,strlen(v)); }

/* ---------- registration (single table, no drift) ---------- */
#define CRYPTO_EXPORTS(X) \
    X("randomHex",1,crypto_random) X("md5Hex",1,crypto_md5) \
    X("sha1Hex",1,crypto_sha1) X("sha224Hex",1,crypto_sha224) \
    X("sha256Hex",1,crypto_sha256) X("sha384Hex",1,crypto_sha384) \
    X("sha512Hex",1,crypto_sha512) \
    X("hmacSha1Hex",2,crypto_hmac_sha1) X("hmacSha224Hex",2,crypto_hmac_sha224) \
    X("hmacSha256Hex",2,crypto_hmac_sha256) X("hmacSha384Hex",2,crypto_hmac_sha384) \
    X("hmacSha512Hex",2,crypto_hmac_sha512) \
    X("pbkdf2Hex",5,crypto_pbkdf2) X("hkdfHex",5,crypto_hkdf) \
    X("scryptHex",6,crypto_scrypt) \
    X("aesGcmEncryptHex",4,aes_gcm_encrypt) X("aesGcmDecryptHex",5,aes_gcm_decrypt) \
    X("aesGcmDecryptHex2",5,aes_gcm_decrypt2) \
    X("aesCtrCryptHex",3,aes_ctr_crypt) X("aesCbcEncryptHex",3,aes_cbc_encrypt) \
    X("aesCbcDecryptHex",3,aes_cbc_decrypt) X("aesCbcCryptHex",5,aes_cbc_crypt) \
    X("timingSafeEqual",2,crypto_timing_safe_equal) \
    X("x25519GenerateHex",0,x25519_generate) X("x25519PublicHex",1,x25519_public) \
    X("x25519DeriveHex",2,x25519_derive) \
    X("ed25519GenerateHex",0,ed25519_generate) X("ed25519PublicHex",1,ed25519_public) \
    X("ed25519SignHex",2,ed25519_sign) X("ed25519VerifyHex",3,ed25519_verify) \
    X("ecGenerateHex",1,ec_generate) X("ecPublicHex",2,ec_public) \
    X("ecDeriveHex",3,ec_derive) X("ecdsaSignHex",4,ecdsa_sign) \
    X("ecdsaVerifyHex",5,ecdsa_verify) \
    X("rsaGenerateHex",1,rsa_generate) X("rsaSignHex",4,rsa_sign) \
    X("rsaVerifyHex",5,rsa_verify) X("rsaEncryptHex",3,rsa_encrypt) \
    X("rsaDecryptHex",3,rsa_decrypt) X("opensslVersion",0,crypto_version)
#define X_DEF(name, arity, fn) MBJS_CFUNC_DEF(name, arity, fn),
static int crypto_mod_init(MBJSContext *ctx, MBJSModuleDef *m)
{
    const MBJSCFunctionListEntry tab[] = { CRYPTO_EXPORTS(X_DEF) };
    return rt.SetModuleExportList(ctx, m, tab, (int)(sizeof(tab)/sizeof(tab[0])));
}
MBJSModuleDef *mbjs_init_module_mochiossil(MBJSContext *ctx, const char *name)
{
    const MBJSCFunctionListEntry tab[] = { CRYPTO_EXPORTS(X_DEF) };
    MBJSModuleDef *m;
    if (mbjs_runtime_resolve(&rt)) return NULL;
    m = rt.NewCModule(ctx, name ? name : "mbjs:mochiossil", crypto_mod_init);
    if (!m) return NULL;
    if (rt.AddModuleExportList(ctx, m, tab, (int)(sizeof(tab)/sizeof(tab[0]))) != 0) return NULL;
    return m;
}
#ifndef MBJS_RUNTIME_EMBEDDED
MBJS_MODULE_EXTERN MBJSModuleDef *mbjs_init_module(MBJSContext *ctx, const char *name)
{ return mbjs_init_module_mochiossil(ctx, name); }
#endif
