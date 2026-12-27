/*
 * lib/cli/main.js — TGPM CLI dispatcher (main entry for the launcher).
 */
import { VERSION, LOCKFILE, MODULES_DIR, NODE_MODULES_DIR, MANIFEST } from "../constants.js";
import { println, warn, fail } from "../util/io.js";
import { cwd, join } from "../util/path.js";
import { isFile, isDir, readdir, writeText } from "../util/fs.js";
import { stableStringify } from "../util/json.js";
import { readManifest } from "../core/manifest.js";
import { readLockfile, writeLockfile } from "../core/lockfile.js";
import { parseArgs, resolveOpts } from "./args.js";
import { usage } from "./usage.js";
import { cmdInstall, cmdAdd, cmdRemove, cmdUpdate } from "./commands/install.js";
import { cmdResolve, cmdOutdated, cmdInfo } from "./commands/resolve.js";
import { cmdStore, cmdVerify, cmdGc, cmdLink } from "./commands/store.js";
import { cmdFetch, cmdPack } from "./commands/fetch.js";
import { cmdRun, cmdExec } from "./commands/run.js";
import { cmdInit, cmdDoctor, cmdVersion, cmdHelp } from "./commands/meta.js";
import { cmdCi, cmdHelper } from "./commands.js";

export function main(argv) {
  if (!argv) argv = typeof scriptArgs !== "undefined" ? scriptArgs.slice(1) : [];
  const args = parseArgs(argv);
  const cmd = args._.shift() || "help";
  try {
    switch (cmd) {
      case "install":
      case "i": return cmdInstall(args);
      case "add": return cmdAdd(args);
      case "fetch": return cmdFetch(args);
      case "init": return cmdInit(args);
      case "exec":
      case "x": return cmdExec(args);
      case "remove":
      case "rm":
      case "uninstall": return cmdRemove(args);
      case "update":
      case "upgrade": return cmdUpdate(args);
      case "resolve":
      case "ls": return cmdResolve(args);
      case "outdated": return cmdOutdated(args);
      case "info":
      case "view": return cmdInfo(args);
      case "verify": return cmdVerify(args);
      case "gc":
      case "prune": return cmdGc(args);
      case "link": return cmdLink(args);
      case "pack": return cmdPack(args);
      case "run": return cmdRun(args);
      case "store": return cmdStore(args);
      case "doctor": return cmdDoctor(args);
      case "ci": return cmdCi(argv.slice(1), cmdEnv());
      case "helper": return cmdHelper(argv.slice(1), cmdEnv());
      case "version":
      case "--version":
      case "-v": println(VERSION); return 0;
      case "help":
      case "--help":
      case "-h": return cmdHelp();
      default:
        warn("unknown command: " + cmd);
        usage();
        return 1;
    }
  } catch (e) {
    warn(e && e.message ? e.message : String(e));
    return 1;
  }
}

/**
 * Minimal kernel view for lib/cli/commands.js (ci/helper), which predates
 * the module split and needs a legacy-shaped kernel object.
 */
function cmdEnv() {
  return {
    cwd, join, isFile, isDir, readdir, writeText, stableStringify,
    readManifest, readLockfile, writeLockfile, println, warn, fail, usage, parseArgs, resolveOpts,
    constants: () => ({ LOCKFILE, MODULES_DIR, NODE_MODULES_DIR, MANIFEST }),
  };
}
