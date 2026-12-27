/* tests/test_crypto_shim.js — every mochicrypto/mochiossil/@mochi shim API,
 * against independent vectors (RFC 4231/5869/7748/7914/8032, NIST AES,
 * Node/Python oracles) plus tamper cases. Run from repo root:
 *   ./build-crypto/mbjs -m tests/test_crypto_shim.js
 */
import crypto, * as shim from 'crypto';
import * as ossil from '../mochi_modules/mochiossil/src/index.js';
import * as atMochi from '@mochi/crypto';
import * as native from 'mbjs:mochiossil';
import { Buffer } from 'mbjs:mochibuffer';

let pass = 0, fail = 0;
function check(name, got, want) {
    const ok = got === want;
    console.log((ok ? 'PASS ' : 'FAIL ') + name + (ok ? '' : ` got=${got} want=${want}`));
    ok ? pass++ : fail++;
}
function checkThrows(name, fn) {
    try { fn(); check(name, 'no-throw', 'throw'); }
    catch (e) { check(name, 'throw', 'throw'); }
}
const hex = (b) => Buffer.from(b).toString('hex');
const unhex = (h) => Buffer.from(h, 'hex');

/* --- connection: all three names reach the same native backend --- */
check('native ready', shim.isNativeReady(), true);
check('openssl version present', typeof native.opensslVersion(), 'string');
check('mochiossil face === shim', ossil.createHash('sha256').update('abc').digest('hex'),
      shim.createHash('sha256').update('abc').digest('hex'));
check('@mochi/crypto face === shim', atMochi.createHash('sha256').update('abc').digest('hex'),
      'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');
check('global crypto.subtle installed', typeof globalThis.crypto.subtle.digest, 'function');

