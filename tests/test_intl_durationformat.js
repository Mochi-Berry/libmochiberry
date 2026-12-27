/* Intl.DurationFormat native C port test.
   Runs under node v26.4.0 and mbjs; node is authoritative.
   Documented per-runtime differences:
   - locale data covers en/id/de; other locales fall back to en in mbjs
     (node has ICU data).
   - node names the clock style "digital"; mbjs also accepts "numeric"
     as an alias (node rejects it), so that row only runs outside node.
   - numberingSystem is validated but digits are always latn in mbjs. */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(String(a)) + " !== " + JSON.stringify(String(b)));
}
function eqParts(actual, expectedJson, msg) {
    const a = JSON.stringify(actual);
    if (a !== expectedJson)
        throw new Error(msg + ": " + a + " !== " + expectedJson);
}
function throwsName(fn, name, msg) {
    let threw = null;
    try { fn(); } catch (e) { threw = e; }
    if (!threw || threw.constructor.name !== name)
        throw new Error(msg + ": expected " + name + ", got " + (threw ? threw.constructor.name : "no throw"));
}
const IS_NODE = typeof process !== "undefined" && process.versions && process.versions.node;
const DF = Intl.DurationFormat;

eq(new DF("en-US", { style: "long" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1 hour, 30 minutes, 5 seconds", "en-US long hms");
eq(new DF("en-US", { style: "short" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1 hr, 30 min, 5 sec", "en-US short hms");
eq(new DF("en-US", { style: "narrow" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1h 30m 5s", "en-US narrow hms");
eq(new DF("id-ID", { style: "long" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1 jam, 30 menit, 5 detik", "id-ID long hms");
eq(new DF("id-ID", { style: "short" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1 j, 30 mnt, 5 dtk", "id-ID short hms");
eq(new DF("id-ID", { style: "narrow" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1 j, 30 mnt, 5 dtk", "id-ID narrow hms");
eq(new DF("de-DE", { style: "long" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1 Stunde, 30 Minuten und 5 Sekunden", "de-DE long hms");
eq(new DF("de-DE", { style: "short" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1 Std., 30 Min. und 5 Sek.", "de-DE short hms");
eq(new DF("de-DE", { style: "narrow" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1h, 30 Min. und 5 Sek.", "de-DE narrow hms");
eq(new DF("en-US", { style: "long" }).format({ years: 2, months: 2, weeks: 2, days: 2, hours: 2, minutes: 2, seconds: 2, milliseconds: 2, microseconds: 2, nanoseconds: 2 }), "2 years, 2 months, 2 weeks, 2 days, 2 hours, 2 minutes, 2 seconds, 2 milliseconds, 2 microseconds, 2 nanoseconds", "en-US long all units");
eq(new DF("id-ID", { style: "long" }).format({ years: 2, months: 2, weeks: 2, days: 2, hours: 2, minutes: 2, seconds: 2, milliseconds: 2, microseconds: 2, nanoseconds: 2 }), "2 tahun, 2 bulan, 2 minggu, 2 hari, 2 jam, 2 menit, 2 detik, 2 milidetik, 2 mikrodetik, 2 nanodetik", "id-ID long all units");
eq(new DF("de-DE", { style: "long" }).format({ years: 2, months: 2, weeks: 2, days: 2, hours: 2, minutes: 2, seconds: 2, milliseconds: 2, microseconds: 2, nanoseconds: 2 }), "2 Jahre, 2 Monate, 2 Wochen, 2 Tage, 2 Stunden, 2 Minuten, 2 Sekunden, 2 Millisekunden, 2 Mikrosekunden und 2 Nanosekunden", "de-DE long all units");
eq(new DF("en-US", { style: "long" }).format({ seconds: 1 }), "1 second", "en-US long 1 second");
eq(new DF("en-US", { style: "long" }).format({ seconds: 2 }), "2 seconds", "en-US long 2 seconds");
eq(new DF("en-US").format({ seconds: 12345 }), "12,345 sec", "en-US grouping");
eq(new DF("id-ID", { style: "long" }).format({ seconds: 1 }), "1 detik", "id-ID long 1 second");
eq(new DF("id-ID", { style: "long" }).format({ seconds: 2 }), "2 detik", "id-ID long 2 seconds");
eq(new DF("id-ID").format({ seconds: 12345 }), "12.345 dtk", "id-ID grouping");
eq(new DF("de-DE", { style: "long" }).format({ seconds: 1 }), "1 Sekunde", "de-DE long 1 second");
eq(new DF("de-DE", { style: "long" }).format({ seconds: 2 }), "2 Sekunden", "de-DE long 2 seconds");
eq(new DF("de-DE").format({ seconds: 12345 }), "12.345 Sek.", "de-DE grouping");
eq(new DF("de-DE", { style: "narrow" }).format({ milliseconds: 1 }), "1ms", "de narrow 1 ms");
eq(new DF("de-DE", { style: "narrow" }).format({ milliseconds: 2 }), "2 ms", "de narrow 2 ms");
eq(new DF("en-US", { hoursDisplay: "always", minutesDisplay: "always" }).format({ hours: 1 }), "1 hr, 0 min", "en display always");
eq(new DF("en-US").format({ hours: 0 }), "", "en zero field");
eq(new DF("en-US", { style: "long" }).format(Temporal.Duration.from({ hours: 1, minutes: 30 })), "1 hour, 30 minutes", "Temporal.Duration input");
eq(new DF("en-US").format("PT1H30M5S"), "1 hr, 30 min, 5 sec", "string duration input");
eq(new DF("en-US", { style: "digital" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1:30:05", "digital en");
eq(new DF("de-DE", { style: "digital" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1:30:05", "digital de");
eq(new DF("id-ID", { style: "digital" }).format({ hours: 1, minutes: 30, seconds: 5 }), "1.30.05", "digital id");
eq(new DF("en-US", { style: "digital" }).format({ hours: 1, minutes: 5, seconds: 5 }), "1:05:05", "digital padding");
eq(new DF("en-US", { style: "digital" }).format({ seconds: 5, milliseconds: 678 }), "0:00:05.678", "digital subsec");
eq(new DF("en-US", { style: "digital", fractionalDigits: 2 }).format({ seconds: 5, milliseconds: 678 }), "0:00:05.67", "digital frac 2");
eq(new DF("en-US", { style: "digital" }).format({ years: 2, days: 3, hours: 1, minutes: 30, seconds: 5 }), "2 yrs, 3 days, 1:30:05", "digital with date units");
eq(new DF("en-US", { style: "digital" }).format({ hours: 0, minutes: 0, seconds: 0 }), "0:00:00", "digital zeros");
eqParts(new DF("en-US", { style: "long" }).formatToParts({ hours: 1, minutes: 30 }), "[{\"type\":\"integer\",\"value\":\"1\",\"unit\":\"hour\"},{\"type\":\"literal\",\"value\":\" \",\"unit\":\"hour\"},{\"type\":\"unit\",\"value\":\"hour\",\"unit\":\"hour\"},{\"type\":\"literal\",\"value\":\", \"},{\"type\":\"integer\",\"value\":\"30\",\"unit\":\"minute\"},{\"type\":\"literal\",\"value\":\" \",\"unit\":\"minute\"},{\"type\":\"unit\",\"value\":\"minutes\",\"unit\":\"minute\"}]", "parts en long hm");
eqParts(new DF("en-US", { style: "digital" }).formatToParts({ hours: 1, minutes: 30, seconds: 5 }), "[{\"type\":\"integer\",\"value\":\"1\",\"unit\":\"hour\"},{\"type\":\"literal\",\"value\":\":\"},{\"type\":\"integer\",\"value\":\"30\",\"unit\":\"minute\"},{\"type\":\"literal\",\"value\":\":\"},{\"type\":\"integer\",\"value\":\"05\",\"unit\":\"second\"}]", "parts en digital");
eqParts(new DF("en-US").formatToParts({ seconds: 12345 }), "[{\"type\":\"integer\",\"value\":\"12\",\"unit\":\"second\"},{\"type\":\"group\",\"value\":\",\",\"unit\":\"second\"},{\"type\":\"integer\",\"value\":\"345\",\"unit\":\"second\"},{\"type\":\"literal\",\"value\":\" \",\"unit\":\"second\"},{\"type\":\"unit\",\"value\":\"sec\",\"unit\":\"second\"}]", "parts en grouping");
eqParts(new DF("de-DE", { style: "long" }).formatToParts({ hours: 2, minutes: 1, seconds: 3 }), "[{\"type\":\"integer\",\"value\":\"2\",\"unit\":\"hour\"},{\"type\":\"literal\",\"value\":\" \",\"unit\":\"hour\"},{\"type\":\"unit\",\"value\":\"Stunden\",\"unit\":\"hour\"},{\"type\":\"literal\",\"value\":\", \"},{\"type\":\"integer\",\"value\":\"1\",\"unit\":\"minute\"},{\"type\":\"literal\",\"value\":\" \",\"unit\":\"minute\"},{\"type\":\"unit\",\"value\":\"Minute\",\"unit\":\"minute\"},{\"type\":\"literal\",\"value\":\" und \"},{\"type\":\"integer\",\"value\":\"3\",\"unit\":\"second\"},{\"type\":\"literal\",\"value\":\" \",\"unit\":\"second\"},{\"type\":\"unit\",\"value\":\"Sekunden\",\"unit\":\"second\"}]", "parts de long 3 units");
{
    const ro = new DF("de-DE", { style: "narrow", hours: "long", millisecondsDisplay: "always", fractionalDigits: 2 }).resolvedOptions();
    eq(ro.locale, "de-DE", "resolved locale");
    eq(ro.numberingSystem, "latn", "resolved numberingSystem");
    eq(ro.style, "narrow", "resolved style");
    eq(ro.hours, "long", "resolved hours");
    eq(ro.milliseconds, "narrow", "resolved milliseconds");
    eq(ro.millisecondsDisplay, "always", "resolved millisecondsDisplay");
    eq(ro.fractionalDigits, 2, "resolved fractionalDigits");
}
{
    const ro = new DF("en-US").resolvedOptions();
    eq(ro.locale, "en-US", "default locale");
    eq(ro.style, "short", "default style");
    eq(ro.numberingSystem, "latn", "default numberingSystem");
    eq(ro.seconds, "short", "default seconds style");
    eq(ro.secondsDisplay, "auto", "default seconds display");
    eq(Object.prototype.toString.call(new DF("en-US")), "[object Intl.DurationFormat]", "toStringTag");
}
