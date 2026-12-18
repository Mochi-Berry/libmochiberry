/* Intl.supportedValuesOf differential test (native C port).
   mbjs embeds a small Intl dataset, so its exact lists are:
     calendar        ["gregory"]
     collation       []
     currency        ["EUR", "GBP", "IDR", "JPY", "USD"]
     numberingSystem ["latn"]
     timeZone        ["Asia/Jakarta", "Asia/Jayapura", "Asia/Makassar", "UTC"]
     unit            ["day", "hour", "minute", "month", "second", "week", "year"]
   node ships full ICU: its lists are much larger, so exact lists are
   asserted per-runtime (mbjs only) and node only gets generic checks.
   node's timeZone list has no plain "UTC" entry, so that membership is
   mbjs-only too. */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(String(a)) + " !== " + JSON.stringify(String(b)));
}
function throwsName(fn, name, msg) {
    let threw = null;
    try { fn(); } catch (e) { threw = e; }
    if (!threw || threw.constructor.name !== name)
        throw new Error(msg + ": expected " + name + ", got " + (threw ? threw.constructor.name : "no throw"));
}
const IS_NODE = typeof process !== "undefined" && process.versions && process.versions.node;
const KEYS = ["calendar", "collation", "currency", "numberingSystem", "timeZone", "unit"];
const MBJS_LISTS = {
    calendar: ["gregory"],
    collation: [],
    currency: ["EUR", "GBP", "IDR", "JPY", "USD"],
    numberingSystem: ["latn"],
    timeZone: ["Asia/Jakarta", "Asia/Jayapura", "Asia/Makassar", "UTC"],
    unit: ["day", "hour", "minute", "month", "second", "week", "year"],
};

for (const k of KEYS) {
    const a = Intl.supportedValuesOf(k);
    eq(Array.isArray(a), true, k + " is array");
    for (const v of a)
        eq(typeof v, "string", k + " entry string");
}

eq(Intl.supportedValuesOf("calendar").includes("gregory"), true, "calendar has gregory");
eq(Intl.supportedValuesOf("numberingSystem").includes("latn"), true, "numberingSystem has latn");
if (!IS_NODE)
    eq(Intl.supportedValuesOf("timeZone").includes("UTC"), true, "timeZone has UTC");

for (const tz of Intl.supportedValuesOf("timeZone"))
    new Intl.DateTimeFormat("en", { timeZone: tz });

throwsName(() => Intl.supportedValuesOf("bogus"), "RangeError", "invalid key");
throwsName(() => Intl.supportedValuesOf(""), "RangeError", "empty key");
throwsName(() => Intl.supportedValuesOf(), "RangeError", "undefined key");
throwsName(() => Intl.supportedValuesOf(Symbol()), "TypeError", "symbol key");

eq(Intl.supportedValuesOf({ toString() { return "calendar"; } }).length,
   Intl.supportedValuesOf("calendar").length, "key is String(key)");

for (const k of KEYS) {
    const first = Intl.supportedValuesOf(k);
    const len = first.length;
    first.push("mutation");
    eq(Intl.supportedValuesOf(k).length, len, k + " fresh copy");
}

if (!IS_NODE) {
    for (const k of KEYS) {
        const got = Intl.supportedValuesOf(k);
        const want = MBJS_LISTS[k];
        eq(got.length, want.length, k + " exact length");
        for (let i = 0; i < want.length; i++)
            eq(got[i], want[i], k + " exact " + i);
    }
}
