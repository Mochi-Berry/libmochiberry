import { dotI8 } from './index.js';

const VECTOR_LEN = 64;
const ropeCache = new Map();

export function quantizeI8(values, scale = 0.05, n) {
    const len = n === undefined
        ? (values && typeof values.length === 'number' ? values.length : 0)
        : Math.min(n, values ? values.length : 0);
    const out = new Int8Array(len);
    const inv = 1 / (scale > 0 ? scale : 0.05);
    for (let i = 0; i < len; i++) {
        let q = Math.round((values[i] || 0) * inv);
        if (q > 127) q = 127;
        else if (q < -128) q = -128;
        out[i] = q;
    }
    return out;
}

export function qwenLatentVector(base, text, scale = 0.05) {
    const out = new Float32Array(VECTOR_LEN);
    if (base && typeof base.length === 'number') {
        const n = Math.min(VECTOR_LEN, base.length);
        for (let i = 0; i < n; i++) out[i] = Number(base[i]) || 0;
    }
    const s = String(text || '');
    for (let i = 0; i < s.length; i++) {
        out[i & 63] += ((s.charCodeAt(i) & 31) / 64) - 0.25;
    }
    let peak = 0.000001;
    for (let i = 0; i < VECTOR_LEN; i++) {
        const v = Math.abs(out[i]);
        if (v > peak) peak = v;
    }
    const inv = 1 / peak;
    for (let i = 0; i < VECTOR_LEN; i++) {
        let v = out[i] * inv;
        if (v > 1) v = 1;
        else if (v < -1) v = -1;
        out[i] = v;
    }
    return out;
}

export function qwenLatentScore(a, b, scale = 0.05) {
    const qa = quantizeI8(a, scale);
    const qb = quantizeI8(b, scale);
    const d = dotI8(qa, qb);
    const na = dotI8(qa, qa);
    const nb = dotI8(qb, qb);
    const den = Math.sqrt(na) * Math.sqrt(nb);
    return den ? d / den : 0;
}

export function qwenAttentionScore(q, k, scale = 1) {
    return dotI8(q, k) * scale;
}

export function qwenSoftmaxF32(scores) {
    const n = scores && typeof scores.length === 'number' ? scores.length : 0;
    const out = new Float32Array(n);
    let peak = -Infinity;
    for (let i = 0; i < n; i++) {
        const v = Number(scores[i]) || 0;
        if (v > peak) peak = v;
    }
    let sum = 0;
    for (let i = 0; i < n; i++) {
        const e = Math.exp((Number(scores[i]) || 0) - peak);
        out[i] = e;
        sum += e;
    }
    const inv = 1 / (sum || 1);
    for (let i = 0; i < n; i++) out[i] *= inv;
    return out;
}

export function qwenRmsNormF32(x, weight, eps = 0.000001) {
    const n = x && typeof x.length === 'number' ? x.length : 0;
    const out = new Float32Array(n);
    let sum = 0;
    for (let i = 0; i < n; i++) {
        const v = Number(x[i]) || 0;
        sum += v * v;
    }
    const invRms = 1 / Math.sqrt(sum / (n || 1) + eps);
    for (let i = 0; i < n; i++) {
        const w = weight && typeof weight.length === 'number' ? (Number(weight[i]) || 0) : 1;
        out[i] = (Number(x[i]) || 0) * invRms * w;
    }
    return out;
}

function ropeFactors(pos, dim, theta) {
    const key = String(pos) + ':' + String(dim) + ':' + String(theta);
    const hit = ropeCache.get(key);
    if (hit) return hit;
    const half = dim >> 1;
    const cos = new Float32Array(half);
    const sin = new Float32Array(half);
    for (let i = 0; i < half; i++) {
        const freq = pos / Math.pow(theta, (2 * i) / dim);
        cos[i] = Math.cos(freq);
        sin[i] = Math.sin(freq);
    }
    const factors = { cos, sin };
    ropeCache.set(key, factors);
    return factors;
}

