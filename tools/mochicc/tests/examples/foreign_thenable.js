const foreign = { then(res) { console.log("foreign then called"); res(42); res(43); } };
Promise.resolve(foreign).then(v => console.log("got", v));
const bad = { then(res, rej) { rej("nope"); } };
Promise.resolve(bad).then(v => console.log("bad got", v), e => console.log("bad rejected", e));
async function f() { const v = await foreign; console.log("awaited", v); }
f();
