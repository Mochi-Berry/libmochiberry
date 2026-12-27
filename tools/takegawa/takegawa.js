/*
 * takegawa.js — TGPM v0.2.0 entry point (launcher target).
 *
 * The implementation lives entirely under lib/; the public facade is
 * lib/takegawa.js. This module is the *entry* module: it re-exports the whole
 * API and owns the bootstrap block, because `import.meta.main` is only true
 * here — it is false inside lib/takegawa.js when that file is imported.
 *
 * The native launcher (launcher/takegawa.c) sets __TGPM_MAIN__ / __TGPM_ARGV__
 * / __TGPM_EXIT_CODE__ on globalThis and evaluates this file, so `takegawa`
 * and `mbjs -m takegawa.js ...` reach the same code path.
 */

export * from "./lib/takegawa.js";

import { main } from "./lib/cli/main.js";

if (import.meta.main || (typeof globalThis !== "undefined" && globalThis.__TGPM_MAIN__)) {
  const argv = globalThis.__TGPM_ARGV__ || (typeof scriptArgs !== "undefined" ? scriptArgs.slice(1) : []);
  const code = main(argv);
  if (typeof globalThis !== "undefined") globalThis.__TGPM_EXIT_CODE__ = code;
  if (typeof globalThis.__TGPM_SET_EXIT__ === "function") globalThis.__TGPM_SET_EXIT__(code);
}