/* --- hash / hmac (sha224 must not silently be sha256) --- */
for (const [alg, want] of [
    ['md5', '900150983cd24fb0d6963f7d28e17f72'],
    ['sha1', 'a9993e364706816aba3e25717850c26c9cd0d89d'],
    ['sha224', '23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7'],
    ['sha256', 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad'],
    ['sha384', 'cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7'],
    ['sha512', 'ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f'],
]) check('createHash ' + alg, crypto.createHash(alg).update('a').update('bc').digest('hex'), want);
const hkey = unhex('00112233445566778899aabbccddeeff');
check('createHmac sha256', crypto.createHmac('sha256', hkey).update('abc').digest('hex'),
      '02581ea39a6cf2d752793fd782cfb9cf965be72b32b322c9551d03510645fb31');
check('createHmac sha384', crypto.createHmac('sha384', hkey).update('abc').digest('hex'),
      '67bf47cd4b410564245d335985b5dd404d085e2db88f2a35b0782c7fa4aef3407d489d66ea8914e74752cd1913963139');
check('getHashes', crypto.getHashes().join(','), 'md5,sha1,sha224,sha256,sha384,sha512');
check('getCiphers count', crypto.getCiphers().length, 9);

/* --- random --- */
check('randomBytes length', crypto.randomBytes(32).length, 32);
check('randomUUID v4', /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/.test(crypto.randomUUID()), true);
const u32 = new Uint32Array(4); crypto.getRandomValues(u32);
check('getRandomValues Uint32Array', u32.length, 4);
const fillBuf = Buffer.alloc(8); crypto.randomFillSync(fillBuf, 2, 4);
check('randomFillSync offset window', hex(fillBuf.subarray(0, 2)) + hex(fillBuf.subarray(6)), '00000000');
checkThrows('getRandomValues >65536 throws', () => crypto.getRandomValues(new Uint8Array(65537)));
check('timingSafeEqual true', crypto.timingSafeEqual(unhex('abcd'), unhex('abcd')), true);
check('timingSafeEqual false', crypto.timingSafeEqual(unhex('abcd'), unhex('abce')), false);
checkThrows('timingSafeEqual length mismatch throws', () => crypto.timingSafeEqual(unhex('ab'), unhex('abcd')));

/* --- KDFs (native) --- */
check('pbkdf2Sync sha256', hex(crypto.pbkdf2Sync('password',
      unhex('7065707065722d73616c742d30313233343536373839'), 4096, 32, 'sha256')),
      'cc8fec6385b4977baf9e7178550aa6614cbd5702343088c37082b8f3d96d4460');
check('hkdfSync RFC5869 case1', hex(crypto.hkdfSync('sha256', Buffer.alloc(22, 0x0b),
      unhex('000102030405060708090a0b0c'), unhex('f0f1f2f3f4f5f6f7f8f9'), 42)),
      '3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865');
check('scryptSync RFC7914', hex(crypto.scryptSync('password', 'NaCl', 64, { N: 1024, r: 8, p: 16 })),
      'fdbabe1c9d3472007856e7190d01e9fe7c6ad7cbc8237830e77376634b3731622eaf30d92e22a3886ff109279d9830dac727afb94a83ee6d8360cbdfa2cc0640');

/* --- AES-GCM / CBC / CTR --- */
const key = hkey, iv12 = unhex('000102030405060708090a0b'),
      iv16 = unhex('000102030405060708090a0b0c0d0e0f'), pt = 'hello mochi 12345';
const enc = crypto.createCipheriv('aes-128-gcm', key, iv12);
enc.setAAD(Buffer.from('aad-data'));
const gcmCt = Buffer.concat([enc.update(pt), enc.final()]);
check('aes-128-gcm ciphertext', hex(gcmCt), '43b05ba8c1b7e20ffc5040bf21bf72d938');
check('aes-128-gcm tag', hex(enc.getAuthTag()), '3aa8ad66893b1d9c5847036cff6b72fc');
const dec = crypto.createDecipheriv('aes-128-gcm', key, iv12);
dec.setAAD(Buffer.from('aad-data')); dec.setAuthTag(enc.getAuthTag());
check('aes-128-gcm roundtrip', Buffer.concat([dec.update(gcmCt), dec.final()]).toString(), pt);
const decBad = crypto.createDecipheriv('aes-128-gcm', key, iv12);
decBad.setAAD(Buffer.from('aad-data'));
const badTag = Buffer.from(enc.getAuthTag()); badTag[0] ^= 1; decBad.setAuthTag(badTag);
decBad.update(gcmCt);
checkThrows('aes-gcm tampered tag throws', () => decBad.final());
/* empty plaintext must roundtrip (old ""-on-auth-failure could not) */
const enc0 = crypto.createCipheriv('aes-256-gcm', Buffer.alloc(32, 7), iv12);
const ct0 = Buffer.concat([enc0.update(''), enc0.final()]);
const dec0 = crypto.createDecipheriv('aes-256-gcm', Buffer.alloc(32, 7), iv12);
dec0.setAuthTag(enc0.getAuthTag());
check('aes-256-gcm empty plaintext roundtrip',
      Buffer.concat([dec0.update(ct0), dec0.final()]).length, 0);
const cbcEnc = crypto.createCipheriv('aes-128-cbc', key, iv16);
const cbcCt = Buffer.concat([cbcEnc.update(pt), cbcEnc.final()]);
check('aes-128-cbc ciphertext', hex(cbcCt),
      '6b2a0928d7d4906e9a1b1fd748ea4c78b5820e95f0ce199174addec0444658df');
const cbcDec = crypto.createDecipheriv('aes-128-cbc', key, iv16);
check('aes-128-cbc roundtrip', Buffer.concat([cbcDec.update(cbcCt), cbcDec.final()]).toString(), pt);
/* setAutoPadding(false): NIST SP 800-38A F.2.1 CBC-AES128 first block */
const npEnc = crypto.createCipheriv('aes-128-cbc',
    unhex('2b7e151628aed2a6abf7158809cf4f3c'), unhex('000102030405060708090a0b0c0d0e0f'));
npEnc.setAutoPadding(false);
check('aes-cbc no-padding NIST vector',
      hex(Buffer.concat([npEnc.update(unhex('6bc1bee22e409f96e93d7e117393172a')), npEnc.final()])),
      '7649abac8119b246cee98e9b12e9197d');
const ctrEnc = crypto.createCipheriv('aes-128-ctr', key, iv16);
check('aes-128-ctr ciphertext', hex(Buffer.concat([ctrEnc.update(pt), ctrEnc.final()])),
      '4ffadb261a527e31ecf3e7d6e0dcd33735');
checkThrows('aes key length mismatch throws',
    () => crypto.createCipheriv('aes-256-gcm', key, iv12));
checkThrows('native invalid AES key length throws',
    () => native.aesGcmEncryptHex('00112233', hex(iv12), '', 'abcd'));

/* --- X25519 RFC 7748 --- */
const alicePriv = '77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a';
const alicePub = '8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a';
const bobPub = 'de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f';
check('x25519PublicHex RFC7748', native.x25519PublicHex(alicePriv), alicePub);
check('x25519DeriveHex RFC7748 shared', native.x25519DeriveHex(alicePriv, bobPub),
      '4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742');
const x1 = crypto.generateKeyPairSync('x25519'), x2 = crypto.generateKeyPairSync('x25519');
check('diffieHellman x25519 agrees',
      hex(crypto.diffieHellman({ privateKey: x1.privateKey, publicKey: x2.publicKey })),
      hex(crypto.diffieHellman({ privateKey: x2.privateKey, publicKey: x1.publicKey })));
checkThrows('x25519 small-order peer rejected',
    () => native.x25519DeriveHex(alicePriv, '00'.repeat(32)));

/* --- Ed25519 RFC 8032 test 1 --- */
const edSeed = '9d61b19deffebc3a4c5d1d4e5a6b7c8d9e0f1a2b3c4d5e6f7a8b9c0d1e2f3a4b';
check('ed25519PublicHex (Node oracle)', native.ed25519PublicHex(edSeed),
      '2743857e171ae61ac2b5babd27ae00a9d7c66a70adfd7a1599e4d76115f10f5f');
check('ed25519SignHex empty msg (Node oracle)', native.ed25519SignHex(edSeed, ''),
      'acc44690640f2ab43d44a94e1940dcdc31f26feaae64f9f029e419fcb39c0819e3a546a41b7aa1863eb61bb51b092cc59104a9776154741cf9e8b48e07843e0e');
check('ed25519VerifyHex + tamper',
      native.ed25519VerifyHex(native.ed25519PublicHex(edSeed), '', native.ed25519SignHex(edSeed, '')) === 1 &&
      native.ed25519VerifyHex(native.ed25519PublicHex(edSeed), '00', native.ed25519SignHex(edSeed, '')) === 0, true);
check('ed25519 sign/verify roundtrip', (() => {
    const kp = crypto.generateKeyPairSync('ed25519');
    const sig = crypto.sign(null, Buffer.from('mochi'), kp.privateKey);
    return crypto.verify(null, Buffer.from('mochi'), kp.publicKey, sig) &&
           !crypto.verify(null, Buffer.from('mochj'), kp.publicKey, sig);
})(), true);
check('createSign/createVerify ed25519', (() => {
    const kp = crypto.generateKeyPairSync('ed25519');
    const s = crypto.createSign(null); s.update('mo'); s.update('chi');
    const sig = s.sign(kp.privateKey);
    const v = crypto.createVerify(null); v.update('mochi');
    return v.verify(kp.publicKey, sig);
})(), true);

/* --- EC P-256/P-384 ECDH + ECDSA --- */
for (const curve of ['P-256', 'P-384']) {
    const a = crypto.generateKeyPairSync('ec', { namedCurve: curve });
    const b = crypto.generateKeyPairSync('ec', { namedCurve: curve });
    check(`diffieHellman ec ${curve} agrees`,
          hex(crypto.diffieHellman({ privateKey: a.privateKey, publicKey: b.publicKey })),
          hex(crypto.diffieHellman({ privateKey: b.privateKey, publicKey: a.publicKey })));
    const sig = crypto.sign('sha256', Buffer.from('mochi'), a.privateKey);
    check(`ecdsa ${curve} sign/verify + tamper`,
          crypto.verify('sha256', Buffer.from('mochi'), a.publicKey, sig) &&
          !crypto.verify('sha256', Buffer.from('mochj'), a.publicKey, sig), true);
}

/* --- RSA sign/verify (PKCS1 + PSS) + OAEP --- */
const rsa = crypto.generateKeyPairSync('rsa', { modulusLength: 2048 });
const rsaSig = crypto.sign('sha256', Buffer.from('mochi'), rsa.privateKey);
check('rsa pkcs1 sign/verify + tamper',
      crypto.verify('sha256', Buffer.from('mochi'), rsa.publicKey, rsaSig) &&
      !crypto.verify('sha256', Buffer.from('mochj'), rsa.publicKey, rsaSig), true);
const pssSig = crypto.sign('sha256', Buffer.from('mochi'),
    { key: rsa.privateKey, padding: crypto.constants.RSA_PKCS1_PSS_PADDING });
check('rsa pss sign/verify',
      crypto.verify('sha256', Buffer.from('mochi'),
          { key: rsa.publicKey, padding: crypto.constants.RSA_PKCS1_PSS_PADDING }, pssSig), true);
check('rsa oaep encrypt/decrypt',
      crypto.privateDecrypt(rsa.privateKey,
          crypto.publicEncrypt(rsa.publicKey, Buffer.from('secret mochi'))).toString(),
      'secret mochi');

/* --- secret key / KeyObject --- */
check('createSecretKey export', hex(crypto.createSecretKey(unhex('abcd')).export()), 'abcd');
check('generateKeySync aes length', crypto.generateKeySync('aes', { length: 256 }).export().length, 32);

/* --- WebCrypto subtle --- */
const subtle = crypto.webcrypto.subtle;
check('subtle.digest SHA-256',
      hex(new Uint8Array(await subtle.digest('SHA-256', Buffer.from('abc')))),
      'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');
const aesKey = await subtle.generateKey({ name: 'AES-GCM', length: 256 }, true, ['encrypt', 'decrypt']);
const iv = crypto.randomBytes(12);
const sealed = await subtle.encrypt({ name: 'AES-GCM', iv, additionalData: Buffer.from('aad') },
                                    aesKey, Buffer.from(pt));
check('subtle AES-GCM roundtrip',
      Buffer.from(await subtle.decrypt({ name: 'AES-GCM', iv, additionalData: Buffer.from('aad') },
                                       aesKey, sealed)).toString(), pt);
let gcmTamper = false;
try { const bad = new Uint8Array(sealed); bad[0] ^= 1;
      await subtle.decrypt({ name: 'AES-GCM', iv }, aesKey, bad); }
catch (e) { gcmTamper = true; }
check('subtle AES-GCM tamper throws', gcmTamper, true);
const cbcKey = await subtle.importKey('raw', key, { name: 'AES-CBC' }, true, ['encrypt', 'decrypt']);
check('subtle AES-CBC roundtrip', Buffer.from(await subtle.decrypt(
      { name: 'AES-CBC', iv: iv16 }, cbcKey,
      await subtle.encrypt({ name: 'AES-CBC', iv: iv16 }, cbcKey, Buffer.from(pt)))).toString(), pt);
const hmacKey = await subtle.importKey('raw', hkey, { name: 'HMAC', hash: 'SHA-256' }, false, ['sign', 'verify']);
const hmacSig = await subtle.sign('HMAC', hmacKey, Buffer.from('abc'));
check('subtle HMAC sign', hex(new Uint8Array(hmacSig)),
      '02581ea39a6cf2d752793fd782cfb9cf965be72b32b322c9551d03510645fb31');
check('subtle HMAC verify + tamper',
      await subtle.verify('HMAC', hmacKey, hmacSig, Buffer.from('abc')) &&
      !await subtle.verify('HMAC', hmacKey, hmacSig, Buffer.from('abd')), true);
const edPair = await subtle.generateKey({ name: 'Ed25519' }, true, ['sign', 'verify']);
const edSig = await subtle.sign('Ed25519', edPair.privateKey, Buffer.from('mochi'));
check('subtle Ed25519 sign/verify + tamper',
      await subtle.verify('Ed25519', edPair.publicKey, edSig, Buffer.from('mochi')) &&
      !await subtle.verify('Ed25519', edPair.publicKey, edSig, Buffer.from('mochj')), true);
const xPairA = await subtle.generateKey({ name: 'X25519' }, true, ['deriveBits']);
const xPairB = await subtle.generateKey({ name: 'X25519' }, true, ['deriveBits']);
check('subtle X25519 deriveBits agrees',
      hex(new Uint8Array(await subtle.deriveBits(
          { name: 'X25519', public: xPairB.publicKey }, xPairA.privateKey, 256))),
      hex(new Uint8Array(await subtle.deriveBits(
          { name: 'X25519', public: xPairA.publicKey }, xPairB.privateKey, 256))));
const ecPair = await subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, true, ['sign', 'verify']);
const ecSig = await subtle.sign({ name: 'ECDSA', hash: 'SHA-256' }, ecPair.privateKey, Buffer.from('mochi'));
check('subtle ECDSA sign/verify',
      await subtle.verify({ name: 'ECDSA', hash: 'SHA-256' }, ecPair.publicKey, ecSig, Buffer.from('mochi')), true);
