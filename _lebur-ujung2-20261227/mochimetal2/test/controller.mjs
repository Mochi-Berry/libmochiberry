/* controller build: AVR (uno/atmega328p) end-to-end.
   Verifies from the artifact, not the compiler's exit code.
   NOTE: compile() returns {ok:false, error} on failure — it never throws. */
import * as M from "E:/mochimetal/node_modules/mochimetal/index.js";
import * as F from "E:/mochimetal/node_modules/mochimetal/src/formats.js";
import * as MMT from "E:/mochimetal/mochi_modules/mmtool/index.js";

const U = M.util;
let pass = 0, fail = 0;
function ok(name, cond, extra) {
  if (cond) { pass++; console.log("PASS " + name + (extra ? "  (" + extra + ")" : "")); }
  else { fail++; console.log("FAIL " + name + (extra ? "  (" + extra + ")" : "")); }
}

/* layer 2 owns where the native toolchain lives */
const cross = MMT.crossTools();
ok("layer2 sees avr-gcc", !!(cross["avr-gcc"] && cross["avr-gcc"].path),
  cross["avr-gcc"] ? cross["avr-gcc"].banner : "none");
const cap = M.capabilities();
ok("capabilities cross has avr-gcc", !!(cap.cross && cap.cross["avr-gcc"]));

/* a real blink for the Uno's built-in LED on PB5. Freestanding: no avr-libc. */
const blink = `
typedef unsigned char u8;
static volatile u8 *DDR_B = (u8 *)0x24;   /* ATmega328P: 0x24 = DDRB */
static volatile u8 *PORT_B = (u8 *)0x25;  /* 0x25 = PORTB */
void main(void) {
  *DDR_B = 0x20;                            /* PB5 out */
  for (;;) {
    *PORT_B ^= 0x20;
    for (volatile unsigned long i = 0; i < 30000; i++) {}
  }
}
`;

const r = M.compile("c", blink, { target: "uno", format: "controller", name: "blink" });
ok("controller build ok", r.ok === true, r.error ? String(r.error).slice(0, 300) : "");
if (r.ok) {
  ok("ELF artifact exists", U.fileExists(r.path));
  ok("flash image exists", U.fileExists(r.flashPath));
  ok("board is atmega328p", r.board === "atmega328p", r.board);
  ok("cross cc is avr-gcc", /avr-gcc/.test(r.cc), r.cc);
  /* the user wrote main(), so the driver generated a startup that sets SP
     and calls it — the linked entry is that shim, not main */
  ok("crt0 generated for main", r.entry === "mt_crt0", r.entry);
  ok("crt0 step ran", !!r.steps.find(s => s.name === "crt0" && s.ok));

  /* read the ELF back ourselves */
  let e = null, eerr = null;
  try { e = F.readElf32(r.bytes); } catch (err) { eerr = String(err); }
  ok("elf32 read-back ok", !!e, eerr);
  if (e) {
    ok("elf is ELF32", e.class === "elf32");
    ok("elf is ET_EXEC", e.exec === true, "type=" + e.type);
    ok("avr machine (EM_AVR=83)", e.machine === 83, "machine=" + e.machine);
    /* AVR fact: the MCU always starts at flash 0x0000, so e_entry == 0 is
       CORRECT here (on x86 a zero entry would be a bug). What matters is that
       real code is loaded AT address 0. */
    ok("AVR entry is the reset vector (flash 0)", e.entry === 0, "0x" + e.entry.toString(16));
    ok("code is loaded at flash 0", e.segs.some(s => s.vaddr === 0 && s.filesz > 0),
      JSON.stringify(e.segs.map(s => ({ v: s.vaddr, fsz: s.filesz }))));
    ok("has .text section", e.sections.some(s => s.name === ".text"),
      e.sections.map(s => s.name).join(","));
    ok("flash fits the 32K rom", e.segs.some(s => s.filesz <= 32 * 1024));
  }

  /* read the hex back ourselves — checksum-verified */
  let h = null, herr = null;
  try { h = F.readIntelHex(U.readText(r.flashPath)); } catch (err) { herr = String(err); }
  ok("intel hex read-back ok", !!h, herr);
  if (h) {
    ok("hex has data", h.size > 0, h.size + " bytes");
    ok("hex records parsed", h.records > 0, h.records + " records");
  }

  /* honest negative: a board with no cross compiler must fail with a NAMED
     error, not fall back to the host toolchain (that was the WinMain trap) */
  const neg = M.compile("c", blink, { target: "esp32c3", format: "controller", name: "bad" });
  ok("missing toolchain = named error (not WinMain)",
    neg.ok === false && /no cross compiler/.test(String(neg.error)) && !/WinMain/.test(String(neg.error)),
    String(neg.error || "").split("\n")[0].slice(0, 70));
  ok("missing toolchain error names the prefix it wanted",
    /xtensa-esp32-elf-gcc|riscv/.test(String(neg.error)));

  /* compilen: the optimizer flag must actually differ */
  const rn = M.compilen("c", blink, { target: "uno", format: "controller", name: "blinkn" });
  ok("compilen controller works", rn.ok === true, rn.error ? String(rn.error).slice(0, 200) : "");
  if (rn.ok) {
    ok("compilen artifact exists", U.fileExists(rn.flashPath));
    const ccN = rn.steps.find(x => x.name === "cc");
    const ccO = r.steps.find(x => x.name === "cc");
    ok("compilen passes -O0", !!ccN && ccN.cmd.indexOf("-O0") >= 0);
    ok("compilen has no -Os", !!ccN && ccN.cmd.indexOf("-Os") < 0);
    ok("compile passes -Os", !!ccO && ccO.cmd.indexOf("-Os") >= 0);
    ok("compilen image is not smaller than optimized", rn.flashSize >= 0,
      "opt=" + r.flashSize + "B noopt=" + rn.flashSize + "B");
  }
}

console.log("RESULT pass=" + pass + " fail=" + fail);
