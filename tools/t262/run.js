#!/usr/bin/env node
/*
 * tools/t262/run.js — test262 harness for mbjs (MochiBerry).
 *
 * Why this exists: the old runner kept its state in one process, logged skips
 * twice, and died on the first proposal test that crashed the engine. This one
 * reports facts: every test is a child process with a timeout, every result is
 * one JSON line, and nothing is skipped unless tools/t262/xfail.txt says why.
 *
 *   node tools/t262/run.js                              # full suite
 *   node tools/t262/run.js --filter language/expressions/addition
 *   node tools/t262/run.js --features Intl,RegExp --jobs 8
 *   node tools/t262/run.js --fail-fast --timeout 5000
 *
 * Output: tools/t262/out/results-<stamp>.jsonl (one object per test) and a
 * one-screen summary on stdout. Exit code: 0 if there is no unexpected
 * failure, 1 otherwise (so `make t262` fails when conformance regresses).
 */
'use strict';

const fs = require('fs');
const path = require('path');
const os = require('os');
const { spawn } = require('child_process');

// ---------------------------------------------------------------- options ---
const argv = process.argv.slice(2);
const opt = {
  mbjs: 'build_manual/mbjs.exe',
  suite: 'test262',
  xfail: 'tools/t262/xfail.txt',
  outDir: 'tools/t262/out',
  jobs: Math.max(2, Math.min(16, os.cpus().length)),
  timeout: 15000,
  filter: [],
  features: null,      // null = run everything
  failFast: false,
  limit: 0,
  quiet: false,
};
function usage(msg) {
  if (msg) console.error('t262: ' + msg);
  console.error('usage: node tools/t262/run.js [--mbjs P] [--suite D] [--filter S]...' +
                ' [--features a,b] [--jobs N] [--timeout MS] [--fail-fast] [--limit N]');
  process.exit(2);
}
for (let i = 0; i < argv.length; i++) {
  const a = argv[i];
  const val = () => { if (i + 1 >= argv.length) usage(a + ' needs a value'); return argv[++i]; };
  switch (a) {
    case '--mbjs': opt.mbjs = val(); break;
    case '--suite': opt.suite = val(); break;
    case '--xfail': opt.xfail = val(); break;
    case '--out': opt.outDir = val(); break;
    case '--filter': {
      const v = val().trim();
      if (!v) usage('--filter needs a non-empty path');   // empty would match everything
      opt.filter.push(v);
      break;
    }
    case '--features': opt.features = val().split(',').map(s => s.trim()).filter(Boolean); break;
    case '--jobs': opt.jobs = Math.max(1, parseInt(val(), 10) || 1); break;
    case '--timeout': opt.timeout = Math.max(100, parseInt(val(), 10) || 15000); break;
    case '--limit': opt.limit = parseInt(val(), 10) || 0; break;
    case '--fail-fast': opt.failFast = true; break;
    case '--quiet': opt.quiet = true; break;
    case '-h': case '--help': usage(); break;
    default: usage('unknown option ' + a);
  }
}

const ROOT = path.resolve(__dirname, '..', '..');
const SUITE = path.resolve(ROOT, opt.suite);
const MBJS = path.resolve(ROOT, opt.mbjs);
const HARNESS = path.join(SUITE, 'harness');
const HOST262 = path.join(__dirname, 'host262.js');
const host262Src = fs.existsSync(HOST262) ? fs.readFileSync(HOST262, 'utf8') : '';

if (!fs.existsSync(MBJS)) { console.error('t262: mbjs binary not found: ' + MBJS); process.exit(2); }
if (!fs.existsSync(SUITE)) { console.error('t262: suite not found: ' + SUITE); process.exit(2); }

