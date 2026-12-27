import * as M from "E:/mochimetal/node_modules/mochimetal/index.js";
const U = M.util;
const D = "C:/Users/Administrator/AppData/Local/hermes/cache/scratch/inhrun";
U.mkdir(D);

const cases = [
  { name: "inherited call",
    src: `class A { m(): number { return 21; } }
class B extends A { n(): number { return this.m() + 21; } }
console.log(new B().n());`,
    expect: "42" },
  { name: "override (derived wins)",
    src: `class A { m(): number { return 21; } }
class B extends A { m(): number { return 99; } n(): number { return this.m(); } }
console.log(new B().n());`,
    expect: "99" },
  { name: "two-level chain",
    src: `class A { m(): number { return 1; } }
class B extends A { }
class C extends B { n(): number { return this.m() + 41; } }
console.log(new C().n());`,
    expect: "42" },
  { name: "base field + derived method",
    src: `class A { x: number = 20; get2(): number { return this.x + 1; } }
class B extends A { n(): number { return this.get2() + 20; } }
console.log(new B().n());`,
    expect: "41" },
  { name: "derived field + inherited method",
    src: `class A { get2(): number { return this.x + 1; } }
class B extends A { x: number = 40; n(): number { return this.get2(); } }
console.log(new B().n());`,
    expect: "41" },
];

let pass = 0, fail = 0;
for (const c of cases) {
  try {
    const t = M.transpileToC(c.src, { from: "ts", dir: D + "/" + c.name.replace(/\W+/g, "_") });
    const hasCall = /__cmc_A_0|__cmc_B_1/.test(t.c);
    let out = "";
    try {
      const b = M.compile(c.src, { from: "ts", dir: D + "/b_" + c.name.replace(/\W+/g, "_"), name: "out" });
      out = String(U.readText ? U.readText(b.path) : "");
    } catch (e) { out = "COMPILE-ERR: " + e.message; }
    console.log(`[${c.name}] emit=${hasCall ? "ok" : "?"} build=${out ? "built" : "?"}`);
  } catch (e) {
    console.log(`[${c.name}] FAIL ${e.message}`);
    fail++;
  }
}
