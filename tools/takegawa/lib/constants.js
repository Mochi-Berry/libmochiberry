/*
 * lib/constants.js — TGPM v0.2.0 naming, npm-parity.
 *
 * v0.2.0 drops every legacy name. The project manifests are exactly the npm
 * ones (package.json + package-lock.json v3) plus a MochiBerry-side
 * mochi.json in three places (project root, node_modules/<pkg>,
 * mochi_modules/<pkg>). There is no takegawa.json, takegawa.lock or
 * takegawa_modules anymore — old projects are renamed by hand once.
 */

export const VERSION = "0.2.0";
export const PROG = "takegawa";

/* npm parity */
export const MANIFEST = "package.json";
export const LOCKFILE = "package-lock.json";
export const NODE_MODULES_DIR = "node_modules";

/* MochiBerry side */
export const MOCHI_MANIFEST = "mochi.json";
export const MODULES_DIR = "mochi_modules";

/* detected but never converted (doctor warns only) */
export const LEGACY_MANIFEST = "takegawa.json";
export const LEGACY_LOCKFILE = "takegawa.lock";
export const LEGACY_MODULES_DIR = "takegawa_modules";

export const STORE_FORMAT = 2;   /* v0.2.0 store layout */
export const LOCKFILE_VERSION = 3;   /* npm v3, plus a tgpm extension */

export const MODULE_KINDS = ["project", "js-package", "native-module"];

/* aliases for doctor/legacy reporting */
export const MANIFEST_NAMES = [MANIFEST];
export const MOCHI_MANIFEST_NAMES = [MOCHI_MANIFEST];