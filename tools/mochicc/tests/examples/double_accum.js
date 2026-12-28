let a = [];
for (let i = 0; i < 100; i++) a.push(i * 1.5);
let s = 0;
for (let r = 0; r < 10; r++) for (let i = 0; i < a.length; i++) s += a[i];
console.log(s);
function f(x) { return x * 2 + 1; }
let t = 0;
for (let i = 0; i < 100; i++) t += f(i);
console.log(t);