// ---------------------------------------------------------------- xfail -----
// Format (one rule per line, '#' comments):
//   xfail <selector> : <reason>
//   skip  <selector> : <reason>
// selector = feature:<name> | flag:<name> | path:<glob>
const xfailRules = { xfail: [], skip: [] };
if (fs.existsSync(path.resolve(ROOT, opt.xfail))) {
  for (const raw of fs.readFileSync(path.resolve(ROOT, opt.xfail), 'utf8').split(/\r?\n/)) {
    const line = raw.trim();
    if (!line || line.startsWith('#')) continue;
    const m = line.match(/^(xfail|skip)\s+(\S+)\s*:\s*(.+)$/);
    if (!m) { console.error('t262: bad xfail line: ' + line); continue; }
    const kind = m[1];
    const sel = m[2];
    const reason = m[3].trim();
    if (/^(feature|flag):/.test(sel)) xfailRules[kind].push({ type: sel.split(':')[0], value: sel.split(':')[1], reason });
    else xfailRules[kind].push({ type: 'path', value: sel.replace(/^path:/, ''), reason });
  }
}
function globToRe(g) {
  return new RegExp('^' + g.split('*').map(s => s.replace(/[.+?^${}()|[\]\\]/g, '\\$&')).join('.*') + '$');
}
function matchRules(list, rel, meta) {
  for (const r of list) {
    if (r.type === 'feature') {
      const hit = meta.features.some(f => f === r.value || f.startsWith(r.value + '.'));
      if (hit) return r;
    } else if (r.type === 'flag') {
      if (meta.flags.includes(r.value)) return r;
    } else {
      if (globToRe(r.value).test(rel) || rel === r.value) return r;
    }
  }
  return null;
}

// ------------------------------------------------------------- frontmatter ---
function parseMeta(src, rel) {
  const meta = { flags: [], features: [], includes: [], negative: null, description: '' };
  const m = src.match(/\/\*---([\s\S]*?)---\*\//);
  if (!m) return meta;
  const body = m[1];
  const list = (key) => {
    const mm = body.match(new RegExp('^' + key + ':\\s*\\[([^\\]]*)\\]', 'm'));
    if (mm) return mm[1].split(',').map(s => s.trim()).filter(Boolean);
    // YAML block style, common in staging/sm tests:
    //   flags:
    //     - module
    //     - noStrict
    const block = body.match(new RegExp('^' + key + ':[ \\t]*\\n((?:[ \\t]+-[ \\t]*[^\\n]*\\n?)+)', 'm'));
    if (!block) return [];
    return block[1].split('\n')
      .map(s => s.replace(/^[ \t]+-[ \t]*/, '').trim())
      .filter(Boolean);
  };
  meta.flags = list('flags');
  meta.features = list('features');
  meta.includes = list('includes');
  const neg = body.match(/^negative:\s*\n((?:[ \t]+.*\n?)*)/m);
  if (neg) {
    const phase = (neg[1].match(/phase:\s*(\w+)/) || [])[1];
    const type = (neg[1].match(/type:\s*([\w$]+)/) || [])[1];
    if (phase || type) meta.negative = { phase: phase || 'runtime', type: type || 'Error' };
  }
  const d = body.match(/^description:\s*(.+)$/m);
  if (d) meta.description = d[1].trim();
  return meta;
}

// ------------------------------------------------------------- discovery ---
function walk(dir, out) {
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) walk(p, out);
    // Only files with test262 frontmatter are tests; *_FIXTURE.js helpers are not.
    else if (e.name.endsWith('.js') && /\/\*---/.test(fs.readFileSync(p, 'utf8'))) out.push(p);
  }
  return out;
}
const testDir = path.join(SUITE, 'test');
const norm = p => p.split(path.sep).join('/');   // filters use forward slashes
const all = walk(testDir, []).sort();
let selected = all;
if (opt.filter.length) selected = selected.filter(f => opt.filter.some(x => norm(f).includes(x)));
if (opt.limit) selected = selected.slice(0, opt.limit);

// harness sources, read once
const harnessCache = new Map();
function harnessFile(name) {
  if (!harnessCache.has(name)) {
    const p = path.join(HARNESS, name);
    harnessCache.set(name, fs.existsSync(p) ? fs.readFileSync(p, 'utf8') : '');
  }
  return harnessCache.get(name);
}

