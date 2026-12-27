/*
 * lib/core/installer.js — install, installGlobal, verify for TGPM.
 */
import { MODULES_DIR, NODE_MODULES_DIR, LOCKFILE } from "../constants.js";
import { join, dirname } from "../util/path.js";
import { isDir, mkdirp, rmrf, exists } from "../util/fs.js";
import { readManifest } from "./manifest.js";
import { readLockfile, writeLockfile, buildLock } from "./lockfile.js";
import { resolveTree } from "./resolver.js";
import { defaultHome, storePaths, treeHash } from "./store.js";
import { updateIndex } from "./index-db.js";
import { materialize, writeBinShims } from "./linker.js";

export function install(rootDir, opts) {
  opts = opts || {};
  const home = opts.home || defaultHome();
  const mode = opts.mode || "linked";
  const rootManifest = opts.manifest || readManifest(rootDir);
  const existingLock = opts.update ? null : readLockfile(rootDir);
  const lockMap = existingLock && existingLock.packages ? existingLock.packages : null;

  const tree = resolveTree(rootManifest, { ...opts, baseDir: rootDir, home, lock: lockMap });
  const modulesDir = join(rootDir, mode === "copy" ? NODE_MODULES_DIR : MODULES_DIR);

  /* npm v3 shape: packages keyed by the directory the package landed in.
     Native packages live in mochi_modules/, JS packages in node_modules/. */
  const treeForLock = { packages: {} };
  const links = {};
  for (const name of Object.keys(tree.packages).sort()) {
    const pkg = tree.packages[name];
    const native = !!(pkg.manifest && pkg.manifest.mochi &&
                      pkg.manifest.mochi.kind === "native-module");
    const rec = { version: pkg.version, resolved: pkg.source || pkg.spec || "" };
    if (native) rec.native = true;
    treeForLock.packages[name] = rec;
    links[name] = native ? "mochi_modules" : "node_modules";
  }
  const lock = buildLock(rootManifest, treeForLock, links);
  const lockKey = (nm) => (links[nm] === "mochi_modules" ? MODULES_DIR : NODE_MODULES_DIR) +
    "/" + nm;

  if (opts.frozen) {
    if (!existingLock) throw new Error("--frozen-lockfile requires an existing " + LOCKFILE);
    const cur = existingLock.packages || {};
    const newKeys = Object.keys(lock.packages).sort();
    let same = Object.keys(cur).length === newKeys.length;
    if (same) {
      for (const k of newKeys) {
        if (!cur[k] || cur[k].version !== lock.packages[k].version) {
          same = false;
          break;
        }
      }
    }
    if (!same) throw new Error("--frozen-lockfile: " + LOCKFILE + " is out of date; run `takegawa install`");
  }

  const installed = [];
  const binEntries = [];
  for (const name of Object.keys(tree.packages).sort()) {
    const pkg = tree.packages[name];
    const dest = join(rootDir, links[name] === "mochi_modules" ? MODULES_DIR : NODE_MODULES_DIR, name);
    const info = materialize(pkg, home, dest, mode);
    lock.packages[lockKey(name)].integrity = info.integrity;
    installed.push({ name, version: pkg.version, how: info.how, store: info.storeDir });
    binEntries.push({ name, manifest: pkg.manifest, dest });
  }
  /* Per-package .bin directories (node_modules/.bin, mochi_modules/.bin). */
  const bins = writeBinShims(binEntries);

  if (!opts.frozen) writeLockfile(rootDir, lock);
  return { installed, lock, tree, modulesDir, bins };
}

export function installGlobal(pkgSpec, opts) {
  opts = opts || {};
  const home = opts.home || defaultHome();
  const modules = storePaths(home).globalModules;
  const tree = resolveTree(pkgSpec.manifest, { ...opts, baseDir: pkgSpec.dir, home, production: true });
  const all = {};
  for (const name of Object.keys(tree.packages)) all[name] = tree.packages[name];
  all[pkgSpec.name] = pkgSpec;
  const installed = [];
  const binEntries = [];
  for (const name of Object.keys(all).sort()) {
    const p = all[name];
    const dest = join(modules, name);
    const info = materialize(p, home, dest, opts.mode || "linked");
    installed.push({ name, version: p.version, how: info.how, store: info.storeDir, dest });
    binEntries.push({ name, manifest: p.manifest, dest });
  }
  const bins = writeBinShims(binEntries, storePaths(home).bin);
  return { installed, bins };
}

export function verify(rootDir, opts) {
  opts = opts || {};
  const home = opts.home || defaultHome();
  const lock = readLockfile(rootDir);
  if (!lock) return { ok: false, errors: ["no " + LOCKFILE] };
  const errors = [];
  for (const name of Object.keys(lock.packages || {})) {
    if (!name) continue; // root entry has no integrity
    const rec = lock.packages[name];
    if (!rec || !rec.integrity) continue;
    const storeDir = join(storePaths(home).store, rec.integrity);
    if (!isDir(storeDir)) {
      errors.push("missing store entry for " + name + "@" + rec.version);
      continue;
    }
    const actual = treeHash(storeDir);
    if (actual !== rec.integrity) errors.push("integrity mismatch for " + name + "@" + rec.version);
  }
  return { ok: errors.length === 0, errors };
}
