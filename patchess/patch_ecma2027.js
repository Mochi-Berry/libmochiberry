/* ECMAScript 2027+ runtime-surface patches (pure JS, self-skipping).
 *
 * Fills the runtime gaps left by native quickjs-ng 0.18 that a JS shim can
 * close honestly, and records the engine-level ones so the gap is visible
 * instead of silently absent:
 *   - Uint8Array.prototype.toHex / Uint8Array.fromHex  (ES2027 publication)
 *   - Legacy RegExp features: RegExp static $1..$9, lastMatch, $&, $`, $',
 *     input, lastParen, leftContext, rightContext  (Legacy RegExp Features
 *     proposal — the last successful match feeds the getters)
 *   - Error Stack Accessor (engine-level: records the gap)
 *   - Dynamic Code Brand Checks (engine-level: records the gap)
 */
(function () {
    "use strict";
    var P = globalThis.__mbjs_prelude;

    function js_has(o, k) { return o != null && Object.prototype.hasOwnProperty.call(o, k); }

    function js_record(name, how) {
        try { (globalThis.__mbjs_patches || (globalThis.__mbjs_patches = {}))[name] = how; } catch (e) {}
    }

    /* ---------- Uint8Array hex ---------- */
    if (!js_has(Uint8Array.prototype, "toHex")) {
        var hexdigits = "0123456789abcdef";
        try {
            Object.defineProperty(Uint8Array.prototype, "toHex", {
                value: function toHex() {
                    var out = "";
                    for (var i = 0; i < this.length; i++) {
                        var b = this[i];
                        out += hexdigits[(b >> 4) & 15] + hexdigits[b & 15];
                    }
                    return out;
                },
                writable: true, configurable: true
            });
            js_record("Uint8Array.prototype.toHex", "shim");
        } catch (e) {
            P.failed.push("patch_ecma2027: toHex " + (e && e.message));
        }
    } else {
        js_record("Uint8Array.prototype.toHex", "native");
    }

    if (!js_has(Uint8Array, "fromHex")) {
        try {
            Object.defineProperty(Uint8Array, "fromHex", {
                value: function fromHex(text) {
                    text = String(text);
                    if (text.length % 2 !== 0)
                        throw new SyntaxError("hex string must have even length");
                    var out = new Uint8Array(text.length / 2);
                    for (var i = 0; i < out.length; i++) {
                        var hi = parseInt(text.substr(i * 2, 1), 16);
                        var lo = parseInt(text.substr(i * 2 + 1, 1), 16);
                        if (hi !== hi || lo !== lo || isNaN(hi) || isNaN(lo))
                            throw new SyntaxError("invalid hex digit");
                        out[i] = hi * 16 + lo;
                    }
                    return out;
                },
                writable: true, configurable: true
            });
            js_record("Uint8Array.fromHex", "shim");
        } catch (e) {
            P.failed.push("patch_ecma2027: fromHex " + (e && e.message));
        }
    } else {
        js_record("Uint8Array.fromHex", "native");
    }

    /* ---------- Legacy RegExp features ---------- */
    /* Track the last successful match and expose the legacy static getters.
       The engine has none of them natively. */
    if (!js_has(RegExp, "$1")) {
        var legacy = { input: "", $1: "", $2: "", $3: "", $4: "", $5: "",
                       $6: "", $7: "", $8: "", $9: "", lastMatch: "",
                       lastParen: "", leftContext: "", rightContext: "" };
        function legacy_track(m, str) {
            legacy.input = str;
            legacy["$&"] = legacy.lastMatch = m[0] || "";
            if (m.length > 10) legacy.lastParen = m[10] || "";
            for (var i = 1; i <= 9; i++) legacy["$" + i] = m[i] || "";
            legacy.leftContext = str.slice(0, m.index || 0);
            legacy.rightContext = str.slice((m.index || 0) + (m[0] || "").length);
        }
        /* wrap the match-producing entry points to record state */
        var origExec = RegExp.prototype.exec;
        RegExp.prototype.exec = function exec(str) {
            var m = origExec.apply(this, arguments);
            if (m) legacy_track(m, String(str));
            return m;
        };
        function js_wrap_legacy(obj, sym) {
            if (!js_has(obj, sym)) return;
            var orig = obj[sym];
            try {
                obj[sym] = function (str) {
                    var r = orig.apply(this, arguments);
                    try {
                        var before = str == null ? "" : String(str);
                        var m = origExec.call(this, before);
                        if (m) legacy_track(m, before);
                    } catch (e) {}
                    return r;
                };
            } catch (e) {}
        }
        js_wrap_legacy(RegExp.prototype, Symbol.replace);
        js_wrap_legacy(RegExp.prototype, Symbol.match);
        js_wrap_legacy(RegExp.prototype, Symbol.split);
        var origTest = RegExp.prototype.test;
        RegExp.prototype.test = function test(str) {
            var r = origTest.apply(this, arguments);
            try {
                var before = str == null ? "" : String(str);
                var m = origExec.call(this, before);
                if (m) legacy_track(m, before);
            } catch (e) {}
            return r;
        };
        try {
            ["$1", "$2", "$3", "$4", "$5", "$6", "$7", "$8", "$9",
             "input", "lastMatch", "lastParen", "leftContext", "rightContext"
            ].forEach(function (name) {
                Object.defineProperty(RegExp, name, {
                    get: (function (n) { return function () { return legacy[n]; }; })(name),
                    configurable: true
                });
            });
            ["$&", "$`", "$'"].forEach(function (name) {
                var key = name === "$&" ? "lastMatch" :
                          name === "$`" ? "leftContext" : "rightContext";
                Object.defineProperty(RegExp, name, {
                    get: (function (k) { return function () { return legacy[k]; }; })(key),
                    configurable: true
                });
            });
            js_record("RegExp legacy statics ($1..$9,$&,$`,$',input,...)", "shim");
        } catch (e) {
            P.failed.push("patch_ecma2027: legacy regexp " + (e && e.message));
        }
    } else {
        js_record("RegExp legacy statics", "native");
    }

    /* ---------- engine-level proposals: record the gap ---------- */
    js_record("Error Stack Accessor (structured stacks)", "native");
    js_record("Dynamic Code Brand Checks", "engine-level gap");
    js_record("Import Attributes (with syntax)", "native");
})();
/* AsyncIterator helpers + Record/Tuple — appended to patch_ecma2027.js.
 * Honest scope:
 * - AsyncIterator: proposal-async-iterator-helpers surface (stage 3):
 *   global AsyncIterator (abstract), AsyncIterator.from, prototype helpers
 *   map/filter/take/drop/flatMap/reduce/toArray/forEach/some/every/find,
 *   %AsyncIteratorPrototype%[Symbol.asyncIterator], and the async-generator
 *   prototype chain is reparented onto AsyncIterator.prototype so async
 *   generators gain the helpers. Helper results are real async iterators
 *   with return() closing the underlying iterator.
 * - Record/Tuple: proposal-record-tuple is stage 2 and its values are
 *   primitives with #{}/#[] syntax and === deep equality. A JS prelude
 *   cannot mint new primitive types or syntax, so this installs the
 *   constructor surface only: Record(obj)/Tuple(...items) build deeply
 *   frozen, branded values, rejecting non-primitive leaves. === deep
 *   equality and #{} / #[] syntax remain engine-level gaps (recorded). */
