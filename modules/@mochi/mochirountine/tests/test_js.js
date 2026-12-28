const assert = require('assert');
const mr = require('../index.cjs'); /* Node CJS; index.js = ESM mbjs stackful */
(async () => {
  const order = [];
  function* worker(id) { for (let i = 0; i < 3; i++) { order.push(id + i); yield mr.yield(i); } return id; }
  const [a, b] = await Promise.all([mr.spawn(worker, 'a'), mr.spawn(worker, 'b')]);
  assert.strictEqual(a, 'a'); assert.strictEqual(b, 'b');
  assert.deepStrictEqual(order, ['a0','b0','a1','b1','a2','b2']);
  const ch = mr.channel(0);
  function* producer() { for (let i = 0; i < 3; i++) ch.send(i * 10); }
  function* consumer() { const got = []; for (let i = 0; i < 3; i++) got.push(yield* ch.recv()); return got; }
  const [, got] = await Promise.all([mr.spawn(producer), mr.spawn(consumer)]);
  assert.deepStrictEqual(got, [0, 10, 20]);
  const mapped = await mr.parallelMap([1,2,3,4], async (x) => x * x, 2);
  assert.deepStrictEqual(mapped, [1,4,9,16]);
  console.log('JS fallback scheduler: spawn/yield/channel/parallelMap OK (stackless, ditandai)');
  if (mr.native) {
    console.log('native:', mr.nativeInfo());
    assert.strictEqual(mr.nativeParallelSum(100000, 4), 1249950000);
    console.log('native fiber via N-API: parallelSum OK');
  } else console.log('native addon tidak ada');
  console.log('ALL JS TESTS PASS');
})().catch((e) => { console.error(e); process.exit(1); });
