/*
 * lib/core/manifest-utils.js — manifest parsing and dependency helpers for TGPM.
 */

export function parseManifest(text, file) {
  let obj;
  try {
    obj = JSON.parse(text);
  } catch (e) {
    throw new Error("invalid JSON in " + (file || "manifest") + ": " + e.message);
  }
  if (!obj || typeof obj !== "object" || Array.isArray(obj)) {
    throw new Error("manifest must be a JSON object: " + (file || ""));
  }
  return obj;
}

export function dependenciesOf(m, opts) {
  opts = opts || {};
  const deps = {};
  const add = (src) => {
    if (!src) return;
    for (const k of Object.keys(src)) deps[k] = src[k];
  };
  add(m.dependencies);
  add(m.optionalDependencies);
  if (!opts.production) add(m.devDependencies);
  return deps;
}

/** Runtime deps of a package pulled in transitively: never its devDeps. */
export function runtimeDependencies(m) {
  const deps = {};
  if (m.dependencies) for (const k of Object.keys(m.dependencies)) deps[k] = m.dependencies[k];
  if (m.optionalDependencies) for (const k of Object.keys(m.optionalDependencies)) deps[k] = m.optionalDependencies[k];
  return deps;
}
