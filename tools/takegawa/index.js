/*
 * index.js — facade + entry bootstrap.
 * Re-exports the API; when run directly (mbjs -m index.js) also runs CLI,
 * previously facade-only so direct run produced no output.
 */
export * from "./lib/takegawa.js";
import { main } from "./lib/cli/main.js";
if (import.meta.main || (typeof globalThis !== "undefined" && globalThis.__TGPM_MAIN__)) {
  const argv = globalThis.__TGPM_ARGV__ || (typeof scriptArgs !== "undefined" ? scriptArgs.slice(1) : []);
  const code = main(argv);
  if (typeof globalThis !== "undefined") globalThis.__TGPM_EXIT_CODE__ = code;
  if (typeof globalThis.__TGPM_SET_EXIT__ === "function") globalThis.__TGPM_SET_EXIT__(code);
}
