/* Temporal.ZonedDateTime native C port test.
   Runs under node v26.4.0 and mbjs; node is authoritative (it has native
   ZonedDateTime). Documented per-runtime differences:
   - supported time zone ids are the embedded table (Asia/Jakarta, UTC,
     America/New_York, ...); unknown ids throw RangeError in mbjs.
   - DST rules are modern-era: only 2020 transitions are asserted.
   - ISO calendar only. */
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
const Z = Temporal.ZonedDateTime;
const I = Temporal.Instant;
const P = Temporal.PlainDateTime;
const mk = (iso, tz) => new Z(I.from(iso).epochNanoseconds, tz);

/* ---- ctor + getters ---- */
const z0 = new Z(0n, "Asia/Jakarta");
eq(z0.toString(), "1970-01-01T07:00:00+07:00[Asia/Jakarta]", "ctor");
eq(z0.timeZoneId, "Asia/Jakarta", "timeZoneId");
eq(z0.calendarId, "iso8601", "calendarId");
eq(z0.offset, "+07:00", "offset");
eq(z0.offsetNanoseconds, 25200e9, "offsetNanoseconds");
eq(z0.epochMilliseconds, 0, "epochMilliseconds");
eq(String(z0.epochNanoseconds), "0", "epochNanoseconds");
eq(z0.year, 1970, "year");
eq(z0.month, 1, "month");
eq(z0.monthCode, "M01", "monthCode");
eq(z0.day, 1, "day");
eq(z0.hour, 7, "hour");
eq(z0.minute, 0, "minute");
eq(z0.second, 0, "second");
eq(z0.millisecond, 0, "millisecond");
eq(z0.microsecond, 0, "microsecond");
eq(z0.nanosecond, 0, "nanosecond");
eq(z0.dayOfWeek, 4, "dayOfWeek");
eq(z0.dayOfYear, 1, "dayOfYear");
eq(z0.weekOfYear, 1, "weekOfYear");
eq(z0.yearOfWeek, 1970, "yearOfWeek");
eq(z0.daysInMonth, 31, "daysInMonth");
eq(z0.daysInYear, 365, "daysInYear");
eq(z0.monthsInYear, 12, "monthsInYear");
eq(z0.inLeapYear, false, "inLeapYear");
eq(z0.hoursInDay, 24, "hoursInDay fixed");
eq(z0.era, undefined, "era");
eq(z0.eraYear, undefined, "eraYear");
eq(new Z(123456789n, "UTC").epochNanoseconds, 123456789n, "ctor epochNs");
throwsName(() => new Z(0n, "Mars/Base"), "RangeError", "ctor bad zone");
throwsName(() => new Z(8640000000000000000001n, "UTC"), "RangeError", "ctor out of range");
throwsName(() => Z(0n, "UTC"), "TypeError", "ctor no new");

/* ---- DST: hoursInDay, add ---- */
const ny = (iso) => mk(iso, "America/New_York");
eq(ny("2020-03-08T12:00:00Z").hoursInDay, 23, "hoursInDay spring");
eq(ny("2020-11-01T12:00:00Z").hoursInDay, 25, "hoursInDay fall");
eq(ny("2020-03-07T12:00:00Z").add({ days: 1 }).toString(),
    "2020-03-08T07:00:00-04:00[America/New_York]", "add day across gap");
eq(ny("2020-03-08T06:59:59Z").add({ days: 1 }).toString(),
    "2020-03-09T01:59:59-04:00[America/New_York]", "add day into gap");
eq(ny("2020-03-08T06:59:59Z").add({ hours: 1 }).toString(),
    "2020-03-08T03:59:59-04:00[America/New_York]", "add hour across gap");
eq(ny("2020-10-31T12:00:00Z").add({ days: 1 }).toString(),
    "2020-11-01T08:00:00-05:00[America/New_York]", "add day over overlap");
eq(mk("2020-03-31T00:00:00Z", "UTC").subtract({ months: 1 }).toString(),
    "2020-02-29T00:00:00+00:00[UTC]", "subtract month");

/* ---- until / since ---- */
eq(ny("2020-03-08T06:59:59Z").until(ny("2020-03-08T07:00:00Z")).toString(), "PT1S", "until default");
eq(ny("2020-03-08T06:59:59Z").until(ny("2020-03-08T07:00:00Z"), { largestUnit: "day" }).toString(),
    "PT1S", "until day across gap");
eq(mk("2020-01-31T00:00:00Z", "UTC").until(mk("2020-03-01T00:00:00Z", "UTC"), { largestUnit: "month" }).toString(),
    "P1M1D", "until months");
eq(mk("2020-01-01T00:00:00Z", "Asia/Jakarta").until(mk("2020-02-01T00:00:00Z", "Asia/Jakarta"), { largestUnit: "day" }).toString(),
    "P31D", "until days");
