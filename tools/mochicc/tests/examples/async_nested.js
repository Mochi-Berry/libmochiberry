async function ambil(n) { await null; return n * 2; }
async function utama() {
  let total = 0;
  for (let i = 1; i <= 3; i++) {
    const v = await ambil(i);
    total += v;
    console.log("i " + i + " total " + total);
  }
  {
    const x = await ambil(10);
    if (x > 10) { await null; console.log("besar " + x); } else { console.log("kecil"); }
  }
  let j = 0;
  while (j < 2) {
    j++;
    await null;
    console.log("while " + j);
    if (j === 1) continue;
    console.log("lanjut " + j);
  }
  for (const nama of ["a", "b"]) { await null; console.log("of " + nama); }
  const gabung = await ambil(1) + await ambil(2);
  console.log("gabung " + gabung);
  return total + gabung;
}
utama().then(v => console.log("hasil " + v));
console.log("mulai");
