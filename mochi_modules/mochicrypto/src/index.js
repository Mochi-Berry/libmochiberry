/*
 * mochicrypto shim — Node `crypto` + WebCrypto `subtle` over the native
 * mochiossil OpenSSL backend (mbjs:mochiossil, fused when OpenSSL was found
 * at build time). One shim serves mochicrypto, mochiossil and @mochi/crypto:
 * the uploads tree had two drifting copies whose subtle only did
 * PBKDF2/digest and whose Node surface had no sign/verify/keypair/KDFs.
 *
 * Connected here: randomBytes/Fill/UUID, getRandomValues (all integer
 * views), createHash/createHmac (md5, sha1/224/256/384/512 — sha224 is no
 * longer silently sha256), pbkdf2/hkdf/scrypt (+async), timingSafeEqual
 * (throws on length mismatch, like Node), createCipheriv/Decipheriv
 * (aes-128/192/256-gcm/ctr/cbc, setAAD/setAuthTag/getAuthTag/setAutoPadding),
 * generateKeyPair(Sync) (x25519/ed25519/ec P-256/P-384/rsa), sign/verify,
 * createSign/createVerify, diffieHellman, publicEncrypt/privateDecrypt
 * (RSA-OAEP), createSecretKey/PublicKey/PrivateKey, KeyObject, getHashes,
 * getCiphers, constants, and subtle.{digest,importKey,exportKey,
 * generateKey,encrypt,decrypt,sign,verify,deriveBits,deriveKey,
 * wrapKey,unwrapKey}.
 */
let native = null, nativeFailure = null, Buffer = null;
try { native = await import('mbjs:mochiossil'); }
catch (e) {
    try { native = await import('mbjs:mochicrypto'); }
    catch (e2) { nativeFailure = e2; }
}
try { Buffer = (await import('mbjs:mochibuffer')).Buffer; } catch (e) { /* fall through */ }
if (!Buffer) throw new Error('mochicrypto: mbjs:mochibuffer unavailable');

function ensureNative() {
    if (native) return native;
    throw new Error(`mochicrypto: native mochiossil unavailable (engine built without OpenSSL?): ${nativeFailure ? nativeFailure.message : 'not loaded'}`);
}
export const isNativeReady = () => !!native;
export const nativeError = () => nativeFailure;
export const nativeModule = () => native;

/* ---------- byte helpers ---------- */
function toBytes(v, encoding) {
    if (v == null) return new Uint8Array(0);
    if (v instanceof KeyObject) return v._buf;
    if (v instanceof CryptoKey) return v._buf;
    if (typeof v === 'string') return Buffer.from(v, encoding || 'utf8');
    if (v instanceof ArrayBuffer) return new Uint8Array(v);
    if (ArrayBuffer.isView(v)) return new Uint8Array(v.buffer, v.byteOffset, v.byteLength);
    if (Array.isArray(v)) return Uint8Array.from(v);
    return Buffer.from(v);
}
const toHex = (v, enc) => Buffer.from(toBytes(v, enc)).toString('hex');
const fromHex = (h) => Buffer.from(String(h || ''), 'hex');
function out(bytes, encoding) {
    const b = Buffer.from(bytes);
    return encoding && encoding !== 'buffer' ? b.toString(encoding) : b;
}

/* ---------- digests ---------- */
const DIGESTS = { md5: [5, 'md5Hex', 'hmacSha256Hex'], sha1: [1, 'sha1Hex', 'hmacSha1Hex'],
    sha224: [6, 'sha224Hex', 'hmacSha224Hex'], sha256: [2, 'sha256Hex', 'hmacSha256Hex'],
    sha384: [3, 'sha384Hex', 'hmacSha384Hex'], sha512: [4, 'sha512Hex', 'hmacSha512Hex'] };
