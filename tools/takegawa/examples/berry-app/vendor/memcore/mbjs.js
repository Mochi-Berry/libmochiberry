/* mbjs.js — the JS face of a native module.
 *
 * The engine can only load a native artifact by file path, and which path is
 * right depends on the platform `mochi.json` names. This file is that indirection:
 * TGPM resolves the target platform and rewrites the line below at install time,
 * so application code never hardcodes a triplet.
 */
export * from "./native/windows-x86_64/memcore.dll";