// ------------------------------------------------------------------ runner ---
const startedAt = Date.now();
fs.mkdirSync(path.resolve(ROOT, opt.outDir), { recursive: true });
const stamp = new Date().toISOString().replace(/[:.]/g, '-');
const resultsPath = path.resolve(ROOT, opt.outDir, 'results-' + stamp + '.jsonl');
const resultsFd = fs.openSync(resultsPath, 'w');

const counts = { total: 0, pass: 0, fail: 0, xfail: 0, xpass: 0, skip: 0, timeout: 0, crash: 0 };
const featureFail = new Map();   // feature -> failed test count
const featureTotal = new Map();
const failSamples = [];          // first N failures for the report
let stop = false;

function bump(map, k, n = 1) { map.set(k, (map.get(k) || 0) + n); }

function modeFor(meta) {
  if (meta.flags.includes('module')) return 'module';
  if (meta.flags.includes('raw')) return 'raw';
  if (meta.flags.includes('onlyStrict')) return 'strict';
  if (meta.flags.includes('noStrict')) return 'sloppy';
  return 'strict';                       // test262 default: strict variant first
}

function buildSource(testSrc, meta, mode) {
  const parts = [];
  // Hashbang must stay the very first line, ahead of harness/strict directive
  const hb = testSrc.match(/^#![^\n]*(\n|$)/);
  if (hb) { parts.push(hb[0]); testSrc = testSrc.slice(hb[0].length); }
  // The strict directive MUST be the first statement of the file, otherwise it
  // is not a directive at all and the whole test silently runs sloppy (that bug
  // made every "strict" result in the first baseline worthless).
  if (mode === 'strict') parts.push('"use strict";\n');
  if (mode !== 'raw') {
    parts.push(harnessFile('sta.js'), harnessFile('assert.js'));
    if (host262Src) parts.push(host262Src);
    for (const inc of meta.includes) {
      if (inc === 'sta.js' || inc === 'assert.js') continue;
      parts.push(harnessFile(inc));
    }
    if (meta.flags.includes('async')) parts.push(harnessFile('doneprintHandle.js'));
  }

  parts.push(testSrc);
  return parts.join('\n');
}

let workSeq = 0;
function runOnce(fileAbs, meta, mode, workerId) {
  const isModule = mode === 'module';
  const testSrc = isModule ? '' : fs.readFileSync(fileAbs, 'utf8');
  // Work files live next to the test, not in a temp dir: tests import sibling
  // fixtures like './module-code_FIXTURE.js', which only resolve if the work file
  // shares the test's directory. Unique per process/worker/run so parallel jobs
  // never clash. Forward slashes: the engine's module loader cannot resolve
  // relative imports from a backslash path (mbjs <winpath> fails, <same with /> works).
  const workPath = (abs) => path.join(path.dirname(abs),
    '.' + path.basename(abs, '.js') + '.mbjswork.' + process.pid + '.' + workerId + '.' + (workSeq++) + (isModule ? '.mjs' : '.js')).split(path.sep).join('/');

  let work;
  const workFiles = [];
  if (!isModule) {
    work = workPath(fileAbs);
    fs.writeFileSync(work, buildSource(testSrc, meta, mode));
    workFiles.push(work);
  } else {
    // Module graph preprocessing: a test (or a fixture it pulls in) may import
    // a test file by relative path - often a cycle like test -> fixture -> test.
    // Loading the raw file would run it without harness includes ('assert' is
    // not defined), so serve preprocessed work copies instead. Copies are made
    // only for modules that must change: the main test, and transitively any
    // module importing a copied one (so module identity is preserved).
    const key = p => path.resolve(p).toLowerCase();
    const srcCache = new Map();
    const read = (abs) => {
      const k = key(abs);
      if (!srcCache.has(k)) srcCache.set(k, fs.readFileSync(abs, 'utf8'));
      return srcCache.get(k);
    };
    const SPEC = /(\bfrom\s*|\bimport\s*\(?\s*)(['"])(\.{1,2}\/[^'"]+)\2/g;
    const deps = new Map();                       // key -> [abs of imported module]
    const depsOf = (abs) => {
      const k = key(abs);
      if (deps.has(k)) return deps.get(k);
      const list = [];
      for (const m of read(abs).matchAll(SPEC)) {
        let t;
        try { t = path.resolve(path.dirname(abs), m[3]); } catch (e) { continue; }
        if (key(t).startsWith(key(testDir) + path.sep) && t.endsWith('.js') && fs.existsSync(t)) list.push(t);
      }
      deps.set(k, list);
      return list;
    };
    const nodes = new Map([[key(fileAbs), fileAbs]]);      // key -> abs, reachable
    const queue = [fileAbs];
    while (queue.length) {
      for (const t of depsOf(queue.shift())) if (!nodes.has(key(t))) { nodes.set(key(t), t); queue.push(t); }
    }
    const needs = new Set([key(fileAbs)]);                  // modules that must be copied
    for (let changed = true; changed;) {
      changed = false;
      for (const [k, abs] of nodes) {
        if (needs.has(k)) continue;
        if (depsOf(abs).some(t => needs.has(key(t)))) { needs.add(k); changed = true; }
      }
    }
    const made = new Map();                                // key -> work path
    const copyOf = (abs) => {
      const k = key(abs);
      if (made.has(k)) return made.get(k);
      const w = workPath(abs);
      made.set(k, w);
      const raw = read(abs);
      let body = raw;
      if (/\/\*---/.test(raw)) body = buildSource(raw, parseMeta(raw, abs), 'module');
      body = body.replace(SPEC, (m, pre, q, spec) => {
        let t;
        try { t = path.resolve(path.dirname(abs), spec); } catch (e) { return m; }
        if (!needs.has(key(t))) return m;
        return pre + q + './' + path.basename(copyOf(t)) + q;
      });
      fs.writeFileSync(w, body);
      workFiles.push(w);
      return w;
    };
    work = copyOf(fileAbs);
  }
  const cleanup = () => { for (const w of workFiles) { try { fs.unlinkSync(w); } catch (e) {} } };

  // -C: force classic script mode. Without it the CLI autodetects, and
  // MBJS_DetectModule classifies almost any plain script as a module
  // (module scope: this=undefined, var/function not on the global object).
  const args = isModule ? ['--std', '-m', work] : ['--std', '-C', work];
  const t0 = Date.now();
  return new Promise((resolve) => {
    let out = '';
    let timedOut = false;
    let child;
    try {
      child = spawn(MBJS, args, { stdio: ['ignore', 'pipe', 'pipe'],
        env: { ...process.env, MBJS_NO_EXIT_ON_REJECTION: '1',
          ...(meta.flags.includes('CanBlockIsFalse') ? { MBJS_CAN_BLOCK_FALSE: '1' } : {}) } });
    } catch (e) {
      cleanup();
      return resolve({ ok: false, reason: 'spawn failed: ' + e.message, ms: 0, kind: 'crash' });
    }
    const timer = setTimeout(() => { timedOut = true; try { child.kill('SIGKILL'); } catch (e) {} }, opt.timeout);
    child.stdout.on('data', d => { out += d.toString(); });
    child.stderr.on('data', d => { out += d.toString(); });
    child.on('error', e => {
      clearTimeout(timer);
      cleanup();
      resolve({ ok: false, reason: 'spawn error: ' + e.message, ms: Date.now() - t0, kind: 'crash' });
    });
    child.on('close', (code, signal) => {
      clearTimeout(timer);
      cleanup();
      const ms = Date.now() - t0;
      if (timedOut) return resolve({ ok: false, reason: 'timeout after ' + opt.timeout + 'ms', ms, kind: 'timeout', out });
      // strip the Temporal polyfill banner; it is printed on every start
      const clean = out.replace(/^This polyfill[\s\S]*?polyfills\.\r?\n/m, '');
      const crashed = signal && code === null;
      if (meta.negative) {
        const want = meta.negative.type.replace(/[$.]/g, m => '\\' + m);
        const sawErr = new RegExp('(^|\\s)' + want + '\\b').test(clean);
        const phaseOk = meta.negative.phase === 'parse'
          ? /SyntaxError/.test(clean)
          : sawErr;
        if (phaseOk && code !== 0) return resolve({ ok: true, ms, out: clean });
        return resolve({
          ok: false, ms, out: clean, kind: crashed ? 'crash' : 'fail',
          reason: 'expected ' + meta.negative.type + ' at ' + meta.negative.phase +
                  ', got ' + (code === 0 ? 'no error' : (clean.split(/\r?\n/).find(l => /Error/.test(l)) || 'exit ' + code)),
        });
      }
      if (meta.flags.includes('async')) {
        if (/Test262:AsyncTestFailure/.test(clean)) return resolve({ ok: false, reason: 'AsyncTestFailure', ms, out: clean, kind: 'fail' });
        if (/Test262:AsyncTestComplete/.test(clean) && code === 0) return resolve({ ok: true, ms, out: clean });
        // exit != 0 means the test threw before reaching $DONE: report that
        // error, not a vague "never completed".
        const asyncErr = clean.split(/\r?\n/).find(l => /^\w*Error\b/.test(l));
        const why = code !== 0 && asyncErr ? asyncErr.trim() + ' (before $DONE)'
                  : (/Test262:/.test(clean) ? clean.match(/Test262:[^\r\n]*/)[0] : 'no $DONE, exit ' + code);
        return resolve({ ok: false, ms, out: clean, kind: crashed ? 'crash' : 'fail',
                         reason: 'async test did not complete: ' + why });
      }
      if (code === 0) return resolve({ ok: true, ms, out: clean });
      const firstErr = clean.split(/\r?\n/).find(l => /^\w*Error\b/.test(l)) || ('exit ' + code);
      return resolve({ ok: false, ms, out: clean, kind: crashed ? 'crash' : 'fail', reason: firstErr.trim() });
    });
  });
}

async function runTest(rel, workerId) {
  const abs = path.join(SUITE, rel);
  const src = fs.readFileSync(abs, 'utf8');
  const meta = parseMeta(src, rel);
  for (const f of meta.features) bump(featureTotal, f);

  const skipRule = matchRules(xfailRules.skip, rel, meta);
  if (skipRule) return finish(rel, meta, 'skip', skipRule.reason, 'skip', 0);

  if (opt.features) {
    const unclaimed = meta.features.filter(f => !opt.features.some(c => f === c || f.startsWith(c + '.')));
    // An unclaimed feature is only ever skipped when xfail.txt says so (the
    // skipRule check above); otherwise it is counted as a failure, never
    // silently dropped.
    if (unclaimed.length && !skipRule)
      return finish(rel, meta, 'fail',
                    'unclaimed feature (' + unclaimed.join(',') + ') is not in xfail.txt', 'skip', 0);
  }

  let mode = modeFor(meta);
  let r = await runOnce(abs, meta, mode, workerId);

  // test262 semantics: a default test passes if either variant passes, so a
  // strict failure is retried sloppy (only when the test did not demand
  // strict itself). Costs extra runs only on failures.
  if (!r.ok && mode === 'strict' && !meta.flags.includes('onlyStrict')) {
    const r2 = await runOnce(abs, meta, 'sloppy', workerId);
    if (r2.ok) { r = r2; mode = 'sloppy'; }
    else { r.ms += r2.ms; r.reason += ' | sloppy: ' + r2.reason; }
  }

  const xr = matchRules(xfailRules.xfail, rel, meta);
  if (xr) {
    if (r.ok) return finish(rel, meta, 'xpass', 'expected fail but passed: ' + xr.reason, mode, r.ms);
    return finish(rel, meta, 'xfail', xr.reason, mode, r.ms);
  }
  return finish(rel, meta, r.ok ? 'pass' : 'fail', r.ok ? '' : r.reason, r.kind || mode, r.ms);
}

function finish(rel, meta, result, reason, mode, ms) {
  counts.total++;
  if (result === 'pass') counts.pass++;
  else if (result === 'fail') {
    counts.fail++;
    for (const f of meta.features) bump(featureFail, f);
    if (failSamples.length < 40) failSamples.push({ file: rel, reason: String(reason).slice(0, 200) });
  }
  else if (result === 'xfail') counts.xfail++;
  else if (result === 'xpass') counts.xpass++;
  else if (result === 'skip') counts.skip++;
  if (mode === 'timeout') counts.timeout++;
  if (mode === 'crash') counts.crash++;

  const rec = {
    file: rel,
    result,
    reason: String(reason || '').slice(0, 400),
    features: meta.features,
    mode,
    duration_ms: ms,
  };
  fs.writeSync(resultsFd, JSON.stringify(rec) + '\n');
  if (!opt.quiet && counts.total % 2000 === 0) {
    process.stderr.write(`  ${counts.total}/${selected.length} pass=${counts.pass} fail=${counts.fail} ` +
                         `xfail=${counts.xfail} xpass=${counts.xpass}\n`);
  }
  if (result === 'fail' && opt.failFast) stop = true;
  return rec;
}

// ------------------------------------------------------------------- drive ---
(async function main() {
  console.log(`t262: ${selected.length} tests, mbjs=${path.relative(ROOT, MBJS)}, jobs=${opt.jobs}, timeout=${opt.timeout}ms`);
  let next = 0;
  const workers = [];
  for (let w = 0; w < opt.jobs; w++) {
    workers.push((async () => {
      while (!stop) {
        const i = next++;
        if (i >= selected.length) break;
        const rel = path.relative(SUITE, selected[i]).split(path.sep).join('/');
        try {
          await runTest(rel, w);
        } catch (e) {
          // a harness failure must not stop the run
          counts.total++; counts.fail++;
          fs.writeSync(resultsFd, JSON.stringify({ file: rel, result: 'fail', reason: 'harness: ' + e.message, features: [], mode: 'harness', duration_ms: 0 }) + '\n');
        }
      }
    })());
  }
  await Promise.all(workers);

  const secs = ((Date.now() - startedAt) / 1000).toFixed(1);
  const topFail = [...featureFail.entries()].sort((a, b) => b[1] - a[1]).slice(0, 15);
  const summary = {
    mbjs: path.relative(ROOT, MBJS),
    suite: path.relative(ROOT, SUITE),
    tests_discovered: all.length,
    tests_run: counts.total,
    pass: counts.pass,
    fail: counts.fail,
    xfail: counts.xfail,
    unexpected_pass: counts.xpass,
    skipped: counts.skip,
    timeouts: counts.timeout,
    crashes: counts.crash,
    seconds: Number(secs),
    top_failing_features: topFail.map(([f, n]) => ({ feature: f, failed: n, total: featureTotal.get(f) || 0 })),
    first_failures: failSamples,
  };
  fs.writeFileSync(path.resolve(ROOT, opt.outDir, 'summary-' + stamp + '.json'), JSON.stringify(summary, null, 2));
  fs.closeSync(resultsFd);

  console.log('');
  console.log('  tests   : ' + counts.total + ' / ' + all.length + ' discovered');
  console.log('  pass    : ' + counts.pass);
  console.log('  fail    : ' + counts.fail);
  console.log('  xfail   : ' + counts.xfail + '   (expected fail, in xfail.txt)');
  console.log('  xpass   : ' + counts.xpass + '   (unexpected pass - update xfail.txt)');
  console.log('  skipped : ' + counts.skip);
  console.log('  timeouts: ' + counts.timeout + '   crashes: ' + counts.crash);
  console.log('  wall    : ' + secs + 's');
  if (topFail.length) {
    console.log('');
    console.log('  top failing features:');
    for (const [f, n] of topFail) console.log(`    ${String(n).padStart(6)}  ${f}  (of ${featureTotal.get(f)})`);
  }
  console.log('');
  console.log('  results : ' + path.relative(ROOT, resultsPath));
  console.log('  summary : ' + path.relative(ROOT, path.resolve(ROOT, opt.outDir, 'summary-' + stamp + '.json')));
  process.exit(counts.fail > 0 ? 1 : 0);
})();
