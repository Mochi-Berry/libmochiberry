'use strict';
// gen_report.js — builds REPORT.md from results/*.txt for the MochiBerry showdown.
const fs = require('fs');
const path = require('path');
const dir = __dirname;
const W = ['w1_int_acc_1m', 'w2_arr_dense_1m', 'w3_call_ret_1m', 'w4_fib28', 'w5_sumto_10m'];
const EXP = {
  w1_int_acc_1m: '256782', w2_arr_dense_1m: '121880',
  w3_call_ret_1m: '-495707855', w4_fib28: '317811', w5_sumto_10m: '50000005000000',
};
const order = [
  'node_maxopt0', 'node_maxopt1', 'node_maxopt2', 'node_default', 'node_jitless',
  'bun_llint', 'bun_default', 'lumen_interp', 'lumen_bytecode', 'lumen_jit_thr8',
  'lumen_jit_thr0', 'qjsng_0_18', 'mbjs_interp', 'mbjs_mochilli0a',
  'mbjs_mochilli0b', 'mbjs_auto', 'mbvm_aot', 'standalone_native_interp',
  'standalone_native_auto', 'lua_stock_O2', 'lua_stock_Os', 'gcc_O0', 'gcc_O1',
  'gcc_O2', 'gcc_O3', 'gcc_O3_native', 'mcc_native_O0', 'mcc_native_O1',
  'mcc_native_O2', 'mcc_native_O3', 'mcc_mbc_vm',
];
const pretty = {
  node_maxopt0: 'Node --max-opt=0 (Ignition)',
  node_maxopt1: 'Node --max-opt=1 (Sparkplug)',
  node_maxopt2: 'Node --max-opt=2 (Maglev)',
  node_default: 'Node default (TurboFan)',
  node_jitless: 'Node --jitless (no exec mem)',
  bun_llint: 'Bun BUN_JSC_useJIT=0 (LLInt)',
  bun_default: 'Bun default (JSC JIT)',
  lumen_interp: 'Lumen --tier=interp',
  lumen_bytecode: 'Lumen --tier=bytecode',
  lumen_jit_thr8: 'Lumen --tier=jit (thr 8)',
  lumen_jit_thr0: 'Lumen --tier=jit (thr 0)',
  qjsng_0_18: 'QuickJS-ng 0.18.0',
  mbjs_interp: 'MochiBerry mbjs --mochilli=off (stack interp)',
  mbjs_mochilli0a: 'MochiBerry interp + MochiLLI 0a threaded',
  mbjs_mochilli0b: 'MochiBerry interp + MochiLLI 0b native',
  mbjs_auto: 'MochiBerry default auto (MochiLLI -> TurboJet)',
  mbvm_aot: 'MochiBerry mbvm AOT .mbc VM',
  standalone_native_interp: 'MochiBerry standalone native (interp)',
  standalone_native_auto: 'MochiBerry standalone native + JIT',
  lua_stock_O2: 'Lua 5.5 stock -O2',
  lua_stock_Os: 'Lua 5.5 stock -Os',
  gcc_O0: 'C gcc -O0', gcc_O1: 'C gcc -O1', gcc_O2: 'C gcc -O2', gcc_O3: 'C gcc -O3',
  gcc_O3_native: 'C gcc -O3 -march=native',
  mcc_native_O0: 'mcc native -O0', mcc_native_O1: 'mcc native -O1',
  mcc_native_O2: 'mcc native -O2', mcc_native_O3: 'mcc native -O3',
  mcc_mbc_vm: 'mcc run (MBC bytecode VM)',
};
const resDir = path.join(dir, 'results');
const data = {};
for (const f of fs.readdirSync(resDir).filter(f => f.endsWith('.txt') && !f.startsWith('mj') && f !== 'lli_test.txt')) {
  const name = f.slice(0, -4);
  const txt = fs.readFileSync(path.join(resDir, f), 'utf8');
  data[name] = {};
  for (const line of txt.split(/\r?\n/)) {
    const m = /^BENCH (\S+) (\S+) (\S+)/.exec(line);
    if (!m) continue;
    if (m[3] !== EXP[m[1]]) console.error('MISMATCH', name, m[1], m[3]);
    data[name][m[1]] = parseFloat(m[2]);
  }
}
const fmt = v => v === undefined ? '-' : (v === 0 ? '<0.001' : v.toFixed(2));
let md = '# MochiBerry Showdown - benchmark report\n\nHost: Windows x64 (MinGW-w64 gcc 15.1). Workloads identik (checksum diverifikasi):\n\n';
md += '- W1 `int_acc_1m`: `s=(s*31+i)%1000003` 1M iter -> `256782`\n- W2 `arr_dense_1m`: isi+jumlah Int32Array 1M -> `121880`\n- W3 `call_ret_1m`: 1M panggilan `stepHash` -> `-495707855`\n- W4 `fib28`: rekursif fib(28) -> `317811`\n- W5 `sumto_10m`: `sumTo(10_000_000)` -> `50000005000000`\n\n';
md += '## 1. Matrix utama (ms, best-of-N; kecil = cepat)\n\n| Engine / mode | W1 int_acc | W2 arr_dense | W3 call_ret | W4 fib28 | W5 sumTo 10M |\n|---|---:|---:|---:|---:|---:|\n';
for (const k of order) {
  const d = data[k];
  if (!d) continue;
  md += '| ' + pretty[k] + ' | ' + W.map(w => fmt(d[w])).join(' | ') + ' |\n';
}
const base = data['mbjs_interp'];
const geo4 = d => Math.exp(W.slice(0, 4).reduce((s, w) => s + Math.log(d[w]), 0) / 4);
md += '\n## 2. Geomean W1-W4 vs MochiBerry interpreter (x lebih cepat; >1 = lebih cepat dari mbjs interp)\n\nW5 dipisah dari geomean karena gcc mengoptimasi sumTo jadi closed-form (0 ms).\n\n| Engine / mode | Geomean W1-W4 | W1 | W2 | W3 | W4 | W5 (info) |\n|---|---:|---:|---:|---:|---:|---:|\n';
const rows = order.filter(k => data[k] && k !== 'mbjs_interp').map(k => ({ k, g: geo4(base) / geo4(data[k]) })).sort((a, b) => b.g - a.g);
for (const { k, g } of rows) {
  const d = data[k];
  md += '| ' + pretty[k] + ' | ' + g.toFixed(2) + 'x | ' + W.slice(0, 4).map(w => (base[w] / d[w]).toFixed(2)).join(' | ') + ' | ' + (d[W[4]] > 0 ? (base[W[4]] / d[W[4]]).toFixed(2) : '<0.001') + ' |\n';
}
const parseTier = f => {
  const l = (fs.readFileSync(path.join(resDir, f), 'utf8').split(/\r?\n/)[0] || '');
  const m = /^block=(\d+) tier=(\d+) \((.+)\) fields=\d+ iterations=1000000 result=(-?\d+) startup=([\d.]+) ms latency avg=([\d.]+) ms min=([\d.]+) ms/.exec(l);
  return m ? { tv: +m[2], name: m[3], start: +m[5], avg: +m[6], min: +m[7] } : null;
};
md += '\n## 3. MochiJIT tier ladder (affine 1M iter; compiler default gcc)\n\nCold = `.mbcd` kosong; warm = dictionary sudah ada (cache hit tanpa spawn compiler).\n\n| Value | Tier | Nama | Storage | Cold startup | Cold lat.min | Warm startup | Warm lat.min |\n|---:|---:|---|---|---:|---:|---:|---:|\n';
for (const t of [0, 2, 3, 4, 6, 8, 10, 12, 14]) {
  const c = parseTier(`mjtier_${t}_cold.txt`), w = parseTier(`mjtier_${t}_warm.txt`);
  if (!c || !w) continue;
  const store = [0, 2, 3].includes(c.tv) ? 'internal' : (t === 14 ? 'policy (auto -> LLVM 1.5)' : 'external');
  md += `| ${t} | ${t / 2} | ${c.name} | ${store} | ${c.start.toFixed(2)} ms | ${c.min.toFixed(3)} ms | ${w.start.toFixed(2)} ms | ${w.min.toFixed(3)} ms |\n`;
}
md += '\n## 4. Tier external dengan compiler cepat `MJ_CC=mcc` (mochicc/TCC core)\n\n| Value | Tier | Cold startup (gcc) | Cold startup (mcc) | Warm startup (mcc) | lat.min (gcc) | lat.min (mcc) |\n|---:|---|---:|---:|---:|---:|---:|\n';
for (const t of [4, 6, 8, 10, 12]) {
  const g = parseTier(`mjtier_${t}_cold.txt`), c = parseTier(`mjtier_${t}_mcc_cold.txt`), w = parseTier(`mjtier_${t}_mcc_warm.txt`);
  if (!g || !c || !w) continue;
  md += `| ${t} | ${t / 2} | ${g.start.toFixed(0)} ms | ${c.start.toFixed(1)} ms | ${w.start.toFixed(2)} ms | ${g.min.toFixed(3)} ms | ${c.min.toFixed(3)} ms |\n`;
}
const lli = fs.readFileSync(path.join(resDir, 'lli_test.txt'), 'utf8');
const g1 = re => { const m = re.exec(lli); return m ? m[1] : '?'; };
md += '\n## 5. MochiLLI microbench (lli_test: 1M iter `(s*31+i)%1000003`)\n\n- switch reference: **' + g1(/switch\s*:\s*([\d.]+) ms/) + ' ms**\n- tier 0a threaded: **' + g1(/threaded\s*:\s*([\d.]+) ms/) + ' ms**\n- tier 0b copy-and-patch native: **' + g1(/cp\s*:\s*([\d.]+) ms/) + ' ms** (target <10 ms)\n';
md += '\n## 6. Catatan optimasi\n\n- AUTO order: MochiLLI 0b/0a -> TurboJet -> stack interpreter; negatif decision di-cache di bytecode function (`jit_skip`), TurboJet 3-state (ok / sementara / reject permanen) + `MBJS_TJ_TRACE`; `mbjs_lli_prepare` satu pass cache; init VM targeted; `rt->lli_mode` inline di call path.\n- TurboJet codegen: immediate fast paths (`x - 1`, `x < 2` tanpa push/pop literal), encoding imm mov ringkas (imm32 zero/sign-extend), safe-range check 5 instruksi (sar 53) menggantikan dua movabs; fib30 ~175 -> ~160 ms, other TJ workloads ikut membaik.\n- MochiLLI cp: fusi compare+branch diperluas (lte/gt/gte/checked_lt + checked_if_false).\n- MochiJIT: VectorJet(1) affine = LLVM ORC internal (startup 428 -> 16 ms); Auto tanpa probe ganda (56 -> 17 ms); `MJ_CC=mcc` cold compile 10x lebih cepat (40-56 ms vs 460-684 ms) dengan latensi loop ~0.34 ms (gcc ~0.20 ms); warm `.mbcd` startup ~2 ms (mcc) / ~12-13 ms (gcc).\n';
fs.writeFileSync(path.join(dir, 'REPORT.md'), md);
console.log('REPORT.md written,', rows.length, 'rows');