function digestSpec(name) {
    const key = String(name || 'sha256').toLowerCase().replace(/[-_]/g, '');
    const spec = DIGESTS[key];
    if (!spec) throw new Error(`mochicrypto: unsupported digest '${name}'`);
    return { name: key, code: spec[0], hashFn: spec[1], hmacFn: spec[2] };
}
export function getHashes() { return Object.keys(DIGESTS); }
export function getCiphers() {
    const r = [];
    for (const bits of [128, 192, 256]) for (const m of ['gcm', 'ctr', 'cbc']) r.push(`aes-${bits}-${m}`);
    return r;
}
export const constants = { RSA_PKCS1_PADDING: 1, RSA_PKCS1_OAEP_PADDING: 4, RSA_PKCS1_PSS_PADDING: 6 };

/* ---------- random ---------- */
export function randomBytes(size, callback) {
    const n = Math.max(0, Number(size) || 0);
    const run = () => n === 0 ? Buffer.alloc(0) : fromHex(ensureNative().randomHex(n));
    if (callback) { try { callback(null, run()); } catch (e) { callback(e); } return undefined; }
    return run();
}
export function randomFillSync(buf, offset = 0, size) {
    const view = ArrayBuffer.isView(buf) ? new Uint8Array(buf.buffer, buf.byteOffset, buf.byteLength) : buf;
    const start = Number(offset) || 0;
    const end = size == null ? view.length : start + Number(size);
    if (end > start) view.set(randomBytes(end - start), start);
    return buf;
}
export function randomFill(buf, offset, size, cb) {
    if (typeof offset === 'function') { cb = offset; offset = 0; size = undefined; }
    if (typeof size === 'function') { cb = size; size = undefined; }
    try { randomFillSync(buf, offset, size); if (cb) cb(null, buf); }
    catch (e) { if (cb) cb(e); else throw e; }
}
export function randomUUID() {
    const b = randomBytes(16);
    b[6] = (b[6] & 0x0f) | 0x40; b[8] = (b[8] & 0x3f) | 0x80;
    const h = Buffer.from(b).toString('hex');
    return `${h.slice(0,8)}-${h.slice(8,12)}-${h.slice(12,16)}-${h.slice(16,20)}-${h.slice(20)}`;
}
export function getRandomValues(array) {
    if (!ArrayBuffer.isView(array) || array instanceof DataView)
        throw new TypeError('crypto.getRandomValues: expected an integer typed array');
    if (array.byteLength > 65536)
        throw new Error('crypto.getRandomValues: byteLength exceeds 65536');
    new Uint8Array(array.buffer, array.byteOffset, array.byteLength)
        .set(randomBytes(array.byteLength));
    return array;
}

/* ---------- hash / hmac ---------- */
class HashLike {
    constructor(fn) { this._fn = fn; this._chunks = []; this._done = false; }
    update(data, encoding) {
        if (this._done) throw new Error('mochicrypto: digest already called');
        this._chunks.push(toBytes(data, encoding)); return this;
    }
    digest(encoding) {
        this._done = true;
        return out(fromHex(this._fn(toHex(Buffer.concat(this._chunks)))), encoding);
    }
    copy() { const h = new HashLike(this._fn); h._chunks = this._chunks.slice(); return h; }
}
export function createHash(algorithm) {
    const spec = digestSpec(algorithm), api = ensureNative();
    return new HashLike((hex) => api[spec.hashFn](hex));
}
export function createHmac(algorithm, key) {
    const spec = digestSpec(algorithm), api = ensureNative();
    if (spec.name === 'md5') throw new Error('mochicrypto: HMAC-MD5 not connected (use sha1+)');
    const secret = toHex(key);
    return new HashLike((hex) => api[spec.hmacFn](secret, hex));
}
export function timingSafeEqual(a, b) {
    const x = toBytes(a), y = toBytes(b);
    if (x.length !== y.length)
        throw new Error('mochicrypto: timingSafeEqual input lengths must match');
    return Number(ensureNative().timingSafeEqual(toHex(x), toHex(y))) === 1;
}

