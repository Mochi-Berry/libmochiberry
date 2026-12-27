/* Temporal toLocaleString - native routing through Intl.DateTimeFormat
   (Duration through Intl.DurationFormat).

   Deviations of the mbjs runtime (asserted conditionally via IS_NODE):
   - Calendars: ISO 8601 only. Non-ISO calendar ids are rejected with a
     RangeError, both at construction (PlainDate.from("2020-01-01[u-ca=hebrew]"))
     and in toLocaleString options ({ calendar: "hebrew" }). node v26 has ICU
     data for hebrew and formats it.
   - Intl.DateTimeFormat data covers en/id/de only; other locales fall back
     to en.
   - node v26's PlainYearMonth/PlainMonthDay.toLocaleString throws
     RangeError ("Mismatched calendars.") for every call, so those rows assert
     our spec-style behavior only outside node.
   - Duration.toLocaleString delegates to Intl.DurationFormat; the polyfill
     DurationFormat bundled in this runtime is a minimal stub (English labels,
     ignores style/locale), so duration rows assert routing equality with
     Intl.DurationFormat rather than literal strings.
   - ZonedDateTime default time-zone name field is not supported by the
     minimal DateTimeFormat; rows always restrict the fields explicitly. */

const IS_NODE = typeof process !== "undefined" && process.versions && process.versions.node;

let failures = 0;
function eq(actual, expected, label) {
    if (!Object.is(actual, expected)) {
        failures++;
        console.error("FAIL " + label + ": " + JSON.stringify(actual) + " !== " + JSON.stringify(expected));
    }
}
function throwsName(fn, name, label) {
    try {
        fn();
        failures++;
        console.error("FAIL " + label + ": no throw");
    } catch (e) {
        if (e.constructor.name !== name) {
            failures++;
            console.error("FAIL " + label + ": threw " + e.constructor.name + " (" + e.message + "), want " + name);
        }
    }
}
function dtf(locale, opts, date) {
    return new Intl.DateTimeFormat(locale, opts).format(date);
}

const T = Temporal;
const i = T.Instant.from("2020-01-02T03:04:05.678Z");
const iDate = new Date(Date.UTC(2020, 0, 2, 3, 4, 5, 678));
const pd = T.PlainDate.from("2020-01-02");
const pt = T.PlainTime.from("03:04:05.678");
const pdt = T.PlainDateTime.from("2020-01-02T03:04:05.678");
const pym = T.PlainYearMonth.from("2020-01");
const pmd = T.PlainMonthDay.from("01-02");
const z = T.ZonedDateTime.from("2020-01-02T03:04:05.678-05:00[America/New_York]");
const zu = T.ZonedDateTime.from("2020-01-02T03:04:05.678+00:00[UTC]");
const du = T.Duration.from({ hours: 1, minutes: 30, seconds: 5 });

/* ---- Instant ---- */
eq(i.toLocaleString("en-US", { dateStyle: "medium", timeStyle: "medium", timeZone: "UTC" }),
   dtf("en-US", { dateStyle: "medium", timeStyle: "medium", timeZone: "UTC" }, iDate), "instant dateStyle+timeStyle");
eq(i.toLocaleString("en-US", { year: "numeric", month: "long", day: "2-digit", timeZone: "UTC" }),
   dtf("en-US", { year: "numeric", month: "long", day: "2-digit", timeZone: "UTC" }, iDate), "instant components");
eq(i.toLocaleString("en-US", { timeZone: "UTC" }), "1/2/2020, 3:04:05 AM", "instant default options");
eq(i.toLocaleString("de-DE", { dateStyle: "full", timeStyle: "medium", timeZone: "UTC" }),
   dtf("de-DE", { dateStyle: "full", timeStyle: "medium", timeZone: "UTC" }, iDate), "instant de");
eq(i.toLocaleString("id-ID", { dateStyle: "long", timeStyle: "short", timeZone: "UTC" }),
   dtf("id-ID", { dateStyle: "long", timeStyle: "short", timeZone: "UTC" }, iDate), "instant id");

/* ---- PlainDate ---- */
eq(pd.toLocaleString("en-US"), "1/2/2020", "plaindate default");
eq(pd.toLocaleString("en-US", { dateStyle: "long" }),
   dtf("en-US", { dateStyle: "long", timeZone: "UTC" }, new Date(Date.UTC(2020, 0, 2))), "plaindate long");
eq(pd.toLocaleString("en-US", { year: "numeric" }), "2020", "plaindate year only");
eq(pd.toLocaleString("en-US", { month: "long", day: "numeric" }),
   dtf("en-US", { month: "long", day: "numeric", timeZone: "UTC" }, new Date(Date.UTC(2020, 0, 2))), "plaindate month day");
eq(pd.toLocaleString("de-DE", { dateStyle: "long" }),
   dtf("de-DE", { dateStyle: "long", timeZone: "UTC" }, new Date(Date.UTC(2020, 0, 2))), "plaindate de");
eq(pd.toLocaleString("id-ID", { dateStyle: "long" }),
   dtf("id-ID", { dateStyle: "long", timeZone: "UTC" }, new Date(Date.UTC(2020, 0, 2))), "plaindate id");
