/*
 * @mochi/mochirountine — shim ESM untuk mbjs (stackful asli).
 *
 *   import { fiber, yieldValue, go, run, chan, sleep } from '@mochi/mochirountine';
 *
 * Closure JS jalan DI stack fiber native (binding native/mochirountine_mbjs.c
 * -> ./mochirountine.so, loader mbjs import "*.so"): yieldValue() bebas dari
 * nested call / rekursi sedalam apa pun, local & frame hidup apa adanya.
 * Beda dari generator/async stackless yang hanya suspend di frame teratas.
 *
 * Node: pakai index.cjs (scheduler generator stackless + N-API), dipilih
 * lewat package.json exports.require. File ini khusus mbjs (top-level await
 * import .so; tidak ada require/module/setTimeout di mbjs).
 *
 * Specifier '@mochi/mochirountine' dan alias '@mochi:mochirountine':
 * normalizer engine mengkanonikkan '@mochi:<pkg>' -> '@mochi/<pkg>'
 * sebelum cache lookup, dan loader mengembalikan modul yang sudah
 * ter-load untuk path hasil resolve yang sama, jadi kedua ejaan (dan
 * import berulang dari modul mana pun) adalah SATU instance singleton.
 * Resolve bare specifier: mochi_modules/ lalu node_modules/, walk cwd.
 *
 * Batas jujur:
 * - Satu MBJSContext = satu thread JS: scheduler JS workers=1.
 *   M:N work-stealing penuh hanya dari C (mr_sched_create).
 * - Stack fiber kelas pool 16K/32K/64K/256K; minta lebih besar kena
 *   kelas terbesar 256K. Overflow = SIGSEGV guard page (terdeteksi).
 * - JIT (MochiLLI copy-and-patch) jalan di stack fiber. Akar segfault
 *   lama: scratch compiler ~304-340 KiB di stack C (fiber maks 256 KiB)
 *   + budget overflow 1 MiB yang tak pernah menyala di stack fiber.
 *   Engine memindah scratch ke heap + menunda compile native bila sisa
 *   budget <64 KiB (fiber SMALL/MED: tier threaded, tetap JIT);
 *   binding meng-anchor budget per fiber, jadi rekursi kelewat dalam =
 *   RangeError, bukan SIGSEGV. MOCHIROUNTINE_NO_JIT=1 = interpreter.
 * - Panggil destroy() sesudah fiber/chan selesai: registry native
 *   menahan ref JS sampai destroy (kalau tidak, leak report mbjs).
 * - Host Linux saat ini tidak mengekspor MBJS_* (visibility hidden),
 *   binding resolve entry point lewat .symtab host; resolveMode()
 *   melaporkan "dlsym" | "symtab". Host stripped butuh fix engine.
 */

let native = null, nativeFailure = null;
try { native = await import('./mochirountine.so'); }
catch (e) { nativeFailure = e; }

function ensureNative() {
    if (native) return native;
    throw new Error('mochirountine: native ./mochirountine.so gagal dimuat ' +
        '(build dulu: ./build_js.sh): ' +
        (nativeFailure ? nativeFailure.message : 'tidak dimuat'));
}
export const isNativeReady = () => !!native;
export const nativeError = () => nativeFailure;
export const isNativeStackful = true; /* di mbjs: closure JS di fiber stack */

export const STACK = { TINY: 16 * 1024, SMALL: 32 * 1024,
                       MED: 64 * 1024, LARGE: 256 * 1024 };
export const MR = { OK: 0, DONE: 1, ERR: -1, CANCELLED: -2 };

export class CancelledError extends Error {
    constructor(msg) { super(msg || 'mochirountine: cancelled'); this.name = 'CancelledError'; }
}
function rethrowCancelled(e) {
    if (e && e.message === 'mochirountine: cancelled')
        throw new CancelledError();
    throw e;
}

/* ---------- fiber manual (resume/yield) ---------- */
export class Fiber {
    constructor(fn, opts) {
        const n = ensureNative();
        if (typeof fn !== 'function')
            throw new TypeError('fiber(fn[, {stackSize}])');
        this._id = n.fiberCreate(fn, opts && opts.stackSize);
        this._done = false;
        this._result = undefined;
    }
    /* resume(v): pertama v jadi argumen fn, berikutnya nilai balik
       yieldValue(). -> {done, value}; exception fiber dilempar ulang. */
    resume(value) {
        const n = ensureNative();
        if (this._done) return { done: true, value: this._result };
        let r;
        try { r = n.resume(this._id, value); }
        catch (e) { this._done = n.fiberDone(this._id); rethrowCancelled(e); }
        this._done = r.done;
        if (r.done) this._result = r.value;
        return r;
    }
    get done() { return this._done; }
    get result() { return this._result; }
    stackUsed() { return ensureNative().stackUsed(this._id); }
    destroy() { ensureNative().fiberDestroy(this._id); }
}
export function fiber(fn, opts) { return new Fiber(fn, opts); }

/* Dari dalam fiber mana pun (manual/scheduler), sedalam apa pun. */
export function yieldValue(value) {
    try { return ensureNative().yieldValue(value); }
    catch (e) { rethrowCancelled(e); }
}
export { yieldValue as yield }; /* namespace-only: import * as mr; mr.yield */

/* id fiber yang sedang jalan (0 di luar fiber) */
export function self() { return ensureNative().selfId(); }

