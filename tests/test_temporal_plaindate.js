/* Temporal.PlainDate + Temporal.PlainDateTime differential test (native C port).
   Runs under node v26.4.0 and mbjs. Documented per-runtime differences:
   - ISO calendar only: a non-"iso8601" calendar argument is accepted by node
     but throws RangeError in mbjs until multi-calendar support (phase 6).
   - node v26 lacks PlainDateTime.prototype.withPlainDate; mbjs implements it.
   - Duration round/total with a PlainDate relativeTo is node-only for now. */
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
const PD = Temporal.PlainDate;
const PDT = Temporal.PlainDateTime;
const D = Temporal.Duration;

/* ---- PlainDate: constructor ---- */
eq(new PD(2020, 1, 1).toString(), "2020-01-01", "date ctor");
eq(new PD(2020, 2, 29).day, 29, "date ctor leap");
eq(new PD(0, 1, 1).toString(), "0000-01-01", "date ctor year 0");
eq(new PD(-1, 2, 3).toString(), "-000001-02-03", "date ctor negative year");
eq(new PD(12020, 1, 1).toString(), "+012020-01-01", "date ctor 5-digit year");
eq(new PD(2020, 1, 1, "iso8601").toString(), "2020-01-01", "date ctor iso calendar");
if (IS_NODE) {
    eq(new PD(2020, 1, 1, "gregory").toString(), "2020-01-01[u-ca=gregory]", "node ctor gregory");
} else {
    throwsName(() => new PD(2020, 1, 1, "gregory"), "RangeError", "mbjs ctor gregory");
}
throwsName(() => PD(2020, 1, 1), "TypeError", "date ctor no new");
throwsName(() => new PD(2020, 13, 1), "RangeError", "date ctor month 13");
throwsName(() => new PD(2020, 0, 1), "RangeError", "date ctor month 0");
throwsName(() => new PD(2020, 1, 0), "RangeError", "date ctor day 0");
throwsName(() => new PD(2021, 2, 29), "RangeError", "date ctor non-leap feb 29");
eq(new PD(2020, 1.5, 1).toString(), "2020-01-01", "date ctor fraction truncates");
throwsName(() => new PD(NaN, 1, 1), "RangeError", "date ctor NaN");

/* ---- PlainDate: from ---- */
eq(PD.from("2020-05-06").toString(), "2020-05-06", "date from string");
eq(PD.from("2020-05-06T12:34:56").toString(), "2020-05-06", "date from datetime");
eq(PD.from("2020-05-06T12:34+02:00").toString(), "2020-05-06", "date from offset");
eq(PD.from(new PDT(2021, 2, 3, 4, 5)).toString(), "2021-02-03", "date from datetime obj");
eq(PD.from(PD.from("2020-01-02")).toString(), "2020-01-02", "date from date");
eq(PD.from({ year: 2020, month: 5, day: 6 }).toString(), "2020-05-06", "date from bag");
eq(PD.from({ year: 2020, monthCode: "M05", day: 6 }).toString(), "2020-05-06", "date from monthCode");
eq(PD.from({ year: 2020, month: 5, day: 40 }, { overflow: "constrain" }).toString(), "2020-05-31", "date from constrain");
eq(PD.from({ year: 2020, month: 5, day: 40 }).toString(), "2020-05-31", "date from default constrain");
throwsName(() => PD.from({ year: 2020, month: 5, day: 40 }, { overflow: "reject" }), "RangeError", "date from reject");
throwsName(() => PD.from({}), "TypeError", "date from empty bag");
throwsName(() => PD.from("2020-05"), "RangeError", "date from yearmonth string");
throwsName(() => PD.from("2020-05-06T12:00Z"), "RangeError", "date from Z");
throwsName(() => PD.from({ year: 2020, month: 5, monthCode: "M06", day: 6 }), "RangeError", "date from month+monthCode");
if (IS_NODE) {
    eq(PD.from({ year: 2020, month: 5, day: 6, calendar: "gregory" }).toString(),
        "2020-05-06[u-ca=gregory]", "node from gregory");
} else {
    throwsName(() => PD.from({ year: 2020, month: 5, day: 6, calendar: "gregory" }), "RangeError", "mbjs from gregory");
}

