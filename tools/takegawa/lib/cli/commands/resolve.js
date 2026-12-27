/*
 * lib/cli/commands/resolve.js — resolve, outdated, info commands.
 */
import { join, cwd } from "../../util/path.js";
import { println } from "../../util/io.js";
import { fail } from "../../util/io.js";
import { readManifest } from "../../core/manifest.js";
import { resolveTree } from "../../core/resolver.js";
import { outdated as outdatedApi, info as infoApi } from "../../core/lifecycle.js";
import { resolveOpts } from "../args.js";

function pad(s, n) {
  s = String(s);
  return s.length >= n ? s : s + " ".repeat(n - s.length);
}

export function cmdResolve(args) {
  const opts = resolveOpts(args);
  const dir = cwd();
  const manifest = readManifest(dir);
  const tree = resolveTree(manifest, { ...opts, baseDir: dir });
  for (const name of Object.keys(tree.packages).sort()) {
    const p = tree.packages[name];
    println(name + "@" + p.version + "  (" + p.source + ")");
  }
  return 0;
}

export function cmdOutdated(args) {
  const opts = resolveOpts(args);
  const rows = outdatedApi(cwd(), opts);
  if (rows.length === 0) {
    println("all dependencies are up to date");
    return 0;
  }
  println(pad("package", 24) + pad("current", 12) + pad("wanted", 12) + "latest");
  for (const r of rows) {
    println(pad(r.name, 24) + pad(r.current, 12) + pad(r.wanted, 12) + r.latest);
  }
  return 0;
}

export function cmdInfo(args) {
  const opts = resolveOpts(args);
  const spec = args._[0];
  if (!spec) fail("info requires <pkg>[@range]");
  const meta = infoApi(spec, { ...opts, baseDir: cwd() });
  println(meta.name + "@" + meta.version);
  println("  source:     " + meta.source);
  println("  dir:        " + meta.dir);
  println("  main:       " + meta.main);
  println("  conditions: " + meta.conditions.join(", "));
  const deps = Object.keys(meta.dependencies);
  println("  deps:       " + (deps.length ? deps.join(", ") : "(none)"));
  return 0;
}
