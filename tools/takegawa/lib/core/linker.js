/*
 * lib/core/linker.js — directory linking and bin shim utilities for TGPM.
 */
import * as os from "mbjs:os";
import * as std from "mbjs:std";
import { join, dirname, basename, resolvePath } from "../util/path.js";
import { exists, isFile, isDir, mkdirp, readdir, rmrf, copyTree, readBytes, writeText } from "../util/fs.js";
import { shell, winPath } from "../util/shell.js";
import { storePackage, storePaths } from "./store.js";

/**
 * Remove a directory link (junction/symlink) without touching its target.
 * os.remove() removes only the link on Windows and POSIX; for a real
 * directory it fails (not empty) and we fall back to rmrf.
 */
function removeLink(link) {
  if (!exists(link)) return;
  try {
    const r = os.remove(link);
    if ((typeof r === "number" ? r : 0) === 0 && !exists(link)) return;
  } catch (e) { /* not a link -> real dir */ }
  rmrf(link);
}


export function linkDir(target, link) {
  if (exists(link)) removeLink(link);
  mkdirp(dirname(link));
  if (typeof os.symlink === "function") {
    try {
      const r = os.symlink(target, link);
      if ((typeof r === "number" ? r : 0) === 0 && exists(link)) return "symlink";
    } catch (e) {
      /* fall through */
    }
  }
  const isWin = os.platform === "win32";
  if (isWin) {
    const cs = std.getenv("ComSpec") || "cmd.exe";
    shell(cs + " /c mklink /J " + winPath(link) + " " + winPath(target));
    if (exists(link)) return "junction";
  }
  copyTree(target, link, (src) => basename(src) !== ".tgpm-store.json");
  return "copy";
}

export function normalizeBin(bin, defaultName) {
  const out = [];
  if (!bin) return out;
  if (typeof bin === "string") {
    out.push([basename(defaultName), bin]);
  } else if (typeof bin === "object") {
    for (const key of Object.keys(bin)) out.push([key, bin[key]]);
  }
  return out;
}

/** Locate a MochiBerry runtime to embed in bin shims. */
export function findRuntime() {
  if (typeof os.exePath === "function") {
    const exe = os.exePath();
    if (/^mbjs(\.exe)?$/i.test(basename(exe))) return exe;
    const dir = dirname(exe);
    const isWin = os.platform === "win32";
    const names = isWin ? ["mbjs.exe", "mbjs.cmd", "mbjs.bat"] : ["mbjs"];
    for (const n of names) {
      const p = join(dir, n);
      if (isFile(p)) return p;
    }
  }
  const env = std.getenv("MBJS") || std.getenv("MBJS_BIN");
  if (env) return env;
  return "mbjs";
}

export function writeBinShims(entries, binDir) {
  const created = [];
  const work = [];
  for (const e of entries) {
    for (const pair of normalizeBin(e.manifest && e.manifest.bin, e.name)) {
      work.push({ e, cmd: pair[0], rel: pair[1] });
    }
  }
  if (!work.length) return created;
  const runtime = findRuntime();
  const isWin = os.platform === "win32";
  for (const w of work) {
    /* npm semantics: a package's shims live in the .bin directory that sits
       beside the package itself (node_modules/.bin or mochi_modules/.bin). */
    const outDir = binDir || join(dirname(w.e.dest), ".bin");
    mkdirp(outDir);
    const script = resolvePath(w.rel, w.e.dest);
    const target = join(outDir, isWin ? w.cmd + ".cmd" : w.cmd);
    const body = isWin
      ? "@echo off\r\n\"" + winPath(runtime) + "\" \"" + winPath(script) + "\" %*\r\n"
      : "#!/bin/sh\nexec \"" + runtime + "\" \"" + script + "\" \"$@\"\n";
    writeText(target, body);
    if (!isWin) shell("chmod +x \"" + target + "\"");
    created.push(w.cmd);
  }
  return created;
}

export function materialize(pkg, home, dest, mode) {
  const stored = storePackage(pkg.dir, home);
  mkdirp(dirname(dest));
  let how;
  if (mode === "copy") {
    if (exists(dest)) removeLink(dest);
    copyTree(stored.storeDir, dest, (src) => basename(src) !== ".tgpm-store.json");
    how = "copy";
  } else {
    how = linkDir(stored.storeDir, dest);
  }
  return { ...stored, how };
}
