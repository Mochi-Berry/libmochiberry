/*
 * lib/core/lockfile.js — package-lock.json, npm v3, with a tgpm extension.
 *
 * The lockfile keeps the npm v3 shape so npm tooling can still read it, and
 * adds a `tgpm` block so TGPM remembers how the tree was produced:
 *
 *   {
 *     "name": "my-app", "version": "1.0.0",
 *     "lockfileVersion": 3, "requires": true,
 *     "packages": {
 *       "":                        { name, version, dependencies, tgpm },
 *       "node_modules/left-pad":   { version, resolved, integrity, dev },
 *       "mochi_modules/mochinet":  { version, resolved, integrity, tgpm: { kind } }
 *     },
 *     "tgpm": { "format": 2, "mode": "linked" }
 *   }
 *
 * The key rule: when npm (or anything else) rewrites the file, the `packages`
 * keys are preserved and the tgpm extension is re-attached. `mochi_modules/*`
 * keys are TGPM-only and survive a rewrite untouched.
 */

import { LOCKFILE, NODE_MODULES_DIR, MODULES_DIR, STORE_FORMAT } from "../constants.js";
import { fsApi } from "./fs-api.js";

/* Turn one tree record into an npm-v3 packages entry. */
function entryFor(name, rec, opts, dirPrefix) {
  const key = dirPrefix ? dirPrefix + "/" + name : name;
  const e = {
    version: rec.version,
    resolved: rec.resolved || rec.source || "",
  };
  if (rec.integrity) e.integrity = rec.integrity;
  if (rec.dev) e.dev = true;
  if (rec.optional) e.optional = true;
  if (opts && opts.link) e.link = opts.link;
  return [key, e];
}

/* dirPrefix defaults to the directory the package was materialised into. */
export function buildLock(rootManifest, tree, links) {
  links = links || {};
  const packages = {};
  const deps = {};
  for (const k of Object.keys(rootManifest.dependencies || {})) deps[k] =
    rootManifest.dependencies[k];
  for (const k of Object.keys(rootManifest.optionalDependencies || {})) deps[k] =
    rootManifest.optionalDependencies[k];
  packages[""] = {
    name: rootManifest.name,
    version: rootManifest.version || "0.0.0",
    dependencies: deps,
  };
  for (const name of Object.keys(tree.packages || {}).sort()) {
    const rec = tree.packages[name];
    const dir = links[name] === "mochi_modules" || rec.native ?
      MODULES_DIR : NODE_MODULES_DIR;
    const [key, e] = entryFor(name, rec, links[name] ? { link: links[name] } : null, dir);
    if (rec.native) e.tgpm = { kind: "native-module" };
    packages[key] = e;
  }
  return {
    name: rootManifest.name,
    version: rootManifest.version || "0.0.0",
    lockfileVersion: 3,
    requires: true,
    packages,
    tgpm: { format: STORE_FORMAT },
  };
}

/* Re-attach the tgpm extension and the mochi_modules entries after a
 * foreign (npm) rewrite of the file. */
export function preserveTgpm(oldLock, newLock) {
  if (!oldLock || !oldLock.tgpm) return newLock;
  newLock.tgpm = { ...oldLock.tgpm, ...(newLock.tgpm || {}) };
  const nativeKeys = Object.keys(oldLock.packages || {})
    .filter((k) => k.startsWith(MODULES_DIR + "/"));
  for (const k of nativeKeys) {
    newLock.packages[k] = newLock.packages[k] || oldLock.packages[k];
  }
  return newLock;
}

export function readLockfile(dir, fs) {
  fs = fs || fsApi;
  const p = fs.join(dir, LOCKFILE);
  if (!fs.isFile(p)) return null;
  return fs.parseJson(fs.readText(p), p);
}

export function writeLockfile(dir, lock, fs) {
  fs = fs || fsApi;
  fs.writeText(fs.join(dir, LOCKFILE), fs.stableStringify(lock) + "\n");
}

export default { buildLock, preserveTgpm, readLockfile, writeLockfile };
