/* test/jsx.mjs — focused JSX/TSX suite for the mochimetal pipeline.
 *
 * Covers the lowering stripTypes performs (<Tag a={b}>…</Tag> ->
 * React.createElement) end-to-end: strip -> emit C -> gcc -> run, with the
 * stdout asserted where the runtime can observe it.  A fresh output dir per
 * case is mandatory (shared dirs cross-contaminate emitted C). */
import * as M from "E:/mochimetal/node_modules/mochimetal/index.js";
import { stripTypes } from "E:/mochimetal/node_modules/mochimetal/src/ts.js";

const U = M.util;
const D = "C:/Users/Administrator/AppData/Local/hermes/cache/scratch/jsxtest";
U.mkdir(D);

const CASES = [
  { n: "simple tag", src: `const el = <div>hi</div>;\nconsole.log(el.type);`, expect: "div" },
  { n: "string+expr+bool attrs", src: `const el = <div id={"a"} data-n={7} ok />;\nconsole.log(el.props.id + "/" + el.props["data-n"] + "/" + el.props.ok);`, expect: "a/7/true" },
  { n: "string attr", src: `const el = <div id="a">hi</div>;\nconsole.log(el.props.id);`, expect: "a" },
  { n: "expression child", src: `const x = 41;\nconst el = <div>{x + 1}</div>;\nconsole.log(el.children[0]);`, expect: "42" },
  { n: "nested elements", src: `const el = <div>a<b>bold</b>c</div>;\nconsole.log(el.children.length + ":" + el.children[1].type);`, expect: "3:b" },
  { n: "fragment", src: `const el = <><i>q</i></>;\nconsole.log(el.type + ":" + el.children[0].type);`, expect: "React.Fragment:i" },
  { n: "self-closing", src: `const el = <br />;\nconsole.log(el.type);`, expect: "br" },
  { n: "member expression tag", src: `const C = { M: "CM" };
const el = <C.M />;
console.log(el.type);`, expect: "CM" },
  { n: "spread attribute", src: `const rest = { a: 9 };\nconst el = <div {...rest} />;\nconsole.log(el.props.a);`, expect: "9" },
  { n: "spread mixed with distinct attrs", src: `const rest = { a: 1 };
const el = <div id="keep" {...rest} b="last" />;
console.log(el.props.id + "/" + el.props.a + "/" + el.props.b);`, expect: "keep/1/last" },
  { n: "comment-only child is not a child", src: `const el = <div>{/* only comment */}x</div>;\nconsole.log(el.children.length + ":" + el.children[0]);`, expect: "1:x" },
  { n: "comment attr is dropped", src: `const el = <div a={/* init */ 42} />;\nconsole.log(el.props.a);`, expect: "42" },
  { n: "adjacent expr+text child", src: `const el = <div>{1 + 1}px</div>;\nconsole.log(el.children[0] + ":" + el.children[1]);`, expect: "2:px" },
];

let pass = 0, fail = 0;
for (const c of CASES) {
  const row = { name: c.n, ok: false };
  try { stripTypes(c.src); } catch (e) { fail++; console.log("FAIL " + c.n + "  strip: " + String(e.message).slice(0, 80)); continue; }
  const cd = D + "/" + c.n.replace(/[^a-z0-9]+/gi, "_");
  U.mkdir(cd);
  try {
    const t = M.transpileToC(c.src, { from: "ts", dir: cd });
    if (t.c.indexOf("createElement") < 0) { fail++; console.log("FAIL " + c.n + "  emitted C has no createElement call"); continue; }
    const incs = [];
    const cmochi = M.findCmochiCode({});
    if (cmochi) {
      const root = U.dirname(cmochi);
      if (U.isDirectory(U.joinPath(root, "runtime"))) incs.push(U.joinPath(root, "runtime"));
      if (U.isDirectory(U.joinPath(root, "mochi_modules", "include"))) incs.push(U.joinPath(root, "mochi_modules", "include"));
    }
    const r = M.cToBinary(t.c, { format: "exe", name: "jsxtest", dir: cd, includes: incs });
    if (!r.ok || !U.fileExists(r.path)) { fail++; console.log("FAIL " + c.n + "  build: " + String(r.error || "no artifact").slice(0, 90)); continue; }
    const out = U.spawn(r.path);
    const got = String(out.stdout || "").replace(/\r?\n/g, "\n").trim();
    if (got === c.expect) { pass++; console.log("PASS " + c.n); }
    else { fail++; console.log("FAIL " + c.n + "  got " + JSON.stringify(got) + " want " + JSON.stringify(c.expect)); }
  } catch (e) { fail++; console.log("FAIL " + c.n + "  " + String(e.message).split("\n")[0].slice(0, 90)); }
}
console.log("JSX: " + pass + "/" + CASES.length + " passed");