/* ---- PlainDate: getters ---- */
const leap = PD.from("2020-02-29");
eq(leap.year, 2020, "date year");
eq(leap.month, 2, "date month");
eq(leap.monthCode, "M02", "date monthCode");
eq(leap.day, 29, "date day");
eq(leap.dayOfWeek, 6, "date dayOfWeek");
eq(leap.dayOfYear, 60, "date dayOfYear");
eq(leap.weekOfYear, 9, "date weekOfYear");
eq(leap.yearOfWeek, 2020, "date yearOfWeek");
eq(leap.daysInMonth, 29, "date daysInMonth");
eq(leap.daysInYear, 366, "date daysInYear");
eq(leap.monthsInYear, 12, "date monthsInYear");
eq(leap.inLeapYear, true, "date inLeapYear");
eq(leap.calendarId, "iso8601", "date calendarId");
eq(leap.era, undefined, "date era");
eq(leap.eraYear, undefined, "date eraYear");
const ny = PD.from("2021-01-01");
eq(ny.weekOfYear, 53, "date weekOfYear boundary");
eq(ny.yearOfWeek, 2020, "date yearOfWeek boundary");
eq(PD.from("2021-12-31").weekOfYear, 52, "date weekOfYear last");
eq(PD.from("2021-12-31").dayOfWeek, 5, "date dayOfWeek friday");

/* ---- PlainDate: with ---- */
eq(PD.from("2020-01-01").with({ day: 20 }).toString(), "2020-01-20", "date with day");
eq(PD.from("2020-01-01").with({ monthCode: "M05" }).toString(), "2020-05-01", "date with monthCode");
eq(PD.from("2020-01-01").with({ year: 2021, month: 2, day: 28 }).toString(), "2021-02-28", "date with all");
throwsName(() => PD.from("2020-01-01").with({}), "TypeError", "date with empty");
throwsName(() => PD.from("2020-01-01").with({ month: 5, monthCode: "M06" }), "RangeError", "date with month+monthCode");
eq(PD.from("2020-01-01").with({ day: 32 }).toString(), "2020-01-31", "date with day 32 constrain");
throwsName(() => PD.from("2020-01-01").with({ day: 32 }, { overflow: "reject" }), "RangeError", "date with day 32 reject");

/* ---- PlainDate: add / subtract ---- */
const d0 = PD.from("2020-01-01");
eq(d0.add({ days: 30 }).toString(), "2020-01-31", "date add days");
eq(d0.add({ weeks: 2 }).toString(), "2020-01-15", "date add weeks");
eq(PD.from("2020-01-31").add({ months: 1 }).toString(), "2020-02-29", "date add month clamp");
eq(PD.from("2000-02-29").add({ years: 1 }).toString(), "2001-02-28", "date add year clamp");
eq(d0.add({ hours: 25 }).toString(), "2020-01-02", "date add 25h");
eq(d0.add({ hours: 12 }).toString(), "2020-01-01", "date add 12h");
eq(d0.add({ hours: 36 }).toString(), "2020-01-02", "date add 36h trunc");
eq(d0.add({ minutes: 1440 }).toString(), "2020-01-02", "date add 1440min");
eq(d0.subtract({ hours: 25 }).toString(), "2019-12-31", "date subtract 25h");
eq(PD.from("2020-03-01").subtract({ days: 1 }).toString(), "2020-02-29", "date subtract leap");
eq(PD.from("2020-03-31").subtract({ months: 1 }).toString(), "2020-02-29", "date subtract month clamp");
eq(d0.add(new D()).toString(), "2020-01-01", "date add zero");

/* ---- PlainDate: until / since ---- */
eq(d0.until("2020-03-01").toString(), "P60D", "date until day");
eq(d0.until("2021-03-05", { largestUnit: "year" }).toString(), "P1Y2M4D", "date until year");
eq(PD.from("2020-01-31").until("2020-03-01", { largestUnit: "month" }).toString(), "P1M1D", "date until month");
eq(d0.until("2020-02-01", { largestUnit: "week" }).toString(), "P4W3D", "date until week");
eq(PD.from("2021-01-01").until("2020-01-01").toString(), "-P366D", "date until negative");
eq(PD.from("2021-01-01").since("2020-01-01").toString(), "P366D", "date since");
eq(PD.from("2021-01-01").since("2020-01-01", { largestUnit: "year" }).toString(), "P1Y", "date since year");
eq(d0.until("2020-01-16", { smallestUnit: "week" }).toString(), "P2W", "date until round week");
eq(d0.until("2020-01-16", { smallestUnit: "week", roundingMode: "trunc" }).toString(), "P2W", "date until round week trunc");
eq(d0.until("2020-01-18", { smallestUnit: "week", roundingMode: "trunc" }).toString(), "P2W", "date until round week trunc 2");
eq(d0.until("2020-01-11", { smallestUnit: "week" }).toString(), "P1W", "date until round week trunc default");
eq(d0.until("2020-01-11", { smallestUnit: "week", roundingMode: "halfExpand" }).toString(), "P1W", "date until round week half");
eq(d0.until("2020-01-12", { smallestUnit: "week", roundingMode: "halfExpand" }).toString(), "P2W", "date until round week half up");

