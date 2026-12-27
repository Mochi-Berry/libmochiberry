/*
 * lib/core/index-db.js — global store index (index.json) for TGPM.
 */
import { isFile, readText, writeText } from "../util/fs.js";
import { storePaths } from "./store.js";
import { stableStringify } from "../util/json.js";

export function readIndex(home) {
  const p = storePaths(home).index;
  if (!isFile(p)) return {};
  try {
    return JSON.parse(readText(p));
  } catch (e) {
    return {};
  }
}

export function updateIndex(home, name, version, integrity) {
  const paths = storePaths(home);
  const idx = readIndex(home);
  if (!idx[name]) idx[name] = {};
  idx[name][version] = { integrity };
  writeText(paths.index, stableStringify(idx) + "\n");
}
