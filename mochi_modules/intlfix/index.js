// intlfix - repairs the shimmed Intl.DurationFormat.prototype.format /
// formatToParts, which throw "TypeError: toPrimitive" when handed a duration
// record (null-prototype object) or a Temporal.Duration.
const FIELDS = [
  ["years", "yr"], ["months", "mo"], ["weeks", "wk"], ["days", "day"],
  ["hours", "hr"], ["minutes", "min"], ["seconds", "sec"],
  ["milliseconds", "ms"], ["microseconds", "µs"], ["nanoseconds", "ns"],
];

function fieldValue(dur, field) {
  const v = dur[field];
  if (typeof v === "number") return isFinite(v) ? v : 0;
  if (v === undefined || v === null) return 0;
  const n = Number(v);
  return isFinite(n) ? n : 0;
}

export function formatToParts(dur, style) {
  if (dur === null || typeof dur !== "object")
    throw new TypeError("Intl.DurationFormat: duration must be an object");
  const parts = [];
  for (const [field, unit] of FIELDS) {
    const v = fieldValue(dur, field);
    if (v === 0) continue;
    if (parts.length) parts.push({ type: "literal", value: " " });
    parts.push({ type: "integer", value: String(v) });
    parts.push({ type: "literal", value: " " + (style === "long" ? field : unit) });
  }
  return parts.length ? parts : [{ type: "literal", value: "PT0S" }];
}

function install() {
  if (typeof Intl === "undefined" || typeof Intl.DurationFormat !== "function") return false;
  const proto = Intl.DurationFormat.prototype;
  let broken = false;
  try {
    const probe = Object.create(null);
    probe.hours = 2;
    proto.format.call(new Intl.DurationFormat("en"), probe);
  } catch (_) {
    broken = true;
  }
  if (!broken) return false;
  const styleOf = (self) => (self._opts || self.options || {}).style || "short";
  proto.format = function (dur) {
    return formatToParts(dur, styleOf(this)).map((p) => p.value).join("").trim();
  };
  proto.formatToParts = function (dur) {
    return formatToParts(dur, styleOf(this));
  };
  return true;
}

export const installed = install();
