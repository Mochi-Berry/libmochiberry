/*
 * lib/core/store.js — content-addressed store (CAS) for TGPM.
 */
import * as std from "mbjs:std";
import { MODULES_DIR, STORE_FORMAT } from "../constants.js";
import { sha256Hex, utf8Bytes } from "./integrity.js";
import { join, resolvePath } from "../util/path.js";
import { exists, isDir, isFile, readdir, mkdirp, copyTree, readBytes, writeText, rmrf } from "../util/fs.js";
import { stableStringify } from "../util/json.js";

function treeRecords(dir, prefix, records) {
  for (const name of readdir(dir).sort()) {
    if (name === ".tgpm-store.json") continue;
    const full = join(dir, name);
    const rel = prefix ? prefix + "/" + name : name;
    if (isDir(full)) {
      treeRecords(full, rel, records);
    } else if (isFile(full)) {
      const bytes = readBytes(full);
      records.push("F " + rel + "\0" + sha256Hex(bytes || new Uint8Array(0)) + "\n");
    }
  }
  return records;
}

export function treeHash(dir) {
  const records = treeRecords(dir, "", []).sort();
  return sha256Hex(utf8Bytes(records.join("")));
}

export function defaultHome() {
  const env = std.getenv("TAKEGAWA_HOME");
  if (env) return resolvePath(env);
  const user = std.getenv("USERPROFILE") || std.getenv("HOME") || ".";
  return join(user, ".takegawa");
}

export function storePaths(home) {
  home = home || defaultHome();
  return {
    home,
    store: join(home, "store"),
    cache: join(home, "cache"),
    globalModules: join(home, "global", MODULES_DIR),
    bin: join(home, "bin"),
    registry: join(home, "registry"),
    index: join(home, "index.json"),
  };
}

export function storePackage(dir, home) {
  const paths = storePaths(home);
  const integrity = treeHash(dir);
  const storeDir = join(paths.store, integrity);
  if (!isDir(storeDir)) {
    mkdirp(paths.store);
    copyTree(dir, storeDir);
    writeText(join(storeDir, ".tgpm-store.json"), stableStringify({ format: STORE_FORMAT, integrity }) + "\n");
  }
  return { integrity, storeDir };
}
