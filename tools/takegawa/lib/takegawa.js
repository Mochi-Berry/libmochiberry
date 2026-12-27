/*
 * lib/takegawa.js — public facade for TGPM v0.2.0.
 *
 * Everything lives under this directory:
 *   lib/constants.js         naming: package.json, package-lock.json (v3),
 *                            mochi.json (3 sides), mochi_modules/ + node_modules/
 *   lib/util/                path, fs, json, shell, io (mbjs std/os wrappers)
 *   lib/core/                sha256, semver, exports, manifest, store, linker,
 *                            resolver, installer, lifecycle, lockfile
 *   lib/net/                 fetch, github (planned registry transport)
 *   lib/cli/                 CLI dispatcher + commands/
 *
 * This file re-exports the public API (tests and embedding rely on it) and
 * bootstraps the CLI when run by the native launcher (takegawa.c) or directly
 * with `mbjs -m takegawa.js ...`.
 */

import { main } from "./cli/main.js";
import { VERSION, MANIFEST, LOCKFILE, MODULES_DIR, NODE_MODULES_DIR } from "./constants.js";

/* --- public API re-exports --------------------------------------------- */
import {
  join, dirname, basename, normalize, resolvePath, relativePath, cwd, isAbsolutePath, toSlash,
} from "./util/path.js";
import {
  exists, isDir, isFile, readText, writeText, readBytes, writeBytes, mkdirp, readdir, rmrf, copyTree,
} from "./util/fs.js";
import { shell, cdCmd, winPath } from "./util/shell.js";
import { parseJson, stableStringify } from "./util/json.js";
import { println, warn, fail } from "./util/io.js";
import { sha256, sha256Hex, toHex } from "./core/integrity.js";
import {
  parseVersion, compareVersions, satisfies, maxSatisfying, rangeToComparatorSets,
} from "./core/semver.js";
import { defaultConditions, resolveExports } from "./core/exports.js";
import { readManifest, validateManifest, findManifest, readMochiManifest, writeMochiManifest, inferKind } from "./core/manifest.js";
import { parseManifest, dependenciesOf, runtimeDependencies } from "./core/manifest-utils.js";
import { readLockfile, writeLockfile, buildLock } from "./core/lockfile.js";
import { defaultHome, storePaths, treeHash, storePackage } from "./core/store.js";
import { readIndex, updateIndex } from "./core/index-db.js";
import { sourceSpec, resolvePackage, resolveTree, fetchPackage } from "./core/resolver.js";
import { install, installGlobal, verify } from "./core/installer.js";
import { availableVersions, outdated, info, garbageCollect } from "./core/lifecycle.js";
import { linkDir, normalizeBin, findRuntime, writeBinShims, materialize } from "./core/linker.js";

export {
  /* naming */
  VERSION, MANIFEST, LOCKFILE, MODULES_DIR, NODE_MODULES_DIR,
  /* path */
  join, dirname, basename, normalize, resolvePath, relativePath, cwd, isAbsolutePath, toSlash,
  /* fs */
  exists, isDir, isFile, readText, writeText, readBytes, writeBytes, mkdirp, readdir, rmrf, copyTree,
  /* shell + json */
  shell, cdCmd, winPath, parseJson, stableStringify, println, warn, fail,
  /* integrity + semver + exports */
  sha256, sha256Hex, toHex, parseVersion, compareVersions, satisfies, maxSatisfying, rangeToComparatorSets,
  defaultConditions, resolveExports,
  /* manifests */
  readManifest, validateManifest, findManifest, readMochiManifest, writeMochiManifest, inferKind,
  parseManifest, dependenciesOf, runtimeDependencies,
  readLockfile, writeLockfile, buildLock,
  /* store */
  defaultHome, storePaths, treeHash, storePackage, readIndex, updateIndex,
  /* resolver + install + lifecycle */
  sourceSpec, resolvePackage, resolveTree, fetchPackage,
  install, installGlobal, verify,
  availableVersions, outdated, info, garbageCollect,
  linkDir, normalizeBin, findRuntime, writeBinShims, materialize,
  /* CLI */
  main,
};