/* ---------- scheduler + channel ---------- */
let defaultSched = null;
function sched() {
    if (!defaultSched) defaultSched = ensureNative().schedCreate(1);
    return defaultSched;
}

/* go(fn[, arg][, {stackSize}]): antrekan fiber; jalan saat run().
   Handle {id, done, join(), cancel(), stackUsed(), destroy()}. */
export function go(fn, arg, opts) {
    const n = ensureNative();
    if (typeof fn !== 'function') throw new TypeError('go(fn[, arg])');
    if (arg && typeof arg === 'object' && opts === undefined &&
        ('stackSize' in arg) && Object.keys(arg).length === 1) {
        opts = arg; arg = undefined;
    }
    const id = n.go(sched(), fn, opts && opts.stackSize, arg);
    return {
        id,
        get done() { return n.fiberDone(id); },
        /* Di dalam fiber blokir sampai target selesai; di main sesudah
           run(). Exception target dilempar ulang apa adanya. */
        join() {
            try { return n.join(id).value; }
            catch (e) { rethrowCancelled(e); }
        },
        cancel() { return n.cancel(id) === MR.OK; },
        stackUsed() { return n.stackUsed(id); },
        destroy() { n.fiberDestroy(id); },
    };
}
/* spawn(fn, ...args): alias go() gaya lane Node, tapi fn fungsi biasa
   (bukan generator) dan jalan stackful saat run(), bukan Promise. */
export function spawn(fn, ...args) {
    return go(() => fn(...args));
}
/* Blokir sampai semua fiber scheduler selesai. -> jumlah switch. */
export function run() { return ensureNative().schedRun(sched()); }

export function sleep(ms) {
    try { ensureNative().sleepMs(ms | 0); }
    catch (e) { rethrowCancelled(e); }
}
export function cancelled() { return ensureNative().cancelled(); }

/* chan(capacity=0 rendezvous): send/recv blokir fiber scheduler;
   trySend/tryRecv tidak blokir. */
export function chan(capacity) {
    const n = ensureNative();
    const id = n.chanCreate(capacity | 0);
    const ch = {
        id,
        send(value) {
            const r = n.chanSend(id, value);
            if (r === MR.CANCELLED) throw new CancelledError();
            if (r !== MR.OK) throw new Error('chan.send: kode ' + r);
        },
        /* -> nilai, undefined bila ditutup & kosong. recvResult()
           membedakan undefined kiriman vs channel tutup. */
        recv() { return ch.recvResult().value; },
        recvResult() {
            const r = n.chanRecv(id);
            if (r.code === MR.CANCELLED) throw new CancelledError();
            return { done: r.code === MR.DONE, value: r.value };
        },
        trySend(value) { return n.chanTrySend(id, value) === MR.OK; },
        tryRecv() {
            const r = n.chanTryRecv(id);
            return r.code === MR.OK ? { ok: true, value: r.value }
                                    : { ok: false, done: r.code === MR.DONE };
        },
        close() { n.chanClose(id); },
        destroy() { n.chanDestroy(id); },
    };
    return ch;
}
export const channel = chan;

/* parallelMap sinkron di atas go/run (kooperatif, satu thread JS). */
export function parallelMap(items, fn) {
    const handles = items.map((x, i) => go(() => fn(x, i)));
    run();
    return handles.map(h => { const v = h.join(); h.destroy(); return v; });
}

/* ---------- info ---------- */
export function backend() { return ensureNative().backend(); }
export function resolveMode() { return ensureNative().resolveMode(); }
export function overheadBytes() { return ensureNative().overheadBytes(); }
export function poolStats() { return ensureNative().poolStats(); }
export function nativeInfo() {
    return { backend: backend(), resolveMode: resolveMode(),
             overheadBytes: overheadBytes(), isNativeStackful: true };
}

/* berry37: intrinsic global mr_* untuk opcode OP_mr_escape (0xFC).
   Dulu opcode dispatch ke global yang tidak pernah dipasang modul ini,
   jadi mr_yield() dari bytecode selalu TypeError. Sekarang dipasang ke
   fiber native asli (binding .so) begitu modul dimuat; global yang
   sudah ada (shadow user) tidak ditimpa. Argumen tunggal sesuai ABI
   escape: pasangan dikirim sebagai array [handle, nilai]. */
if (native) {
    const install = (name, fn) => {
        if (typeof globalThis[name] !== 'function') globalThis[name] = fn;
    };
    install('mr_spawn', (fn) => go(fn));
    install('mr_yield', (v) => yieldValue(v));
    install('mr_resume', (a) => Array.isArray(a) ? a[0].resume(a[1]) : a.resume());
    install('mr_sleep', (ms) => { sleep(ms | 0); return ms | 0; });
    install('mr_chan_send', (a) => { a[0].send(a[1]); return a[1]; });
    install('mr_chan_recv', (ch) => ch.recv());
    install('mr_join', (h) => h.join());
    install('mr_cancel', (h) => h.cancel());
}

export default { fiber, Fiber, yieldValue, self, go, spawn, run, sleep,
                 cancelled, chan, channel, parallelMap, backend, resolveMode,
                 overheadBytes, poolStats, nativeInfo, STACK, MR,
                 CancelledError, isNativeReady, nativeError, isNativeStackful };
