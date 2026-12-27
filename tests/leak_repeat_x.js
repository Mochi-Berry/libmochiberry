/* Repeated "x" string stress: every round builds a 200K-char string with
 * += "x", runs 20K repeat() allocations, then drops them. After GC the
 * engine heap must stay bounded (no leaked strings/ropes/atoms). Run with
 * mbjs or mbvm (non-isolated): both provide mbjs:os and mbjs:std. */
import * as os from "mbjs:os";
import * as std from "mbjs:std";

function heap() {
  std.gc();
  return os.memoryInfo().heapSize;
}

const base = heap();
for (let round = 0; round < 4; round++) {
  let s = "";
  for (let i = 0; i < 200000; i++) s += "x";
  if (s.length !== 200000) throw new Error("bad concat length");
  for (let i = 0; i < 20000; i++) {
    const t = "x".repeat(500);
    if (t.length !== 500) throw new Error("bad repeat length");
  }
  s = null;
  const used = heap();
  if (used - base > 2 * 1024 * 1024)
    throw new Error("memory leak: heap grew " + (used - base) +
                    " bytes in round " + round);
}
print("leak_repeat_x: OK heap=" + heap());
