// Rest objek assignment (versi-berry41 rehearsal): dulu
// emitPatternAssign warning-unsupported, binding rest diam-diam
// tetap nilai lama. Target di-seed shape-nya (let rest = {y:0,z:0}),
// rest hasil copy mandiri, bukan alias sumber.
let x = 0;
let rest = {y: 0, z: 0};
({x, ...rest} = {x: 1, y: 2, z: 3});
console.log(x, rest.y, rest.z);
let a = 0;
let empty = {};
({a, ...empty} = {a: 9});
console.log(a);
let v = 0;
let renamed = {y: 0, z: 0};
({x: v, ...renamed} = {x: 5, y: 6, z: 7});
console.log(v, renamed.y, renamed.z);
let b = 0;
let nested = {c: 0, d: 0};
({a: {b, ...nested}} = {a: {b: 1, c: 2, d: 3}});
console.log(b, nested.c, nested.d);
const src = {x: 1, y: 2, z: 3};
let copied = {y: 0, z: 0};
({x, ...copied} = src);
copied.y = 99;
console.log(x, src.y, copied.y, copied.z);
let dbl = {y: 0.0, z: 0.0};
({x, ...dbl} = {x: 1, y: 0.5, z: 2});
dbl.y += 0.5;
dbl.y += 0.5;
dbl.y += 0.5;
console.log(x, dbl.y, dbl.z);
const holder = {rest: {y: 0, z: 0}};
({x, ...holder.rest} = {x: 1, y: 2, z: 3});
console.log(x, holder.rest.y, holder.rest.z);
let dflt = {y: 0};
let w = 0;
({x: w = 7, ...dflt} = {y: 2});
console.log(w, dflt.y);
class P { constructor() { this.x = 1; this.y = 2; this.z = 3; } }
let fromClass = {y: 0, z: 0};
({x, ...fromClass} = new P());
console.log(x, fromClass.y, fromClass.z);
let str = {y: "", z: 0};
({x, ...str} = {x: 1, y: "hi", z: 3});
console.log(x, str.y, str.z);
let total = 0;
for (let i = 0; i < 3; i++) {
  ({x, ...rest} = {x: i, y: i + 1, z: i + 2});
  total += x + rest.y + rest.z;
}
console.log(total, x, rest.y, rest.z);
