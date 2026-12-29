// Compound/logical lewat member + computed: operator dulu diabaikan
// emitMemberAssign dan field struct int truncasi tiap iterasi.
const o = { x: 0 };
for (let i = 0; i < 4; i++) o.x += 0.5;
console.log(o.x);
const a = [0];
for (let i = 0; i < 4; i++) a[0] += 0.5;
console.log(a[0]);
const p = { y: 1 };
p.y ||= 0.5;
console.log(p.y);
const q = { z: 0 };
q.z ||= 0.5;
console.log(q.z);
const r = { v: 0 };
[r.v] = [0.5];
console.log(r.v);
class C { constructor() { this.n = 0; } }
const c = new C();
for (let i = 0; i < 4; i++) c.n += 0.5;
console.log(c.n);
let s = 0;
for (let i = 0; i < 4; i++) [s] = [s + 0.5];
console.log(s);
