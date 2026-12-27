async function langkah(n) {
  await null;
  return n;
}
async function utama() {
  let i = 0;
  while (await langkah(i) < 3) {
    console.log("while", i);
    i++;
  }
  for (let j = 0; await langkah(j) < 2; j += await langkah(1)) {
    console.log("for", j);
  }
  let k = 0;
  do {
    console.log("do", k);
    k++;
  } while (await langkah(k) < 2);
  for (let m = 0; m < 3; m += await langkah(1)) {
    if (m === 1) continue;
    console.log("upd", m);
  }
  return i + k;
}
utama().then(v => console.log("hasil", v));
console.log("mulai");
