// Deklarasi pola default/rest/nested (versi-berry39 rehearsal):
// dulu emitPattern membaca .name polos -> codegen crash untuk
// default/rest/nested, rest objek dilewati diam-diam.
const o = {x: 5};
let {x = 1, y = 2} = o;
console.log(x, y);
let [a = 10, b = 20] = [1];
console.log(a, b);
let [c, ...r] = [1, 2, 3];
console.log(c, r.length, r[0], r[1]);
const src = {p: 1, q: 2, z: 3};
let {p, ...rest} = src;
console.log(p, rest.q, rest.z);
let {n: {m = 7}, list: [h, ...tail]} = {n: {}, list: [9, 8, 6]};
console.log(m, h, tail.length, tail[0]);
let {d = 0.5} = {};
for (let i = 0; i < 3; i++) d += 0.5;
let [s = 0.25] = [];
s += 0.25;
console.log(d, s);
let [t] = [0.5];
t += 0.5;
console.log(t);
let [u, v = u + 1] = [5];
console.log(u, v);
let calls = 0;
function dflt() { calls += 1; return 99; }
let {w = dflt()} = {w: 5};
let {k = dflt()} = {};
console.log(w, k, calls);
const arr = [1, 2, 3];
let [first, ...copy] = arr;
copy[0] = 99;
console.log(arr[1], copy[0]);
let g = 0;
let gtail = [0];
[g, ...gtail] = [4, 5, 6];
console.log(g, gtail.length, gtail[1]);
let [, ...holes] = [1, 2, 3];
console.log(holes.length, holes[0]);
