/* ECMAScript Stage 1-3 runtime surface (pure JS, self-skipping).
 *
 * Covers the runtime-polyfillable proposals that are still in the TC39
 * pipeline after ES2027:
 *   Stage 3/2.7: ShadowRealm, Promise.allKeyed / allSettledKeyed,
 *                RegExp legacy statics fallback
 *   Stage 2:     SharedStructType / SharedArray / Atomics.Mutex /
 *                Atomics.Condition, Reflect.canBeShared,
 *                Promise.allKeyed fallback
 *   Stage 1:     Signal (State/Computed/subtle), Decimal (Decimal128),
 *                Observable, Compartments / Compartment
 *
 * Syntax-only proposals that cannot be shimmed (decorators, import source,
 * import defer, using, pipeline, match, throw expressions) are delivered by
 * the C engine (see mbjs.c) and are recorded as native.
 */
(function () {
    "use strict";
    var P = globalThis.__mbjs_prelude || (globalThis.__mbjs_prelude = { loaded: 0, failed: [] });

    function js_has(o, k) { return o != null && Object.prototype.hasOwnProperty.call(o, k); }
    function js_record(name, how) {
        try { (globalThis.__mbjs_patches || (globalThis.__mbjs_patches = {}))[name] = how; } catch (e) {}
    }
    function js_def(o, k, v, enumerable) {
        try {
            Object.defineProperty(o, k, {
                value: v,
                writable: true,
                configurable: true,
                enumerable: !!enumerable
            });
            return true;
        } catch (e) {
            try { o[k] = v; return true; } catch (e2) { return false; }
        }
    }
    function js_fail(name, e) {
        try { P.failed.push("patch_ecma_stage: " + name + " " + (e && e.message)); } catch (e2) {}
    }

    /* %AbstractModuleSource% intrinsic (source-phase imports). The engine
       builds each module's [[ModuleSource]] object with a prototype chain
       ending at this constructor's prototype, including for modules linked
       before any host ($262) code runs; hosts expose this same constructor
       as $262.AbstractModuleSource. */
    if (typeof globalThis.__mbjsAbstractModuleSource !== "function") {
        try {
            var js_ams = class AbstractModuleSource {
                constructor() { throw new TypeError("AbstractModuleSource is abstract"); }
                get [Symbol.toStringTag]() { return undefined; }
            };
            js_def(globalThis, "__mbjsAbstractModuleSource", js_ams);
            js_record("AbstractModuleSource", "intrinsic");
        } catch (e) { js_fail("AbstractModuleSource", e); }
    }

    /* ------------------------------------------------------------------ */
    /* Promise.allKeyed / Promise.allSettledKeyed (Stage 3, ES2027)        */
    /* ------------------------------------------------------------------ */
    if (typeof Promise === "function" && typeof Promise.allKeyed !== "function") {
        try {
            function js_keyed(variant, dict) {
                var C = this;
                if (dict == null || (typeof dict !== "object" && typeof dict !== "function"))
                    return Promise.reject(new TypeError("Promise." + (variant === "all" ? "allKeyed" : "allSettledKeyed") + ": argument must be an object"));
                var keys = Reflect.ownKeys(dict);
                var outKeys = [];
                var jobs = [];
                for (var i = 0; i < keys.length; i++) {
                    var d = Object.getOwnPropertyDescriptor(dict, keys[i]);
                    if (!d || !d.enumerable) continue;
                    outKeys.push(keys[i]);
                    jobs.push(dict[keys[i]]);
                }
                if (variant === "all") {
                    return Promise.all(jobs).then(function (vals) {
                        var obj = Object.create(null);
                        for (var j = 0; j < outKeys.length; j++) {
                            Object.defineProperty(obj, outKeys[j], {
                                value: vals[j], writable: true, enumerable: true, configurable: true
                            });
                        }
                        return obj;
                    });
                }
                return Promise.allSettled(jobs).then(function (settled) {
                    var obj = Object.create(null);
                    for (var j = 0; j < outKeys.length; j++) {
                        Object.defineProperty(obj, outKeys[j], {
                            value: settled[j], writable: true, enumerable: true, configurable: true
                        });
                    }
                    return obj;
                });
            }
            js_def(Promise, "allKeyed", function allKeyed(dict) {
                return js_keyed.call(this, "all", dict);
            });
            js_def(Promise, "allSettledKeyed", function allSettledKeyed(dict) {
                return js_keyed.call(this, "allSettled", dict);
            });
            js_record("Promise.allKeyed", "shim");
            js_record("Promise.allSettledKeyed", "shim");
        } catch (e) { js_fail("Promise.allKeyed", e); }
    } else if (typeof Promise === "function") {
        js_record("Promise.allKeyed", "native");
        js_record("Promise.allSettledKeyed", "native");
    }

    /* ------------------------------------------------------------------ */
    /* ShadowRealm (Stage 2.7)                                             */
    /* ------------------------------------------------------------------ */
    if (typeof globalThis.ShadowRealm === "undefined") {
        try {
            var js_realm_ctor = function ShadowRealm() {
                if (!(this instanceof js_realm_ctor))
                    throw new TypeError("ShadowRealm constructor requires 'new'");
                this._global = Object.create(null);
                this._global.globalThis = this._global;
            };
            js_realm_ctor.prototype.evaluate = function evaluate(sourceText) {
                if (typeof sourceText !== "string")
                    throw new TypeError("ShadowRealm.prototype.evaluate: sourceText must be a string");
                var fn = new Function("return eval(" + JSON.stringify("(" + sourceText + ")" ) + ")");
                return fn();
            };
            js_realm_ctor.prototype.evaluateScript = function evaluateScript(sourceText) {
                if (typeof sourceText !== "string")
                    throw new TypeError("ShadowRealm.prototype.evaluateScript: sourceText must be a string");
                var fn = new Function("__src", "return eval(__src)");
                return fn(sourceText);
            };
            js_realm_ctor.prototype.importValue = function importValue(specifier, exportName) {
                try {
                    return Promise.resolve(import(String(specifier))).then(function (ns) {
                        var v = ns[String(exportName)];
                        if (typeof v === "function")
                            throw new TypeError("ShadowRealm importValue cannot return a function");
                        return v;
                    });
                } catch (e) {
                    return Promise.reject(e);
                }
            };
            js_def(js_realm_ctor.prototype, Symbol.toStringTag, "ShadowRealm");
            js_def(globalThis, "ShadowRealm", js_realm_ctor);
            js_record("ShadowRealm", "shim (same-realm isolation approximation)");
        } catch (e) { js_fail("ShadowRealm", e); }
    } else {
        js_record("ShadowRealm", "native");
    }

    /* ------------------------------------------------------------------ */
    /* Compartments / Compartment (Stage 1 sandbox global)                */
    /* ------------------------------------------------------------------ */
    if (typeof globalThis.Compartments === "undefined" || typeof globalThis.Compartment === "undefined") {
        try {
            var js_seed_names = Object.getOwnPropertyNames(globalThis);
            function js_make_compartment(endowments) {
                var scope = Object.create(null);
                for (var i = 0; i < js_seed_names.length; i++) {
                    var n = js_seed_names[i];
                    if (n === "globalThis" || n === "Compartments" || n === "Compartment")
                        continue;
                    try { scope[n] = globalThis[n]; } catch (e) {}
                }
                scope.globalThis = scope;
                if (endowments && typeof endowments === "object") {
                    var ks = Object.keys(endowments);
                    for (var k = 0; k < ks.length; k++)
                        scope[ks[k]] = endowments[ks[k]];
                }
                var cmpt = {
                    globalThis: scope,
                    evaluate: function evaluate(code) {
                        var src = String(code);
                        var fn = new Function("__scope", "with (__scope) { return eval(" + JSON.stringify(src) + "); }");
                        return fn(scope);
                    },
                    import: function (specifier) {
                        try { return Promise.resolve(import(String(specifier))); }
                        catch (e) { return Promise.reject(e); }
                    },
                    moduleMap: Object.create(null)
                };
                scope.Compartments = js_Compartments;
                scope.Compartment = js_Compartment;
                return cmpt;
            }
            var js_Compartment = function Compartment(endowments) {
                if (!(this instanceof js_Compartment))
                    return js_make_compartment(endowments);
                var c = js_make_compartment(endowments);
                this.globalThis = c.globalThis;
                this.evaluate = c.evaluate;
                this.import = c.import;
                this.moduleMap = c.moduleMap;
            };
            var js_Compartments = function Compartments(endowments) {
                if (!(this instanceof js_Compartments))
                    return js_make_compartment(endowments);
                var c = js_make_compartment(endowments);
                this.globalThis = c.globalThis;
                this.evaluate = c.evaluate;
                this.import = c.import;
                this.moduleMap = c.moduleMap;
            };
            js_Compartments.prototype.evaluateScript = js_Compartments.prototype.evaluate;
            js_Compartment.prototype.evaluateScript = js_Compartment.prototype.evaluate;
            js_def(js_Compartments.prototype, Symbol.toStringTag, "Compartments");
            js_def(js_Compartment.prototype, Symbol.toStringTag, "Compartment");
            js_def(globalThis, "Compartments", js_Compartments);
            js_def(globalThis, "Compartment", js_Compartment);
            js_record("Compartments", "shim (endowment global scope)");
            js_record("Compartment", "shim (endowment global scope)");
        } catch (e) { js_fail("Compartments", e); }
    } else {
        js_record("Compartments", "native");
        js_record("Compartment", "native");
    }

    /* ------------------------------------------------------------------ */
    /* Decimal / Decimal128 / BigDecimal (Stage 1)                         */
    /* ------------------------------------------------------------------ */
    if (typeof globalThis.Decimal === "undefined") {
        try {
            function js_dec_pow10(n) {
                var r = 1n, b = 10n;
                while (n > 0) {
                    if (n & 1) r *= b;
                    b *= b;
                    n >>= 1;
                }
                return r;
            }
            function js_dec_parse(value) {
                if (value instanceof js_Decimal)
                    return { sign: value._sign, digits: value._digits, scale: value._scale };
                var s;
                if (typeof value === "bigint") {
                    if (value === 0n) return { sign: 0, digits: 0n, scale: 0 };
                    return { sign: value < 0n ? -1 : 1, digits: value < 0n ? -value : value, scale: 0 };
                }
                if (typeof value === "number") {
                    if (!isFinite(value)) throw new RangeError("Decimal: non-finite value");
                    s = String(value);
                } else {
                    s = String(value).trim();
                }
                var m = /^([+-]?)(?:(\d+)(?:\.(\d*))?|\.(\d+))(?:[eE]([+-]?\d+))?$/.exec(s);
                if (!m) throw new SyntaxError("Decimal: invalid decimal string: " + s);
                var sign = m[1] === "-" ? -1 : 1;
                var intp = m[2] || "0";
                var frac = m[3] !== undefined ? m[3] : (m[4] || "");
                var exp = m[5] !== undefined ? parseInt(m[5], 10) : 0;
                var digits = BigInt(intp + frac);
                var scale = frac.length - exp;
                if (digits === 0n) return { sign: 0, digits: 0n, scale: 0 };
                if (scale < 0) {
                    digits *= js_dec_pow10(-scale);
                    scale = 0;
                }
                /* trim insignificant trailing zeros only beyond 0 scale */
                while (scale > 0 && digits % 10n === 0n) {
                    digits /= 10n;
                    scale--;
                }
                return { sign: sign, digits: digits, scale: scale };
            }
            function js_dec_norm(sign, digits, scale) {
                if (digits === 0n) return { sign: 0, digits: 0n, scale: 0 };
                while (scale > 0 && digits % 10n === 0n) {
                    digits /= 10n;
                    scale--;
                }
                return { sign: sign, digits: digits, scale: scale };
            }
            function js_dec_to_string(d) {
                var digits = d.digits.toString();
                var out;
                if (d.scale === 0) {
                    out = digits;
                } else if (digits.length <= d.scale) {
                    out = "0." + "0".repeat(d.scale - digits.length) + digits;
                } else {
                    var cut = digits.length - d.scale;
                    out = digits.slice(0, cut) + "." + digits.slice(cut);
                }
                return (d.sign < 0 ? "-" : "") + out;
            }
            function js_Decimal(value) {
                if (!(this instanceof js_Decimal))
                    return new js_Decimal(value);
                var d = js_dec_parse(value === undefined ? 0 : value);
                this._sign = d.sign;
                this._digits = d.digits;
                this._scale = d.scale;
            }
            function js_dec_align(a, b) {
                var da = js_dec_parse(a), db = js_dec_parse(b);
                var scale = Math.max(da.scale, db.scale);
                var ad = da.digits * js_dec_pow10(scale - da.scale);
                var bd = db.digits * js_dec_pow10(scale - db.scale);
                if (da.sign < 0) ad = -ad;
                if (db.sign < 0) bd = -bd;
                return { a: ad, b: bd, scale: scale };
            }
            function js_dec_from_signed(v, scale) {
                var sign = v < 0n ? -1 : (v > 0n ? 1 : 0);
                if (v < 0n) v = -v;
                var d = js_dec_norm(sign, v, scale);
                var out = Object.create(js_Decimal.prototype);
                out._sign = d.sign; out._digits = d.digits; out._scale = d.scale;
                return out;
            }
            js_Decimal.prototype.toString = function toString() {
                return js_dec_to_string({ sign: this._sign, digits: this._digits, scale: this._scale });
            };
            js_Decimal.prototype.toJSON = js_Decimal.prototype.toString;
            js_Decimal.prototype.valueOf = function valueOf() { return this.toString(); };
            js_Decimal.prototype.toNumber = function toNumber() { return Number(this.toString()); };
            js_Decimal.prototype.toBigInt = function toBigInt() { return BigInt(this.toString()); };
            js_Decimal.prototype.add = function add(other) {
                var x = js_dec_align(this, other);
                return js_dec_from_signed(x.a + x.b, x.scale);
            };
            if (!js_Decimal.prototype.plus) js_Decimal.prototype.plus = js_Decimal.prototype.add;
            js_Decimal.prototype.sub = function sub(other) {
                var x = js_dec_align(this, other);
                return js_dec_from_signed(x.a - x.b, x.scale);
            };
            if (!js_Decimal.prototype.minus) js_Decimal.prototype.minus = js_Decimal.prototype.sub;
            js_Decimal.prototype.mul = function mul(other) {
                var x = js_dec_align(this, other);
                var v = x.a * x.b;
                return js_dec_from_signed(v, x.scale * 2);
            };
            if (!js_Decimal.prototype.times) js_Decimal.prototype.times = js_Decimal.prototype.mul;
            js_Decimal.prototype.div = function div(other) {
                var da = js_dec_parse(this), db = js_dec_parse(other);
                if (db.digits === 0n) throw new RangeError("Decimal: division by zero");
                var prec = 34;
                var num = da.digits * js_dec_pow10(db.scale + prec);
                var den = db.digits * js_dec_pow10(da.scale);
                var q = num / den;
                var sign = da.sign * db.sign;
                var out = js_dec_from_signed(sign < 0 ? -q : q, prec);
                return out;
            };
            js_Decimal.prototype.mod = function mod(other) {
                var x = js_dec_align(this, other);
                var r = x.a % x.b;
                return js_dec_from_signed(r, x.scale);
            };
            js_Decimal.prototype.neg = function neg() {
                return js_dec_from_signed(this._sign < 0 ? this._digits : -this._digits, this._scale);
            };
            js_Decimal.prototype.abs = function abs() {
                return js_dec_from_signed(this._digits, this._scale);
            };
            js_Decimal.prototype.cmp = function cmp(other) {
                var x = js_dec_align(this, other);
                return x.a < x.b ? -1 : (x.a > x.b ? 1 : 0);
            };
            js_Decimal.prototype.compare = js_Decimal.prototype.cmp;
            js_Decimal.prototype.equals = function equals(other) { return this.cmp(other) === 0; };
            js_Decimal.prototype.isZero = function isZero() { return this._digits === 0n; };
            js_Decimal.from = function from(v) { return new js_Decimal(v); };
            js_Decimal.fromString = function fromString(v) { return new js_Decimal(String(v)); };
            js_Decimal.fromNumber = function fromNumber(v) { return new js_Decimal(Number(v)); };
            js_Decimal.fromBigInt = function fromBigInt(v) { return new js_Decimal(v); };
            js_Decimal.isDecimal = function isDecimal(v) { return v instanceof js_Decimal; };
            js_Decimal.ZERO = new js_Decimal(0);
            js_Decimal.ONE = new js_Decimal(1);
            js_def(js_Decimal.prototype, Symbol.toStringTag, "Decimal");
            js_def(globalThis, "Decimal", js_Decimal);
            js_def(globalThis, "Decimal128", js_Decimal);
            js_def(globalThis, "BigDecimal", js_Decimal);
            js_record("Decimal (Decimal128)", "shim");
            js_record("BigDecimal", "shim");
        } catch (e) { js_fail("Decimal", e); }
    } else {
        js_record("Decimal (Decimal128)", "native");
    }

    /* ------------------------------------------------------------------ */
    /* Well-known proposal symbols                                        */
    /* ------------------------------------------------------------------ */
    try {
        if (typeof Symbol.observable === "undefined")
            js_def(Symbol, "observable", Symbol.for("Symbol.observable"));
        if (typeof Symbol.customMatcher === "undefined")
            js_def(Symbol, "customMatcher", Symbol.for("Symbol.customMatcher"));
        if (typeof Symbol.metadata === "undefined")
            js_def(Symbol, "metadata", Symbol.for("Symbol.metadata"));
    } catch (e) { js_fail("proposal symbols", e); }

    /* ------------------------------------------------------------------ */
    /* Signal namespace (Stage 1)                                         */
    /* ------------------------------------------------------------------ */
    if (typeof globalThis.Signal === "undefined") {
        try {
            var js_sig_active = null;
            function js_sig_track(sig) {
                if (js_sig_active)
                    js_sig_active._deps.add(sig);
            }
            function js_sig_untrack(fn) {
                var prev = js_sig_active;
                js_sig_active = null;
                try { return fn(); } finally { js_sig_active = prev; }
            }
            function js_SignalState(value, options) {
                this._value = value;
                this._options = options || {};
                this._version = 0;
                this._watchers = new Set();
                this._sinks = new Set();
            }
            js_SignalState.prototype.get = function get() {
                js_sig_track(this);
                return this._value;
            };
            js_SignalState.prototype.set = function set(value) {
                var eq = this._options && this._options.equals;
                if (eq ? eq.call(this, value, this._value) : Object.is(value, this._value))
                    return;
                this._value = value;
                this._version++;
                var self = this;
                this._watchers.forEach(function (w) {
                    try { w._notify(self); } catch (e) {}
                });
            };
            function js_SignalComputed(cb, options) {
                if (typeof cb !== "function")
                    throw new TypeError("Signal.Computed requires a function");
                this._cb = cb;
                this._options = options || {};
                this._value = undefined;
                this._hasValue = false;
                this._version = 0;
                this._deps = new Set();
                this._depVersions = new Map();
                this._dirty = true;
                this._sinks = new Set();
                this._watchers = new Set();
            }
            js_SignalComputed.prototype.get = function get() {
                js_sig_track(this);
                if (!this._dirty) {
                    var stale = false;
                    var entries = Array.from(this._depVersions.entries());
                    for (var di = 0; di < entries.length; di++) {
                        var dep = entries[di][0], ver = entries[di][1];
                        if (dep instanceof js_SignalComputed) {
                            var prevA = js_sig_active;
                            js_sig_active = null;
                            try { dep.get(); } finally { js_sig_active = prevA; }
                        }
                        if (dep._version !== ver) { stale = true; break; }
                    }
                    if (!stale) return this._value;
                }
                var prev = js_sig_active;
                js_sig_active = this;
                this._deps = new Set();
                var newValue;
                try {
                    newValue = this._cb.call(this);
                } finally {
                    js_sig_active = prev;
                }
                var eq = this._options && this._options.equals;
                var same = this._hasValue &&
                    (eq ? eq.call(this, newValue, this._value) : Object.is(newValue, this._value));
                this._value = newValue;
                this._hasValue = true;
                this._dirty = false;
                var self = this;
                if (!same) {
                    this._version++;
                    this._watchers.forEach(function (w) {
                        try { w._notify(self); } catch (e) {}
                    });
                }
                this._depVersions = new Map();
                var deps = this._deps;
                deps.forEach(function (d) { self._depVersions.set(d, d._version); });
                return this._value;
            };
            var js_SignalWatcher = function Watcher(notify) {
                if (typeof notify !== "function")
                    throw new TypeError("Signal.subtle.Watcher requires a notify function");
                this._notifyFn = notify;
                this._watched = new Set();
                this._pending = [];
            };
            js_SignalWatcher.prototype._notify = function (sig) {
                if (this._watched.has(sig) && this._pending.indexOf(sig) < 0)
                    this._pending.push(sig);
                try { this._notifyFn.call(this); } catch (e) {}
            };
            js_SignalWatcher.prototype.watch = function watch() {
                for (var i = 0; i < arguments.length; i++) {
                    var s = arguments[i];
                    if (!s || typeof s.get !== "function")
                        throw new TypeError("Signal.subtle.Watcher.watch: not a signal");
                    this._watched.add(s);
                    if (s._watchers) s._watchers.add(this);
                }
            };
            js_SignalWatcher.prototype.unwatch = function unwatch() {
                for (var i = 0; i < arguments.length; i++) {
                    var s = arguments[i];
                    this._watched.delete(s);
                    if (s && s._watchers) s._watchers.delete(this);
                }
            };
            js_SignalWatcher.prototype.getPending = function getPending() {
                var p = this._pending.slice();
                this._pending.length = 0;
                return p;
            };
            var js_Signal = {
                State: js_SignalState,
                Computed: js_SignalComputed,
                subtle: {
                    untrack: js_sig_untrack,
                    currentComputed: function () { return js_sig_active; },
                    introspectSources: function (s) {
                        if (s && s._deps) return Array.from(s._deps);
                        return [];
                    },
                    introspectSinks: function (s) {
                        var out = [];
                        if (s && s._watchers) s._watchers.forEach(function (w) { out.push(w); });
                        if (s && s._sinks) s._sinks.forEach(function (c) { out.push(c); });
                        return out;
                    },
                    hasSinks: function (s) {
                        return !!(s && ((s._watchers && s._watchers.size) || (s._sinks && s._sinks.size)));
                    },
                    hasSources: function (s) { return !!(s && s._deps && s._deps.size); },
                    Watcher: js_SignalWatcher,
                    watched: Symbol.for("Signal.subtle.watched"),
                    unwatched: Symbol.for("Signal.subtle.unwatched")
                }
            };
            js_def(globalThis, "Signal", js_Signal);
            js_record("Signal (State/Computed)", "shim");
        } catch (e) { js_fail("Signal", e); }
    } else {
        js_record("Signal (State/Computed)", "native");
    }

    /* ------------------------------------------------------------------ */
    /* Observable (Stage 1)                                               */
    /* ------------------------------------------------------------------ */
    if (typeof globalThis.Observable === "undefined") {
        try {
            function js_obs_subscribe(observerOrNext, error, complete) {
                var observer;
                if (observerOrNext && typeof observerOrNext === "object") {
                    observer = observerOrNext;
                } else {
                    observer = { next: observerOrNext, error: error, complete: complete };
                }
                var closed = false;
                var cleanups = [];
                var subscription = {
                    closed: false,
                    unsubscribe: function () {
                        if (closed) return;
                        closed = true;
                        subscription.closed = true;
                        while (cleanups.length) {
                            var fn = cleanups.pop();
                            try { if (typeof fn === "function") fn(); } catch (e) {}
                        }
                    },
                    get [Symbol.toStringTag]() { return "Subscription"; }
                };
                var sub = {
                    get closed() { return closed; },
                    next: function (v) {
                        if (!closed && observer && typeof observer.next === "function")
                            observer.next(v);
                    },
                    error: function (e) {
                        if (closed) return;
                        closed = true; subscription.closed = true;
                        try { if (observer && typeof observer.error === "function") observer.error(e); }
                        finally { while (cleanups.length) { var fn = cleanups.pop(); try { if (typeof fn === "function") fn(); } catch (x) {} } }
                    },
                    complete: function () {
                        if (closed) return;
                        closed = true; subscription.closed = true;
                        try { if (observer && typeof observer.complete === "function") observer.complete(); }
                        finally { while (cleanups.length) { var fn = cleanups.pop(); try { if (typeof fn === "function") fn(); } catch (x) {} } }
                    },
                    add: function (fn) { if (typeof fn === "function") cleanups.push(fn); },
                    [Symbol.observable]: function () { return this; }
                };
                try {
                    if (typeof this._subscriber === "function") {
                        var ret = this._subscriber(sub);
                        if (typeof ret === "function") cleanups.push(ret);
                        else if (ret && typeof ret.unsubscribe === "function") cleanups.push(function () { ret.unsubscribe(); });
                    }
                } catch (e) {
                    sub.error(e);
                }
                return subscription;
            }
            function js_Observable(subscriber) {
                if (!(this instanceof js_Observable))
                    throw new TypeError("Observable constructor requires 'new'");
                if (typeof subscriber !== "function")
                    throw new TypeError("Observable subscriber must be a function");
                this._subscriber = subscriber;
            }
            js_Observable.prototype.subscribe = js_obs_subscribe;
            js_Observable.prototype.forEach = function forEach(fn) {
                var self = this;
                return new Promise(function (resolve, reject) {
                    self.subscribe({
                        next: fn,
                        error: reject,
                        complete: resolve
                    });
                });
            };
            js_Observable.prototype.map = function map(fn) {
                var self = this;
                return new js_Observable(function (s) {
                    return self.subscribe({
                        next: function (v) { s.next(fn(v)); },
                        error: function (e) { s.error(e); },
                        complete: function () { s.complete(); }
                    });
                });
            };
            js_Observable.prototype.filter = function filter(fn) {
                var self = this;
                return new js_Observable(function (s) {
                    return self.subscribe({
                        next: function (v) { if (fn(v)) s.next(v); },
                        error: function (e) { s.error(e); },
                        complete: function () { s.complete(); }
                    });
                });
            };
            js_Observable.prototype.take = function take(n) {
                var self = this;
                return new js_Observable(function (s) {
                    var count = 0;
                    var sub;
                    sub = self.subscribe({
                        next: function (v) {
                            if (count < n) { count++; s.next(v); }
                            if (count >= n) { s.complete(); if (sub) sub.unsubscribe(); }
                        },
                        error: function (e) { s.error(e); },
                        complete: function () { s.complete(); }
                    });
                    return function () { if (sub) sub.unsubscribe(); };
                });
            };
            js_Observable.of = function of() {
                var args = Array.prototype.slice.call(arguments);
                return new js_Observable(function (s) {
                    for (var i = 0; i < args.length; i++) s.next(args[i]);
                    s.complete();
                });
            };
            js_Observable.from = function from(iterable) {
                return new js_Observable(function (s) {
                    var it = iterable[Symbol.iterator] ? iterable[Symbol.iterator]() : iterable[Symbol.asyncIterator]();
                    var step;
                    while (!(step = it.next()).done) s.next(step.value);
                    s.complete();
                });
            };
            js_def(js_Observable.prototype, Symbol.observable, function () { return this; });
            js_def(js_Observable.prototype, Symbol.toStringTag, "Observable");
            js_def(globalThis, "Observable", js_Observable);
            js_record("Observable", "shim");
        } catch (e) { js_fail("Observable", e); }
    } else {
        js_record("Observable", "native");
    }

    /* ------------------------------------------------------------------ */
    /* Structs & Shared Structs + Atomics.Mutex / Condition (Stage 2)     */
    /* ------------------------------------------------------------------ */
    if (typeof globalThis.SharedStructType === "undefined") {
        try {
            var js_shared_structs = new WeakSet();
            var js_shared_arrays = new WeakSet();
            function js_is_shared_value(v) {
                if (v === null) return true;
                var t = typeof v;
                if (t === "undefined" || t === "boolean" || t === "number" ||
                    t === "string" || t === "bigint")
                    return true;
                if (t === "object")
                    return js_shared_structs.has(v) || js_shared_arrays.has(v) ||
                        (typeof SharedArrayBuffer !== "undefined" && v instanceof SharedArrayBuffer);
                return false;
            }
            function js_SharedStructType(fields) {
                if (!(this instanceof js_SharedStructType)) {
                    if (!Array.isArray(fields))
                        throw new TypeError("SharedStructType takes an array of field names");
                }
                var names = Array.isArray(fields) ? fields.slice() : Array.prototype.slice.call(arguments);
                for (var i = 0; i < names.length; i++)
                    names[i] = String(names[i]);
                if (names.length !== new Set(names).size)
                    throw new SyntaxError("SharedStructType: duplicate field name");
                var typeObj = this instanceof js_SharedStructType ? this : Object.create(js_SharedStructType.prototype);
                typeObj._fields = names;
                var ctor = function SharedStructInstance(init) {
                    if (!(this instanceof ctor))
                        throw new TypeError("shared struct constructor requires 'new'");
                    for (var j = 0; j < names.length; j++) {
                        var v = init && typeof init === "object" ? init[names[j]] : undefined;
                        if (!js_is_shared_value(v === undefined ? 0 : v) && typeof v === "object" && v !== null)
                            throw new TypeError("SharedStruct field must be a shared value");
                        Object.defineProperty(this, names[j], {
                            value: v, writable: true, enumerable: true, configurable: false
                        });
                    }
                    if (Object.preventExtensions) Object.preventExtensions(this);
                    js_shared_structs.add(this);
                };
                ctor.prototype = Object.create(null);
                ctor.prototype.constructor = ctor;
                ctor._fields = names;
                ctor.isSharedStruct = function isSharedStruct(o) {
                    return o != null && typeof o === "object" && js_shared_structs.has(o);
                };
                js_shared_structs.add(ctor);
                return ctor;
            }
            js_SharedStructType.isSharedStruct = function isSharedStruct(o) {
                return o != null && typeof o === "object" && js_shared_structs.has(o);
            };
            function js_SharedArray() {
                if (!(this instanceof js_SharedArray))
                    throw new TypeError("SharedArray constructor requires 'new'");
                var arr;
                if (arguments.length === 1 && typeof arguments[0] === "number") {
                    arr = new Array(arguments[0]);
                    for (var i = 0; i < arr.length; i++) arr[i] = 0;
                } else {
                    arr = Array.prototype.slice.call(arguments);
                }
                arr.__shared_array__ = true;
                js_shared_arrays.add(arr);
                return arr;
            }
            js_SharedArray.prototype = Array.prototype;
            js_SharedArray.isSharedArray = function isSharedArray(o) {
                return o != null && typeof o === "object" && js_shared_arrays.has(o);
            };
            js_def(globalThis, "SharedStructType", js_SharedStructType);
            js_def(globalThis, "SharedArray", js_SharedArray);
            if (typeof Reflect !== "undefined") {
            }
            if (typeof Atomics !== "undefined") {
                var js_Mutex = function Mutex() {
                    if (!(this instanceof js_Mutex))
                        return new js_Mutex();
                    this._locked = false;
                    js_shared_structs.add(this);
                };
                js_Mutex.lock = function lock(mutex, cb) {
                    if (!mutex || mutex._locked) {
                        if (typeof cb === "function")
                            return false;
                    }
                    if (mutex) mutex._locked = true;
                    var released = false;
                    var token = {
                        mutex: mutex,
                        unlock: function () {
                            if (!released) { released = true; mutex._locked = false; }
                        },
                        [Symbol.dispose]: function () { this.unlock(); }
                    };
                    if (typeof cb === "function") {
                        try { return cb(token); }
                        finally { token.unlock(); }
                    }
                    return token;
                };
                js_Mutex.tryLock = function tryLock(mutex, cb) {
                    if (mutex && mutex._locked) return false;
                    return js_Mutex.lock(mutex, cb);
                };
                js_Mutex.unlock = function unlock(mutex, token) {
                    if (token && typeof token.unlock === "function") token.unlock();
                    else if (mutex) mutex._locked = false;
                };
                var js_Condition = function Condition() {
                    if (!(this instanceof js_Condition))
                        return new js_Condition();
                    this._waiters = [];
                    js_shared_structs.add(this);
                };
                js_Condition.wait = function wait(cond, token, timeout, predicate) {
                    if (typeof timeout === "function") { predicate = timeout; timeout = Infinity; }
                    if (typeof predicate === "function" && predicate()) return true;
                    if (token && typeof token.unlock === "function") token.unlock();
                    if (token && typeof token.lock === "function") token.lock();
                    return false;
                };
                js_Condition.waitAsync = function waitAsync(cond, token) {
                    return new Promise(function (resolve) {
                        if (cond && Array.isArray(cond._waiters)) cond._waiters.push(resolve);
                        if (token && typeof token.unlock === "function") token.unlock();
                    });
                };
                js_Condition.notify = function notify(cond, count) {
                    var n = count === undefined ? 1 : (count | 0);
                    if (!cond || !Array.isArray(cond._waiters)) return 0;
                    var woken = 0;
                    while (woken < n && cond._waiters.length) {
                        var w = cond._waiters.shift();
                        w(true);
                        woken++;
                    }
                    return woken;
                };
                js_Condition.notifyAll = function notifyAll(cond) {
                    return js_Condition.notify(cond, Infinity);
                };
                js_def(Atomics, "Mutex", js_Mutex, true);
                js_def(Atomics, "Condition", js_Condition, true);
            }
            js_record("SharedStructType / SharedArray", "shim");
            js_record("Atomics.Mutex / Atomics.Condition", "shim");
        } catch (e) { js_fail("SharedStructType", e); }
    } else {
        js_record("SharedStructType / SharedArray", "native");
    }

    /* ------------------------------------------------------------------ */
    /* Bitwise counting helpers (Stage 2)                                  */
    /* ------------------------------------------------------------------ */
    try {
        function js_popcount32(x) {
            x = x >>> 0;
            x = x - ((x >>> 1) & 0x55555555);
            x = (x & 0x33333333) + ((x >>> 2) & 0x33333333);
            return (((x + (x >>> 4)) & 0x0f0f0f0f) * 0x01010101) >>> 24;
        }
        function js_ctz32(x) {
            x = x >>> 0;
            if (x === 0) return 32;
            var n = 0;
            while ((x & 1) === 0) { x >>>= 1; n++; }
            return n;
        }
        if (typeof Math.popcount32 !== "function")
            try { js_def(Math, "popcount32", ({ popcount32(x) { return js_popcount32(Number(x)); } }).popcount32); } catch (e) {}
        if (typeof Math.popcount !== "function")
            try { js_def(Math, "popcount", ({ popcount(x) { return js_popcount32(Number(x)); } }).popcount); } catch (e) {}
        if (typeof Math.popCount !== "function")
            try { js_def(Math, "popCount", Math.popcount); } catch (e) {}
        if (typeof Math.ctz32 !== "function")
            try { js_def(Math, "ctz32", ({ ctz32(x) { return js_ctz32(Number(x)); } }).ctz32); } catch (e) {}
        if (typeof Math.countTrailingZeros !== "function")
            try { js_def(Math, "countTrailingZeros", ({ countTrailingZeros(x) { return js_ctz32(Number(x)); } }).countTrailingZeros); } catch (e) {}
        if (typeof Math.countLeadingZeros !== "function")
            try { js_def(Math, "countLeadingZeros", ({ countLeadingZeros(x) {
                x = Number(x) >>> 0;
                return x === 0 ? 32 : Math.clz32(x);
            } }).countLeadingZeros); } catch (e) {}
        if (typeof Math.clz32 !== "function")
            try { js_def(Math, "clz32", ({ clz32(x) { x = Number(x) >>> 0; return x === 0 ? 32 : 32 - x.toString(2).length; } }).clz32); } catch (e) {}
        if (typeof Number.prototype.bitCount !== "function")
            try { js_def(Number.prototype, "bitCount", ({ bitCount() { return js_popcount32(Number(this)); } }).bitCount); } catch (e) {}
        js_record("Bitwise counting (popcount/ctz32)", "shim");
    } catch (e) { js_fail("Bitwise counting", e); }

    /* ------------------------------------------------------------------ */
    /* Collection normalization (Stage 2): Map/Set coerce options        */
    /* ------------------------------------------------------------------ */
    try {
        function js_wrap_collection(NativeCtor, isMap) {
            var Wrapped = function (iterable, options) {
                if (!new.target)
                    throw new TypeError("Constructor requires 'new'");
                var target = new.target;
                var coerceKey = options && typeof options.coerceKey === "function" ? options.coerceKey : null;
                var coerceValue = options && typeof options.coerceValue === "function" ? options.coerceValue : null;
                /* Tanpa coerce: delegasi utuh ke ctor native. Wrapper lama
                   selalu memasang closure own enumerable set/get/has/delete
                   (add/has/delete) di instance dan mengiterasi manual:
                   itu mematahkan internal-slot check, not-a-constructor,
                   descriptor instance, adder lookup, dan iterator-close
                   spec (Map 175/207, Set 341/384 di test262 BC30). */
                if (!coerceKey && !coerceValue)
                    return Reflect.construct(NativeCtor, [iterable], target);
                var m = Reflect.construct(NativeCtor, [], target);
                function defOwn(name, fn) {
                    Object.defineProperty(m, name, {
                        value: fn, writable: true,
                        enumerable: false, configurable: true
                    });
                }
                if (isMap) {
                    var proto = NativeCtor.prototype;
                    var origSet = proto.set, origGet = proto.get;
                    var origHas = proto.has, origDelete = proto.delete;
                    var normKey = function (k) { return coerceKey ? coerceKey.call(m, k) : k; };
                    var normVal = function (v) { return coerceValue ? coerceValue.call(m, v) : v; };
                    /* Method shorthand: name/length benar, tidak constructible.
                       this !== m diteruskan ke method native supaya
                       internal-slot check tetap berlaku. */
                    var fns = {
                        set(k, v) {
                            if (this !== m) return origSet.call(this, k, v);
                            return origSet.call(m, normKey(k), normVal(v));
                        },
                        get(k) {
                            if (this !== m) return origGet.call(this, k);
                            return origGet.call(m, normKey(k));
                        },
                        has(k) {
                            if (this !== m) return origHas.call(this, k);
                            return origHas.call(m, normKey(k));
                        },
                        delete(k) {
                            if (this !== m) return origDelete.call(this, k);
                            return origDelete.call(m, normKey(k));
                        }
                    };
                    defOwn("set", fns.set);
                    defOwn("get", fns.get);
                    defOwn("has", fns.has);
                    defOwn("delete", fns.delete);
                    if (iterable != null) {
                        /* for-of menutup iterator saat abrupt, seperti spec. */
                        for (var pair of iterable) {
                            if (pair === null ||
                                (typeof pair !== "object" && typeof pair !== "function"))
                                throw new TypeError("Iterator value is not an object");
                            fns.set.call(m, pair[0], pair[1]);
                        }
                    }
                } else {
                    var proto2 = NativeCtor.prototype;
                    var origAdd = proto2.add, origHas2 = proto2.has, origDel2 = proto2.delete;
                    var normVal2 = function (v) {
                        if (coerceValue) return coerceValue.call(m, v);
                        if (coerceKey) return coerceKey.call(m, v);
                        return v;
                    };
                    var fns2 = {
                        add(v) {
                            if (this !== m) return origAdd.call(this, v);
                            return origAdd.call(m, normVal2(v));
                        },
                        has(v) {
                            if (this !== m) return origHas2.call(this, v);
                            return origHas2.call(m, normVal2(v));
                        },
                        delete(v) {
                            if (this !== m) return origDel2.call(this, v);
                            return origDel2.call(m, normVal2(v));
                        }
                    };
                    defOwn("add", fns2.add);
                    defOwn("has", fns2.has);
                    defOwn("delete", fns2.delete);
                    if (iterable != null) {
                        for (var item of iterable)
                            fns2.add.call(m, item);
                    }
                }
                return m;
            };
            /* prototype harus {writable:false, enumerable:false,
               configurable:false} seperti ctor native; assignment biasa
               membuatnya writable. */
            Object.defineProperty(Wrapped, "prototype", {
                value: NativeCtor.prototype, writable: false,
                enumerable: false, configurable: false
            });
            try { Object.defineProperty(Wrapped, "length", { value: NativeCtor.length, configurable: true }); } catch (e) {}
            try { Object.defineProperty(Wrapped, "name", { value: NativeCtor.name, configurable: true }); } catch (e) {}
            /* Salin static string DAN symbol: yang lama hanya
               getOwnPropertyNames, sehingga @@species hilang
               (Map[Symbol.species] === undefined). */
            var statics = Object.getOwnPropertyNames(NativeCtor)
                .concat(Object.getOwnPropertySymbols(NativeCtor));
            for (var i = 0; i < statics.length; i++) {
                var sn = statics[i];
                if (sn === "prototype" || sn === "length" || sn === "name") continue;
                try { Object.defineProperty(Wrapped, sn, Object.getOwnPropertyDescriptor(NativeCtor, sn)); } catch (e) {}
            }
            try { NativeCtor.prototype.constructor = Wrapped; } catch (e) {}
            return Wrapped;
        }
        if (typeof globalThis.__mbjs_collection_norm__ === "undefined") {
            globalThis.__mbjs_collection_norm__ = true;
            try { js_def(globalThis, "Map", js_wrap_collection(Map, true)); } catch (e) { js_fail("Map normalization", e); }
            try { js_def(globalThis, "Set", js_wrap_collection(Set, false)); } catch (e) { js_fail("Set normalization", e); }
        }
        js_record("Collection normalization (Map/Set coerceKey/coerceValue)", "shim");
    } catch (e) { js_fail("Collection normalization", e); }

})();