/* ---------- KDFs (native, not JS reimplementations) ---------- */
export function pbkdf2Sync(password, salt, iterations, keylen, digest = 'sha256') {
    const spec = digestSpec(digest);
    return fromHex(ensureNative().pbkdf2Hex(toHex(password), toHex(salt),
        Math.max(1, Number(iterations) || 1), Math.max(1, Number(keylen) || 1), spec.code));
}
export function hkdfSync(digest, ikm, salt, info, keylen) {
    const spec = digestSpec(digest);
    return fromHex(ensureNative().hkdfHex(spec.code, toHex(ikm), toHex(salt),
        toHex(info), Math.max(1, Number(keylen) || 1)));
}
export function scryptSync(password, salt, keylen, options = {}) {
    const N = options.N || 16384, r = options.r || 8, p = options.p || 1;
    return fromHex(ensureNative().scryptHex(toHex(password), toHex(salt),
        N, r, p, Math.max(1, Number(keylen) || 1)));
}
function asyncify(syncFn) {
    return (...args) => {
        const cb = typeof args[args.length - 1] === 'function' ? args.pop() : null;
        try { const r = syncFn(...args); if (cb) cb(null, r); return r; }
        catch (e) { if (cb) { cb(e); return undefined; } throw e; }
    };
}
export const pbkdf2 = asyncify(pbkdf2Sync);
export const hkdf = asyncify(hkdfSync);
export const scrypt = asyncify(scryptSync);

/* ---------- cipher ---------- */
function cipherSpec(algorithm) {
    const m = /^aes-(128|192|256)-(gcm|ctr|cbc)$/i.exec(String(algorithm || ''));
    if (!m) throw new Error(`mochicrypto: unsupported cipher '${algorithm}'`);
    return { bits: Number(m[1]), mode: m[2].toLowerCase() };
}
class CipherLike {
    constructor(algorithm, key, iv, decrypt) {
        this._spec = cipherSpec(algorithm); this._decrypt = decrypt;
        this._key = toBytes(key); this._iv = toBytes(iv);
        if (this._key.length * 8 !== this._spec.bits)
            throw new Error(`mochicrypto: ${algorithm} needs a ${this._spec.bits / 8}-byte key, got ${this._key.length}`);
        this._chunks = []; this._aad = new Uint8Array(0);
        this._tag = null; this._padding = true; this._finished = false;
    }
    setAAD(data) { this._aad = toBytes(data); return this; }
    setAuthTag(tag) { this._tag = toBytes(tag); return this; }
    setAutoPadding(autoPadding = true) { this._padding = !!autoPadding; return this; }
    getAuthTag() {
        if (!this._tag) throw new Error('mochicrypto: auth tag unavailable (call final() first)');
        return Buffer.from(this._tag);
    }
    update(data, inputEncoding, outputEncoding) {
        if (this._finished) throw new Error('mochicrypto: cipher already finalized');
        this._chunks.push(toBytes(data, inputEncoding));
        return out(new Uint8Array(0), outputEncoding);
    }
    final(outputEncoding) {
        this._finished = true;
        const api = ensureNative(), input = toHex(Buffer.concat(this._chunks));
        const key = toHex(this._key), iv = toHex(this._iv);
        if (this._spec.mode === 'gcm') {
            if (!this._decrypt) {
                const packed = JSON.parse(api.aesGcmEncryptHex(key, iv, toHex(this._aad), input));
                this._tag = fromHex(packed.tag);
                return out(fromHex(packed.data), outputEncoding);
            }
            if (!this._tag) throw new Error('mochicrypto: GCM decipher needs setAuthTag()');
            const r = JSON.parse(api.aesGcmDecryptHex2(key, iv, toHex(this._aad), input, toHex(this._tag)));
            if (!r.ok) throw new Error('mochicrypto: GCM authentication failed');
            return out(fromHex(r.data), outputEncoding);
        }
        if (this._spec.mode === 'ctr')
            return out(fromHex(api.aesCtrCryptHex(key, iv, input)), outputEncoding);
        return out(fromHex(api.aesCbcCryptHex(key, iv, input,
            this._decrypt ? 1 : 0, this._padding ? 1 : 0)), outputEncoding);
    }
}
export function createCipheriv(algorithm, key, iv) { return new CipherLike(algorithm, key, iv, false); }
export function createDecipheriv(algorithm, key, iv) { return new CipherLike(algorithm, key, iv, true); }

