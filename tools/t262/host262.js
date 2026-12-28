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
    createRealm: function () {
      if (typeof g.__mbjsCreateRealm !== 'function') return undefined;
      var realmGlobal = g.__mbjsCreateRealm();
      return { global: realmGlobal };
    },
    detachArrayBuffer: function (buffer) {
      if (buffer && typeof buffer.transfer === 'function') return buffer.transfer();
      throw new TypeError('detachArrayBuffer: buffer cannot be detached');
    }
  };
  Object.defineProperty(g, '$262', { value: host, writable: true, configurable: true, enumerable: false });
}());
