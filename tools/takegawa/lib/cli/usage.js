/*
 * lib/cli/usage.js — CLI usage/help text for TGPM.
 */
import { VERSION } from "../constants.js";
import { println } from "../util/io.js";

export function usage() {
  println("Takegawa TGPM " + VERSION + " — the MochiBerry package manager");
  println("");
  println("usage: takegawa <command> [options]");
  println("");
  println("commands:");
  println("  install [pkg]      install dependencies (or add pkg)");
  println("  add <pkg>[@range]  add a dependency and install");
  println("  fetch <url|tgz>    download/extract a package into the cache");
  println("  init [--mochi]     create package.json (+ mochi.json) in this directory");
  println("  exec <cmd...>      run a command with package bin directories on PATH");
  println("  remove <pkg>       remove a dependency and its link");
  println("  update             re-resolve against the newest allowed versions");
  println("  resolve            print the resolved dependency tree");
  println("  outdated           list dependencies with newer allowed versions");
  println("  info <pkg>         show resolved package metadata");
  println("  verify             verify the lockfile against the global store");
  println("  gc                 remove unreferenced entries from the global store");
  println("  link               link the current package into the store");
  println("  pack               pack the current package (tgpm tarball)");
  println("  run <script>       run a script from the manifest");
  println("  store              print global store locations");
  println("  ci                 install exactly what package-lock.json pins");
  println("  helper             mochi.json sidecar housekeeping (sync-node-modules)");
  println("  doctor             environment / manifest / legacy-file checks");
  println("  version            print the version");
  println("  help               show this help");
  println("");
  println("options:");
  println("  -g, --global       operate on the global store");
  println("  --node-modules     copy into node_modules instead of linking");
  println("  --copy             alias for --node-modules");
  println("  --production       skip devDependencies");
  println("  --frozen-lockfile  fail instead of updating the lockfile");
  println("  --update           ignore the lockfile and re-resolve");
  println("  --registry <dir>   use <dir> as the package registry");
  println("  --home <dir>       override TAKEGAWA_HOME");
  println("  --conditions <c>   comma-separated export conditions");
}
