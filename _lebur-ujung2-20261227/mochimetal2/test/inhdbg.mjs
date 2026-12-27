import * as M from "E:/mochimetal/node_modules/mochimetal/index.js";
const U = M.util;
const D = "C:/Users/Administrator/AppData/Local/hermes/cache/scratch/inh";
U.mkdir(D);
const src = `class A { m(): number { return 21; } }\nclass B extends A { n(): number { return this.m() + 21; } }\nconsole.log(new B().n());`;
const t = M.transpileToC(src, { from: "ts", dir: D });
console.log("--- emitted C ---");
console.log(t.c);
console.log("--- end ---");