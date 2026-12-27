/*
 * lib/cli/commands/fetch.js — fetch and pack commands.
 */
import { join, cwd, basename, dirname } from "../../util/path.js";
import { isDir, isFile, mkdirp, readdir, rmrf, readBytes, writeBytes } from "../../util/fs.js";
import { println, fail } from "../../util/io.js";
import { shell, cdCmd } from "../../util/shell.js";
import { sha256Hex } from "../../core/integrity.js";
import { readManifest } from "../../core/manifest.js";
import { sourceSpec, fetchPackage } from "../../core/resolver.js";
import { storePaths } from "../../core/store.js";
import { resolveOpts } from "../args.js";
import { treeHash } from "../../core/store.js";

export function cmdFetch(args) {
  const opts = resolveOpts(args);
  const spec = args._[0];
  if (!spec) fail("fetch requires <url|tgz>");
  const dir = cwd();
  const pkg = fetchPackage(spec, { ...opts, baseDir: dir });
  println("fetched " + pkg.name + "@" + pkg.version);
  println("  archive: " + pkg.archive);
  println("  dir:     " + pkg.dir);
  return 0;
}

export function cmdPack(args) {
  const opts = resolveOpts(args);
  const dir = cwd();
  const manifest = readManifest(dir);
  const out = join(dir, manifest.name + "-" + manifest.version + ".tgz");
  rmrf(out);
  const ex = [".git", ".hg", ".svn", "node_modules", "mochi_modules",
              ".takegawa", basename(out)];
  const exArgs = ex.map((e) => ' --exclude="' + e + '"').join('');
  /* tar into a temp file OUTSIDE the package dir: archiving `.` while
     writing the tgz into `.` makes GNU tar abort with
     'file changed as we read it'. */
  const tmpOut = join(dirname(dir), ".tgpm-pack-" + Date.now() + ".tgz");
  const tmpBase = basename(tmpOut);
  let res = shell(cdCmd(dirname(dir), 'tar -czf "' + tmpBase + '"' + exArgs +
    ' --exclude=".tgpm-pack-*" -C "' + basename(dir) + '" .'));
  if (!res.ok || !isFile(tmpOut)) {
    rmrf(tmpOut);
    fail("pack failed: " + res.out);
  }
  writeBytes(out, readBytes(tmpOut));
  rmrf(tmpOut);
  if (!res.ok) fail("pack failed: " + res.out);
  const bytes = readBytes(out);
  const sha = sha256Hex(bytes || new Uint8Array(0));
  println("packed " + manifest.name + "@" + manifest.version);
  println("  " + out + "  (" + bytes.length + " bytes, sha256=" + sha + ")");
  return 0;
}
