// native-only acceptance (docs: MochiBerry-Native-C99-ECMAScript-2027-Design.md)
// Every Intl/Temporal API exposed by the engine must be implemented in C,
// never by a JS shim installed at startup. A shim is detected by the function
// source: native C functions stringify as "... { [native code] }".
// Runs under node too (node's Intl/Temporal are native as well).

if (typeof print === "undefined") globalThis.print = console.log;
var G = globalThis;
var fails = 0, checks = 0;
var isNative = (fn) => typeof fn === "function" &&
    Function.prototype.toString.call(fn).indexOf("[native code]") >= 0;

function check(name, fn) {
    checks++;
    if (fn === undefined || fn === null) {
        fails++;
        print("MISSING: " + name);
        return;
    }
    if (!isNative(fn)) {
        fails++;
        print("NOT NATIVE: " + name + " -> " +
              String(Function.prototype.toString.call(fn)).slice(0, 70));
    }
}
function checkGetter(proto, prop, name) {
    var d = Object.getOwnPropertyDescriptor(proto, prop);
    if (!d) { checks++; fails++; print("MISSING: " + name); return; }
    check(name, d.get || d.value);
}

// ── Intl constructors and statics ───────────────────────────────
["Collator", "DateTimeFormat", "NumberFormat", "PluralRules",
 "RelativeTimeFormat", "ListFormat", "DisplayNames", "Segmenter",
 "Locale"].forEach((n) => { if (Intl[n]) check("Intl." + n, Intl[n]); });
if (Intl.DurationFormat) check("Intl.DurationFormat", Intl.DurationFormat);
check("Intl.getCanonicalLocales", Intl.getCanonicalLocales);
check("Intl.supportedValuesOf", Intl.supportedValuesOf);

// ── Intl prototype surface ─────────────────────────────────────
check("DateTimeFormat.prototype.resolvedOptions", Intl.DateTimeFormat.prototype.resolvedOptions);
check("DateTimeFormat.prototype.formatToParts", Intl.DateTimeFormat.prototype.formatToParts);
check("DateTimeFormat.prototype.formatRange", Intl.DateTimeFormat.prototype.formatRange);
checkGetter(Intl.DateTimeFormat.prototype, "format", "DateTimeFormat.prototype.format getter");
check("NumberFormat.prototype.formatToParts", Intl.NumberFormat.prototype.formatToParts);
checkGetter(Intl.NumberFormat.prototype, "format", "NumberFormat.prototype.format getter");
check("Segmenter.prototype.segment", Intl.Segmenter.prototype.segment);
check("ListFormat.prototype.format", Intl.ListFormat.prototype.format);
check("PluralRules.prototype.select", Intl.PluralRules.prototype.select);
checkGetter(Intl.Collator.prototype, "compare", "Collator.prototype.compare getter");
check("DurationFormat.prototype.formatToParts", Intl.DurationFormat ? Intl.DurationFormat.prototype.formatToParts : null);

// ── Temporal constructors, statics, Now ───────────────────────
var T = G.Temporal;
if (T) {
    ["Instant", "Duration", "PlainDate", "PlainTime", "PlainDateTime",
     "PlainYearMonth", "PlainMonthDay", "ZonedDateTime"].forEach((n) => {
        if (T[n]) check("Temporal." + n, T[n]);
    });
    ["instant", "plainDateISO", "plainDateTimeISO", "plainTimeISO",
     "timeZoneId", "zonedDateTimeISO"].forEach((n) => check("Temporal.Now." + n, T.Now[n]));
    check("Temporal.Instant.from", T.Instant.from);
    check("Temporal.Instant.compare", T.Instant.compare);
    check("Temporal.PlainDate.from", T.PlainDate.from);
    check("Temporal.PlainDateTime.from", T.PlainDateTime.from);
    check("Temporal.Duration.from", T.Duration.from);
    check("Temporal.ZonedDateTime.from", T.ZonedDateTime.from);
    check("Instant.prototype.toString", T.Instant.prototype.toString);
    check("Instant.prototype.add", T.Instant.prototype.add);
    check("PlainDate.prototype.add", T.PlainDate.prototype.add);
    check("PlainDate.prototype.until", T.PlainDate.prototype.until);
    check("Duration.prototype.round", T.Duration.prototype.round);
    check("ZonedDateTime.prototype.add", T.ZonedDateTime.prototype.add);
    checkGetter(T.PlainDate.prototype, "year", "PlainDate.prototype.year getter");
    checkGetter(T.Instant.prototype, "epochNanoseconds", "Instant.prototype.epochNanoseconds getter");
}

// ── Date bridge ───────────────────────────────────────────────
check("Date.prototype.toTemporalInstant", Date.prototype.toTemporalInstant);

print("test_native_only: " + (fails ? "FAIL " + fails + "/" + checks : "ok (" + checks + " checks)"));
if (fails) throw new Error("non-native implementations detected");
