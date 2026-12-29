let s = 0;
for (let i = 0; i < 4; i++) { [s] = [s + 0.5]; }
console.log(s);
const o = { x: 0 };
let { x } = o;
for (let i = 0; i < 4; i++) x += 0.5;
console.log(x);
let t = 0;
for (let i = 0; i < 4; i++) { ({ v: t } = { v: t + 0.5 }); }
console.log(t);
let a = 1;
let b = 2;
[a, b] = [b, a];
console.log(a + "," + b);
let u = 0;
u ||= 0.5;
console.log(u);
let w = 1;
w &&= 0.5;
console.log(w);
