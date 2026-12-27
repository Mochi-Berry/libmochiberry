/*
 * lib/cli/commands/meta.js — init, doctor, version, help commands.
 */
import { MANIFEST, MOCHI_MANIFEST, MODULES_DIR, NODE_MODULES_DIR,
         LEGACY_MANIFEST, LEGACY_LOCKFILE, LEGACY_MODULES_DIR } from "../../constants.js";
import { join, cwd, resolvePath } from "../../util/path.js";
import { isFile, isDir, writeText, mkdirp } from "../../util/fs.js";
import { println, warn } from "../../util/io.js";
import { stableStringify } from "../../util/json.js";
import { VERSION } from "../../constants.js";
import { usage } from "../usage.js";
import { readManifest } from "../../core/manifest.js";

export function cmdInit(args) {
  const dir = cwd();
  const pkgPath = join(dir, MANIFEST);
  if (isFile(pkgPath)) {
    warn(MANIFEST + " already exists in " + dir + " (not overwritten)");
    return 1;
  }
  const name = basenameOf(dir);
  const manifest = {
    name,
    version: "0.1.0",
    description: "",
    type: "module",
    main: "index.js",
    license: "MIT",
    dependencies: {},
  };
  mkdirp(dir);
  writeText(pkgPath, stableStringify(manifest) + "\n");
  println("created " + MANIFEST + " (" + name + "@0.1.0)");
  if (args.flags.mochi) {
    const mochiPath = join(dir, MOCHI_MANIFEST);
    const mochi = {
      kind: "project",
      $comment: "MochiBerry project manifest — resolved by the MochiBerry runtime",
      entry: { mbjs: "./index.mjs", default: "./index.js" },
      engines: { mochiberry: ">=0.1.0" },
    };
    writeText(mochiPath, stableStringify(mochi) + "\n");
    println("created " + MOCHI_MANIFEST);
  }
  return 0;
}

function basenameOf(p) {
  const s = String(p).replace(/[\\/]+$/, "");
  const i = s.lastIndexOf("/") >= 0 ? Math.max(s.lastIndexOf("/"), s.lastIndexOf("\\")) : -1;
  return i >= 0 ? s.slice(i + 1) : s;
}

export function cmdDoctor(args) {
  let problems = 0;
  const dir = cwd();

  if (!isFile(join(dir, MANIFEST))) {
    warn("no " + MANIFEST + " in " + dir);
    problems++;
  }

  const names = [
    [LEGACY_MANIFEST, "rename to " + MANIFEST + " and move the tgpm block into it"],
    [LEGACY_LOCKFILE, "rename to package-lock.json and run install"],
    [LEGACY_MODULES_DIR, "rename to " + MODULES_DIR],
  ];
  for (const [file, how] of names) {
    const p = join(dir, file);
    if (isFile(p) || isDir(p)) {
      warn("legacy " + file + ": " + how);
    }
  }

  for (const d of [MODULES_DIR, NODE_MODULES_DIR]) {
    const p = join(dir, d);
    if (isDir(p)) println("found " + d + "/ (" + d + " used)");
  }

  if (problems === 0) println("doctor: everything looks fine");
  else println("doctor: " + problems + " problem(s)");
  return problems ? 1 : 0;
}

export function cmdVersion() {
  println(JSON.stringify({ name: "takegawa", version: VERSION, manager: "tgpm" }, null, 2));
  return 0;
}

export function cmdHelp() {
  usage();
  return 0;
}
