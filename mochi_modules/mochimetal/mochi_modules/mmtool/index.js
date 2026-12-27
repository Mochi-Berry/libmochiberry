/*
 * mochimetal — mochi_modules/mmtool  (layer 2 of the two-layer layout)
 *
 * Layer 1 (node_modules/mochimetal) is pure JS: parsers, emitters, drivers.
 * Layer 2 is this: the NATIVE half — the host toolchain itself.
 *
 * mbjs cannot compile anything by itself, and its PATH is missing both
 * System32 and the compiler bin, so "where does the toolchain live on this
 * host" is a policy question the native layer owns, while the bounded walk and
 * the --version proof belong to layer 1 (src/tools.js, which is the only place
 * that must get discovery right).  This plugin owns the ROOT LIST and hands it
 * to that walker.
 *
 * Do NOT re-implement discovery here.  An earlier version guessed a bin
 * directory from the package folder name and found nothing on this host,
 * because the real toolchain sits at
 * <WinGet Packages>/<pkg>/mingw64/bin rather than <pkg>/bin.  Delegating keeps
 * one source of truth and makes this testable.
 */
import * as util from '../../node_modules/mochimetal/src/util.js';
import { setExtraRoots, capabilities } from '../../node_modules/mochimetal/src/tools.js';

/* where to look, in addition to layer 1's env-derived roots.  Paths that do
   not exist on this host are harmless: the walker filters them out.
   The AVR cross toolchain is a ROOT of its own: layer 1's walk only records
   directories that CONTAIN a marker, and the avr bin holds avr-gcc.exe /
   avr-ld.exe — never the host's gcc.exe — so without naming it here the
   cross compiler stays invisible. */
export const SEARCH_ROOTS = [
  'C:/Users/Administrator/AppData/Local/Microsoft/WinGet/Packages',
  'C:/Users/Administrator/AppData/Local/xtool/avr-gcc-16.1.0-x64-windows/bin',
  'C:/mingw64', 'C:/msys64', 'C:/tools/mingw64',
  'C:/Program Files/mingw64', 'C:/Program Files/NASM', 'C:/tools/nasm',
];

/** cross-compiler prefixes this host is known to carry, with the root that
 *  holds them.  Used by the controller builds (AVR / ARM / RISC-V boards). */
export const CROSS_ROOTS = [
  { isa: 'avr', root: 'C:/Users/Administrator/AppData/Local/xtool/avr-gcc-16.1.0-x64-windows/bin' },
];

/** register the native root policy, then report what layer 1 can now see */
export function probeAll() {
  setExtraRoots(SEARCH_ROOTS);
  const c = capabilities();
  const out = {};
  const flags = {};
  for (const key of ['cc', 'nasm', 'gas', 'ld', 'ar', 'objdump', 'objcopy']) {
    const v = c[key];
    if (!v) continue;
    /* layer 1 reports real paths for cc/nasm and plain booleans for the
       binutils; only entries with a path are usable here */
    if (typeof v === 'object' && v.path) out[key] = v;
    else flags[key] = !!v;
  }
  return { engine: c.engine, tools: out, flags, count: Object.keys(out).length };
}

/** {name: absolutePath} — the shape the JS layer passes to a spawner */
export function locate() {
  const out = {};
  for (const [k, v] of Object.entries(probeAll().tools)) out[k] = v.path;
  return out;
}

/** prove one executable really runs (the DEAD-stub check) and read its banner */
export function verify(path) {
  if (!util.fileExists(path)) return null;
  const r = util.spawnArgs(path, ['--version']);
  const text = String(r.combined || r.stdout || '');
  if (/is not recognized|cannot find|could not open|Access is denied|not a valid/i.test(text)) return null;
  return { path, banner: (text.split('\n').filter(Boolean)[0] || '').trim().slice(0, 120) };
}

/** the cross compilers this host can see, by prefix — real paths, proven */
export function crossTools() {
  probeAll();
  const c = capabilities();
  const out = {};
  for (const [k, v] of Object.entries(c.cross || {})) {
    if (v && v.path && v.banner) out[k] = { path: v.path, banner: v.banner };
  }
  return out;
}

/** the guarantee layer 2 exists for: every tool resolves to an absolute path */
export function absoluteOnly() {
  const out = locate();
  const bad = [];
  for (const [k, p] of Object.entries(out)) if (!util.isAbsolute(p)) bad.push(k);
  return { ok: bad.length === 0, all: out, bad };
}

export default { SEARCH_ROOTS, CROSS_ROOTS, probeAll, locate, verify, crossTools, absoluteOnly };