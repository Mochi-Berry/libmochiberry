(function () {
  var g = globalThis;
  var gcFn = typeof g.gc === 'function' ? g.gc : function () {};
  var evalFn = typeof g.eval === 'function' ? g.eval : null;

  /* $262.agent over os.Worker (needs --std). Reports travel through a
     SharedArrayBuffer ring per agent because worker postMessage handlers
     on the main thread only run once the main script yields, while
     getReport() is polled synchronously. Ring: Int32 header [head, tail]
     byte offsets into the byte area after 8 bytes; message = u16 length
     + UTF-8 bytes. "\0leaving" is an internal marker. */
  var agents = [];
  var agentSeq = 0;
  var RING = 8192;
  function ringRead(agent) {
    var head = Atomics.load(agent.head, 0);
    var tail = Atomics.load(agent.head, 1);
    if (head === tail) return null;
    var bytes = agent.bytes;
    var len = bytes[8 + (tail % RING)] | (bytes[8 + ((tail + 1) % RING)] << 8);
    var out = new Uint8Array(len);
    for (var i = 0; i < len; i++) out[i] = bytes[8 + ((tail + 2 + i) % RING)];
    Atomics.store(agent.head, 1, tail + 2 + len);
    return new TextDecoder().decode(out);
  }
  var workerPrelude = [
    'import * as os from "mbjs:os";',
    'const __parent = os.Worker.parent;',
    'let __reportSab = null, __bcCb = null, __left = false;',
    'const __pending = [];',
    'function __writeReport(str) {',
    '  if (!__reportSab) { __pending.push(str); return; }',
    '  const head = new Int32Array(__reportSab, 0, 2);',
    '  const bytes = new Uint8Array(__reportSab);',
    '  const enc = new TextEncoder().encode(str);',
    '  let h = Atomics.load(head, 0);',
    '  bytes[8 + (h % ' + RING + ')] = enc.length & 255;',
    '  bytes[8 + ((h + 1) % ' + RING + ')] = (enc.length >> 8) & 255;',
    '  for (let i = 0; i < enc.length; i++) bytes[8 + ((h + 2 + i) % ' + RING + ')] = enc[i];',
    '  Atomics.store(head, 0, h + 2 + enc.length);',
    '  Atomics.notify(head, 0);',
    '}',
    'globalThis.$262 = { agent: {',
    '  receiveBroadcast: function (cb) { __bcCb = cb; },',
    '  report: function (s) { __writeReport(String(s)); },',
    '  sleep: function (ms) { os.sleep(ms); },',
    '  monotonicNow: function () { return performance.now(); },',
    '  leaving: function () { __left = true; __writeReport("\\0leaving"); __parent.postMessage({ __leaving: 1 }); if (__reportSab) __parent.onmessage = null; },',
    '  timeouts: { yield: 5, small: 50, long: 500, huge: 4000 },',
    '} };',
    '__parent.onmessage = function (e) {',
    '  const d = e.data;',
    '  if (d && d.__reportSab) {',
    '    __reportSab = d.__reportSab;',
    '    while (__pending.length) __writeReport(__pending.shift());',
    '    if (__left) __parent.onmessage = null;',
    '    return;',
    '  }',
    '  if (__bcCb) __bcCb(d);',
    '};',
    ''
  ].join('\n');
  var agent = {
    start: function (script) {
      if (!g.os || !g.std) throw new Error('$262.agent needs --std');
      var path = '/tmp/mbjs-t262-agent-' + Date.now() + '-' + (agentSeq++) +
                 '-' + Math.floor(Math.random() * 1e9) + '.mjs';
      var f = g.std.open(path, 'w');
      f.puts(workerPrelude + script);
      f.close();
      var worker = new g.os.Worker(path);
      var sab = new SharedArrayBuffer(8 + RING);
      var rec = { worker: worker, sab: sab,
                  head: new Int32Array(sab, 0, 2),
                  bytes: new Uint8Array(sab), left: false };
      worker.onmessage = function (e) {
        if (e.data && e.data.__leaving) worker.onmessage = null;
      };
      worker.postMessage({ __reportSab: sab });
      agents.push(rec);
    },
    broadcast: function (sab) {
      agents.forEach(function (a) { if (!a.left) a.worker.postMessage(sab); });
    },
    getReport: function () {
      for (var round = 0; round < 2; round++) {
        for (var i = 0; i < agents.length; i++) {
          if (agents[i].pending !== undefined) {
            var p = agents[i].pending; delete agents[i].pending;
            var nxt2 = null;
            for (var w2 = 0; w2 < 5 && nxt2 === null; w2++) {
              agent.sleep(2);
              nxt2 = ringRead(agents[i]);
            }
            if (nxt2 === '\0leaving') {
              agents[i].left = true;
              agents[i].worker.onmessage = null;
            } else if (nxt2 !== null) agents[i].pending = nxt2;
            return p;
          }
          var r = ringRead(agents[i]);
          if (r === '\0leaving') {
            agents[i].left = true;
            agents[i].worker.onmessage = null;
            return agent.getReport();
          }
          if (r !== null) {
            /* consume a following leaving marker so the worker port is
               released and the process can exit after the last report */
            var nxt = null;
            for (var w = 0; w < 5 && nxt === null; w++) {
              agent.sleep(2);
              nxt = ringRead(agents[i]);
            }
            if (nxt === '\0leaving') {
              agents[i].left = true;
              agents[i].worker.onmessage = null;
            } else if (nxt !== null) {
              agents[i].pending = nxt;
            }
            return r;
          }
        }
      }
      return null;
    },
    sleep: function (ms) {
      if (g.os && g.os.sleep) g.os.sleep(ms);
      else Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);
    },
    monotonicNow: function () { return performance.now(); },
    leaving: function () {},
    timeouts: { yield: 5, small: 50, long: 500, huge: 4000 }
  };

  /* One $262 host object per realm: evalScript and createRealm must act
     on that realm (test262 createRealm returns the new realm's $262),
     while detach/gc/agent helpers are realm-agnostic. */
  function makeHost(globalObj) {
    return {
      global: globalObj,
      gc: function () {
        if (typeof globalObj.gc === 'function') globalObj.gc();
        else gcFn();
      },
      evalScript: function (code) {
        if (typeof globalObj.__mbjsEvalScript === 'function')
          return globalObj.__mbjsEvalScript(code);
        if (!evalFn) throw new Error('eval is not available in this context');
        return (0, evalFn)(code);
      },
      createRealm: function () {
        if (typeof globalObj.__mbjsCreateRealm !== 'function')
          return undefined;
        var realmGlobal = globalObj.__mbjsCreateRealm();
        var realmHost = makeHost(realmGlobal);
        if ('IsHTMLDDA' in host) realmHost.IsHTMLDDA = host.IsHTMLDDA;
        if ('AbstractModuleSource' in host)
          realmHost.AbstractModuleSource = host.AbstractModuleSource;
        try {
          Object.defineProperty(realmGlobal, '$262',
            { value: realmHost, writable: true, configurable: true, enumerable: false });
        } catch (e) { /* realm global may reject the definition */ }
        return realmHost;
      },
      detachArrayBuffer: function (buffer) {
        /* Detaching an already-detached buffer is a no-op for the host
           operation; transfer() would throw on it. */
        if (buffer && buffer.detached) return undefined;
        if (buffer && typeof buffer.transfer === 'function') return buffer.transfer();
        throw new TypeError('detachArrayBuffer: buffer cannot be detached');
      },
      agent: agent
    };
  }
  var host = makeHost(g);
  if (typeof g.__mbjsIsHTMLDDA === 'function')
    host.IsHTMLDDA = g.__mbjsIsHTMLDDA();
  /* %AbstractModuleSource% (source-phase imports): abstract, throws */
  host.AbstractModuleSource = g.__mbjsAbstractModuleSource || class AbstractModuleSource {
    constructor() { throw new TypeError('AbstractModuleSource is abstract'); }
    get [Symbol.toStringTag]() { return undefined; }
  };
  if (typeof g.setTimeout !== 'function' && g.os && g.os.setTimeout) {
    g.setTimeout = function (cb, ms) { return g.os.setTimeout(cb, ms || 0); };
    g.clearTimeout = function (id) { if (g.os.clearTimeout) g.os.clearTimeout(id); };
  }
  try {
    Object.defineProperty(g, '$262', { value: host, writable: true, configurable: true, enumerable: false });
  } catch (e) {
    /* The test itself may declare `var $262`, whose hoisted global binding
       is non-configurable/enumerable and already exists by the time this
       runs; fall back to plain assignment so the test's own assignment
       can still overwrite it. */
    g.$262 = host;
  }
}());
