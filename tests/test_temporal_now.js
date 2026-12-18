/* Temporal.Now native C port test + Date.prototype.toTemporalInstant.
   Runs under node v26.4.0 and mbjs; node is authoritative.
   Documented per-runtime differences:
   - timeZoneId() resolves the system time zone via
     Intl.DateTimeFormat().resolvedOptions().timeZone, falling back to UTC
     when the embedded zone table does not know the id.
   - expected Now values are derived in the SAME zone as timeZoneId(), since
     Date local-time getters may follow the OS zone while Temporal.Now
     follows Intl.
   - ISO calendar only. */
function eq(a, b, msg) {
    if (a !== b)
        throw new Error(msg + ": " + JSON.stringify(String(a)) + " !== " + JSON.stringify(String(b)));
}
function ok(v, msg) {
    if (!v)
        throw new Error(msg);
}
const T = Temporal;
const systemZone = new Intl.DateTimeFormat().resolvedOptions().timeZone;

/* ---- timeZoneId ---- */
eq(typeof T.Now.timeZoneId(), "string", "timeZoneId type");
eq(T.Now.timeZoneId(), systemZone, "timeZoneId matches Intl");

/* ---- plainDateISO ---- */
{
    const t0 = Date.now();
    const pd = T.Now.plainDateISO();
    const t1 = Date.now();
    ok(pd instanceof T.PlainDate, "plainDateISO instanceof");
    const mk = (ms) => T.Instant.fromEpochMilliseconds(ms).toZonedDateTimeISO(T.Now.timeZoneId()).toPlainDate();
    ok(pd.equals(mk(t0)) || pd.equals(mk(t1)), "plainDateISO value: " + pd.toString());
}

/* ---- plainTimeISO ---- */
{
    const t0 = Date.now();
    const pt = T.Now.plainTimeISO();
    const t1 = Date.now();
    ok(pt instanceof T.PlainTime, "plainTimeISO instanceof");
    const mk = (ms) => T.Instant.fromEpochMilliseconds(ms).toZonedDateTimeISO(T.Now.timeZoneId()).toPlainTime();
    const secs = (x) => x.hour * 3600 + x.minute * 60 + x.second;
    const near = (x, y) => Math.abs(secs(x) - secs(y)) <= 2;
    ok(near(pt, mk(t0)) || near(pt, mk(t1)), "plainTimeISO value: " + pt.toString());
}

/* ---- plainDateTimeISO ---- */
{
    const t0 = Date.now();
    const pdt = T.Now.plainDateTimeISO();
    const t1 = Date.now();
    ok(pdt instanceof T.PlainDateTime, "plainDateTimeISO instanceof");
    const mk = (ms) => T.Instant.fromEpochMilliseconds(ms).toZonedDateTimeISO(T.Now.timeZoneId()).toPlainDateTime();
    const near = (x, y) =>
        x.toPlainDate().equals(y.toPlainDate()) &&
        Math.abs(x.hour * 3600 + x.minute * 60 + x.second - (y.hour * 3600 + y.minute * 60 + y.second)) <= 2;
    ok(near(pdt, mk(t0)) || near(pdt, mk(t1)), "plainDateTimeISO value: " + pdt.toString());
}

/* ---- zonedDateTimeISO ---- */
{
    const t0 = Date.now();
    const z = T.Now.zonedDateTimeISO();
    const t1 = Date.now();
    ok(z instanceof T.ZonedDateTime, "zonedDateTimeISO instanceof");
    ok(z.timeZoneId === T.Now.timeZoneId(), "zonedDateTimeISO tz");
    ok(z.epochMilliseconds >= t0 - 2000 && z.epochMilliseconds <= t1 + 2000,
       "zonedDateTimeISO epoch: " + z.epochMilliseconds);
}

/* ---- now.instant ---- */
{
    const t0 = Date.now();
    const i = T.Now.instant();
    const t1 = Date.now();
    ok(i instanceof T.Instant, "instant instanceof");
    ok(i.epochMilliseconds >= t0 - 2000 && i.epochMilliseconds <= t1 + 2000, "instant epoch");
}

/* ---- Date.prototype.toTemporalInstant ---- */
{
    eq(typeof Date.prototype.toTemporalInstant, "function", "toTemporalInstant type");
    const ms = 1577934245678;
    const i = new Date(ms).toTemporalInstant();
    ok(i instanceof T.Instant, "toTemporalInstant instanceof");
    eq(i.epochMilliseconds, ms, "toTemporalInstant value");
    eq(i.toString(), "2020-01-02T03:04:05.678Z", "toTemporalInstant toString");
    const now = Date.now();
    eq(new Date(now).toTemporalInstant().epochMilliseconds, now, "toTemporalInstant now");
}

/* ---- Now methods return natives, not polyfill instances ---- */
ok(Object.getPrototypeOf(T.Now.plainDateISO()) === T.PlainDate.prototype, "plainDateISO proto");
ok(Object.getPrototypeOf(T.Now.plainDateTimeISO()) === T.PlainDateTime.prototype, "plainDateTimeISO proto");
ok(Object.getPrototypeOf(T.Now.plainTimeISO()) === T.PlainTime.prototype, "plainTimeISO proto");
ok(Object.getPrototypeOf(T.Now.zonedDateTimeISO()) === T.ZonedDateTime.prototype, "zonedDateTimeISO proto");

ok(Object.prototype.hasOwnProperty.call(Date.prototype, "toTemporalInstant"), "toTemporalInstant own");
