/*
 * lib/cli/commands/store.js — store, verify, gc, link commands.
 */
import { join, cwd } from "../../util/path.js";
import { println, fail } from "../../util/io.js";
import { isDir } from "../../util/fs.js";
import { readManifest } from "../../core/manifest.js";
import { storePaths } from "../../core/store.js";
import { storePackage } from "../../core/store.js";
import { verify as verifyApi } from "../../core/installer.js";
import { garbageCollect } from "../../core/lifecycle.js";
import { resolveOpts } from "../args.js";

export function cmdStore(args) {
  const opts = resolveOpts(args);
  const paths = storePaths(opts.home);
  println("home:   " + paths.home);
  println("store:  " + paths.store);
  println("cache:  " + paths.cache);
  println("global: " + paths.globalModules);
  println("bin:    " + paths.bin);
  println("index:  " + paths.index);
  return 0;
}

export function cmdVerify(args) {
  const opts = resolveOpts(args);
  const dir = cwd();
  const res = verifyApi(dir, opts);
  if (res.ok) {
    println("lockfile verified: all entries present in store");
    return 0;
  }
  for (const e of res.errors) println("  error: " + e);
  return 1;
}

export function cmdGc(args) {
  const opts = resolveOpts(args);
  const dry = !!args.flags.dryRun;
  const res = garbageCollect({ ...opts, root: cwd(), dryRun: dry });
  println("gc: removed=" + res.removed.length + " kept=" + res.kept.length + (dry ? " (dry run)" : ""));
  for (const e of res.removed) println("  removed " + e);
  return 0;
}

export function cmdLink(args) {
  const opts = resolveOpts(args);
  const dir = cwd();
  const manifest = readManifest(dir);
  const res = storePackage(dir, opts.home);
  println("linked " + manifest.name + "@" + manifest.version + " -> " + res.integrity);
  println("  " + res.storeDir);
  return 0;
}
