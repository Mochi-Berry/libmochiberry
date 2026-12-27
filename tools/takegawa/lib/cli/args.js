/*
 * lib/cli/args.js — argument parsing and option resolution for TGPM CLI.
 */
import { join, resolvePath } from "../util/path.js";
import { defaultHome, storePaths } from "../core/store.js";

export function parseArgs(argv) {
  const out = { _: [], flags: {}, options: {} };
  const takesValue = new Set(["registry", "home", "conditions", "mode"]);
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--") {
      out._.push(...argv.slice(i + 1));
      break;
    }
    if (a.startsWith("--")) {
      let key = a.slice(2);
      let val;
      const eq = key.indexOf("=");
      if (eq >= 0) {
        val = key.slice(eq + 1);
        key = key.slice(0, eq);
      }
      if (takesValue.has(key)) {
        if (val === undefined) val = argv[++i];
        out.options[key] = val;
      } else {
        out.flags[key] = val === undefined ? true : val;
      }
    } else if (a === "-g") {
      out.flags.global = true;
    } else {
      out._.push(a);
    }
  }
  return out;
}

export function resolveOpts(args) {
  const home = args.options.home ? resolvePath(args.options.home) : defaultHome();
  const mode = args.flags["node-modules"] || args.flags.copy || args.options.mode === "copy" ? "copy" : "linked";
  return {
    home,
    mode,
    production: !!args.flags.production,
    frozen: !!args.flags["frozen-lockfile"] || !!args.flags.frozen,
    update: !!args.flags.update,
    registry: args.options.registry ? resolvePath(args.options.registry) : join(home, "registry"),
  };
}

export function parseSpec(spec) {
  let name = spec;
  let range = "*";
  const at = spec.lastIndexOf("@");
  if (at > 0) {
    name = spec.slice(0, at);
    range = spec.slice(at + 1) || "*";
  }
  return { name, range };
}
