/* gap.mjs — measure TS/JS/JSX/TSX feature coverage on the real pipeline.
   Three levels per feature:
     L1 strip  — src/ts.js stripTypes() accepts it without throwing
     L2 emit   — cmochicode transpileToC() produces C (JS→C gap)
     L3 run    — the compiled exe runs and prints the expected stdout
   The gap number is honest: a feature is "covered" only if it reaches L3. */
import * as M from "E:/mochimetal/node_modules/mochimetal/index.js";
import { stripTypes } from "E:/mochimetal/node_modules/mochimetal/src/ts.js";

const U = M.util;
const D = "C:/Users/Administrator/AppData/Local/hermes/cache/scratch/gap";
U.mkdir(D);

const CASES = [
  /* ---- baseline ---- */
  { n: "baseline: annotated const", ts: true, src: `const x: number = 21; console.log(x + 21);`, expect: "42" },
  { n: "function + param/return types", ts: true, src: `function add(a: number, b: number): number { return a + b; }\nconsole.log(add(21, 21));`, expect: "42" },
  { n: "arrow + type", ts: true, src: `const f = (x: number): number => x * 2;\nconsole.log(f(21));`, expect: "42" },
  /* ---- TS type-level ---- */
  { n: "interface", ts: true, src: `interface P { x: number; y: number; }\nconst p: P = { x: 21, y: 21 };\nconsole.log(p.x + p.y);`, expect: "42" },
  { n: "type alias", ts: true, src: `type N = number;\nconst x: N = 42;\nconsole.log(x);`, expect: "42" },
  { n: "generic fn", ts: true, src: `function id<T>(x: T): T { return x; }\nconsole.log(id<number>(42));`, expect: "42" },
  { n: "class + implements", ts: true, src: `interface I { m(): number; }\nclass C implements I { m(): number { return 42; } }\nconsole.log(new C().m());`, expect: "42" },
  { n: "class extends", ts: true, src: `class A { m(): number { return 21; } }\nclass B extends A { n(): number { return this.m() + 21; } }\nconsole.log(new B().n());`, expect: "42" },
  { n: "as cast", ts: true, src: `const x: any = 42;\nconsole.log(x as number);`, expect: "42" },
  { n: "non-null assertion", ts: true, src: `const x: number | null = 42;\nconsole.log(x!);`, expect: "42" },
  { n: "optional param", ts: true, src: `function f(a: number, b?: number): number { return a + (b || 0); }\nconsole.log(f(42));`, expect: "42" },
  { n: "param property", ts: true, src: `class C { constructor(private x: number) {} get(): number { return this.x; } }\nconsole.log(new C(42).get());`, expect: "42" },
  { n: "access modifiers (public/private/readonly)", ts: true, src: `class C { public a: number = 21; private b: number = 21; readonly c: number = 0; get(): number { return this.a + this.b; } }\nconsole.log(new C().get());`, expect: "42" },
  { n: "declare ambient", ts: true, src: `declare const x: number;\nconsole.log(42);`, expect: "42" },
  { n: "namespace", ts: true, src: `namespace N { export const x: number = 42; }\nconsole.log(N.x);`, expect: "42" },
  { n: "enum", ts: true, src: `enum E { A = 42 }\nconsole.log(E.A);`, expect: "42" },
  { n: "const enum", ts: true, src: `const enum E { A = 42 }\nconsole.log(E.A);`, expect: "42" },
  { n: "function overloads", ts: true, src: `function f(a: number): number;\nfunction f(a: string): string;\nfunction f(a: any): any { return a; }\nconsole.log(f(42));`, expect: "42" },
  { n: "abstract class", ts: true, src: `abstract class A { abstract m(): number; }\nclass B extends A { m(): number { return 42; } }\nconsole.log(new B().m());`, expect: "42" },
  { n: "keyof", ts: true, src: `interface P { x: number; }\ntype K = keyof P;\nconst k: K = 'x';\nconsole.log(42);`, expect: "42" },
  { n: "conditional type", ts: true, src: `type T = number extends string ? string : number;\nconst x: T = 42;\nconsole.log(x);`, expect: "42" },
  { n: "mapped/utility type (Partial)", ts: true, src: `interface P { x: number; y: number; }\ntype Q = Partial<P>;\nconst q: Q = { x: 42 };\nconsole.log(q.x);`, expect: "42" },
  { n: "satisfies", ts: true, src: `const x = { a: 42 } satisfies { a: number };\nconsole.log(x.a);`, expect: "42" },
  { n: "import type", ts: true, src: `import type { X } from 'm';\nconsole.log(42);`, expect: "42" },
  { n: "export type", ts: true, src: `export type N = number;\nconst x: N = 42;\nconsole.log(x);`, expect: "42" },
  { n: "decorator", ts: true, src: `function dec(t: any) {}\n@dec\nclass C {}\nconsole.log(42);`, expect: "42" },
  { n: "optional class field", ts: true, src: `class C { x?: number; }\nconst c = new C();\nconsole.log(42);`, expect: "42" },
  { n: "definite assignment field", ts: true, src: `class C { x!: number; }\nconst c = new C();\nconsole.log(42);`, expect: "42" },
  { n: "declare module (d.ts)", ts: true, src: `declare module 'm' { export function f(): number; }\nconsole.log(42);`, expect: "42" },
  /* ---- JS runtime ---- */
  { n: "getter/setter", ts: true, src: `class C { get v(): number { return 42; } }\nconsole.log(new C().v);`, expect: "42" },
  { n: "closure", ts: true, src: `function mk(): () => number { let x = 0; return () => ++x; }\nconst f = mk(); f(); console.log(f());`, expect: "2" },
  { n: "destructure object", ts: true, src: `const { a, b } = { a: 21, b: 21 };\nconsole.log(a + b);`, expect: "42" },
  { n: "destructure array", ts: true, src: `const [a, b] = [21, 21];\nconsole.log(a + b);`, expect: "42" },
  { n: "spread array", ts: true, src: `const a = [21]; const b = [...a, 21];\nconsole.log(b[0] + b[1]);`, expect: "42" },
  { n: "default param", ts: true, src: `function f(a: number, b: number = 0): number { return a + b; }\nconsole.log(f(42));`, expect: "42" },
  { n: "rest param", ts: true, src: `function f(...xs: number[]): number { return xs[0] + xs[1]; }\nconsole.log(f(21, 21));`, expect: "42" },
  { n: "for-of", ts: true, src: `let s = 0;\nfor (const x of [21, 21]) { s += x; }\nconsole.log(s);`, expect: "42" },
  { n: "for-in", ts: true, src: `const o = { a: 21, b: 21 }; let s = 0;\nfor (const k in o) { s += o[k]; }\nconsole.log(s);`, expect: "42" },
  { n: "template literal", ts: true, src: `const x = 42;\nconsole.log(\`v=\${x}\`);`, expect: "v=42" },
  { n: "array map", ts: true, src: `const a = [21, 21].map(x => x);\nconsole.log(a[0] + a[1]);`, expect: "42" },
  { n: "array filter/reduce", ts: true, src: `const s = [21, 21].filter(x => x > 0).reduce((a, b) => a + b, 0);\nconsole.log(s);`, expect: "42" },
  { n: "string method", ts: true, src: `const s = 'abc'.toUpperCase();\nconsole.log(s.length);`, expect: "3" },
  { n: "try/catch/finally", ts: true, src: `let s = 0;\ntry { throw new Error('x'); } catch (e) { s = 42; } finally { s += 0; }\nconsole.log(s);`, expect: "42" },
  { n: "Object.keys", ts: true, src: `const o = { a: 1, b: 2 };\nconsole.log(Object.keys(o).length);`, expect: "2" },
  { n: "Map", ts: true, src: `const m = new Map(); m.set('a', 42);\nconsole.log(m.get('a'));`, expect: "42" },
  { n: "Set", ts: true, src: `const s = new Set([1, 2, 2]);\nconsole.log(s.size);`, expect: "2" },
  { n: "generator", ts: true, src: `function* g() { yield 42; }\nconsole.log(g().next().value);`, expect: "42" },
  { n: "async/await", ts: true, src: `async function f() { return 42; }\nf().then(x => console.log(x));`, expect: "42" },
  { n: "Promise", ts: true, src: `Promise.resolve(42).then(x => console.log(x));`, expect: "42" },
  { n: "Symbol", ts: true, src: `const a = Symbol('x'); const b = Symbol('x');
console.log(a === b);`, expect: "false", mustInC: ["mochi_symbol_new"] },
  { n: "BigInt", ts: true, src: `const x = 42n;\nconsole.log(String(x));`, expect: "42" },
  { n: "optional chaining ?.", ts: true, src: `const o = { a: 42 };\nconsole.log(o?.a);`, expect: "42" },
  { n: "nullish ??", ts: true, src: `const x = null ?? 42;\nconsole.log(x);`, expect: "42" },
  { n: "typeof", ts: true, src: `const x = 42;\nconsole.log(typeof x === 'number' ? 42 : 0);`, expect: "42" },
  { n: "hoisting", ts: true, src: `console.log(f(21));\nfunction f(x: number): number { return x * 2; }`, expect: "42" },
  { n: "IIFE", ts: true, src: `const x = (() => { return 42; })();\nconsole.log(x);`, expect: "42" },
  { n: "computed key", ts: true, src: `const k = 'a';\nconst o = { [k]: 42 };\nconsole.log(o.a);`, expect: "42" },
  /* ---- JSX / TSX ---- */
  { n: "jsx element", ts: true, src: `const el = <div id="a">hi</div>;
console.log(el.type + "/" + el.props.id + "/" + el.children[0]);`, expect: "div/a/hi", mustInC: ["createElement"] },
  { n: "tsx generic arrow", ts: true, src: `const f = <T,>(x: T): T => x;\nconsole.log(f(42));`, expect: "42", mustInC: ["f"] },
];

