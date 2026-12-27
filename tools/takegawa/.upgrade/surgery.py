#!/usr/bin/env python3
"""Move takegawa.js into lib/kernel.js and wire it to the v0.2.0 modules.

Each replacement is verified: if an anchor is not found the script stops so a
half-upgraded kernel is never left behind.
"""
import os, sys

ROOT = r"E:/takegawa"
SRC = os.path.join(ROOT, "takegawa.js")
DST = os.path.join(ROOT, "lib", "kernel.js")

src = open(SRC, encoding="utf-8", newline="").read()
orig = src

RULES = []

def rule(old, new, count=1):
    RULES.append((old, new, count))

# ---- 1. constants -> imports + delegating wrappers ----------------------
rule(
'''export const VERSION = "0.1.0";
export const MANIFEST_NAMES = ["takegawa.json", "package.json"];
export const LOCKFILE = "takegawa.lock";
export const MODULES_DIR = "takegawa_modules";
export const NODE_MODULES_DIR = "node_modules";
export const STORE_FORMAT = 1;''',
'''/*
 * v0.2.0: the names and the manifests live in the modules under lib/.
 * lib/constants.js keeps npm parity (package.json / package-lock.json v3 /
 * mochi_modules / node_modules) and lib/core/* implements the two manifests.
 */
import { VERSION, MANIFEST, LOCKFILE, MODULES_DIR, NODE_MODULES_DIR,
         STORE_FORMAT, MOCHI_MANIFEST, PROG,
         LEGACY_MANIFEST, LEGACY_LOCKFILE, LEGACY_MODULES_DIR } from "./constants.js";
import { readManifest as readManifestApi, validateManifest as validateManifestApi,
         findManifest as findManifestApi, readMochiManifest,
         writeMochiManifest } from "./core/manifest.js";
import { readLockfile as readLockfileApi, writeLockfile as writeLockfileApi,
         buildLock } from "./core/lockfile.js";

/* the fs surface lib/core/* needs, backed by std/os */
const fsApi = { join, isFile, isDir, readText, writeText, stableStringify, parseJson: parseJsonApi };

function parseJsonApi(text, file) {
  try {
    const o = JSON.parse(text);
    if (!o || typeof o !== "object" || Array.isArray(o)) throw new Error("must be an object");
    return o;
  } catch (e) {
    fail("invalid JSON in " + (file || "manifest") + ": " + e.message);
  }
}

export function readManifest(dir) { return readManifestApi(dir, fsApi); }
export function validateManifest(m) { return validateManifestApi(m, parseVersion); }
export function findManifest(dir) { return findManifestApi(dir, fsApi); }
export function readLockfile(dir) { return readLockfileApi(dir, fsApi); }
export function writeLockfile(dir, lock) { return writeLockfileApi(dir, fsApi); }''')

# ---- 2. delete the old lockfile helpers ---------------------------------
rule('''export function readLockfile(dir) {
  const p = join(dir, LOCKFILE);
  if (!isFile(p)) return null;
  return parseManifest(readText(p), p);
}

export function writeLockfile(dir, lock) {
  writeText(join(dir, LOCKFILE), stableStringify(lock) + "\\n");
}
''', "", 1)

# ---- 3. readManifest: drop the local copy (delegating wrapper exists) ----
rule('''export function readManifest(dir) {
  const file = findManifest(dir);
  if (!file) fail("no takegawa.json/package.json in " + dir);
  const m = parseManifest(readText(file), file);
  m.__file = file;
  m.__dir = dir;
  return m;
}
''', "", 1)

rule('''export function findManifest(dir) {
  for (const name of MANIFEST_NAMES) {
    const p = join(dir, name);
    if (isFile(p)) return p;
  }
  return null;
}
''', "", 1)

# ---- 4. validateManifest: keep local behaviour but with the v0.2 rules ---
rule('''export function validateManifest(m) {
  const errs = [];
  if (!m.name || typeof m.name !== "string") errs.push("name is required");
  if (!m.version || !parseVersion(m.version)) errs.push("version must be a valid semver string");
  if (m.exports !== undefined && typeof m.exports !== "string" && typeof m.exports !== "object") {
    errs.push("exports must be a string, object or array");
  }
  if (m.dependencies !== undefined && (typeof m.dependencies !== "object" || Array.isArray(m.dependencies))) {
    errs.push("dependencies must be an object");
  }
  return errs;
}
''', "", 1)

# ---- 5. findPackageRoot error text --------------------------------------
rule('fail("no takegawa.json/package.json found in archive");',
     'fail("no package.json found in archive");')
# (the readManifest text carrying this string is removed further up)

# ---- 6. install(): npm-v3 lockfile -------------------------------------
rule('''  const lock = {
    lockfileVersion: 1,
    format: STORE_FORMAT,
    name: rootManifest.name || basename(rootDir),
    version: rootManifest.version || "0.0.0",
    mode,
    packages: {},
  };

  for (const name of Object.keys(tree.packages).sort()) {
    const pkg = tree.packages[name];
    lock.packages[name] = {
      version: pkg.version,
      source: pkg.source,
      link: mode,
    };
  }
''', '''  /* npm v3 shape: packages keyed by the directory the package landed in.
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
''', 1)