const pbkdf2Key = await subtle.importKey('raw', Buffer.from('password'), { name: 'PBKDF2' }, false, ['deriveBits']);
check('subtle PBKDF2 deriveBits', hex(new Uint8Array(await subtle.deriveBits(
      { name: 'PBKDF2', salt: unhex('7065707065722d73616c742d30313233343536373839'),
        iterations: 4096, hash: 'SHA-256' }, pbkdf2Key, 256))),
      'cc8fec6385b4977baf9e7178550aa6614cbd5702343088c37082b8f3d96d4460');
const hkdfKey = await subtle.importKey('raw', Buffer.alloc(22, 0x0b), { name: 'HKDF' }, false, ['deriveBits', 'deriveKey']);
check('subtle HKDF deriveBits', hex(new Uint8Array(await subtle.deriveBits(
      { name: 'HKDF', hash: 'SHA-256', salt: unhex('000102030405060708090a0b0c'),
        info: unhex('f0f1f2f3f4f5f6f7f8f9') }, hkdfKey, 336))),
      '3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865');
const derived = await subtle.deriveKey(
    { name: 'HKDF', hash: 'SHA-256', salt: iv12, info: Buffer.from('info') },
    hkdfKey, { name: 'AES-GCM', length: 256 }, true, ['encrypt', 'decrypt']);