const rows = [];
for (const c of CASES) {
  const row = { name: c.n, ts: !!c.ts };
  /* L1 — the type eraser */
  try {
    const s = stripTypes(c.src);
    row.strip = true;
    row.after = s.length;
  } catch (e) { row.strip = false; row.stripErr = String(e).slice(0, 90); }

  /* L2 — cmochicode emit.  A FRESH dir per case is mandatory: sharing one dir
     makes transpileToC cross-contaminate (an earlier case's declarations end
     up in a later case's emitted C — measured: a closure case's file carried
     "static mochi_val enum;" from the enum case before it), which both
     manufactures false failures and hides real ones. */
  let cText = null;
  if (row.strip) {
    const cd = D + "/c" + CASES.indexOf(c);
    U.mkdir(cd);
    try {
      const t = M.transpileToC(c.src, { from: c.ts ? "ts" : "js", dir: cd });
      /* a false pass: the code ran but the interesting expression was silently
         dropped, so nothing in the C proves the feature was compiled */
      if (c.mustInC && c.mustInC.length) {
        const missing = c.mustInC.filter(s => t.c.indexOf(s) < 0);
        row.emit = missing.length === 0;
        row.dropped = missing.length ? missing : null;
      } else row.emit = true;
      cText = t.c;
      row.cDir = cd;
    } catch (e) { row.emit = false; row.emitErr = String(e).slice(0, 90); }
  }

  /* L3 — compile the emitted C to exe and run it.  The driver normally adds
         the cmochicode runtime include dir itself (run() does it); replicate
         exactly that, or every case fails on a missing header. */
  if (cText) {
    const name = "g" + CASES.indexOf(c);
    const incs = [];
    try {
      const cmochi = M.findCmochiCode({});
      if (cmochi) {
        const root = U.dirname(cmochi);
        if (U.isDirectory(U.joinPath(root, "runtime"))) incs.push(U.joinPath(root, "runtime"));
        if (U.isDirectory(U.joinPath(root, "mochi_modules", "include"))) incs.push(U.joinPath(root, "mochi_modules", "include"));
      }
    } catch (e) { /* leave empty */ }
    try {
      const r = M.cToBinary(cText, { format: "exe", name, dir: row.cDir, includes: incs });
      if (r.ok && U.fileExists(r.path)) {
        const out = U.spawn(r.path);
        const s = String(out.stdout || "").replace(/\r?\n/g, "\n").trim();
        row.run = s === c.expect;
        row.got = s.slice(0, 40);
      } else { row.run = false; row.runErr = String(r.error || "no artifact").slice(0, 60); }
    } catch (e) { row.run = false; row.runErr = String(e).slice(0, 60); }
  }
  rows.push(row);
  console.log((row.run ? "OK  " : row.emit ? "EMIT" : row.strip ? "STRIP" : "NO  ") + "  " + c.n
    + (row.dropped ? "  DROPPED[" + row.dropped.join(",") + "]" : "")
    + (row.got !== undefined ? "  ->" + JSON.stringify(row.got) : "")
    + (row.stripErr ? "  strip: " + row.stripErr : "")
    + (row.emitErr ? "  emit: " + row.emitErr : "")
    + (row.runErr ? "  run: " + row.runErr.slice(0, 120).replace(/\s+/g, " ") : ""));
}

/* summary */
const tot = rows.length;
const full = rows.filter(r => r.run === true).length;
const emitOnly = rows.filter(r => r.run !== true && r.emit).length;
const stripOnly = rows.filter(r => !r.emit && r.strip).length;
const noStrip = rows.filter(r => !r.strip).length;
console.log("---");
console.log("TOTAL=" + tot + "  FULL(exe runs)=" + full + "  EMIT-only=" + emitOnly
  + "  STRIP-only=" + stripOnly + "  NO-STRIP=" + noStrip);
console.log("COVERAGE=" + (100 * full / tot).toFixed(1) + "% (full pipeline to working exe)");
