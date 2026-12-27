/* Intl.getCanonicalLocales differential test (baseline for native C port) */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(a) + " !== " + JSON.stringify(b));
}
function arrEq(a, b, msg) { eq(JSON.stringify(a), JSON.stringify(b), msg); }
function throwsRange(fn, msg) {
    let threw = null;
    try { fn(); } catch (e) { threw = e; }
    if (!threw || threw.constructor.name !== "RangeError")
        throw new Error(msg + ": expected RangeError, got " + (threw ? threw.constructor.name : "no throw"));
}

const g = Intl.getCanonicalLocales;
arrEq(g("en-us"), ["en-US"], "en-us");
arrEq(g("EN-Latn-us"), ["en-Latn-US"], "EN-Latn-us");
arrEq(g("zh-hant-tw"), ["zh-Hant-TW"], "zh-hant-tw");
arrEq(g("iw"), ["he"], "language alias iw");
arrEq(g("in"), ["id"], "language alias in");
arrEq(g("und-BU"), ["und-MM"], "region alias BU");
arrEq(g("und-SU"), ["und-RU"], "region alias SU");
arrEq(g("de-DE-1901-1996"), ["de-DE-1901-1996"], "variants kept");
arrEq(g("en-u-nu-latn-ca-gregory"), ["en-u-ca-gregory-nu-latn"], "extension key order");
arrEq(g(["en-us", "fr"]), ["en-US", "fr"], "array input");
arrEq(g(undefined), [], "undefined");
arrEq(g(), [], "no arg");
throwsRange(() => g("en-posix-posix"), "duplicate variant");
throwsRange(() => g("en_US"), "underscore");
throwsRange(() => g(""), "empty string");

(typeof print === "function" ? print : console.log)("test_intl_canonical: all assertions passed");