/* ---------- keys ---------- */
export class KeyObject {
    constructor(type, buf, asymmetricKeyType, curve) {
        this.type = type; this._buf = Buffer.from(toBytes(buf));
        this.asymmetricKeyType = asymmetricKeyType || null;
        this._curve = curve || null;
    }
    export() { return Buffer.from(this._buf); }
}
export function createSecretKey(key) { return new KeyObject('secret', key); }
export function createPublicKey(key) {
    if (key instanceof KeyObject) return new KeyObject('public', key._buf, key.asymmetricKeyType, key._curve);
    if (key && key.key) return createPublicKey(key.key);
    throw new Error('mochicrypto: createPublicKey needs a KeyObject (raw/DER import via generateKeyPairSync export)');
}
export function createPrivateKey(key) {
    if (key instanceof KeyObject) return new KeyObject('private', key._buf, key.asymmetricKeyType, key._curve);
    if (key && key.key) return createPrivateKey(key.key);
    throw new Error('mochicrypto: createPrivateKey needs a KeyObject');
}
function ecCurve(options) {
    const name = String((options && (options.namedCurve || options.curve)) || 'P-256');
    if (/384/.test(name)) return 384;
    if (/256/.test(name)) return 256;
    throw new Error(`mochicrypto: unsupported EC curve '${name}' (P-256/P-384)`);
}
export function generateKeyPairSync(type, options = {}) {
    const api = ensureNative(), kind = String(type).toLowerCase();
    let pair, curve = null;
    if (kind === 'x25519') pair = JSON.parse(api.x25519GenerateHex());
    else if (kind === 'ed25519') pair = JSON.parse(api.ed25519GenerateHex());
    else if (kind === 'ec') { curve = ecCurve(options); pair = JSON.parse(api.ecGenerateHex(curve)); }
    else if (kind === 'rsa') pair = JSON.parse(api.rsaGenerateHex(options.modulusLength || 2048));
    else throw new Error(`mochicrypto: unsupported key type '${type}'`);
    return {
        publicKey: new KeyObject('public', fromHex(pair.publicKey), kind, curve),
        privateKey: new KeyObject('private', fromHex(pair.privateKey), kind, curve),
    };
}
export function generateKeyPair(type, options, callback) {
    if (typeof options === 'function') { callback = options; options = {}; }
    try { const r = generateKeyPairSync(type, options);
        if (callback) callback(null, r.publicKey, r.privateKey); return r; }
    catch (e) { if (callback) { callback(e); return undefined; } throw e; }
}
export function generateKeySync(type, options = {}) {
    if (String(type).toLowerCase() !== 'hmac' && String(type).toLowerCase() !== 'aes')
        throw new Error(`mochicrypto: generateKeySync supports 'hmac'/'aes', got '${type}'`);
    return createSecretKey(randomBytes((options.length || 256) / 8));
}
function keyParts(key) {
    if (key instanceof KeyObject) return key;
    if (key && key.key instanceof KeyObject) return key.key;
    throw new Error('mochicrypto: expected a KeyObject from generateKeyPairSync');
}
export function diffieHellman(options) {
    const priv = keyParts(options.privateKey), pub = keyParts(options.publicKey);
    const api = ensureNative();
    if (priv.asymmetricKeyType === 'x25519')
        return fromHex(api.x25519DeriveHex(toHex(priv._buf), toHex(pub._buf)));
    if (priv.asymmetricKeyType === 'ec')
        return fromHex(api.ecDeriveHex(priv._curve || 256, toHex(priv._buf), toHex(pub._buf)));
    throw new Error(`mochicrypto: diffieHellman unsupported for '${priv.asymmetricKeyType}'`);
}

