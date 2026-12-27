/*
 * lib/cli/commands/run.js — run and exec commands.
 */
import { join, cwd } from "../../util/path.js";
import { isDir, isFile, mkdirp, readdir } from "../../util/fs.js";
import { println, fail } from "../../util/io.js";
import { shell } from "../../util/shell.js";
import { readManifest } from "../../core/manifest.js";
import { resolveOpts } from "../args.js";

function findCommand(cmd, dirs) {
  const extensions = [".cmd", ".bat", ".exe", ""];
  for (const dir of dirs) {
    for (const ext of extensions) {
      const p = join(dir, cmd + ext);
      if (isFile(p)) return p;
    }
  }
  return null;
}

export function cmdRun(args) {
  const opts = resolveOpts(args);
  const dir = cwd();
  const manifest = readManifest(dir);
  const target = args._[0];
  if (!target) {
    const names = Object.keys(manifest.scripts || {});
    if (names.length === 0) {
      println("no scripts in manifest");
      return 0;
    }
    println("scripts:");
    for (const n of names) println("  " + n + " = " + manifest.scripts[n]);
    return 0;
  }
  const script = manifest.scripts && manifest.scripts[target];
  if (script === undefined) fail("no script \"" + target + "\" in manifest");
  return cmdExecNamespace({ _: [target], _rest: args._.slice(1), flags: args.flags, options: args.options });
}

export function cmdExec(args) {
  return cmdExecNamespace(args);
}

function cmdExecNamespace(args) {
  const opts = resolveOpts(args);
  const dir = cwd();
  const first = args._[0];
  const rest = args._rest || args._.slice(1);

  /* `run` looks through manifest scripts first, PATH/bins after. */
  let found = null;
  const binDirs = [join(dir, "node_modules", ".bin"), join(dir, "mochi_modules", ".bin")];
  for (const bd of binDirs) {
    if (!isDir(bd)) continue;
    for (const name of readdir(bd)) {
      const stem = name.replace(/\.[^.]+$/, "");
      if (stem === first) { found = join(bd, name); break; }
    }
    if (found) break;
  }
  if (!found) found = findCommand(first, []);

  let command, argStr;
  if (found) {
    command = shell('"' + found + '" ' + rest.map(shellQuote).join(" "));
  } else {
    command = shell(first + " " + rest.map(shellQuote).join(" "));
  }
  return command.code || 0;
}

function shellQuote(s) {
  return /^[a-zA-Z0-9._\-\/\\:@=%]+$/.test(s) ? s : '"' + s.replace(/"/g, '\\"') + '"';
}