eq(ny("2020-03-08T07:00:00Z").since(ny("2020-03-08T06:59:59Z")).toString(), "PT1S", "since default");

/* ---- round ---- */
eq(mk("2020-01-01T00:29:00Z", "UTC").round({ smallestUnit: "hour" }).toString(),
    "2020-01-01T00:00:00+00:00[UTC]", "round hour");
eq(ny("2020-03-08T12:00:00Z").round({ smallestUnit: "day" }).toString(),
    "2020-03-08T00:00:00-05:00[America/New_York]", "round day spring");
eq(ny("2020-11-01T12:30:00Z").round({ smallestUnit: "day", roundingMode: "halfExpand" }).toString(),
    "2020-11-01T00:00:00-04:00[America/New_York]", "round day fall");

/* ---- toString options ---- */
eq(ny("2020-03-08T06:59:59Z").toString({ offset: "never" }),
    "2020-03-08T01:59:59[America/New_York]", "toString offset never");
eq(ny("2020-03-08T06:59:59Z").toString({ timeZoneName: "never" }),
    "2020-03-08T01:59:59-05:00", "toString tzName never");
eq(ny("2020-03-08T06:59:59Z").toString({ calendarName: "always" }),
    "2020-03-08T01:59:59-05:00[America/New_York][u-ca=iso8601]", "toString cal always");
eq(mk("2020-01-01T00:00:00.123456789Z", "UTC").toString({ fractionalSecondDigits: 2 }),
    "2020-01-01T00:00:00.12+00:00[UTC]", "toString fsd");
eq(mk("2020-01-01T00:00:00Z", "UTC").toString({ timeZoneName: "critical" }),
    "2020-01-01T00:00:00+00:00[!UTC]", "toString critical");
eq(mk("2020-01-01T00:04:05Z", "UTC").toString({ smallestUnit: "minute" }),
    "2020-01-01T00:04+00:00[UTC]", "toString smallestUnit");
eq(z0.toJSON(), "1970-01-01T07:00:00+07:00[Asia/Jakarta]", "toJSON");

/* ---- toPlain* / toInstant ---- */
eq(ny("2020-03-08T06:59:59Z").toPlainDateTime().toString(), "2020-03-08T01:59:59", "toPlainDateTime");
eq(ny("2020-03-08T06:59:59Z").toPlainDate().toString(), "2020-03-08", "toPlainDate");
eq(ny("2020-03-08T06:59:59Z").toPlainTime().toString(), "01:59:59", "toPlainTime");
eq(ny("2020-03-08T06:59:59Z").toInstant().toString(), "2020-03-08T06:59:59Z", "toInstant");

/* ---- from(string) ---- */
eq(Z.from("2020-01-02T03:04:05.006007008-05:00[America/New_York]").toString(),
    "2020-01-02T03:04:05.006007008-05:00[America/New_York]", "from full");
eq(Z.from("2020-01-02T03:04:05[America/New_York]").toString(),
    "2020-01-02T03:04:05-05:00[America/New_York]", "from no offset");
eq(Z.from("2020-01-02T03:04:05Z[America/New_York]").toString(),
    "2020-01-01T22:04:05-05:00[America/New_York]", "from Z");
eq(Z.from("2020-01-02[America/New_York]").toString(),
    "2020-01-02T00:00:00-05:00[America/New_York]", "from date only");
throwsName(() => Z.from("2020-01-02T03:04:05"), "RangeError", "from no zone");
throwsName(() => Z.from("2020-01-02T03:04:05+05:30"), "RangeError", "from offset only");
throwsName(() => Z.from("2020-01-02T03:04:05Z"), "RangeError", "from Z only");
throwsName(() => Z.from("2020-01-02T03:04:05-07:00[America/New_York]"), "RangeError", "from offset mismatch");
eq(Z.from("2020-03-08T02:30[America/New_York]").toString(),
    "2020-03-08T03:30:00-04:00[America/New_York]", "from gap compatible");
throwsName(() => Z.from("2020-03-08T02:30-05:00[America/New_York]"), "RangeError", "from gap offset -5");
throwsName(() => Z.from("2020-03-08T02:30-04:00[America/New_York]"), "RangeError", "from gap offset -4");
eq(Z.from("2020-11-01T01:30[America/New_York]").toString(),
    "2020-11-01T01:30:00-04:00[America/New_York]", "from overlap compatible");
eq(Z.from("2020-11-01T01:30-04:00[America/New_York]").toString(),
    "2020-11-01T01:30:00-04:00[America/New_York]", "from overlap -4");
eq(Z.from("2020-11-01T01:30-05:00[America/New_York]").toString(),
    "2020-11-01T01:30:00-05:00[America/New_York]", "from overlap -5");

