/*
 * lib/util/path.js — path helpers for TGPM (mbjs ESM).
 */
import * as os from "mbjs:os";

function isWindows() {
  return os.platform === "win32";
}

export function toSlash(p) {
  return String(p).replace(/\\/g, "/");
}

export function isAbsolutePath(p) {
  p = toSlash(p);
  return p.startsWith("/") || /^[A-Za-z]:\//.test(p) || /^[A-Za-z]:$/.test(p);
}

export function cwd() {
  const r = os.getcwd();
  return Array.isArray(r) ? r[0] : r;
}

export function normalize(p) {
  p = toSlash(p);
  let drive = "";
  const dm = /^([A-Za-z]:)/.exec(p);
  if (dm) {
    drive = dm[1];
    p = p.slice(2);
  }
  const abs = p.startsWith("/");
  const out = [];
  for (const seg of p.split("/")) {
    if (seg === "" || seg === ".") continue;
    if (seg === "..") {
      if (out.length && out[out.length - 1] !== "..") out.pop();
      else if (!abs) out.push("..");
    } else {
      out.push(seg);
    }
  }
  return drive + (abs ? "/" : "") + out.join("/");
}

export function join(...parts) {
  return normalize(parts.map(toSlash).join("/"));
}

export function dirname(p) {
  p = toSlash(p);
  const i = p.lastIndexOf("/");
  if (i === -1) return ".";
  return p.slice(0, i) || "/";
}

export function basename(p) {
  p = toSlash(p);
  const i = p.lastIndexOf("/");
  return i === -1 ? p : p.slice(i + 1);
}

export function resolvePath(p, base) {
  if (isAbsolutePath(p)) return normalize(p);
  if (!base) return normalize(p);
  return normalize(join(base, p));
}

export function relativePath(from, to) {
  from = normalize(from);
  to = normalize(to);
  const fp = from.split("/").filter(Boolean);
  const tp = to.split("/").filter(Boolean);
  let common = 0;
  while (common < fp.length && common < tp.length && fp[common] === tp[common]) common++;
  const ups = fp.length - common;
  const rest = tp.slice(common);
  if (ups === 0 && rest.length === 0) return ".";
  return "../".repeat(ups) + rest.join("/");
}