rule('''  for (const name of Object.keys(tree.packages).sort()) {
    const pkg = tree.packages[name];
    const dest = join(modulesDir, name);
    const info = materialize(pkg, home, dest, mode);
    lock.packages[name].integrity = info.integrity;
    installed.push({ name, version: pkg.version, how: info.how, store: info.storeDir });
    binEntries.push({ name, manifest: pkg.manifest, dest });
  }''', '''  for (const name of Object.keys(tree.packages).sort()) {
    const pkg = tree.packages[name];
    const dest = join(links[name] === "mochi_modules" ? MODULES_DIR : NODE_MODULES_DIR, name);
    const info = materialize(pkg, home, dest, mode);
    lock.packages[lockKey(name)].integrity = info.integrity;
    installed.push({ name, version: pkg.version, how: info.how, store: info.storeDir });
    binEntries.push({ name, manifest: pkg.manifest, dest });
  }''', 1)

rule('''    const cur = existingLock.packages || {};
    const newKeys = Object.keys(lock.packages).sort();
    let same = Object.keys(cur).length === newKeys.length;
    if (same) {
      for (const k of newKeys) {
        if (!cur[k] || cur[k].version !== lock.packages[k].version) {
          same = false;
          break;
        }
      }
    }''', '''    const cur = existingLock.packages || {};
    const newKeys = Object.keys(lock.packages).sort();
    let same = Object.keys(cur).length === newKeys.length;
    if (same) {
      for (const k of newKeys) {
        if (!cur[k] || cur[k].version !== lock.packages[k].version) {
          same = false;
          break;
        }
      }
    }''', 1)

# ---- 7. install: root project must be written to the lock ----------------
rule('''  if (!opts.frozen) writeLockfile(rootDir, lock);
  return { installed, lock, tree, modulesDir, bins };''',
'''  if (!opts.frozen) writeLockfile(rootDir, lock);
  return { installed, lock, tree, modulesDir, bins };''', 1)

# ---- 8. cmdInit: package.json + optional mochi.json (root) --------------
rule('''function cmdInit(args) {
  void args;
  const dir = cwd();
  const found = findManifest(dir);
  if (found) {
    println("manifest already exists: " + found);
    return 0;
  }
  let name = basename(dir).toLowerCase().replace(/[^a-z0-9._-]/g, "-");
  if (!name) name = "package";
  const manifest = {
    name,
    version: "0.1.0",
    type: "module",
    exports: { ".": { mbjs: "./index.js", default: "./index.js" } },
    dependencies: {},
    scripts: {},
  };
  writeText(join(dir, MANIFEST_NAMES[0]), stableStringify(manifest) + "\\n");
  if (!isFile(join(dir, "index.js"))) writeText(join(dir, "index.js"), "export default {};\\n");
  println("created " + MANIFEST_NAMES[0] + " for " + name);
  return 0;
}''', '''function cmdInit(args) {
  const dir = cwd();
  const found = findManifest(dir);
  if (found) {
    println("manifest already exists: " + found);
    return 0;
  }
  let name = basename(dir).toLowerCase().replace(/[^a-z0-9._-]/g, "-");
  if (!name) name = "package";
  const manifest = {
    name,
    version: "1.0.0",
    type: "module",
    main: "./index.js",
    exports: { ".": { mbjs: "./index.js", "default": "./index.js" } },
    dependencies: {},
    scripts: {},
    license: "MIT",
  };
  if (args["mochi"] || args["m"]) {
    /* root mochi.json — the project face */
    const mochi = {
      kind: "project",
      runtime: { engine: "mochiberry", entry: "mbjs" },
      moduleDirs: [MODULES_DIR, NODE_MODULES_DIR],
    };
    writeMochiManifest(dir, mochi, fsApi);
    manifest.tgpm = { linkMode: "linked", runtime: "mbjs" };
  }
  writeText(join(dir, MANIFEST), stableStringify(manifest) + "\\n");
  if (!isFile(join(dir, "index.js"))) writeText(join(dir, "index.js"), "export default {};\\n");
  println("created " + MANIFEST + (args["mochi"] || args["m"] ? " + " + MOCHI_MANIFEST : "") +
          " for " + name);
  return 0;
}''', 1)

# ---- 9. doctor: passive legacy detection (never converts) ---------------
rule('''  if (typeof os.symlink !== "function" && !isWindows()) println("symlink   missing");
  println(problems ? problems + " problem(s)" : "no problems found");
  return problems ? 1 : 0;
}''', '''  if (typeof os.symlink !== "function" && !isWindows()) println("symlink   missing");
  /* v0.2.0 never converts anything: it only says what it sees. */
  for (const legacy of [LEGACY_MANIFEST, LEGACY_LOCKFILE, LEGACY_MODULES_DIR]) {
    const p = join(cwd(), legacy);
    if (isFile(p) || isDir(p)) {
      warn("legacy " + legacy + " found — rename by hand: package.json / package-lock.json / mochi_modules");
    }
  }
  println(problems ? problems + " problem(s)" : "no problems found");
  return problems ? 1 : 0;
}''', 1)

# ---- 10. pack excludes use the new dir name -----------------------------
rule('const excludes = ["takegawa_modules", "node_modules", ".git", ".tgpm-store.json"]',
     'const excludes = [MODULES_DIR, NODE_MODULES_DIR, ".git", ".tgpm-store.json"]')

# ---------------------------------------------------------------- 
before = len(src)
for old, new, count in RULES:
    if src.count(old) != count:
        print("ANCHOR FAIL: occurrences=%d expected=%d for:\n%s" % (src.count(old), count, old[:120]))
        sys.exit(2)
    src = src.replace(old, new, count)

os.makedirs(os.path.dirname(DST), exist_ok=True)
open(DST, "w", encoding="utf-8", newline="").write(src)
print("wrote lib/kernel.js: %d -> %d bytes, %d replacements" % (before, len(src), len(RULES)))