/* ---- PlainDate: misc ---- */
eq(PD.compare("2020-01-01", "2020-01-02"), -1, "date compare less");
eq(PD.compare("2020-01-02", "2020-01-02"), 0, "date compare equal");
eq(PD.compare("2021-01-02", "2020-01-02"), 1, "date compare greater");
throwsName(() => PD.compare("2020-01-01"), "TypeError", "date compare one arg");
eq(d0.equals("2020-01-01"), true, "date equals");
eq(d0.equals("2020-01-02"), false, "date equals false");
eq(d0.toString({ calendarName: "always" }), "2020-01-01[u-ca=iso8601]", "date toString calendar always");
eq(d0.toString({ calendarName: "never" }), "2020-01-01", "date toString calendar never");
eq(JSON.stringify(d0), "\"2020-01-01\"", "date toJSON");
eq(d0[Symbol.toStringTag], "Temporal.PlainDate", "date toStringTag");
throwsName(() => d0.valueOf(), "TypeError", "date valueOf");

/* ---- PlainDateTime: constructor ---- */
eq(new PDT(2020, 1, 2, 3, 4, 5, 6, 7, 8).toString(), "2020-01-02T03:04:05.006007008", "dt ctor");
eq(new PDT(2020, 1, 2).toString(), "2020-01-02T00:00:00", "dt ctor defaults");
throwsName(() => PDT(2020, 1, 2), "TypeError", "dt ctor no new");
throwsName(() => new PDT(2020, 13, 2), "RangeError", "dt ctor month 13");
throwsName(() => new PDT(2020, 1, 2, 24), "RangeError", "dt ctor hour 24");
eq(new PDT(2020, 1, 2, 0, 0, 0, 0, 0, 1.5).nanosecond, 1, "dt ctor fraction truncates");

/* ---- PlainDateTime: from ---- */
eq(PDT.from("2020-01-02T03:04").toString(), "2020-01-02T03:04:00", "dt from datetime string");
eq(PDT.from("2020-01-02").toString(), "2020-01-02T00:00:00", "dt from date string");
eq(PDT.from("2020-01-02T03:04+05:00").toString(), "2020-01-02T03:04:00", "dt from offset");
eq(PDT.from(new PD(2020, 1, 2)).toString(), "2020-01-02T00:00:00", "dt from PlainDate");
eq(PDT.from(new PDT(2020, 1, 2, 3)).toString(), "2020-01-02T03:00:00", "dt from PlainDateTime");
eq(PDT.from({ year: 2020, month: 1, day: 2, hour: 3 }).toString(), "2020-01-02T03:00:00", "dt from bag");
eq(PDT.from({ year: 2020, month: 13, day: 40 }, { overflow: "constrain" }).toString(), "2020-12-31T00:00:00", "dt from constrain");
throwsName(() => PDT.from("2020-01-02T03:04Z"), "RangeError", "dt from Z");
throwsName(() => PDT.from("03:04:05"), "RangeError", "dt from time string");
throwsName(() => PDT.from({}), "TypeError", "dt from empty bag");

/* ---- PlainDateTime: with / conversions ---- */
eq(new PDT(2020, 1, 2, 3, 4).with({ hour: 10 }).toString(), "2020-01-02T10:04:00", "dt with hour");
eq(new PDT(2020, 1, 2, 3, 4).with({ day: 5, minute: 6 }).toString(), "2020-01-05T03:06:00", "dt with multi");
eq(new PDT(2020, 1, 2, 3, 4).withPlainTime("05:06").toString(), "2020-01-02T05:06:00", "dt withPlainTime");
eq(new PDT(2020, 1, 2, 3, 4).withPlainTime().toString(), "2020-01-02T00:00:00", "dt withPlainTime empty");
eq(new PDT(2020, 1, 2, 3, 4).toPlainDate().toString(), "2020-01-02", "dt toPlainDate");
eq(new PDT(2020, 1, 2, 3, 4).toPlainTime().toString(), "03:04:00", "dt toPlainTime");
if (IS_NODE) {
    throwsName(() => new PDT(2020, 1, 2, 3, 4).withPlainDate("2021-05-06"), "TypeError", "node lacks withPlainDate");
} else {
    eq(new PDT(2020, 1, 2, 3, 4).withPlainDate("2021-05-06").toString(), "2021-05-06T03:04:00", "dt withPlainDate");
}