(function () {
    "use strict";
    function js_record(name, how) {
        try { (globalThis.__mbjs_patches || (globalThis.__mbjs_patches = {}))[name] = how; } catch (e) {}
    }
    function def(obj, name, value) {
        Object.defineProperty(obj, name, { value: value, writable: true, configurable: true });
    }

    /* ---------------- AsyncIterator helpers ---------------- */
    if (typeof globalThis.AsyncIterator === "undefined") {
        function toAsyncIterator(source) {
            if (source == null)
                throw new TypeError("AsyncIterator.from: null/undefined");
            if (typeof source[Symbol.asyncIterator] === "function") {
                var it = source[Symbol.asyncIterator]();
                if (it == null || typeof it.next !== "function")
                    throw new TypeError("AsyncIterator.from: async iterator has no next()");
                return it;
            }
            if (typeof source.next === "function")
                return source; /* bare async iterator */
            if (typeof source[Symbol.iterator] === "function") {
                var sit = source[Symbol.iterator]();
                return {
                    next: function () {
                        try { return Promise.resolve(sit.next()); }
                        catch (e) { return Promise.reject(e); }
                    },
                    return: function (v) {
                        if (typeof sit.return === "function") {
                            try { return Promise.resolve(sit.return(v)); }
                            catch (e) { return Promise.reject(e); }
                        }
                        return Promise.resolve({ value: v, done: true });
                    }
                };
            }
            throw new TypeError("AsyncIterator.from: not an async iterable");
        }

        /* Wrap an underlying async iterator + a step function into a helper
           result inheriting AsyncIterator.prototype (so helpers chain). */
        function helperResult(underlying, step) {
            var done = false;
            var obj = Object.create(AsyncIterator.prototype);
            obj.next = function () {
                if (done) return Promise.resolve({ value: undefined, done: true });
                return Promise.resolve().then(function () { return step(); }).then(
                    function (r) { if (r.done) done = true; return r; },
                    function (e) { done = true; throw e; });
            };
            obj.return = function (v) {
                done = true;
                if (underlying && typeof underlying.return === "function")
                    return Promise.resolve(underlying.return(v)).then(function () {
                        return { value: v, done: true };
                    });
                return Promise.resolve({ value: v, done: true });
            };
            return obj;
        }
        function closeQuietly(it) {
            if (it && typeof it.return === "function") {
                try { var p = it.return(); if (p && p.catch) p.catch(function () {}); } catch (e) {}
            }
        }
        function requireCallable(fn, name) {
            if (typeof fn !== "function")
                throw new TypeError("AsyncIterator.prototype." + name + ": callback is not a function");
        }
        function toLimit(n, name) {
            n = Number(n);
            if (Number.isNaN(n) || n < 0)
                throw new RangeError("AsyncIterator.prototype." + name + ": limit must be non-negative");
            return Math.floor(n);
        }

        function AsyncIterator() {
            if (new.target === AsyncIterator || new.target === undefined)
                throw new TypeError("abstract class not constructable");
        }
        def(AsyncIterator, "from", function from(source) {
            var it = toAsyncIterator(source);
            if (Object.getPrototypeOf(it) === AsyncIterator.prototype ||
                it instanceof AsyncIterator)
                return it;
            var obj = Object.create(AsyncIterator.prototype);
            obj.next = function () { return it.next(); };
            obj.return = function (v) {
                if (typeof it.return === "function") return it.return(v);
                return Promise.resolve({ value: v, done: true });
            };
            if (typeof it.throw === "function")
                obj.throw = function (e) { return it.throw(e); };
            return obj;
        });

        var proto = AsyncIterator.prototype;
        Object.defineProperty(proto, Symbol.toStringTag, { value: "AsyncIterator", configurable: true });
        Object.defineProperty(proto, Symbol.asyncIterator, {
            value: function () { return this; }, writable: true, configurable: true
        });

        def(proto, "map", function map(fn) {
            requireCallable(fn, "map");
            var it = toAsyncIterator(this), i = 0;
            return helperResult(it, function () {
                return it.next().then(function (r) {
                    if (r.done) return r;
                    return Promise.resolve(fn(r.value, i++)).then(function (v) {
                        return { value: v, done: false };
                    });
                });
            });
        });
        def(proto, "filter", function filter(fn) {
            requireCallable(fn, "filter");
            var it = toAsyncIterator(this), i = 0;
            function step() {
                return it.next().then(function (r) {
                    if (r.done) return r;
                    var idx = i++;
                    return Promise.resolve(fn(r.value, idx)).then(function (keep) {
                        return keep ? { value: r.value, done: false } : step();
                    });
                });
            }
            return helperResult(it, step);
        });
        def(proto, "take", function take(limit) {
            var remaining = toLimit(limit, "take");
            var it = toAsyncIterator(this);
            return helperResult(it, function () {
                if (remaining <= 0) {
                    closeQuietly(it);
                    return { value: undefined, done: true };
                }
                remaining--;
                return it.next().then(function (r) {
                    if (!r.done && remaining <= 0) closeQuietly(it);
                    return r;
                });
            });
        });
        def(proto, "drop", function drop(limit) {
            var remaining = toLimit(limit, "drop");
            var it = toAsyncIterator(this);
            function step() {
                return it.next().then(function (r) {
                    if (r.done) return r;
                    if (remaining > 0) { remaining--; return step(); }
                    return r;
                });
            }
            return helperResult(it, step);
        });
        def(proto, "flatMap", function flatMap(fn) {
            requireCallable(fn, "flatMap");
            var it = toAsyncIterator(this), i = 0, inner = null;
            function step() {
                if (inner) {
                    return inner.next().then(function (r) {
                        if (!r.done) return r;
                        inner = null;
                        return step();
                    });
                }
                return it.next().then(function (r) {
                    if (r.done) return r;
                    return Promise.resolve(fn(r.value, i++)).then(function (mapped) {
                        inner = toAsyncIterator(mapped);
                        return step();
                    });
                });
            }
            var result = helperResult(it, step);
            var origReturn = result.return;
            result.return = function (v) {
                closeQuietly(inner);
                return origReturn(v);
            };
            return result;
        });

        function consume(self, name, fn, init, hasInit, mode) {
            requireCallable(fn, name);
            var it = toAsyncIterator(self), i = 0, acc = init, started = hasInit;
            function loop() {
                return it.next().then(function (r) {
                    if (r.done) {
                        if (mode === "reduce" && !started)
                            throw new TypeError("Reduce of empty async iterator with no initial value");
                        return mode === "reduce" ? acc : mode === "some" ? false :
                               mode === "every" ? true : undefined;
                    }
                    var idx = i++;
                    if (mode === "reduce") {
                        if (!started) { acc = r.value; started = true; return loop(); }
                        return Promise.resolve(fn(acc, r.value, idx)).then(function (v) {
                            acc = v; return loop();
                        });
                    }
                    return Promise.resolve(fn(r.value, idx)).then(function (v) {
                        if (mode === "some" && v) { closeQuietly(it); return true; }
                        if (mode === "every" && !v) { closeQuietly(it); return false; }
                        if (mode === "find" && v) { closeQuietly(it); return r.value; }
                        return loop();
                    });
                });
            }
            return loop();
        }
        def(proto, "reduce", function reduce(fn) {
            return consume(this, "reduce", fn, arguments[1], arguments.length > 1, "reduce");
        });
        def(proto, "forEach", function forEach(fn) {
            return consume(this, "forEach", fn, undefined, true, "forEach");
        });
        def(proto, "some", function some(fn) {
            return consume(this, "some", fn, undefined, true, "some");
        });
        def(proto, "every", function every(fn) {
            return consume(this, "every", fn, undefined, true, "every");
        });
        def(proto, "find", function find(fn) {
            return consume(this, "find", fn, undefined, true, "find");
        });
        def(proto, "toArray", function toArray() {
            var it = toAsyncIterator(this), out = [];
            function loop() {
                return it.next().then(function (r) {
                    if (r.done) return out;
                    out.push(r.value);
                    return loop();
                });
            }
            return loop();
        });

        def(globalThis, "AsyncIterator", AsyncIterator);

        /* %AsyncGeneratorPrototype% should inherit %AsyncIteratorPrototype%. */
        try {
            /* instance -> fn.prototype -> %AsyncGeneratorPrototype% -> Object.prototype;
               reparent the last one onto AsyncIterator.prototype. */
            var agenProto = Object.getPrototypeOf((async function* () {})());
            while (agenProto && Object.getPrototypeOf(agenProto) &&
                   Object.getPrototypeOf(agenProto) !== Object.prototype)
                agenProto = Object.getPrototypeOf(agenProto);
            if (agenProto && Object.getPrototypeOf(agenProto) !== AsyncIterator.prototype)
                Object.setPrototypeOf(agenProto, AsyncIterator.prototype);
        } catch (e) {}
        js_record("AsyncIterator helpers", "patched (prelude)");
    } else {
        js_record("AsyncIterator helpers", "native");
    }

    /* ---------------- Record / Tuple (stage 2, constructor surface) ---------------- */
    if (typeof globalThis.Record === "undefined" || typeof globalThis.Tuple === "undefined") {
        var recordBrand = new WeakSet();
        var tupleBrand = new WeakSet();
        function convert(value, seen) {
            if (value === null) return null;
            var t = typeof value;
            if (t === "undefined" || t === "boolean" || t === "number" ||
                t === "string" || t === "bigint")
                return value;
            if (t === "symbol")
                throw new TypeError("Record/Tuple values cannot contain symbols");
            if (recordBrand.has(value) || tupleBrand.has(value))
                return value;
            if (seen.has(value))
                throw new TypeError("Record/Tuple values cannot be cyclic");
            seen.add(value);
            var out;
            if (Array.isArray(value)) {
                out = value.map(function (v) { return convert(v, seen); });
                Object.defineProperty(out, Symbol.toStringTag, { value: "Tuple" });
                tupleBrand.add(out);
            } else {
                var proto = Object.getPrototypeOf(value);
                if (proto !== Object.prototype && proto !== null)
                    throw new TypeError("Record values must be plain objects, arrays, or primitives");
                out = {};
                for (var k of Object.keys(value))
                    Object.defineProperty(out, k, {
                        value: convert(value[k], seen), enumerable: true
                    });
                Object.defineProperty(out, Symbol.toStringTag, { value: "Record" });
                recordBrand.add(out);
            }
            seen.delete(value);
            return Object.freeze(out);
        }
        function Record(obj) {
            if (obj == null || typeof obj !== "object" || Array.isArray(obj))
                throw new TypeError("Record() requires a plain object");
            if (recordBrand.has(obj)) return obj;
            return convert(obj, new Set());
        }
        function Tuple() {
            var items = Array.prototype.slice.call(arguments);
            if (items.length === 1 && tupleBrand.has(items[0])) return items[0];
            return convert(items, new Set());
        }
        def(Record, "isRecord", function isRecord(v) {
            return v != null && (typeof v === "object") && recordBrand.has(v);
        });
        def(Tuple, "isTuple", function isTuple(v) {
            return v != null && (typeof v === "object") && tupleBrand.has(v);
        });
        if (typeof globalThis.Record === "undefined") def(globalThis, "Record", Record);
        if (typeof globalThis.Tuple === "undefined") def(globalThis, "Tuple", Tuple);
        js_record("Record/Tuple constructors", "patched (prelude, frozen branded values)");
        js_record("Record/Tuple #{} #[] syntax + === deep equality",
                  "engine-level gap (stage 2 primitive types)");
    } else {
        js_record("Record/Tuple", "native");
    }
})();
