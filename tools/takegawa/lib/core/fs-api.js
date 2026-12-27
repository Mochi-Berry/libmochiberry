/*
 * lib/core/fs-api.js — the fs surface handed to lib/core/* modules that use
 * dependency injection (manifest.js, lockfile.js) so they stay testable
 * without a real runtime.
 */
import { join } from "../util/path.js";
import { isFile, isDir, readText, writeText } from "../util/fs.js";
import { stableStringify, parseJson } from "../util/json.js";

export const fsApi = {
  join,
  isFile,
  isDir,
  readText,
  writeText,
  stableStringify,
  parseJson,
};
