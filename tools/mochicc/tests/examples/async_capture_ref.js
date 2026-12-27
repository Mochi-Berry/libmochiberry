let x = 1;
queueMicrotask(() => { console.log("cb " + x); x = 3; });
x = 2;
queueMicrotask(() => console.log("after " + x));
async function f() {
  let y = 10;
  Promise.resolve().then(() => { console.log("then " + y); y = 12; });
  y = 11;
  await Promise.resolve();
  await Promise.resolve();
  console.log("async after " + y);
}
f();
