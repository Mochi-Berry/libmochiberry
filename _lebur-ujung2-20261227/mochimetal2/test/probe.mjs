import * as M from "E:/mochimetal/node_modules/mochimetal/index.js";
const jsx = "const el = <div>hi</div>;\nconsole.log(42);";
const t = M.transpileToC(jsx, { from: "js", dir: "C:/Users/Administrator/AppData/Local/hermes/cache/scratch/gap" });
const i = t.c.indexOf("int main");
console.log(t.c.slice(Math.max(0, i - 200), i + 700));