/* ---------- sign / verify / RSA crypt ---------- */
function signWith(algorithm, keyObj, data, pss) {
    const api = ensureNative(), kind = keyObj.asymmetricKeyType;
    if (kind === 'ed25519') return fromHex(api.ed25519SignHex(toHex(keyObj._buf), toHex(data)));
    const spec = digestSpec(algorithm || 'sha256');
    if (kind === 'ec')
        return fromHex(api.ecdsaSignHex(keyObj._curve || 256, spec.code, toHex(keyObj._buf), toHex(data)));
    if (kind === 'rsa')
        return fromHex(api.rsaSignHex(spec.code, toHex(keyObj._buf), toHex(data), pss ? 1 : 0));
    throw new Error(`mochicrypto: sign unsupported for '${kind}'`);
}
function verifyWith(algorithm, keyObj, data, signature, pss) {
    const api = ensureNative(), kind = keyObj.asymmetricKeyType;
    if (kind === 'ed25519')
        return Number(api.ed25519VerifyHex(toHex(keyObj._buf), toHex(data), toHex(signature))) === 1;
    const spec = digestSpec(algorithm || 'sha256');
    if (kind === 'ec')
        return Number(api.ecdsaVerifyHex(keyObj._curve || 256, spec.code,
            toHex(keyObj._buf), toHex(data), toHex(signature))) === 1;
    if (kind === 'rsa')
        return Number(api.rsaVerifyHex(spec.code, toHex(keyObj._buf), toHex(data), toHex(signature), pss ? 1 : 0)) === 1;
    throw new Error(`mochicrypto: verify unsupported for '${kind}'`);
}
export function sign(algorithm, data, key) {
    const k = keyParts(key);
    return signWith(algorithm, k, data, key && key.padding === constants.RSA_PKCS1_PSS_PADDING);
}
export function verify(algorithm, data, key, signature) {
    const k = keyParts(key);
    return verifyWith(algorithm, k, data, signature, key && key.padding === constants.RSA_PKCS1_PSS_PADDING);
}
class SignLike {
    constructor(algorithm, verifyMode) {
        this._algorithm = algorithm; this._verify = verifyMode; this._chunks = [];
    }
    update(data, encoding) { this._chunks.push(toBytes(data, encoding)); return this; }
    sign(key, outputEncoding) {
        return out(signWith(this._algorithm, keyParts(key), Buffer.concat(this._chunks),
            key && key.padding === constants.RSA_PKCS1_PSS_PADDING), outputEncoding);
    }
    verify(key, signature) {
        return verifyWith(this._algorithm, keyParts(key), Buffer.concat(this._chunks), signature,
            key && key.padding === constants.RSA_PKCS1_PSS_PADDING);
    }
}
export function createSign(algorithm) { return new SignLike(algorithm, false); }
export function createVerify(algorithm) { return new SignLike(algorithm, true); }
export function publicEncrypt(key, data) {
    const k = keyParts(key);
    if (k.asymmetricKeyType !== 'rsa') throw new Error('mochicrypto: publicEncrypt needs an RSA key');
    return fromHex(ensureNative().rsaEncryptHex(digestSpec(key.oaepHash || 'sha256').code,
        toHex(k._buf), toHex(data)));
}
export function privateDecrypt(key, data) {
    const k = keyParts(key);
    if (k.asymmetricKeyType !== 'rsa') throw new Error('mochicrypto: privateDecrypt needs an RSA key');
    return fromHex(ensureNative().rsaDecryptHex(digestSpec(key.oaepHash || 'sha256').code,
        toHex(k._buf), toHex(data)));
}