/* ---- from(bag) / from(copy) ---- */
eq(Z.from({ year: 2020, month: 1, day: 2, timeZone: "Asia/Jakarta" }).toString(),
    "2020-01-02T00:00:00+07:00[Asia/Jakarta]", "from bag");
eq(Z.from({ year: 2020, month: 1, day: 2, timeZone: "Asia/Jakarta", offset: "+07:00" }).toString(),
    "2020-01-02T00:00:00+07:00[Asia/Jakarta]", "from bag offset ok");
throwsName(() => Z.from({ year: 2020, month: 1, day: 2, timeZone: "Asia/Jakarta", offset: "+08:00" }),
    "RangeError", "from bag offset bad");
throwsName(() => Z.from({ year: 2020, month: 1, day: 2 }), "TypeError", "from bag no tz");
eq(Z.from(mk("2020-01-02T00:00:00Z", "UTC")).toString(), "2020-01-02T00:00:00+00:00[UTC]", "from copy");

/* ---- with / withTimeZone / withCalendar / withPlainTime ---- */
eq(mk("2020-01-02T00:00:00Z", "Asia/Jakarta").with({ year: 2021 }).toString(),
    "2021-01-02T07:00:00+07:00[Asia/Jakarta]", "with year");
eq(ny("2020-03-07T12:00:00Z").with({ day: 8 }).toString(),
    "2020-03-08T07:00:00-04:00[America/New_York]", "with day across gap");
eq(mk("2020-01-02T00:00:00Z", "UTC").withTimeZone("Asia/Jakarta").toString(),
    "2020-01-02T07:00:00+07:00[Asia/Jakarta]", "withTimeZone");
eq(mk("2020-01-02T00:00:00Z", "UTC").withCalendar("iso8601").toString(),
    "2020-01-02T00:00:00+00:00[UTC]", "withCalendar");
eq(mk("2020-01-02T00:00:00Z", "UTC").withPlainTime("10:00").toString(),
    "2020-01-02T10:00:00+00:00[UTC]", "withPlainTime");

/* ---- startOfDay ---- */
eq(ny("2020-03-08T12:00:00Z").startOfDay().toString(),
    "2020-03-08T00:00:00-05:00[America/New_York]", "startOfDay");

/* ---- compare / equals ---- */
eq(Z.compare(mk("2020-01-01T00:00:00Z", "UTC"), mk("2020-01-02T00:00:00Z", "UTC")), -1, "compare");
eq(mk("2020-01-01T00:00:00Z", "UTC").equals(mk("2020-01-01T00:00:00Z", "+00:00")), false, "equals tz id");

/* ---- transitions ---- */
eq(mk("2020-01-01T00:00:00Z", "America/New_York").getTimeZoneTransition("next").toString(),
    "2020-03-08T03:00:00-04:00[America/New_York]", "transition next");
eq(mk("2020-01-01T00:00:00Z", "America/New_York").getTimeZoneTransition("previous").toString(),
    "2019-11-03T01:00:00-05:00[America/New_York]", "transition previous");
eq(mk("2020-01-01T00:00:00Z", "Asia/Jakarta").getTimeZoneTransition("next"), null, "transition null");

/* ---- integration with Instant / PlainDateTime ---- */
eq(I.from("2020-01-02T00:00:00Z").toZonedDateTimeISO("Asia/Jakarta").toString(),
    "2020-01-02T07:00:00+07:00[Asia/Jakarta]", "Instant.toZonedDateTimeISO");
eq(P.from("2020-01-02T03:04:05").toZonedDateTime("Asia/Jakarta").toString(),
    "2020-01-02T03:04:05+07:00[Asia/Jakarta]", "PlainDateTime.toZonedDateTime");
eq(P.from("2020-03-08T02:30").toZonedDateTime("America/New_York", { disambiguation: "earlier" }).toString(),
    "2020-03-08T01:30:00-05:00[America/New_York]", "PDT.toZonedDateTime earlier");

/* ---- misc ---- */
{
    const x = mk("2020-05-10T00:00:00Z", "Asia/Jakarta");
    eq(x.monthCode, "M05", "misc monthCode");
    eq(x.dayOfWeek, 7, "misc dayOfWeek");
    eq(x.dayOfYear, 131, "misc dayOfYear");
    eq(x.weekOfYear, 19, "misc weekOfYear");
    eq(x.yearOfWeek, 2020, "misc yearOfWeek");
    eq(x.daysInMonth, 31, "misc daysInMonth");
    eq(x.daysInYear, 366, "misc daysInYear");
    eq(x.monthsInYear, 12, "misc monthsInYear");
    eq(x.inLeapYear, true, "misc inLeapYear");
}
throwsName(() => z0.valueOf(), "TypeError", "valueOf");
eq(Object.prototype.toString.call(z0), "[object Temporal.ZonedDateTime]", "tag");
