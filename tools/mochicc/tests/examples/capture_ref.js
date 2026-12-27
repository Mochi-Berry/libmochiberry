let x = 1;
queueMicrotask(() => {
  console.log("cb x", x);
  x = 10;
  queueMicrotask(() => console.log("cb2 x", x));
});
x = 2;
Promise.resolve().then(() => console.log("then x", x));
for (let i = 0; i < 3; i++) {
  queueMicrotask(() => console.log("let", i));
}
for (var j = 0; j < 3; j++) {
  queueMicrotask(() => console.log("var", j));
}
function daftarkan(n) {
  queueMicrotask(() => console.log("param", n));
  n = n + 100;
}
daftarkan(1);
async function f() {
  let y = 1;
  queueMicrotask(() => { y = 5; });
  await null;
  console.log("async y", y);
  y = 6;
  queueMicrotask(() => console.log("async cb y", y));
}
f();
console.log("sync x", x);
