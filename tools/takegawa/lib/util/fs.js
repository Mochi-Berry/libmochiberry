/*
 * lib/util/fs.js — filesystem helpers for TGPM.
 */
import * as std from "mbjs:std";
import * as os from "mbjs:os";
import { normalize, dirname, toSlash, basename, join } from "./path.js";

export function isWindows() {
  return os.platform === "win32";
}

export function exists(p) {
  const r = os.stat(p);
  return !!(Array.isArray(r) ? r[0] : r);
}

function stat(p) {
  const r = os.stat(p);
  return Array.isArray(r) ? r[0] : r;
}

export function isDir(p) {
  const st = stat(p);
  return !!st && (st.mode & os.S_IFMT) === os.S_IFDIR;
}

export function isFile(p) {
  const st = stat(p);
  return !!st && (st.mode & os.S_IFMT) === os.S_IFREG;
}

export function readText(p) {
  const s = std.loadFile(p);
  return s === null ? null : s;
}

export function writeText(p, s) {
  mkdirp(dirname(p));
  std.writeFile(p, s);
}

export function readBytes(p) {
  return std.loadFile(p, { binary: true }) || null;
}

export function writeBytes(p, b) {
  mkdirp(dirname(p));
  std.writeFile(p, b);
}

export function mkdirp(p) {
  p = normalize(p);
  if (p === "." || p === "" || isDir(p)) return;
  const segs = toSlash(p).split("/");
  let cur = "";
  for (let i = 0; i < segs.length; i++) {
    cur = i === 0 ? segs[i] : cur + "/" + segs[i];
    if (cur === "" || /^[A-Za-z]:$/.test(cur)) continue;
    if (isDir(cur)) continue;
    os.mkdir(cur, 511);
  }
}

export function readdir(p) {
  const r = os.readdir(p);
  const names = Array.isArray(r) && Array.isArray(r[0]) ? r[0] : r;
  return (names || []).filter((n) => n !== "." && n !== "..");
}

export function rmrf(p) {
  if (!exists(p)) return;
  if (isDir(p)) {
    for (const n of readdir(p)) rmrf(join(p, n));
    os.remove(p);
  } else {
    os.remove(p);
  }
}

export function copyTree(src, dst, filter) {
  if (filter && !filter(src, dst)) return;
  if (isDir(src)) {
    mkdirp(dst);
    for (const n of readdir(src).sort()) copyTree(join(src, n), join(dst, n), filter);
  } else if (isFile(src)) {
    writeBytes(dst, readBytes(src));
  }
}
