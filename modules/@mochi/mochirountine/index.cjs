'use strict';
/**
 * @mochi/mochirountine (alias @mochi:mochirountine)
 *
 * STATEFUL/STACKFUL PENUH di native: tiap rountine punya stack utuh,
 * yield bebas dari nested call, local+frame hidup apa adanya.
 *
 * Jujur soal JS layer: closure JS belum bisa jalan di fiber stack native
 * (butuh integrasi engine mbjs/cmochicode, lihat native/mochirountine_intrinsic.h).
 * Di Node, spawn/yield di sini = scheduler kooperatif di atas generator
 * (STACKLESS fallback, ditandai jelas), sedangkan nativeParallelSum/
 * nativeInfo = fiber native beneran lewat N-API -> libMochiRountine.so.
 */
let native = null;
try { native = require('./mochirountine.node'); } catch { native = null; }

const queue = [];
let running = false;
function pump() {
  if (running) return;
  running = true;
  while (queue.length) {
    const task = queue.shift();
    if (task.cancelled) { task.reject(new Error('cancelled')); continue; }
    try {
      const r = task.gen.next(task.send);
      if (r.done) task.resolve(r.value);
      else if (r.value && r.value.__mr_sleep) {
        task.timer = setTimeout(() => { task.timer = null; task.send = undefined; queue.push(task); pump(); }, r.value.ms);
      } else if (r.value && r.value.__mr_chan_recv) {
        task.waitChan = r.value.chan;
        r.value.chan._recv(task);
      } else { task.send = r.value; queue.push(task); running = false; setImmediate(pump); return; } /* yield: giliran task lain */
    } catch (e) { task.reject(e); }
  }
  running = false;
  if (queue.length) setImmediate(pump);
}
/** spawn(fnGenerator) -> Promise. fn pakai yield untuk suspend kooperatif. */
function spawn(fn, ...args) {
  const gen = fn(...args);
  if (!gen || typeof gen.next !== 'function')
    throw new TypeError('spawn butuh generator function di JS fallback; native stackful via C/cmochicode');
  let task;
  const promise = new Promise((resolve, reject) => {
    task = { gen, resolve, reject, send: undefined, cancelled: false, timer: null, waitChan: null };
    queue.push(task); setImmediate(pump);
  });
  /* cancel membangunkan task yang tidur/menunggu channel SEKARANG
   * (dulu flag saja dan cancel-nya bahkan tidak terekspos ke pemanggil) */
  promise.cancel = () => {
    if (task.cancelled) return;
    task.cancelled = true;
    if (task.timer) { clearTimeout(task.timer); task.timer = null; }
    if (task.waitChan) {
      const w = task.waitChan.waiters, i = w.indexOf(task);
      if (i >= 0) w.splice(i, 1);
      task.waitChan = null;
    }
    const qi = queue.indexOf(task);
    if (qi >= 0) queue.splice(qi, 1);
    try { task.gen.return(); } catch { /* abaikan */ }
    task.reject(new Error('cancelled'));
  };
  return promise;
}
const yield_ = (v) => v;               /* yield mr.yield(v) di dalam generator */
const sleep = (ms) => ({ __mr_sleep: true, ms });
class Channel {
  /* Fallback Node: send() sinkron tidak bisa blokir, jadi capacity
   * bersifat advisory dan buffer tidak terbatas. Channel blokir
   * beneran (rendezvous/buffered + close) ada di native/mbjs. */
  constructor(capacity = 0) { this.capacity = capacity; this.buf = []; this.waiters = []; this.closed = false; }
  send(v) {
    if (this.closed) throw new Error('channel closed');
    if (this.waiters.length) { const t = this.waiters.shift(); t.waitChan = null; t.send = v; queue.push(t); pump(); return; }
    this.buf.push(v);
  }
  *_recvGen() { return yield { __mr_chan_recv: true, chan: this }; }
  recv() { return this._recvGen(); }   /* yield* chan.recv() */
  _recv(task) {
    if (this.buf.length) { task.waitChan = null; task.send = this.buf.shift(); queue.push(task); }
    else if (this.closed) { task.waitChan = null; task.reject(new Error('channel closed')); }
    else this.waiters.push(task);
  }
  close() {
    this.closed = true;
    const w = this.waiters; this.waiters = [];
    for (const t of w) { t.waitChan = null; t.reject(new Error('channel closed')); }
  }
}
const channel = (capacity) => new Channel(capacity);
async function parallelMap(items, fn, concurrency = 4) {
  const out = new Array(items.length); let i = 0;
  async function worker() { while (i < items.length) { const k = i++; out[k] = await fn(items[k], k); } }
  await Promise.all(Array.from({ length: Math.min(concurrency, items.length) }, worker));
  return out;
}
module.exports = {
  spawn, yield: yield_, sleep, channel, Channel, parallelMap,
  native,                                   /* null bila addon belum terbuild */
  nativeInfo: native ? native.nativeInfo : null,
  nativeParallelSum: native ? native.nativeParallelSum : null,
  isNativeStackful: false,                  /* JS closure: fallback stackless, jujur */
};
