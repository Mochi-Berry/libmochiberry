/* Tes shim mbjs: ~/workspace/mbjs tests/test_mbjs.js
   (dari folder paket; import relatif supaya tidak tergantung resolver) */
import * as mr from '../index.js';

let fails = 0;
function check(name, cond) {
    console.log((cond ? 'ok   ' : 'FAIL ') + name);
    if (!cond) fails++;
}
console.log(`backend=${mr.backend()} resolveMode=${mr.resolveMode()} overhead=${mr.overheadBytes()}B stackful=${mr.isNativeStackful}`);

/* 1. manual resume/yield + nilai dua arah */
{
    const f = mr.fiber((first) => {
        const a = mr.yieldValue(first + 1);
        const b = mr.yieldValue(a + 1);
        return b + 1;
    });
    const r1 = f.resume(10), r2 = f.resume(20), r3 = f.resume(30);
    check('manual yield/resume nilai', r1.value === 11 && r2.value === 21 &&
          r3.done && r3.value === 31 && f.done && f.result === 31);
    f.destroy();
}

/* 2. stackful: yield dari nested call + rekursi, local utuh */
{
    function dalam(depth, acc) {
        const local = depth * 1000 + acc;
        if (depth === 0) { mr.yieldValue(local); return local; }
        const bawah = dalam(depth - 1, acc + 1);
        mr.yieldValue(local); /* yield sesudah nested call balik */
        return bawah + local;
    }
    const f = mr.fiber(() => dalam(50, 0));
    const seen = [];
    let r;
    do { r = f.resume(); if (!r.done) seen.push(r.value); } while (!r.done);
    /* yield: depth0 local=50, lalu naik 49..1? local depth d = d*1000+(50-d) */
    check('nested+rekursi yield 51x', seen.length === 51 && seen[0] === 50);
    let expect = 50;
    for (let d = 1; d <= 50; d++) expect += d * 1000 + (50 - d);
    check('local frame utuh sesudah yield', r.value === expect);
    console.log(`     stackUsed=${f.stackUsed()}B`);
    f.destroy();
}

/* 3. exception fiber dilempar ulang di resume */
{
    const f = mr.fiber(() => { mr.yieldValue(1); throw new RangeError('boom42'); });
    f.resume();
    let caught = null;
    try { f.resume(); } catch (e) { caught = e; }
    check('exception propagasi', caught instanceof RangeError &&
          caught.message === 'boom42' && f.done);
    f.destroy();
}

/* 4. scheduler: go + sleep + channel rendezvous + join */
{
    const ch = mr.chan(0);
    const order = [];
    const prod = mr.go(() => {
        for (let i = 0; i < 5; i++) { ch.send(i * 10); order.push('s' + i); }
        ch.close();
        return 'prod-selesai';
    });
    const cons = mr.go(() => {
        const got = [];
        for (;;) {
            const r = ch.recvResult();
            if (r.done) break;
            got.push(r.value);
        }
        return got;
    });
    const sleeper = mr.go(() => { mr.sleep(30); order.push('tidur'); return 7; });
    const switches = mr.run();
    check('chan rendezvous 0..40', JSON.stringify(cons.join()) === '[0,10,20,30,40]');
    check('join hasil', prod.join() === 'prod-selesai' && sleeper.join() === 7);
    check('sleep jalan', order.includes('tidur'));
    console.log(`     switches=${switches} order=${order.join(',')}`);
    prod.destroy(); cons.destroy(); sleeper.destroy();
    ch.destroy();
}

/* 5. buffered chan trySend/tryRecv dari main + undefined sah */
{
    const ch = mr.chan(2);
    check('trySend buffer', ch.trySend(undefined) && ch.trySend(2) && !ch.trySend(3));
    const a = ch.tryRecv(), b = ch.tryRecv(), c = ch.tryRecv();
    check('tryRecv + undefined', a.ok && a.value === undefined &&
          b.ok && b.value === 2 && !c.ok);
    ch.destroy();
}

/* 6. cancel kooperatif saat sleep */
{
    let hasil = 'belum';
    const h = mr.go(() => {
        try { mr.sleep(5000); hasil = 'tidak-cancel'; }
        catch (e) { hasil = e.name; }
    });
    const pembatal = mr.go(() => { mr.sleep(10); h.cancel(); });
    mr.run();
    check('cancel saat sleep', hasil === 'CancelledError');
    h.destroy(); pembatal.destroy();
}

/* 7. banyak fiber manual + pool reuse */
{
    const N = 2000, fibers = [];
    for (let i = 0; i < N; i++)
        fibers.push(mr.fiber((x) => mr.yieldValue(x) + 1, { stackSize: mr.STACK.SMALL }));
    let sum = 0;
    for (let i = 0; i < N; i++) { fibers[i].resume(i); sum += fibers[i].resume(100).value; }
    check('2000 fiber manual', sum === N * 101);
    for (const f of fibers) f.destroy();
    const pool = mr.poolStats();
    console.log(`     pool sesudah destroy: ${pool.pooled} stack ${pool.bytes / 1024} KiB virtual`);
    check('pool reuse', pool.pooled >= N);
}

/* 8. parallelMap + spawn compat */
{
    check('parallelMap', JSON.stringify(mr.parallelMap([1, 2, 3], x => x * x)) === '[1,4,9]');
}

console.log(fails ? `FAIL ${fails}` : 'ALL MBJS TESTS PASS');
if (fails) throw new Error(fails + ' tes gagal');
