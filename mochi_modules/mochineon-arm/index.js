const I8 = n => new Int8Array(n);
const I16 = n => new Int16Array(n);
const I32 = n => new Int32Array(n);

export function vdupq_n_s32(x) {
    const v = I32(4);
    v[0] = v[1] = v[2] = v[3] = x | 0;
    return v;
}

export function vld1_s8(a, off = 0) {
    const v = I8(8);
    for (let i = 0; i < 8; i++) v[i] = a[off + i] | 0;
    return v;
}

export function vmovl_s8(v) {
    const o = I16(8);
    for (let i = 0; i < 8; i++) o[i] = v[i] | 0;
    return o;
}

export function vmulq_s16(a, b) {
    const o = I16(8);
    for (let i = 0; i < 8; i++) o[i] = (a[i] | 0) * (b[i] | 0);
    return o;
}

export function vpadalq_s16(acc, v) {
    const o = I32(4);
    for (let i = 0; i < 4; i++) o[i] = (acc[i] | 0) + (v[2 * i] | 0) + (v[2 * i + 1] | 0);
    return o;
}

export function vaddvq_s32(v) {
    return (v[0] | 0) + (v[1] | 0) + (v[2] | 0) + (v[3] | 0);
}

export function dotI8(a, b, n) {
    const len = n === undefined || n === null
        ? Math.min(a.length, b.length)
        : Math.min(n, a.length, b.length);
    let q = vdupq_n_s32(0);
    let i = 0;
    for (; i + 16 <= len; i += 16) {
        const a0 = vmovl_s8(vld1_s8(a, i));
        const a1 = vmovl_s8(vld1_s8(a, i + 8));
        const b0 = vmovl_s8(vld1_s8(b, i));
        const b1 = vmovl_s8(vld1_s8(b, i + 8));
        q = vpadalq_s16(q, vmulq_s16(a0, b0));
        q = vpadalq_s16(q, vmulq_s16(a1, b1));
    }
    let total = vaddvq_s32(q);
    for (; i < len; i++) total += (a[i] | 0) * (b[i] | 0);
    return total;
}

export function scoreI8(a, b, n) {
    const len = n === undefined || n === null
        ? Math.min(a.length, b.length)
        : Math.min(n, a.length, b.length);
    let na = 0;
    let nb = 0;
    for (let i = 0; i < len; i++) {
        const x = a[i] | 0;
        const y = b[i] | 0;
        na += x * x;
        nb += y * y;
    }
    const d = dotI8(a, b, len);
    const den = Math.sqrt(na) * Math.sqrt(nb);
    return den ? d / den : 0;
}

const OPS = Object.freeze({
    'dup.i32': '__dup_i32',
    'ld1.i8': '__ld1_s8',
    'ld1.s8': '__ld1_s8',
    'movl.s8': '__movl_s8',
    'mul.q16': '__mulq_s16',
    'padal.q16': '__vpadalq_s16',
    'addv.q32': '__vaddvq_s32',
    'dot.i8': '__dot_i8',
    'score.i8': '__score_i8',
});

export const DOT_ASM = `
q = dup.i32(0)
for (i = 0; i + 16 <= n; i += 16) {
  a0 = ld1.s8(a, i)
  a1 = ld1.s8(a, i + 8)
  b0 = ld1.s8(b, i)
  b1 = ld1.s8(b, i + 8)
  p0 = mul.q16(movl.s8(a0), movl.s8(b0))
  p1 = mul.q16(movl.s8(a1), movl.s8(b1))
  q = padal.q16(q, p0)
  q = padal.q16(q, p1)
}
total = addv.q32(q)
for (; i < n; i++) {
  total = total + a[i] * b[i]
}
return total
`;

