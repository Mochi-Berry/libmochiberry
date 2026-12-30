// Object spread {...src}: statis, dinamis (Map.get), override urut
// literal, null/undefined/skalar no-op, array/string/class, rest
// dari spread, salinan dangkal bukan alias. Dulu warning-unsupported
// + struct tanpa field hasil spread (gcc-fail).
const src = {x: 1, y: 2, inner: {q: 7}, s: "hi"};
const a = {...src, y: 99};
console.log(a.x, a.y, a.inner.q, a.s);
a.x = 50;
console.log(src.x, a.x);
a.inner.q = 8;
console.log(src.inner.q);
const b = {y: "str", ...src};
console.log(b.x, b.y);
const c = {...src, ...{y: 5, z: 6}, z: 7};
console.log(c.x, c.y, c.z);
console.log({...null, ...undefined, ...5}.x);
const d = {...[10, 20]};
console.log(d[0], d[1]);
const e = {..."ab"};
console.log(e[0], e[1]);
class P { constructor() { this.x = 1; this.y = 2; } }
const f = {...new P(), y: 3};
console.log(f.x, f.y);
const m = new Map();
m.set("k", {x: 1, y: 2, z: 3});
const o = {...m.get("k"), y: 99, w: 4};
console.log(o.x, o.y, o.z, o.w);
const {x, ...r} = {...m.get("k")};
console.log(x, r.y, r.z);
const g = {...r, w: 4};
g.y = 100;
console.log(r.y, g.y, g.z, g.w);
const h = {...m.get("missing"), x: 1};
console.log(h.x, h.y);
const k = "dyn";
const comp = {[k]: 1, ...{y: 2}, "str-key": 3, 2: "two"};
console.log(comp.dyn, comp.y, comp["str-key"], comp[2]);
let total = 0;
for (let i = 0; i < 200; i++) {
  m.set(i, {x: i, y: i + 1});
  const t = {...m.get(i), z: 1};
  total += t.x + t.y + t.z;
}
console.log(total);