export function qwenRopeF32(vec, pos, dim, theta = 10000) {
    const out = new Float32Array(vec && typeof vec.length === 'number' ? vec.length : 0);
    for (let i = 0; i < out.length; i++) out[i] = Number(vec[i]) || 0;
    const width = Math.min(dim || out.length, out.length);
    const pairs = width >> 1;
    const factors = ropeFactors(pos, pairs * 2, theta);
    for (let i = 0; i < pairs; i++) {
        const j = i * 2;
        const x = out[j];
        const y = out[j + 1];
        out[j] = x * factors.cos[i] - y * factors.sin[i];
        out[j + 1] = y * factors.cos[i] + x * factors.sin[i];
    }
    return out;
}

export function qwenSwiGLUF32(gate, up) {
    const n = Math.min(gate ? gate.length : 0, up ? up.length : 0);
    const out = new Float32Array(n);
    for (let i = 0; i < n; i++) {
        const g = Number(gate[i]) || 0;
        const sigmoid = 1 / (1 + Math.exp(-g));
        out[i] = g * sigmoid * (Number(up[i]) || 0);
    }
    return out;
}

export function qwenSelftest() {
    const results = [];
    const check = (name, ok) => results.push({ name, ok: !!ok });

    const a = qwenLatentVector(null, 'tolong cek kernel neon qwenmochi');
    const b = qwenLatentVector(a, 'tolong cek kernel neon qwenmochi');
    let ref = new Array(64).fill(0);
    const text = 'tolong cek kernel neon qwenmochi';
    for (let i = 0; i < text.length; i++) ref[i & 63] += (text.charCodeAt(i) % 32) / 64 - 0.25;
    const peak = Math.max(0.000001, Math.max(...ref.map(Math.abs)));
    const refClamped = ref.map(v => Math.max(-1, Math.min(1, v / peak)));
    let latentOk = a.length === 64;
    for (let i = 0; i < 64; i++) if (Math.abs(a[i] - refClamped[i]) > 1e-6) latentOk = false;
    check('latent vector', latentOk);
    check('latent deterministic', qwenLatentScore(a, b) > 0.999);

    const scale = 0.05;
    const q = quantizeI8(a, scale);
    const k = quantizeI8(refClamped, scale);
    let scalar = 0;
    for (let i = 0; i < 64; i++) scalar += q[i] * k[i];
    check('attention score', qwenAttentionScore(q, k) === scalar);

    const probs = qwenSoftmaxF32([1, 2, 3]);
    let sum = 0;
    for (let i = 0; i < probs.length; i++) sum += probs[i];
    check('attention softmax', Math.abs(sum - 1) < 1e-6 && probs[2] > probs[1] && probs[1] > probs[0]);

    const x = new Float32Array([3, -1, 4, -5, 2, 0, 7, -3]);
    const norm = qwenRmsNormF32(x, null);
    let ss = 0;
    for (let i = 0; i < norm.length; i++) ss += norm[i] * norm[i];
    check('rms norm', Math.abs(ss / norm.length - 1) < 1e-4);

    const ropeIn = new Float32Array([1, 0, 1, 0]);
    const rope0 = qwenRopeF32(ropeIn, 0, 4);
    const rope1 = qwenRopeF32(ropeIn, 1, 4);
    let ropeOk = true;
    for (let i = 0; i < 4; i++) if (Math.abs(rope0[i] - ropeIn[i]) > 1e-6) ropeOk = false;
    if (Math.abs(rope1[0] * rope1[0] + rope1[1] * rope1[1] - 1) > 1e-5) ropeOk = false;
    check('rope rotate', ropeOk);

    const gate = new Float32Array([-2, -0.5, 0, 0.5, 2]);
    const up = new Float32Array([1, 2, 3, 4, 5]);
    const swiglu = qwenSwiGLUF32(gate, up);
    let swigluOk = true;
    for (let i = 0; i < gate.length; i++) {
        const expected = gate[i] * (1 / (1 + Math.exp(-gate[i]))) * up[i];
        if (Math.abs(swiglu[i] - expected) > 1e-6) swigluOk = false;
    }
    check('swiglu', swigluOk);

    const pass = results.filter(x => x.ok).length;
    return { pass, fail: results.length - pass, results };
}

export default {
    quantizeI8,
    qwenLatentVector,
    qwenLatentScore,
    qwenAttentionScore,
    qwenSoftmaxF32,
    qwenRmsNormF32,
    qwenRopeF32,
    qwenSwiGLUF32,
    qwenSelftest,
};
