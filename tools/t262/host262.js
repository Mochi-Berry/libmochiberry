(function () {
  var g = globalThis;
  var gcFn = typeof g.gc === 'function' ? g.gc : function () {};
  var evalFn = typeof g.eval === 'function' ? g.eval : null;
  var host = {
    global: g,
    gc: function () { gcFn(); },
    evalScript: function (code) {
      if (!evalFn) throw new Error('eval is not available in this context');
      return (0, evalFn)(code);
    },
    // ponytail: mbjs has no realm API (no Realm/ShadowRealm/Worker), so createRealm
    // cannot make a real realm. Returning undefined keeps cross-realm tests failing
    // honestly instead of faking a same-realm pass. Upgrade when the engine exposes a realm constructor.
    createRealm: function () { return undefined; },
    detachArrayBuffer: function (buffer) {
      if (buffer && typeof buffer.transfer === 'function') return buffer.transfer();
      throw new TypeError('detachArrayBuffer: buffer cannot be detached');
    }
  };
  Object.defineProperty(g, '$262', { value: host, writable: true, configurable: true, enumerable: false });
}());
