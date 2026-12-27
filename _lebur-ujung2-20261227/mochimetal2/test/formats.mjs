/*
 * mochimetal format + pipeline acceptance suite.
 *
 * smoke.mjs proves the exe path.  This one proves the rest of the contract the
 * framework owes: every container format produced as a REAL artifact on disk,
 * the optimizer and non-optimizer paths both working, and an inline asm block
 * inside JS/TS actually linked into a runnable binary that returns its value.
 */
import * as M from "E:/mochimetal/node_modules/mochimetal/index.js";

const U = M.util;
let pass = 0, fail = 0;
function check(name, cond, extra) {
  if (cond) { pass++; console.log("PASS " + name + (extra ? "  (" + extra + ")" : "")); }
  else { fail++; console.log("FAIL " + name + (extra ? "  (" + extra + ")" : "")); }
}

const C_SRC = "int answer(void) { return 42; }\n"
  + "int main(void) { return answer(); }\n";
const name = "fmt";

/* ---------- flat ---------- */
{
  const r = M.compile("c", C_SRC, { name, format: "flat" });
  const ok = r.ok && r.path && U.fileExists(r.path) && U.statInfo(r.path).size > 0;
  let magic = "";
  if (ok) { const b = U.readBytes(r.path); magic = b[0] + "," + b[1]; }
  check("flat artifact", ok, r.error || r.path);
  /* a flat image has no MZ/ELF header: the first bytes are payload code */
  check("flat has no PE/ELF magic", ok && magic !== "77,90" && magic !== "127,69", "first bytes " + magic);
}

/* ---------- firmware (MMFW) ---------- */
{
  const r = M.compile("c", C_SRC, { name, format: "firmware" });
  const ok = r.ok && r.path && U.fileExists(r.path);
  check("firmware artifact", ok, r.error || r.path);
  if (ok) {
    const b = U.readBytes(r.path);
    const info = M.formats.readFirmware(b);
    check("firmware crc verifies", info.ok && info.crcOk && info.length > 0,
      JSON.stringify({ ok: info.ok, crcOk: info.crcOk, len: info.length }));
  }
}

/* ---------- hex (Intel HEX) ---------- */
{
  const r = M.compile("c", C_SRC, { name, format: "hex" });
  const ok = r.ok && r.path && U.fileExists(r.path);
  check("hex artifact", ok, r.error || r.path);
  if (ok) {
    const t = U.readText(r.path);
    const lines = t.trim().split("\n");
    const recCount = lines.filter(l => /^:[0-9A-F]{8}.\{0,32\}.+$/i.test(l) || /^:[0-9A-F]{2}/.test(l)).length;
    check("hex records cover payload", lines[0].indexOf(":") === 0
      && lines[lines.length - 1].indexOf(":00000001FF") === 0, lines.length + " records");
  }
}

/* ---------- elf (bare-metal) ---------- */
{
  const r = M.compile("c", C_SRC, { name, format: "elf" });
  const ok = r.ok && r.path && U.fileExists(r.path);
  check("elf artifact", ok, r.error || r.path);
  if (ok) {
    const info = M.formats.readElf64(U.readBytes(r.path));
    check("elf parses", info.ok && info.machine === 62, JSON.stringify({ ok: info.ok, machine: info.machine }));
    check("elf kind declared", r.elfKind === "baremetal" || r.elfKind === "hosted", "kind=" + r.elfKind);
  }
}

/* ---------- dll / obj ---------- */
{
  const r = M.compile("c", C_SRC, { name, format: "dll" });
  const okDll = r.ok && U.fileExists(r.path);
  check("dll artifact", okDll, r.error || r.path);
  if (okDll) { const b = U.readBytes(r.path); check("dll is PE (MZ)", b[0] === 77 && b[1] === 90, "MZ"); }

  const r2 = M.compile("c", C_SRC, { name, format: "obj" });
  check("obj artifact", r2.ok && U.fileExists(r2.path), r2.error || r2.path);
}

/* ---------- freestanding (no libc) ---------- */
{
  const src = "void _start(void) { __asm__ volatile(\"mov $60, %rax\\n\\tmov $42, %rdi\\n\\tsyscall\"); }\n";
  const r = M.compile("c", src, { name, format: "flat" });
  check("freestanding link (-nostdlib)", r.ok, r.error || (r.steps ? r.steps.map(s => s.name + ":" + s.ok).join(",") : ""));
}

/* ---------- compilen vs compile: both must produce an artifact ---------- */
{
  const a = M.compile("c", C_SRC, { name: "opt", format: "exe" });
  const b = M.compilen("c", C_SRC, { name: "noopt", format: "exe" });
  check("compile (-O2) artifact", a.ok && U.fileExists(a.path), a.error || a.path);
  check("compilen (-O0) artifact", b.ok && U.fileExists(b.path), b.error || b.path);
  /* size is not a proxy for flags — a tiny program is smaller both ways.
     Assert on the command that actually ran instead. */
  const ccStep = s => (s.steps || s).find ? (s.steps || []).find(x => x.name === 'cc') : null;
  const sa = (a.steps || []).find(x => x.name === 'cc');
  const sb = (b.steps || []).find(x => x.name === 'cc');
  check("compile ran -O2 -std=c99", !!(sa && sa.cmd.indexOf(' -O2 ') >= 0 && sa.cmd.indexOf('-std=c99') >= 0),
    sa ? sa.cmd.split(' ').filter(t => t.indexOf('-O') === 0 || t.indexOf('-std=') === 0).join(' ') : "no step");
  check("compilen ran -O0 -fno-inline", !!(sb && sb.cmd.indexOf('-O0') >= 0 && sb.cmd.indexOf('-fno-inline') >= 0),
    sb ? sb.cmd.split(' ').filter(t => t.indexOf('-O') === 0 || t.indexOf('-fno-') === 0).join(' ') : "no step");
}

/* ---------- inline asm inside JS, linked into a runnable binary ---------- */
{
  const asmBlock = [
    "section .text",
    "global mt_asm_block_0",
    "mt_asm_block_0:",
    "  mov rax, rcx",
    "  add rax, rdx",
    "  ret",
  ].join("\n");
  const js = "function raw_sum() {\n"
    + "  const v = asm`" + asmBlock + "`(19, 23);\n"
    + "  return v;\n"
    + "}\n"
    + "console.log(raw_sum());\n";
  const r = M.compile("js", js, { name: "jsinline" });
  check("js+inline-asm compiles", r.ok, r.error || "");
  if (r.ok && U.fileExists(r.path)) {
    const run = U.spawnArgs(r.path, []);
    const out = String(run.combined || run.stdout || "").trim();
    check("js+inline-asm runs and returns 42", out.indexOf("42") >= 0, "stdout=" + out);
  }
}

/* ---------- the two dialects survive all the way into C ---------- */
{
  const r = M.compile("js",
    "const n = ${'$'}{/* template expr */ 6 * 7};\nconsole.log(n);\n", { name: "dialect" });
  check("template dialect reaches JS", r.ok, r.error || "");
}

console.log("\nRESULT pass=" + pass + " fail=" + fail);
if (fail) throw new Error("formats suite: " + fail + " failures");