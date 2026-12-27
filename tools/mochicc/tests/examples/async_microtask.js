console.log("mulai");
async function sapa(nama) {
  console.log("dalam " + nama);
  await null;
  console.log("setelah await " + nama);
  const hasil = await 40 + 2;
  console.log("hasil " + hasil);
}
sapa("berry");
Promise.resolve(7).then(v => console.log("then " + v));
queueMicrotask(() => console.log("micro"));
console.log("akhir");
