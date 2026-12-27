import * as M from "E:/mochimetal/node_modules/mochimetal/index.js";
import { stripTypes } from "E:/mochimetal/node_modules/mochimetal/src/ts.js";
const U = M.util;
const D = "C:/Users/Administrator/AppData/Local/hermes/cache/scratch/gapx";
U.mkdir(D);
const incs = [];
const cmochi = M.findCmochiCode({});
if (cmochi) { const r = U.dirname(cmochi); if (U.isDirectory(U.joinPath(r, "runtime"))) incs.push(U.joinPath(r, "runtime")); }
const FAILS = [
  ["class extends", `class A { m(): number { return 21; } }\nclass B extends A { n(): number { return this.m() + 21; } }\nconsole.log(new B().n());`],
  ["param property", `class C { constructor(private x: number) {} get(): number { return this.x; } }\nconsole.log(new C(42).get());`],
  ["access modifiers", `class C { public a: number = 21; private b: number = 21; readonly c: number = 0; get(): number { return this.a + this.b; } }\nconsole.log(new C().get());`],
  ["namespace", `namespace N { export const x: number = 42; }\nconsole.log(N.x);`],
  ["enum", `enum E { A = 42 }\nconsole.log(E.A);`],
  ["const enum", `const enum E { A = 42 }\nconsole.log(E.A);`],
  ["closure", `function mk(): () => number { let x = 0; return () => ++x; }\nconst f = mk(); f(); console.log(f());`],
  ["optional class field", `class C { x?: number; }\nconst c = new C();\nconsole.log(42);`],
];
for (const [n, src] of FAILS) {
  console.log("=== " + n + " ===");
  const stripped = stripTypes(src);
  console.log("  stripped: " + JSON.stringify(stripped.replace(/\n/g, " ")).slice(0, 160));
  let t = null;
  try { t = M.transpileToC(src, { from: "ts", dir: D }); }
  catch (e) { console.log("  EMIT FAIL: " + String(e).slice(0, 200)); continue; }
  let r = null;
  try { r = M.cToBinary(t.c, { format: "exe", name: "x" + n.replace(/\W/g, ""), dir: D, includes: incs }); }
  catch (e) { r = { ok: false, error: String(e && e.message ? e.message : e) }; }
  if (!r.ok) {
    const err = String(r.error || "");
    const i = err.indexOf("error:");
    console.log("  CC-FAIL: " + (i >= 0 ? err.slice(i, i + 200).replace(/\s+/g, " ") : err.slice(0, 200)));
  } else {
    console.log("  RAN: " + JSON.stringify(U.spawn(r.path).stdout.trim()));
  }
}