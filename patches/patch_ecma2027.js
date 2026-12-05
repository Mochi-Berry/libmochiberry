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
    js_record("Error Stack Accessor (structured stacks)", "engine-level gap");
    js_record("Dynamic Code Brand Checks", "engine-level gap");
    js_record("Import Attributes (with syntax)", "parser-level gap");
})();