/* ---------- WebCrypto subtle ---------- */
export class CryptoKey {
    constructor(type, buf, algorithm, extractable, usages, curve) {
        this.type = type; this._buf = Buffer.from(toBytes(buf));
        this.algorithm = algorithm; this.extractable = !!extractable;
        this.usages = usages || []; this._curve = curve || null;
    }
}
function algName(algorithm) {
    return String((algorithm && algorithm.name) || algorithm || '').toUpperCase();
}
function hashOf(algorithm, fallback) {
    const h = algorithm && algorithm.hash;
    return digestSpec(typeof h === 'string' ? h : (h && h.name) || fallback || 'SHA-256');
}
const subtle = {
    async digest(algorithm, data) {
        const spec = digestSpec(algName(algorithm));
        return fromHex(ensureNative()[spec.hashFn](toHex(data))).buffer;
    },
    async importKey(format, keyData, algorithm, extractable, usages) {
        const name = algName(algorithm);
        if (String(format).toLowerCase() === 'jwk') {
            const jwk = typeof keyData === 'string' ? JSON.parse(keyData) : keyData;
            const raw = Buffer.from(String(jwk.x || jwk.k || '').replace(/-/g, '+').replace(/_/g, '/'), 'base64');
            const type = jwk.d ? 'private' : (name === 'X25519' || name === 'ED25519' || name.startsWith('EC') ? 'public' : 'secret');
            return new CryptoKey(type, raw, { name }, extractable, usages,
                jwk.crv === 'P-384' ? 384 : 256);
        }
        if (!['raw', 'pkcs8', 'spki'].includes(String(format).toLowerCase()))
            throw new Error(`mochicrypto: unsupported importKey format '${format}'`);
        const type = format === 'pkcs8' ? 'private' : format === 'spki' ? 'public'
            : (algorithm && algorithm._type) || 'secret';
        const curve = algorithm && algorithm.namedCurve === 'P-384' ? 384 : 256;
        return new CryptoKey(type, toBytes(keyData), { name }, extractable, usages, curve);
    },
    async exportKey(format, key) {
        if (!key.extractable) throw new Error('mochicrypto: key is not extractable');
        if (String(format).toLowerCase() === 'jwk') {
            const b64 = Buffer.from(key._buf).toString('base64').replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
            return { kty: key.algorithm.name === 'AES-GCM' || key.algorithm.name.startsWith('AES') || key.algorithm.name === 'HMAC' ? 'oct' : 'OKP',
                     x: b64, k: b64, crv: key.algorithm.name, ext: true, key_ops: key.usages };
        }
        return Buffer.from(key._buf).buffer;
    },
    async generateKey(algorithm, extractable, usages) {
        const name = algName(algorithm), api = ensureNative();
        if (name.startsWith('AES-') || name === 'HMAC') {
            const bits = (algorithm && algorithm.length) || 256;
            return new CryptoKey('secret', randomBytes(bits / 8), { name }, extractable, usages);
        }
        const kind = name === 'X25519' ? 'x25519' : name === 'ED25519' ? 'ed25519'
            : name.startsWith('EC') ? 'ec' : name.startsWith('RSA') ? 'rsa' : null;
        if (!kind) throw new Error(`mochicrypto: subtle.generateKey unsupported '${name}'`);
        const curve = algorithm && algorithm.namedCurve === 'P-384' ? 384 : 256;
        const pair = generateKeyPairSync(kind,
            kind === 'ec' ? { namedCurve: `P-${curve}` }
            : kind === 'rsa' ? { modulusLength: algorithm.modulusLength || 2048 } : {});
        return {
            publicKey: new CryptoKey('public', pair.publicKey._buf, { name }, extractable, usages, curve),
            privateKey: new CryptoKey('private', pair.privateKey._buf, { name }, extractable, usages, curve),
        };
    },
    async encrypt(algorithm, key, data) {
        const name = algName(algorithm), api = ensureNative();
        if (name === 'AES-GCM') {
            const packed = JSON.parse(api.aesGcmEncryptHex(toHex(key._buf),
                toHex(algorithm.iv), toHex(algorithm.additionalData || new Uint8Array(0)), toHex(data)));
            return Buffer.concat([fromHex(packed.data), fromHex(packed.tag)]).buffer;
        }
        if (name === 'AES-CBC')
            return fromHex(api.aesCbcCryptHex(toHex(key._buf), toHex(algorithm.iv), toHex(data), 0, 1)).buffer;
        if (name === 'AES-CTR')
            return fromHex(api.aesCtrCryptHex(toHex(key._buf), toHex(algorithm.counter), toHex(data))).buffer;
        if (name === 'RSA-OAEP')
            return fromHex(api.rsaEncryptHex(hashOf(key.algorithm).code, toHex(key._buf), toHex(data))).buffer;
        throw new Error(`mochicrypto: subtle.encrypt unsupported '${name}'`);
    },
    async decrypt(algorithm, key, data) {
        const name = algName(algorithm), api = ensureNative(), bytes = toBytes(data);
        if (name === 'AES-GCM') {
            const tagLen = (algorithm.tagLength || 128) / 8;
            const r = JSON.parse(api.aesGcmDecryptHex2(toHex(key._buf), toHex(algorithm.iv),
                toHex(algorithm.additionalData || new Uint8Array(0)),
                toHex(bytes.subarray(0, bytes.length - tagLen)),
                toHex(bytes.subarray(bytes.length - tagLen))));
            if (!r.ok) throw new Error('mochicrypto: AES-GCM authentication failed');
            return fromHex(r.data).buffer;
        }
        if (name === 'AES-CBC')
            return fromHex(api.aesCbcCryptHex(toHex(key._buf), toHex(algorithm.iv), toHex(bytes), 1, 1)).buffer;
        if (name === 'AES-CTR')
            return fromHex(api.aesCtrCryptHex(toHex(key._buf), toHex(algorithm.counter), toHex(bytes))).buffer;
        if (name === 'RSA-OAEP')
            return fromHex(api.rsaDecryptHex(hashOf(key.algorithm).code, toHex(key._buf), toHex(bytes))).buffer;
        throw new Error(`mochicrypto: subtle.decrypt unsupported '${name}'`);
    },
    async sign(algorithm, key, data) {
        const name = algName(algorithm), api = ensureNative();
        if (name === 'HMAC') {
            const spec = hashOf(key.algorithm);
            return fromHex(api[spec.hmacFn](toHex(key._buf), toHex(data))).buffer;
        }
        if (name === 'ED25519') return fromHex(api.ed25519SignHex(toHex(key._buf), toHex(data))).buffer;
        if (name === 'ECDSA')
            return fromHex(api.ecdsaSignHex(key._curve || 256, hashOf(algorithm).code,
                toHex(key._buf), toHex(data))).buffer;
        if (name === 'RSASSA-PKCS1-V1_5')
            return fromHex(api.rsaSignHex(hashOf(key.algorithm).code, toHex(key._buf), toHex(data), 0)).buffer;
        if (name === 'RSA-PSS')
            return fromHex(api.rsaSignHex(hashOf(key.algorithm).code, toHex(key._buf), toHex(data), 1)).buffer;
        throw new Error(`mochicrypto: subtle.sign unsupported '${name}'`);
    },
    async verify(algorithm, key, signature, data) {
        const name = algName(algorithm), api = ensureNative();
        if (name === 'HMAC') {
            const expected = new Uint8Array(await subtle.sign(algorithm, key, data));
            const got = toBytes(signature);
            return expected.length === got.length &&
                Number(api.timingSafeEqual(toHex(expected), toHex(got))) === 1;
        }
        if (name === 'ED25519')
            return Number(api.ed25519VerifyHex(toHex(key._buf), toHex(data), toHex(signature))) === 1;
        if (name === 'ECDSA')
            return Number(api.ecdsaVerifyHex(key._curve || 256, hashOf(algorithm).code,
                toHex(key._buf), toHex(data), toHex(signature))) === 1;
        if (name === 'RSASSA-PKCS1-V1_5' || name === 'RSA-PSS')
            return Number(api.rsaVerifyHex(hashOf(key.algorithm).code, toHex(key._buf),
                toHex(data), toHex(signature), name === 'RSA-PSS' ? 1 : 0)) === 1;
        throw new Error(`mochicrypto: subtle.verify unsupported '${name}'`);
    },
    async deriveBits(algorithm, key, length) {
        const name = algName(algorithm), api = ensureNative();
        const bytes = Math.ceil((length || 256) / 8);
        if (name === 'PBKDF2')
            return pbkdf2Sync(key._buf, algorithm.salt, algorithm.iterations, bytes, hashOf(algorithm).name).buffer;
        if (name === 'HKDF')
            return hkdfSync(hashOf(algorithm).name, key._buf, algorithm.salt, algorithm.info, bytes).buffer;
        if (name === 'X25519') {
            const peer = algorithm.public;
            return fromHex(api.x25519DeriveHex(toHex(key._buf), toHex(peer._buf))).subarray(0, bytes).buffer;
        }
        if (name === 'ECDH') {
            const peer = algorithm.public;
            return fromHex(api.ecDeriveHex(key._curve || 256, toHex(key._buf), toHex(peer._buf))).subarray(0, bytes).buffer;
        }
        throw new Error(`mochicrypto: subtle.deriveBits unsupported '${name}'`);
    },
    async deriveKey(algorithm, baseKey, derivedKeyType, extractable, usages) {
        const bits = (derivedKeyType && derivedKeyType.length) || 256;
        const raw = await subtle.deriveBits(algorithm, baseKey, bits);
        return new CryptoKey('secret', new Uint8Array(raw),
            { name: algName(derivedKeyType) }, extractable, usages);
    },
    async wrapKey(format, key, wrappingKey, wrapAlgorithm) {
        const raw = await subtle.exportKey('raw', key);
        return subtle.encrypt(wrapAlgorithm, wrappingKey, raw);
    },
    async unwrapKey(format, wrappedKey, unwrappingKey, unwrapAlgorithm, unwrappedKeyAlgorithm, extractable, usages) {
        const raw = await subtle.decrypt(unwrapAlgorithm, unwrappingKey, wrappedKey);
        return subtle.importKey('raw', raw, unwrappedKeyAlgorithm, extractable, usages);
    },
};
export { subtle };
export const webcrypto = { subtle, getRandomValues, randomUUID };
export function installGlobals() {
    if (!native) return false;
    try { globalThis.crypto = webcrypto; }
    catch (e) {
        Object.defineProperty(globalThis, 'crypto',
            { value: webcrypto, configurable: true, writable: true });
    }
    if (!globalThis.Buffer) { try { globalThis.Buffer = Buffer; } catch (e) {} }
    return true;
}
installGlobals();

export default {
    constants, getHashes, getCiphers, randomBytes, randomFill, randomFillSync,
    randomUUID, getRandomValues, createHash, createHmac, timingSafeEqual,
    pbkdf2, pbkdf2Sync, hkdf, hkdfSync, scrypt, scryptSync,
    createCipheriv, createDecipheriv, generateKeyPair, generateKeyPairSync,
    generateKeySync, createSecretKey, createPublicKey, createPrivateKey,
    KeyObject, CryptoKey, diffieHellman, sign, verify, createSign, createVerify,
    publicEncrypt, privateDecrypt, subtle, webcrypto, installGlobals,
    isNativeReady, nativeError, nativeModule,
};