/* ---- PlainDateTime: getters ---- */
const dt = new PDT(2021, 1, 1, 23, 59, 59, 999, 999, 999);
eq(dt.year, 2021, "dt year");
eq(dt.dayOfWeek, 5, "dt dayOfWeek");
eq(dt.dayOfYear, 1, "dt dayOfYear");
eq(dt.weekOfYear, 53, "dt weekOfYear");
eq(dt.yearOfWeek, 2020, "dt yearOfWeek");
eq(dt.daysInMonth, 31, "dt daysInMonth");
eq(dt.daysInYear, 365, "dt daysInYear");
eq(dt.inLeapYear, false, "dt inLeapYear");
eq(dt.calendarId, "iso8601", "dt calendarId");
eq(dt.hour, 23, "dt hour");
eq(dt.minute, 59, "dt minute");
eq(dt.second, 59, "dt second");
eq(dt.millisecond, 999, "dt millisecond");
eq(dt.microsecond, 999, "dt microsecond");
eq(dt.nanosecond, 999, "dt nanosecond");

/* ---- PlainDateTime: add / subtract ---- */
eq(new PDT(2020, 1, 31, 23, 0).add({ months: 1, hours: 2 }).toString(), "2020-03-01T01:00:00", "dt add carry");
eq(new PDT(2020, 3, 1, 1, 0).subtract({ days: 1, minutes: 30 }).toString(), "2020-02-29T00:30:00", "dt subtract");
eq(new PDT(2020, 1, 1, 0, 0).add({ days: -1 }).toString(), "2019-12-31T00:00:00", "dt add negative");

/* ---- PlainDateTime: until / since ---- */
eq(new PDT(2020, 1, 1, 0, 0).until("2021-03-05T02:30", { largestUnit: "year" }).toString(),
    "P1Y2M4DT2H30M", "dt until year");
eq(new PDT(2020, 1, 1, 10, 0).until(new PDT(2020, 1, 2, 12, 30)).toString(), "P1DT2H30M", "dt until day");
eq(new PDT(2021, 1, 1, 0, 0).since("2020-01-01T00:00").toString(), "P366D", "dt since");
eq(new PDT(2020, 1, 1, 0, 0).until("2020-01-01T01:30", { smallestUnit: "hour" }).toString(), "PT1H", "dt until round hour trunc");
eq(new PDT(2020, 1, 1, 0, 0).until("2020-01-01T01:30", { smallestUnit: "hour", roundingMode: "halfExpand" }).toString(), "PT2H", "dt until round hour half");
eq(new PDT(2020, 1, 1, 0, 0).until("2020-01-31T12:00", { largestUnit: "month" }).toString(), "P30DT12H", "dt until month");

/* ---- PlainDateTime: round ---- */
eq(new PDT(2020, 1, 1, 23, 59, 59, 999).round({ smallestUnit: "day" }).toString(),
    "2020-01-02T00:00:00", "dt round day");
eq(new PDT(2020, 1, 1, 12, 34, 56).round({ smallestUnit: "minute" }).toString(),
    "2020-01-01T12:35:00", "dt round minute");
eq(new PDT(2020, 1, 1, 12, 34, 56).round({ smallestUnit: "hour", roundingMode: "trunc" }).toString(),
    "2020-01-01T12:00:00", "dt round hour trunc");
throwsName(() => new PDT(2020, 1, 1).round(), "TypeError", "dt round no options");

/* ---- PlainDateTime: misc ---- */
eq(PDT.compare("2020-01-01T00:00", "2020-01-01T01:00"), -1, "dt compare");
eq(new PDT(2020, 1, 2, 3, 4).equals("2020-01-02T03:04").valueOf(), true, "dt equals");
eq(new PDT(2020, 1, 2, 3, 4).equals("2020-01-02T03:05"), false, "dt equals false");
eq(JSON.stringify(new PDT(2020, 1, 2, 3, 4)), "\"2020-01-02T03:04:00\"", "dt toJSON");
eq(new PDT(2020, 1, 2)[Symbol.toStringTag], "Temporal.PlainDateTime", "dt toStringTag");
throwsName(() => new PDT(2020, 1, 2).valueOf(), "TypeError", "dt valueOf");

/* ---- Duration with relativeTo (per-runtime) ---- */
if (IS_NODE) {
    eq(D.from("P1M").total({ unit: "day", relativeTo: "2020-01-01" }), 31, "node total month rel");
    eq(D.from("P1Y").total({ unit: "month", relativeTo: "2020-01-01" }), 12, "node total year rel");
} else {
    throwsName(() => D.from("P1M").total({ unit: "day", relativeTo: "2020-01-01" }), "RangeError", "mbjs total month rel");
    throwsName(() => D.from("P1Y").total({ unit: "month", relativeTo: "2020-01-01" }), "RangeError", "mbjs total year rel");
}
