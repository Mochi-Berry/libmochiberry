/*
 * lib/core/exports.js — "exports" field resolution for TGPM.
 */

export function defaultConditions() {
  return ["mbjs", "default"];
}

function resolveTarget(target, conditions) {
  if (typeof target === "string") return target;
  if (typeof target === "object") {
    for (const cond of conditions) {
      if (target[cond]) return resolveTarget(target[cond], conditions);
    }
  }
  return null;
}

/**
 * Resolve a subpath against the manifest's `exports` field.
 * Returns a path relative to the package root, or null.
 */
export function resolveExports(pkg, subpath, conditions) {
  conditions = conditions || defaultConditions();
  if (!subpath || subpath === ".") subpath = ".";
  const exports = pkg.exports;
  if (!exports) {
    /* legacy: use main */
    return pkg.main || "./index.js";
  }
  if (exports[subpath] !== undefined) return resolveTarget(exports[subpath], conditions);
  /* glob pattern with "*" */
  for (const key of Object.keys(exports)) {
    const star = key.indexOf("*");
    if (star === -1) continue;
    const prefix = key.slice(0, star);
    const suffix = key.slice(star + 1);
    if (subpath.startsWith(prefix) && (subpath === prefix + suffix || suffix === "")) {
      const wild = subpath.slice(prefix.length, suffix ? subpath.length - suffix.length : undefined);
      const target = resolveTarget(exports[key], conditions);
      if (target) return target.split("*").join(wild);
    }
  }
  return null;
}