export function compile(src) {
    let js = String(src || '')
        .split('\n')
        .map(line => line.replace(/\/\/.*$/, '').trim())
        .filter(Boolean)
        .join('\n');
    const keys = Object.keys(OPS).sort((a, b) => b.length - a.length);
    for (const key of keys) js = js.split(key).join(OPS[key]);
    if (!/\breturn\b/.test(js)) js += '\nreturn 0;';

    const builtins = ['a', 'b', 'n', '__ops', '__dup_i32', '__ld1_s8', '__movl_s8', '__mulq_s16', '__vpadalq_s16', '__vaddvq_s32', '__dot_i8', '__score_i8'];
    const skip = new Set(builtins.concat(['if', 'for', 'while', 'else', 'return', 'let', 'const', 'var', 'true', 'false']));
    const assigned = new Set();
    const re = /^\s*([A-Za-z_$][\w$]*)\s*=/gm;
    let m;
    while ((m = re.exec(js))) if (!skip.has(m[1])) assigned.add(m[1]);
    const loopRe = /\bfor\s*\(\s*([A-Za-z_$][\w$]*)\s*=/g;
    while ((m = loopRe.exec(js))) if (!skip.has(m[1])) assigned.add(m[1]);

    const decl = assigned.size ? 'let ' + Array.from(assigned).join(', ') + ';\n' : '';
    const bind = Array.from(new Set(Object.values(OPS))).map(name => 'const ' + name + '=__ops.' + name + ';').join('');
    return new Function('a', 'b', 'n', '__ops', bind + decl + js);
}

const OPS_IMPL = Object.freeze({
    __dup_i32: vdupq_n_s32,
    __ld1_s8: vld1_s8,
    __movl_s8: vmovl_s8,
    __mulq_s16: vmulq_s16,
    __vpadalq_s16: vpadalq_s16,
    __vaddvq_s32: vaddvq_s32,
    __dot_i8: dotI8,
    __score_i8: scoreI8,
});

let dotAsmFn = null;

export function dotAsm(a, b, n) {
    if (!dotAsmFn) dotAsmFn = compile(DOT_ASM);
    return dotAsmFn(a, b, n === undefined ? Math.min(a.length, b.length) : n, OPS_IMPL);
}

export function selftest() {
    const a = I8(64);
    const b = I8(64);
    for (let i = 0; i < 64; i++) {
        a[i] = ((i * 7) % 251) - 125;
        b[i] = ((i * 13) % 241) - 120;
    }
    let scalar = 0;
    let na = 0;
    let nb = 0;
    for (let i = 0; i < 64; i++) {
        scalar += a[i] * b[i];
        na += a[i] * a[i];
        nb += b[i] * b[i];
    }
    const expectedScore = scalar / (Math.sqrt(na) * Math.sqrt(nb));
    const results = [];
    const check = (name, ok) => results.push({ name, ok: !!ok });
    check('dotI8', dotI8(a, b) === scalar);
    check('dotAsm', dotAsm(a, b) === scalar);
    check('dotI8 tail', dotI8(a, b, 37) === (() => {
        let s = 0;
        for (let i = 0; i < 37; i++) s += a[i] * b[i];
        return s;
    })());
    check('scoreI8', Math.abs(scoreI8(a, b) - expectedScore) < 1e-12);
    check('intrinsic padal', (() => {
        const q = vpadalq_s16(vdupq_n_s32(2), vmulq_s16(vmovl_s8(vld1_s8(a, 0)), vmovl_s8(vld1_s8(b, 0))));
        return vaddvq_s32(q) === (() => {
            let s = 8;
            for (let i = 0; i < 8; i++) s += a[i] * b[i];
            return s;
        })();
    })());
    const pass = results.filter(x => x.ok).length;
    return { pass, fail: results.length - pass, results };
}

export default {
    dotI8,
    dotAsm,
    scoreI8,
    compile,
    DOT_ASM,
    selftest,
    vdupq_n_s32,
    vld1_s8,
    vmovl_s8,
    vmulq_s16,
    vpadalq_s16,
    vaddvq_s32,
};
