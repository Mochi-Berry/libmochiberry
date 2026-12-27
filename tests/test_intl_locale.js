/* Intl.Locale differential test (native C port) */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(a) + " !== " + JSON.stringify(b));
}
function arrEq(a, b, msg) { eq(JSON.stringify(a), JSON.stringify(b), msg); }
function throwsName(fn, name, msg) {
    let threw = null;
    try { fn(); } catch (e) { threw = e; }
    if (!threw || threw.constructor.name !== name)
        throw new Error(msg + ": expected " + name + ", got " + (threw ? threw.constructor.name : "no throw"));
}

const L = (...args) => new Intl.Locale(...args);

eq(L("en-US").toString(), "en-US", "toString");
eq(L("EN-us").toString(), "en-US", "case canonicalization");
eq(L("en-US").language, "en", "language");
eq(L("en-US").region, "US", "region");
eq(L("zh-Hant-TW").script, "Hant", "script");
eq(L("en-US-u-ca-gregory-x-priv").baseName, "en-US", "baseName");
eq(L("de-1901").variants, undefined, "variants accessor is undefined");
eq(L("en-u-ca-gregory").calendar, "gregory", "calendar");
eq(L("en-u-ca-islamicc").calendar, "islamic-civil", "calendar alias");
eq(L("en-u-nu-latn").numberingSystem, "latn", "numberingSystem");
eq(L("en-u-co-emoji").collation, "emoji", "collation");
eq(L("en-u-hc-h23").hourCycle, "h23", "hourCycle");
eq(L("en-u-kf-true").caseFirst, "", "caseFirst true");
eq(L("en-u-fw-mon").firstDayOfWeek, "mon", "firstDayOfWeek");
eq(L("en").numeric, false, "numeric default");
eq(L("en-u-kn").numeric, true, "numeric true");
eq(L("en-u-kn-false").numeric, false, "numeric false");

eq(L("en-US", { region: "su" }).toString(), "en-RU", "region option alias");
eq(L("en-US", { language: "iw" }).toString(), "he-US", "language option alias");
eq(L("en", { calendar: "islamicc" }).calendar, "islamic-civil", "calendar option alias");
eq(L("en", { numeric: true }).toString(), "en-u-kn", "numeric option");
eq(L("en", { numeric: false }).toString(), "en-u-kn-false", "numeric false option");
eq(L("en", { hourCycle: "h23" }).toString(), "en-u-hc-h23", "hourCycle option");
eq(L("en", { caseFirst: "upper" }).toString(), "en-u-kf-upper", "caseFirst option");
eq(L("en", { script: "latn" }).toString(), "en-Latn", "script option");
eq(L("en", { language: "ID" }).toString(), "id", "language option");
eq(L("en", { variants: "1996" }).toString(), "en", "variants option ignored");
eq(L(L("en-u-ca-buddhist")).toString(), "en-u-ca-buddhist", "Locale from Locale");

eq(L("en").maximize().toString(), "en-Latn-US", "maximize en");
eq(L("zh").maximize().toString(), "zh-Hans-CN", "maximize zh");
eq(L("ar").maximize().toString(), "ar-Arab-EG", "maximize ar");
eq(L("en-GB").maximize().toString(), "en-Latn-GB", "maximize en-GB");
eq(L("en-u-ca-buddhist").maximize().toString(), "en-Latn-US-u-ca-buddhist", "maximize keeps extensions");
eq(L("en-US").minimize().toString(), "en", "minimize en-US");
eq(L("en-Latn-US").minimize().toString(), "en", "minimize en-Latn-US");
eq(L("ar-EG").minimize().toString(), "ar", "minimize ar-EG");
eq(L("ar-SA").minimize().toString(), "ar-SA", "minimize keeps ar-SA");
eq(L("zh-TW").minimize().toString(), "zh-TW", "minimize keeps zh-TW");
eq(L("en-US-u-ca-buddhist").minimize().toString(), "en-u-ca-buddhist", "minimize keeps extensions");

arrEq(L("en").getCalendars(), ["gregory"], "getCalendars default");
arrEq(L("en-u-ca-buddhist").getCalendars(), ["buddhist"], "getCalendars ca");
arrEq(L("en").getCollations(), ["emoji", "eor"], "getCollations default");
arrEq(L("en").getHourCycles(), ["h12"], "getHourCycles default");
arrEq(L("en").getNumberingSystems(), ["latn"], "getNumberingSystems default");
eq(L("en").getTimeZones(), undefined, "getTimeZones default");

eq(L("en-US").getWeekInfo().firstDay, 7, "weekInfo en-US firstDay");
arrEq(L("en-US").getWeekInfo().weekend, [6, 7], "weekInfo en-US weekend");
eq(L("en-GB").getWeekInfo().firstDay, 1, "weekInfo en-GB firstDay");
eq(L("id-ID").getWeekInfo().firstDay, 7, "weekInfo id-ID firstDay");
eq(L("ar-EG").getWeekInfo().firstDay, 6, "weekInfo ar-EG firstDay");
arrEq(L("ar-EG").getWeekInfo().weekend, [5, 6], "weekInfo ar-EG weekend");
eq(L("ar").getTextInfo().direction, "rtl", "textInfo ar");
eq(L("en").getTextInfo().direction, "ltr", "textInfo en");

eq(L("en") instanceof Intl.Locale, true, "instanceof");
arrEq(Intl.getCanonicalLocales(L("iw")), ["he"], "getCanonicalLocales(Locale)");
arrEq(Intl.getCanonicalLocales([L("en-US"), "fr"]), ["en-US", "fr"], "getCanonicalLocales list");

throwsName(() => L(null), "TypeError", "null tag");
throwsName(() => L(), "TypeError", "missing tag");
throwsName(() => L(5), "TypeError", "number tag");
throwsName(() => L("en", null), "TypeError", "null options");
throwsName(() => Intl.Locale.prototype.toString.call({}), "TypeError", "brand check");
throwsName(() => L("en_US"), "RangeError", "underscore tag");
throwsName(() => L("en", { hourCycle: "h25" }), "RangeError", "bad hourCycle");
throwsName(() => L("en", { caseFirst: "maybe" }), "RangeError", "bad caseFirst");
throwsName(() => L("en", { calendar: "x" }), "RangeError", "bad calendar");

(typeof print === "function" ? print : console.log)("test_intl_locale: all assertions passed");
