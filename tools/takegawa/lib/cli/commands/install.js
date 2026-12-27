/*
 * lib/cli/commands/install.js — install, add, remove, update commands.
 */
import { MANIFEST, MODULES_DIR, NODE_MODULES_DIR } from "../../constants.js";
import { join, cwd, toSlash, normalize, resolvePath, relativePath } from "../../util/path.js";
import * as os from "mbjs:os";
import { mkdirp, rmrf, writeText, exists } from "../../util/fs.js";
import { println, warn, fail } from "../../util/io.js";
import { stableStringify } from "../../util/json.js";
import { readManifest, validateManifest } from "../../core/manifest.js";
import { parseVersion } from "../../core/semver.js";
import { readLockfile, writeLockfile } from "../../core/lockfile.js";
import { sourceSpec, resolvePackage } from "../../core/resolver.js";
import { install as installApi, installGlobal } from "../../core/installer.js";
import { storePaths } from "../../core/store.js";
import { resolveOpts, parseSpec } from "../args.js";

/**
 * Remove a module dir or junction safely (junction-aware).
 * os.remove() removes only the link; real dirs fall back to rmrf.
 */
function removeLinkSafe(p) {
  if (!exists(p)) return;
  try {
    const r = os.remove(p);
    if ((typeof r === "number" ? r : 0) === 0 && !exists(p)) return;
  } catch (e) { /* fall through */ }
  rmrf(p);
}

export function cmdInstall(args) {
  const opts = resolveOpts(args);
  const target = args._[0];
  const dir = cwd();
  if (args.flags.global) {
    if (!target) fail("install -g requires <pkg>");
    const { name, range } = parseSpec(target);
    const pkg = resolvePackage(name, range, { ...opts, baseDir: dir });
    const res = installGlobal(pkg, opts);
    const infos = res.installed;
    println("installed " + name + "@" + pkg.version + " (+" + (infos.length - 1) + " deps) into " + storePaths(opts.home).globalModules);
    if (res.bins.length) println("linked bin: " + res.bins.join(", ") + " -> " + storePaths(opts.home).bin);
    return 0;
  }
  if (target) return cmdAdd(args);

  const manifest = readManifest(dir);
  const errs = validateManifest(manifest, parseVersion);
  if (errs.length) fail("invalid manifest: " + errs.join("; "));
  const res = installApi(dir, { ...opts, manifest });
  for (const p of res.installed) {
    println("  + " + p.name + "@" + p.version + "  [" + p.how + "]");
  }
  println(res.installed.length + " package(s) installed into " + res.modulesDir);
  if (res.bins.length) println("linked bin: " + res.bins.join(", ") + " -> " + join(res.modulesDir, ".bin"));
  return 0;
}

export function cmdAdd(args) {
  const opts = resolveOpts(args);
  const spec = args._[0];
  if (!spec) fail("add requires <pkg>[@range]");
  const dir = cwd();
  const manifest = readManifest(dir);

  const src = sourceSpec(spec);
  let name, range, pkg;
  if (src) {
    pkg = resolvePackage("", spec, { ...opts, baseDir: dir });
    name = pkg.name;
    if (src.type === "dir") {
      const from = toSlash(normalize(resolvePath(dir))).slice(0, 2).toLowerCase();
      const to = toSlash(normalize(pkg.dir)).slice(0, 2).toLowerCase();
      range = "file:" + (from === to ? relativePath(dir, pkg.dir) : pkg.dir);
    } else {
      range = src.url;
    }
  } else {
    const parsed = parseSpec(spec);
    name = parsed.name;
    range = parsed.range;
    pkg = resolvePackage(name, range, { ...opts, baseDir: dir });
  }
  if (opts.mode === "copy") mkdirp(join(dir, NODE_MODULES_DIR));

  manifest.dependencies = manifest.dependencies || {};
  manifest.dependencies[name] = range;
  delete manifest.__file;
  delete manifest.__dir;
  writeText(join(dir, MANIFEST), stableStringify(manifest) + "\n");

  const res = installApi(dir, { ...opts, manifest });
  println("added " + name + "@" + pkg.version + (src ? " (" + range + ")" : ""));
  if (res.bins.length) println("linked bin: " + res.bins.join(", ") + " -> " + join(res.modulesDir, ".bin"));
  return 0;
}

export function cmdRemove(args) {
  const opts = resolveOpts(args);
  const name = args._[0];
  if (!name) fail("remove requires <pkg>");
  const dir = cwd();
  const manifest = readManifest(dir);
  let removed = false;
  for (const key of ["dependencies", "devDependencies", "optionalDependencies"]) {
    if (manifest[key] && manifest[key][name] !== undefined) {
      delete manifest[key][name];
      removed = true;
    }
  }
  delete manifest.__file;
  delete manifest.__dir;
  writeText(join(dir, MANIFEST), stableStringify(manifest) + "\n");
  removeLinkSafe(join(dir, MODULES_DIR, name));
  removeLinkSafe(join(dir, NODE_MODULES_DIR, name));
  const lock = readLockfile(dir) || { lockfileVersion: 3, packages: {} };
  if (lock.packages) delete lock.packages[name];
  writeLockfile(dir, lock);
  println(removed ? "removed " + name : name + " was not a dependency");
  return 0;
}

export function cmdUpdate(args) {
  const opts = resolveOpts(args);
  const dir = cwd();
  const manifest = readManifest(dir);
  const res = installApi(dir, { ...opts, manifest, update: true });
  for (const p of res.installed) println("  + " + p.name + "@" + p.version + "  [" + p.how + "]");
  println(res.installed.length + " package(s) updated in " + res.modulesDir);
  return 0;
}
