let pesan = "halo";
queueMicrotask(() => console.log("micro " + pesan));
Promise.resolve(20).then(v => v + 1)
  .then(v => { console.log("rantai " + v + " " + pesan); return Promise.resolve(v + 1); })
  .then(v => console.log("rantai2 " + v));
Promise.reject("gagal").catch(e => { console.log("catch " + e); return 5; })
  .then(v => console.log("pulih " + v));
Promise.resolve(7).finally(() => console.log("finally"))
  .then(v => console.log("setelah finally " + v));
new Promise((resolve, reject) => { console.log("executor"); resolve(42); })
  .then(v => console.log("baru " + v));
Promise.all([Promise.resolve(1), 2, Promise.resolve(3)])
  .then(xs => console.log("all " + xs.join(",")));
Promise.race([Promise.resolve("cepat"), new Promise(() => {})])
  .then(v => console.log("race " + v));
Promise.any([Promise.reject("x"), Promise.resolve("menang")])
  .then(v => console.log("any " + v));
Promise.resolve(1).then(null, e => console.log("tidak"))
  .then(v => console.log("passthrough " + v));
async function sapa() { await null; return "sapa"; }
sapa().then(async v => { const w = await Promise.resolve(v + "!"); console.log("async cb " + w); });
console.log("akhir");
