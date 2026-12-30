// Rest objek dari sumber dinamis mochi_val (shape registry):
// Map.get / elemen array campuran / class di Map / rest-dari-rest /
// expando / sumber array+string. Dulu warning-unsupported dan
// binding rest tidak terdeklarasi (deklarasi) atau 0 (assignment).
const m = new Map();
m.set("k", {x: 1, y: 2, z: 3});
const {x, ...r} = m.get("k");
console.log(x, r.y, r.z);
let a = 0;
let seeded = {y: 0, z: 0};
({x: a, ...seeded} = m.get("k"));
console.log(a, seeded.y, seeded.z);
let b = 0;
let dyn = m.get("missing");
({x: b, ...dyn} = m.get("k"));
console.log(b, dyn.y, dyn.z);
const mixed = [{x: 4, y: 5, z: 6}, 42];
const {x: c, ...r2} = mixed[0];
console.log(c, r2.y, r2.z);
class P { constructor() { this.x = 7; this.y = 8; this.z = 9; } }
m.set("p", new P());
const {x: d, ...r3} = m.get("p");
console.log(d, r3.y, r3.z);
const {y, ...r4} = r;
console.log(y, r4.z);
r.y = 99;
r.w = 5;
console.log(r.y, r.z, r.w);
const src = {x: 1, y: 2, z: 3};
m.set("s", src);
src.y = 20;
const {x: e, ...r5} = m.get("s");
console.log(e, r5.y, r5.z);
r5.y = 77;
console.log(src.y, r5.y);
m.set("arr", [10, 20, 30]);
const {0: f, ...r6} = m.get("arr");
console.log(f, r6[1], r6[2]);
m.set("str", "abc");
const {0: g, ...r7} = m.get("str");
console.log(g, r7[1], r7[2]);
const nested = new Map();
nested.set("k", {x: 1, inner: {q: 7}, list: [10, 20], s: "hi", d: 0.5});
const {x: h, ...r8} = nested.get("k");
console.log(h, r8.inner.q, r8.list[1], r8.s, r8.d);
let total = 0;
for (let i = 0; i < 200; i++) m.set(i, {x: i, y: i + 1, z: i + 2});
for (let i = 0; i < 200; i++) {
  const {x: xi, ...ri} = m.get(i);
  total += xi + ri.y + ri.z;
}
console.log(total);
