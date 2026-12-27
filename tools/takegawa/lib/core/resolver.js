/*
 * lib/core/resolver.js — dependency resolution for TGPM.
 */
import { MODULES_DIR, NODE_MODULES_DIR, MANIFEST } from "../constants.js";
import { join, cwd, resolvePath, normalize, toSlash, relativePath, basename, dirname } from "../util/path.js";
import { exists, isDir, isFile, mkdirp, readdir, readBytes, readText, writeBytes, rmrf, writeText } from "../util/fs.js";
import { shell, cdCmd } from "../util/shell.js";
import { sha256Hex } from "./integrity.js";
import { parseVersion, compareVersions, satisfies, maxSatisfying } from "./semver.js";
import { parseManifest, dependenciesOf, runtimeDependencies } from "./manifest-utils.js";
import { readManifest, findManifest } from "./manifest.js";
import { defaultHome, storePaths } from "./store.js";
import { readIndex } from "./index-db.js";

function registryVersions(registry, name) {
  const d = join(registry, name);
  if (!isDir(d)) return [];
  return readdir(d)
    .filter((n) => parseVersion(n) && isDir(join(d, n)))
    .sort(compareVersions);
}

export function sourceSpec(spec) {
  if (typeof spec !== "string") return null;
  if (spec.startsWith("file:")) {
    const p = spec.slice(5);
    if (/\.tgz$|\.tar\.gz$/i.test(p)) return { type: "remote", url: p };
    return { type: "dir", path: p };
  }
  if (/^https?:\/\//i.test(spec)) return { type: "remote", url: spec };
  if (/\.tgz$|\.tar\.gz$/i.test(spec)) return { type: "remote", url: spec };
  if (spec.startsWith(".") || spec.startsWith("/") || /^[A-Za-z]:[\\/]/.test(spec)) {
    return { type: "dir", path: spec };
  }
  return null;
}

export function readPackageAt(dir) {
  const m = readManifest(dir);
  return { dir, manifest: m, name: m.name, version: m.version };
}

function findPackageRoot(dir) {
  if (findManifest(dir)) return dir;
  const entries = readdir(dir).filter((n) => n !== "." && n !== "..");
  for (const name of entries) {
    const sub = join(dir, name);
    if (isDir(sub) && findManifest(sub)) return sub;
  }
  throw new Error("no package.json found in archive");
}

export function fetchPackage(spec, opts) {
  opts = opts || {};
  const home = opts.home || defaultHome();
  const paths = storePaths(home);
  const src = sourceSpec(spec);
  if (!src || src.type !== "remote") throw new Error("not a remote package: " + spec);
  mkdirp(paths.cache);

  let archive;
  if (/^https?:\/\//i.test(src.url)) {
    const tmpName = "download-" + Math.floor(Math.random() * 1e9).toString(36) + ".tgz";
    const tmp = join(paths.cache, tmpName);
    const r = shell(cdCmd(paths.cache, 'curl -fsSL -o "' + tmpName + '" "' + src.url + '"'));
    if (!r.ok || !isFile(tmp)) throw new Error("download failed: " + src.url);
    archive = tmp;
  } else {
    archive = resolvePath(src.url, opts.baseDir || cwd());
    if (!isFile(archive)) throw new Error("archive not found: " + src.url);
  }

  const bytes = readBytes(archive);
  if (!bytes) throw new Error("cannot read archive: " + src.url);
  const sha = sha256Hex(bytes);
  const cached = join(paths.cache, sha + ".tgz");
  if (archive !== cached && !isFile(cached)) writeBytes(cached, bytes);
  if (archive !== cached && /download-/.test(basename(archive))) rmrf(archive);

  const dir = join(paths.cache, sha);
  if (!isDir(dir)) {
    mkdirp(dir);
    const base = basename(cached);
    const r = shell(cdCmd(paths.cache, 'tar -xzf "' + base + '" -C "' + sha + '"'));
    if (!r.ok) {
      rmrf(dir);
      throw new Error("failed to extract archive: " + src.url);
    }
  }
  return { ...readPackageAt(findPackageRoot(dir)), spec, source: "remote", archive: cached };
}

export function resolvePackage(name, spec, opts) {
  opts = opts || {};
  const base = opts.baseDir || cwd();
  const src = sourceSpec(spec);
  if (src && src.type === "dir") {
    const dir = resolvePath(src.path, base);
    if (!isDir(dir)) throw new Error("local package not found: " + src.path);
    const pkg = readPackageAt(dir);
    return { ...pkg, spec, source: "local" };
  }
  if (src && src.type === "remote") {
    return fetchPackage(spec, { ...opts, baseDir: base });
  }

  const range = spec === undefined || spec === null || spec === "" ? "*" : String(spec);

  const nm = join(base, NODE_MODULES_DIR, name);
  if (isDir(nm)) {
    const pkg = readPackageAt(nm);
    if (satisfies(pkg.version, range)) return { ...pkg, spec, source: "node_modules" };
  }
  const mm = join(base, MODULES_DIR, name);
  if (isDir(mm)) {
    const pkg = readPackageAt(mm);
    if (satisfies(pkg.version, range)) return { ...pkg, spec, source: "mochi_modules" };
  }

  const reg = opts.registry || join(defaultHome(), "registry");
  const versions = registryVersions(reg, name);
  const best = maxSatisfying(versions, range);
  if (best) {
    const dir = join(reg, name, best);
    const pkg = readPackageAt(dir);
    return { ...pkg, spec, source: "registry" };
  }

  const idx = readIndex(opts.home);
  if (idx && idx[name]) {
    const candidates = Object.keys(idx[name]).filter((v) => satisfies(v, range));
    const bestV = maxSatisfying(candidates, range);
    if (bestV) {
      const rec = idx[name][bestV];
      const dir = join(storePaths(opts.home).store, rec.integrity);
      if (isDir(dir)) {
        const pkg = readPackageAt(dir);
        return { ...pkg, spec, source: "store" };
      }
    }
  }

  throw new Error("cannot resolve " + name + "@" + range);
}

export function resolveTree(rootManifest, opts) {
  opts = opts || {};
  const baseDir = opts.baseDir || rootManifest.__dir || cwd();
  const packages = {};
  const requirements = {};
  const queue = [];

  const addReq = (name, spec, parent) => {
    (requirements[name] = requirements[name] || []).push({ spec, parent });
    queue.push({ name, spec, baseDir: parent ? parent.dir : baseDir });
  };

  const rootDeps = dependenciesOf(rootManifest, opts);
  for (const name of Object.keys(rootDeps)) addReq(name, rootDeps[name], null);

  while (queue.length) {
    const { name, spec, baseDir: bd } = queue.shift();
    /* Lockfile keys are npm-v3 shape ("node_modules/<name>" and
       "mochi_modules/<name>"), so accept every spelling. */
    const locked = opts.lock
      ? (opts.lock[name] || opts.lock[NODE_MODULES_DIR + "/" + name] ||
         opts.lock[MODULES_DIR + "/" + name])
      : null;
    const isSource = !!sourceSpec(spec);
    const wantLocked = !isSource && locked && satisfies(locked.version, spec === undefined ? "*" : spec);
    const resolved = resolvePackage(name, wantLocked ? locked.version : spec, { ...opts, baseDir: bd });
    const existing = packages[name];
    if (!existing) {
      packages[name] = { ...resolved, requirements: [] };
    } else if (compareVersions(existing.version, resolved.version) !== 0) {
      const highest = compareVersions(existing.version, resolved.version) > 0 ? existing : resolved;
      packages[name] = { ...highest, requirements: existing.requirements, dir: highest.dir, manifest: highest.manifest };
    }
    packages[name].requirements.push(spec);
    if (!existing) {
      const deps = runtimeDependencies(resolved.manifest);
      for (const dep of Object.keys(deps)) {
        addReq(dep, deps[dep], resolved);
      }
    }
  }

  for (const name of Object.keys(packages)) {
    const pkg = packages[name];
    for (const req of requirements[name] || []) {
      if (sourceSpec(req.spec)) continue;
      if (!satisfies(pkg.version, req.spec === undefined ? "*" : req.spec)) {
        throw new Error(
          "version conflict for " + name + ": selected " + pkg.version +
          " does not satisfy " + req.spec + (req.parent ? " required by " + req.parent.name : "")
        );
      }
    }
  }

  return { packages, requirements };
}
