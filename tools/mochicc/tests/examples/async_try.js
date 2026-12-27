const jalan = async (n) => { await null; return n + 1; };
class Mesin { constructor(nama) { this.nama = nama; } async hidup() { await null; return "hidup " + this.nama; } }
async function utama() {
  console.log("arrow " + await jalan(41));
  const m = new Mesin("berry");
  console.log(await m.hidup());
  for (let i = 0; i < 5; i++) { await null; if (i === 2) break; console.log("loop " + i); }
  try { await Promise.reject("rusak"); } catch (e) { console.log("tertangkap"); }
}
utama().catch(e => console.log("utama catch " + e));
Promise.all([Promise.resolve(1), Promise.reject("all gagal")]).catch(e => console.log("all catch " + e));
Promise.reject("tetap").finally(() => console.log("fin2")).catch(e => console.log("fin catch " + e));
console.log("mulai");