throwsName(() => pd.toLocaleString("en-US", { timeStyle: "short" }), "TypeError", "plaindate timeStyle rejected");
throwsName(() => pd.toLocaleString("en-US", { hour: "numeric" }), "TypeError", "plaindate hour rejected");

/* ---- PlainTime ---- */
eq(pt.toLocaleString("en-US"), "3:04:05 AM", "plaintime default");
eq(pt.toLocaleString("en-US", { timeStyle: "medium" }), "3:04:05 AM", "plaintime timeStyle");
eq(pt.toLocaleString("en-US", { hour: "numeric", minute: "2-digit" }), "3:04 AM", "plaintime hm");
eq(pt.toLocaleString("de-DE", { hour: "2-digit", minute: "2-digit" }),
   dtf("de-DE", { hour: "2-digit", minute: "2-digit", timeZone: "UTC" }, new Date(Date.UTC(1970, 0, 1, 3, 4))), "plaintime de");
throwsName(() => pt.toLocaleString("en-US", { dateStyle: "short" }), "TypeError", "plaintime dateStyle rejected");
throwsName(() => pt.toLocaleString("en-US", { year: "numeric" }), "TypeError", "plaintime year rejected");

/* ---- PlainDateTime ---- */
eq(pdt.toLocaleString("en-US", { dateStyle: "short", timeStyle: "short" }), "1/2/20, 3:04 AM", "plaindatetime both");
eq(pdt.toLocaleString("de-DE", { dateStyle: "medium", timeStyle: "medium" }),
   dtf("de-DE", { dateStyle: "medium", timeStyle: "medium", timeZone: "UTC" }, new Date(Date.UTC(2020, 0, 2, 3, 4, 5, 678))), "plaindatetime de");
eq(pdt.toLocaleString("en-US", { timeZone: "UTC" }), pdt.toLocaleString("en-US"), "plaindatetime timeZone ignored");

/* ---- ZonedDateTime ---- */
if (IS_NODE) {
    throwsName(() => zu.toLocaleString("en-US", { dateStyle: "short", timeStyle: "short", timeZone: "UTC" }), "TypeError", "node zdt explicit tz unsupported");
} else {
    eq(zu.toLocaleString("en-US", { dateStyle: "short", timeStyle: "short", timeZone: "UTC" }),
       dtf("en-US", { dateStyle: "short", timeStyle: "short", timeZone: "UTC" }, new Date(zu.epochMilliseconds)), "zdt explicit tz");
}
eq(z.toLocaleString("en-US", { dateStyle: "short", timeStyle: "short" }), "1/2/20, 3:04 AM", "zdt default tz");

/* ---- PlainYearMonth / PlainMonthDay (node v26 throws even for valid calls) ---- */
if (IS_NODE) {
    throwsName(() => pym.toLocaleString("en-US", { year: "numeric", month: "long" }), "RangeError", "node pym unsupported");
    throwsName(() => pmd.toLocaleString("en-US", { month: "long", day: "numeric" }), "RangeError", "node pmd unsupported");
} else {
    eq(pym.toLocaleString("en-US", { year: "numeric", month: "long" }),
       dtf("en-US", { year: "numeric", month: "long", timeZone: "UTC" }, new Date(Date.UTC(2020, 0, 1))), "pym year month");
    eq(pmd.toLocaleString("en-US", { month: "long", day: "numeric" }),
       dtf("en-US", { month: "long", day: "numeric", timeZone: "UTC" }, new Date(Date.UTC(1970, 0, 2))), "pmd month day");
    throwsName(() => pym.toLocaleString("en-US", { day: "numeric" }), "TypeError", "pym day rejected");
    throwsName(() => pmd.toLocaleString("en-US", { year: "numeric" }), "TypeError", "pmd year rejected");
}

/* ---- Duration via Intl.DurationFormat ---- */
{
    const dur = { hours: 1, minutes: 30, seconds: 5 };
    eq(du.toLocaleString("en-US", { style: "long" }),
       new Intl.DurationFormat("en-US", { style: "long" }).format(dur), "duration routes en long");
    eq(du.toLocaleString("id-ID"),
       new Intl.DurationFormat("id-ID").format(dur), "duration routes id default");
}

/* ---- calendar ceiling: ISO only in this runtime ---- */
if (IS_NODE) {
    eq(typeof pd.toLocaleString("en-US", { calendar: "hebrew" }), "string", "node hebrew supported");
    eq(String(T.PlainDate.from("2020-01-01[u-ca=hebrew]")), "2020-01-01[u-ca=hebrew]", "node hebrew from");
} else {
    throwsName(() => pd.toLocaleString("en-US", { calendar: "hebrew" }), "RangeError", "hebrew calendar rejected");
    throwsName(() => T.PlainDate.from("2020-01-01[u-ca=hebrew]"), "RangeError", "hebrew calendar from rejected");
}
throwsName(() => T.PlainDate.prototype.toLocaleString.call({}), "TypeError", "bad receiver");
throwsName(() => T.Duration.prototype.toLocaleString.call({}), "TypeError", "bad receiver duration");

if (failures)
    throw new Error(failures + " failure(s)");