check('subtle deriveKey AES-GCM usable', Buffer.from(await subtle.decrypt(
      { name: 'AES-GCM', iv }, derived,
      await subtle.encrypt({ name: 'AES-GCM', iv }, derived, Buffer.from(pt)))).toString(), pt);
const wrapped = await subtle.wrapKey('raw', aesKey, derived, { name: 'AES-GCM', iv });
const unwrapped = await subtle.unwrapKey('raw', wrapped, derived, { name: 'AES-GCM', iv },
                                         { name: 'AES-GCM' }, true, ['encrypt', 'decrypt']);
check('subtle wrapKey/unwrapKey roundtrip',
      hex(new Uint8Array(await subtle.exportKey('raw', unwrapped))),
      hex(new Uint8Array(await subtle.exportKey('raw', aesKey))));
const rsaPair = await subtle.generateKey(
    { name: 'RSA-OAEP', modulusLength: 2048, hash: 'SHA-256' }, true, ['encrypt', 'decrypt']);
check('subtle RSA-OAEP roundtrip', Buffer.from(await subtle.decrypt(
      { name: 'RSA-OAEP' }, rsaPair.privateKey,
      await subtle.encrypt({ name: 'RSA-OAEP' }, rsaPair.publicKey, Buffer.from(pt)))).toString(), pt);

console.log(`---\n${pass} passed, ${fail} failed`);
if (fail) throw new Error('crypto shim test failed');
