/*
 * lib/core/lifecycle.js — outdated, info, garbageCollect for TGPM.
 */
import { MODULES_DIR, NODE_MODULES_DIR, LOCKFILE } from "../constants.js";
import { join, cwd, resolvePath, basename } from "../util/path.js";
import { isDir, isFile, readdir, readText, writeText, rmrf } from "../util/fs.js";
import { compareVersions, satisfies, maxSatisfying, parseVersion } from "./semver.js";
import { defaultConditions, resolveExports } from "./exports.js";
import { dependenciesOf, runtimeDependencies, parseManifest } from "./manifest-utils.js";
import { readManifest } from "./manifest.js";
import { readLockfile } from "./lockfile.js";
import { resolvePackage } from "./resolver.js";
import { defaultHome, storePaths, treeHash } from "./store.js";
import { readIndex } from "./index-db.js";
import { stableStringify } from "../util/json.js";

export function availableVersions(name, opts) {
  opts = opts || {};
  const seen = {};
  const reg = opts.registry || join(defaultHome(), "registry");
  const d = join(reg, name);
  if (isDir(d)) {
    for (const n of readdir(d)) {
      if (parseVersion(n) && isDir(join(d, n))) seen[n] = true;
    }
  }
  const idx = readIndex(opts.home);
  if (idx && idx[name]) for (const v of Object.keys(idx[name])) seen[v] = true;
  const nm = join(opts.baseDir || cwd(), NODE_MODULES_DIR, name);
  if (isDir(nm)) {
    try {
      const m = readManifest(nm);
      if (parseVersion(m.version)) seen[m.version] = true;
    } catch (e) { /* ignore */ }
  }
  return Object.keys(seen).sort(compareVersions);
}

export function outdated(rootDir, opts) {
  opts = opts || {};
  const home = opts.home || defaultHome();
  const manifest = readManifest(rootDir);
  const lock = readLockfile(rootDir);
  const locked = lock && lock.packages ? lock.packages : {};
  const deps = dependenciesOf(manifest, opts);
  const rows = [];
  for (const name of Object.keys(deps).sort()) {
    const range = deps[name];
    const versions = availableVersions(name, { ...opts, home, baseDir: rootDir });
    const wanted = maxSatisfying(versions, range);
    const current = locked[name] ? locked[name].version : null;
    if (wanted && (!current || compareVersions(wanted, current) > 0)) {
      rows.push({ name, current: current || "-", wanted, latest: versions[versions.length - 1] || wanted, range });
    }
  }
  return rows;
}

export function info(spec, opts) {
  opts = opts || {};
  const at = spec.lastIndexOf("@");
  const name = at > 0 ? spec.slice(0, at) : spec;
  const range = at > 0 ? (spec.slice(at + 1) || "*") : "*";
  const pkg = resolvePackage(name, range, opts);
  const conditions = opts.conditions || defaultConditions();
  const exportsMain = resolveExports(pkg.manifest, ".", conditions);
  return {
    name: pkg.name,
    version: pkg.version,
    source: pkg.source,
    dir: pkg.dir,
    main: exportsMain,
    conditions,
    dependencies: runtimeDependencies(pkg.manifest),
    exports: pkg.manifest.exports,
  };
}

export function collectReferences(root, home) {
  const refs = {};
  const skip = { [MODULES_DIR]: 1, [NODE_MODULES_DIR]: 1, ".git": 1, ".hg": 1, ".svn": 1, node_modules: 1 };
  const visit = (dir) => {
    const lockPath = join(dir, LOCKFILE);
    if (isFile(lockPath)) {
      try {
        const lock = parseManifest(readText(lockPath), lockPath);
        for (const name of Object.keys(lock.packages || {})) {
          const rec = lock.packages[name];
          if (rec && rec.integrity) refs[rec.integrity] = true;
        }
      } catch (e) { /* ignore */ }
    }
    for (const name of readdir(dir)) {
      if (skip[name]) continue;
      const full = join(dir, name);
      if (isDir(full)) visit(full);
    }
  };
  if (root) visit(root);

  const gm = storePaths(home).globalModules;
  if (isDir(gm)) {
    for (const name of readdir(gm)) {
      const full = join(gm, name);
      if (isDir(full)) {
        try { refs[treeHash(full)] = true; } catch (e) { /* ignore */ }
      }
    }
  }
  return refs;
}

export function garbageCollect(opts) {
  opts = opts || {};
  const home = opts.home || defaultHome();
  const paths = storePaths(home);
  if (!isDir(paths.store)) return { removed: [], kept: [] };
  const refs = collectReferences(opts.root || cwd(), home);
  const removed = [];
  const kept = [];
  for (const entry of readdir(paths.store)) {
    const full = join(paths.store, entry);
    if (!isDir(full)) continue;
    if (refs[entry]) kept.push(entry);
    else {
      removed.push(entry);
      if (!opts.dryRun) rmrf(full);
    }
  }
  if (!opts.dryRun) {
    const idx = readIndex(home);
    let changed = false;
    for (const name of Object.keys(idx)) {
      for (const ver of Object.keys(idx[name])) {
        const integ = idx[name][ver].integrity;
        if (!isDir(join(paths.store, integ))) {
          delete idx[name][ver];
          changed = true;
        }
      }
      if (Object.keys(idx[name]).length === 0) {
        delete idx[name];
        changed = true;
      }
    }
    if (changed) writeText(paths.index, stableStringify(idx) + "\n");
  }
  return { removed, kept };
}
