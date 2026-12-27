#!/usr/bin/env node
// Entry gabungan @mochi x alat. Node: npx @mochi/cli <alat> [args]
// MBJS: mbjs bin/mochi.js <alat> [args]. Resolve alat nyata dari
// $MOCHI_TOOLS_ROOT, ~/uploads, atau folder saudara repo ini.
import { existsSync, readFileSync } from "node:fs";
import { homedir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { spawnSync } from "node:child_process";

const here = dirname(fileURLToPath(import.meta.url));
const ALAT = JSON.parse(readFileSync(join(here, "..", "tools.json"), "utf8"));
const roots = [process.env.MOCHI_TOOLS_ROOT, join(homedir(), "uploads"),
  resolve(here, "..", "..", ".."), process.cwd()].filter(Boolean);

export function resolveAlat(cmd) {
  const spec = ALAT[cmd]; if (!spec) return null;
  for (const root of roots) {
    const entry = join(root, spec.dir, spec.entry);
    if (existsSync(entry)) return { ...spec, root, entry };
  }
  return { ...spec, root: null, entry: null };
}

const [cmd, ...rest] = process.argv.slice(2);
if (!cmd || cmd === "--help") {
  console.log("mochi <alat> [args]\nAlat: " +
    Object.entries(ALAT).map(([k, v]) => `${k} (${v.label}, pin ${v.pin} v${v.version})`).join(", "));
  console.log("Modul library: import '@mochi:fs' / '@mochi/fs' / 'node:fs'");
} else if (!ALAT[cmd]) {
  console.error("alat tidak dikenal: " + cmd); process.exit(1);
} else {
  const found = resolveAlat(cmd);
  if (!found.entry) {
    console.error(`mochi ${cmd}: tidak ketemu di ${roots.join(", ")} — set MOCHI_TOOLS_ROOT`);
    process.exit(2);
  }
  if (process.env.MOCHI_CLI_DRY_RUN) {
    console.log(`mochi ${cmd}: ${found.entry} (pin ${found.pin} v${found.version})`);
    process.exit(0);
  }
  const r = spawnSync(process.execPath, [found.entry, ...rest], { stdio: "inherit" });
  process.exit(r.status ?? 1);
}
