/* mochimetal smoke test — run under mbjs or node */
import * as M from "E:/mochimetal/node_modules/mochimetal/index.js";

let pass = 0, fail = 0;
function check(name, cond, extra) {
  if (cond) { pass++; console.log("PASS " + name + (extra ? "  (" + extra + ")" : "")); }
  else { fail++; console.log("FAIL " + name + (extra ? "  (" + extra + ")" : "")); }
}

/* 1. C -> exe */
{
  const r = M.compile("c", "#include <stdio.h>\nint main(void){ printf(\"hello from c\\n\"); return 7; }", { name: "c_exe" });
  check("c->exe ok", r.ok, r.error || "");
  check("c->exe artifact", r.path && M.util.fileExists(r.path), r.path);
}

/* 2. JS -> C99 -> exe (through cmochicode) */
{
  const r = M.compile("js", "const x = 40; const y = 2; console.log('js sum', x + y);", { name: "js_exe" });
  check("js->exe ok", r.ok, r.error || "");
  check("js->exe artifact", r.path && M.util.fileExists(r.path), r.path);
}

/* 3. TS -> C99 -> exe */
{
  const r = M.compile("ts", "function add(a: number, b: number): number { return a + b; }\nconsole.log('ts add', add(21, 21));", { name: "ts_exe" });
  check("ts->exe ok", r.ok, r.error || "");
  check("ts->exe artifact", r.path && M.util.fileExists(r.path), r.path);
}

/* 4. raw asm -> exe (shim main calls the asm symbol) */
{
  const r = M.asm(`
section .text
global mt_add
mt_add:
  mov rax, rcx
  add rax, rdx
  ret
`, { symbol: "mt_add", name: "asm_exe" });
  check("asm->exe ok", r.ok, r.error || "");
  check("asm->exe artifact", r.path && M.util.fileExists(r.path), r.path);
}

/* 5. asm template: ${} and % interpolation */
{
  const r = M.asm(`
section .text
global mt_tpl
mt_tpl:
  mov rax, ${'$'}{2 + 3}
  add rax, %1
  ret
`, { symbol: "mt_tpl", args: [4], name: "asm_tpl" });
  check("asm-template ok", r.ok, r.error || "");
}

/* 6. formats round-trip */
{
  const payload = new Uint8Array([1, 2, 3, 4, 5, 6, 7, 8]);
  const elf = M.formats.elf64(payload, { entry: 0x400000 });
  const re = M.formats.readElf64(elf);
  check("elf64 round-trip", re.ok && re.entry === 0x400000 && re.machine === 62, JSON.stringify({ ok: re.ok, entry: re.entry, machine: re.machine }));

  const pe = M.formats.pe32(payload, {});
  const rp = M.formats.readPe32(pe);
  check("pe32 round-trip", rp.ok && rp.machine === 0x8664, JSON.stringify({ ok: rp.ok, machine: rp.machine }));

  const fw = M.formats.firmware(payload, { entry: 0x08000000 });
  const rf = M.formats.readFirmware(fw);
  check("firmware round-trip crc", rf.ok && rf.crcOk && rf.entry === 0x08000000 && rf.length === 8, JSON.stringify({ ok: rf.ok, crcOk: rf.crcOk, entry: rf.entry }));

  const ih = M.formats.intelHex(payload, { base: 0x1000 });
  check("intelhex nonempty", ih.startsWith(":") && ih.includes(":00000001FF"), ih.split("\n")[0]);
}

/* 7. globalThis.mbjs installed */
{
  check("mbjs global installed", typeof globalThis.mbjs !== "undefined" && typeof globalThis.mbjs.compile === "function");
}

console.log("\nRESULT pass=" + pass + " fail=" + fail);
if (fail) throw new Error("smoke: " + fail + " failures");
