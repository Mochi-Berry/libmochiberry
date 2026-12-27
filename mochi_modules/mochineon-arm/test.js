import * as neon from './index.js';
import * as qwen from './qwenmochi.js';

const r = neon.selftest();
for (const x of r.results) console.log((x.ok ? 'PASS ' : 'FAIL ') + x.name);
console.log('mochineon-arm: ' + r.pass + ' PASS, ' + r.fail + ' FAIL');

const q = qwen.qwenSelftest();
for (const x of q.results) console.log((x.ok ? 'QPASS ' : 'QFAIL ') + x.name);
console.log('qwenmochi: ' + q.pass + ' PASS, ' + q.fail + ' FAIL');
if (r.fail || q.fail) throw new Error('selftest gagal');
