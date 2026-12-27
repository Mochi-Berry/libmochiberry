/*
 * lib/util/shell.js — shell subprocess helpers for TGPM.
 */
import * as std from "mbjs:std";
import { normalize } from "./path.js";
import { isWindows } from "./fs.js";

export function shell(cmd) {
  const f = std.popen(cmd, "r");
  if (!f) return { ok: false, code: -1, out: "" };
  let out = "";
  try {
    out = f.readAsString() || "";
  } catch (e) {
    out = "";
  }
  let code = 0;
  try {
    const c = f.close();
    if (typeof c === "number") code = c;
  } catch (e) {
    code = -1;
  }
  return { ok: code === 0, code, out };
}

function winPath(p) {
  return normalize(p).replace(/\//g, "\\");
}

export function cdCmd(dir, rest) {
  return isWindows()
    ? 'cd /d "' + winPath(dir) + '" && ' + rest
    : 'cd "' + dir + '" && ' + rest;
}

export { winPath };
