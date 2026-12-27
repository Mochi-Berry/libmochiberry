/*
 * lib/core/manifest.js — package.json + mochi.json (three sides).
 *
 * v0.2.0 has exactly two manifests per project:
 *   package.json  — npm identity; a `tgpm` block carries the TGPM-only
 *                   options (linkMode, registry, targets).
 *   mochi.json    — MochiBerry side, one of three kinds:
 *       root             -> { "kind": "project", "runtime": {...},
 *                             "moduleDirs": ["mochi_modules","node_modules"] }
 *       node_modules/*   -> { "kind": "js-package", "entry": "mbjs",
 *                             "nodePolyfills": false }
 *       mochi_modules/*  -> { "kind": "native-module", "abi": "MB_ABI",
 *                             "entrySymbol": "mb_init_module_<name>",
 *                             "targets": { "windows-x86_64": { "dll": ... } } }
 *
 * readManifest() reads BOTH files and returns the merged view:
 *   { name, version, description, type, main, module, types, exports, bin,
 *     dependencies, optionalDependencies, devDependencies, scripts, license,
 *     tgpm, mochi: {...}, kind, __file, __dir }
 * The kind is the mochi.json kind when present, else inferred from the path
 * (root of a project = "project", under node_modules = "js-package",
 *  under mochi_modules = "native-module").
 */

import {
  MANIFEST, LEGACY_MANIFEST, MOCHI_MANIFEST, NODE_MODULES_DIR, MODULES_DIR, MODULE_KINDS,
} from "../constants.js";
import { fsApi } from "./fs-api.js";
import { parseVersion as _parseVersion } from "./semver.js";

export function parseJson(text, file) {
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

export function isWindowsPath(p) {
  return /^[A-Za-z]:[\\/]/.test(p);
}

/* Infer the mochi.json kind from where the manifest sits. */
export function inferKind(dir) {
  const parts = dir.split(/[\\/]/).filter(Boolean);
  const base = parts.length ? parts[parts.length - 1] : "";
  if (base === NODE_MODULES_DIR) return "js-package";
  if (base === MODULES_DIR) return "native-module";
  return "project";
}

export function findManifest(dir, fs) {
  fs = fs || fsApi;
  for (const name of [MANIFEST, LEGACY_MANIFEST]) {
    const p = fs.join(dir, name);
    if (fs.isFile(p)) return p;
  }
  return null;
}

export function readMochiManifest(dir, fs) {
  fs = fs || fsApi;
  const p = fs.join(dir, MOCHI_MANIFEST);
  if (!fs.isFile(p)) return null;
  return parseJson(fs.readText(p), p);
}

/* Read package.json (+ mochi.json sidecar) and return the merged view. */
export function readManifest(dir, fs) {
  fs = fs || fsApi;
  const file = findManifest(dir, fs);
  if (!file) {
    throw new Error("no package.json in " + dir);
  }
  const m = parseJson(fs.readText(file), file);
  const mochi = readMochiManifest(dir, fs);
  if (mochi) m.mochi = mochi;
  m.kind = (mochi && mochi.kind) || inferKind(dir);
  if (!MODULE_KINDS.includes(m.kind)) {
    throw new Error("unknown mochi kind: " + m.kind + " in " + dir);
  }
  m.__file = file;
  m.__dir = dir;
  return m;
}

export function validateManifest(m, parseVersion) {
  parseVersion = parseVersion || _parseVersion;
  const errs = [];
  if (!m.name || typeof m.name !== "string") errs.push("name is required");
  if (!m.version || !parseVersion(m.version)) {
    errs.push("version must be a valid semver string");
  }
  if (m.exports !== undefined && typeof m.exports !== "string" &&
      typeof m.exports !== "object") {
    errs.push("exports must be a string, object or array");
  }
  if (m.dependencies !== undefined &&
      (typeof m.dependencies !== "object" || Array.isArray(m.dependencies))) {
    errs.push("dependencies must be an object");
  }
  if (m.mochi) {
    const k = m.mochi.kind;
    if (!MODULE_KINDS.includes(k)) errs.push("mochi.kind must be one of " + MODULE_KINDS.join(", "));
    if (k === "native-module" && !m.mochi.entrySymbol) {
      errs.push("mochi.entrySymbol is required for a native-module");
    }
    if (k === "js-package" && m.mochi.nodePolyfills === undefined) {
      errs.push("mochi.nodePolyfills is required (false) for a js-package");
    }
  }
  return errs;
}

/* Write a mochi.json sidecar. */
export function writeMochiManifest(dir, obj, fs) {
  fs = fs || fsApi;
  fs.writeText(fs.join(dir, MOCHI_MANIFEST), fs.stableStringify(obj) + "\n");
}

export default { parseJson, readManifest, readMochiManifest, writeMochiManifest,
                 validateManifest, inferKind, findManifest };
