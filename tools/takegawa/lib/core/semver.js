/*
 * lib/core/semver.js — semantic versioning for TGPM (npm-compatible).
 * Ported verbatim from the original lib/kernel.js so behaviour (including
 * prerelease ordering and ^/~/hyphen ranges) is unchanged.
 */

function fail(msg) {
  throw new Error(msg);
}

export function parseVersion(v) {
  if (typeof v !== "string") return null;
  const m = /^v?(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z-.]+))?(?:\+([0-9A-Za-z-.]+))?$/.exec(v.trim());
  if (!m) return null;
  return {
    major: parseInt(m[1], 10),
    minor: parseInt(m[2], 10),
    patch: parseInt(m[3], 10),
    prerelease: m[4] ? m[4].split(".") : [],
    build: m[5] ? m[5].split(".") : [],
  };
}

function cmpNum(a, b) {
  return a < b ? -1 : a > b ? 1 : 0;
}

function cmpPrerelease(a, b) {
  if (a.length === 0 && b.length === 0) return 0;
  if (a.length === 0) return 1; // release > prerelease
  if (b.length === 0) return -1;
  for (let i = 0; i < Math.max(a.length, b.length); i++) {
    if (i >= a.length) return -1;
    if (i >= b.length) return 1;
    const x = a[i], y = b[i];
    const xn = /^\d+$/.test(x), yn = /^\d+$/.test(y);
    if (xn && yn) {
      const c = cmpNum(+x, +y);
      if (c) return c;
    } else if (xn) return -1;
    else if (yn) return 1;
    else {
      const c = x < y ? -1 : x > y ? 1 : 0;
      if (c) return c;
    }
  }
  return 0;
}

export function compareVersions(a, b) {
  if (typeof a === "string") a = parseVersion(a);
  if (typeof b === "string") b = parseVersion(b);
  if (!a || !b) fail("invalid version in comparison");
  return (
    cmpNum(a.major, b.major) ||
    cmpNum(a.minor, b.minor) ||
    cmpNum(a.patch, b.patch) ||
    cmpPrerelease(a.prerelease, b.prerelease)
  );
}

function parsePartial(v) {
  const m = /^\s*[v=\s]*(\d+|[xX*])(?:\.(\d+|[xX*]))?(?:\.(\d+|[xX*]))?(?:-([0-9A-Za-z.-]+))?(?:\+([0-9A-Za-z.-]+))?\s*$/.exec(v);
  if (!m) return null;
  const num = (x) => (x === undefined || /^[xX*]$/.test(x) ? null : +x);
  return {
    major: num(m[1]),
    minor: num(m[2]),
    patch: num(m[3]),
    prerelease: m[4] ? m[4].split(".") : [],
    build: m[5] || "",
  };
}

function fullVersion(p) {
  return {
    major: p.major === null ? 0 : p.major,
    minor: p.minor === null ? 0 : p.minor,
    patch: p.patch === null ? 0 : p.patch,
    prerelease: p.prerelease || [],
    build: p.build || "",
  };
}

function bumpMajor(v) {
  return { major: v.major + 1, minor: 0, patch: 0, prerelease: [], build: "" };
}
function bumpMinor(v) {
  return { major: v.major, minor: v.minor + 1, patch: 0, prerelease: [], build: "" };
}
function bumpPatch(v) {
  return { major: v.major, minor: v.minor, patch: v.patch + 1, prerelease: [], build: "" };
}

function comparatorsFor(token) {
  token = token.trim();
  if (token === "" || token === "*" || /^[xX]$/.test(token)) return [];
  let m = /^(\^|~|>=|<=|>|<|=)?\s*(.+)$/.exec(token);
  let op = m[1] || "";
  const p = parsePartial(m[2]);
  if (!p) fail("invalid range token: " + token);

  const lower = fullVersion(p);
  const anyUpper = p.major === null;
  if (anyUpper) return [];

  if (op === "^") {
    let upper;
    if (p.major > 0 || p.minor === null) upper = bumpMajor(lower);
    else if (p.minor > 0 || p.patch === null) upper = bumpMinor(lower);
    else upper = bumpPatch(lower);
    return [{ op: ">=", v: lower }, { op: "<", v: upper }];
  }
  if (op === "~") {
    const upper = p.minor === null ? bumpMajor(lower) : bumpMinor(lower);
    return [{ op: ">=", v: lower }, { op: "<", v: upper }];
  }
  if (op === "" || op === "=") {
    if (p.minor === null) return [{ op: ">=", v: lower }, { op: "<", v: bumpMajor(lower) }];
    if (p.patch === null) return [{ op: ">=", v: lower }, { op: "<", v: bumpMinor(lower) }];
    return [{ op: "=", v: lower }];
  }
  return [{ op, v: lower }];
}

export function rangeToComparatorSets(range) {
  if (range === undefined || range === null) range = "*";
  range = String(range).trim();
  if (range === "" || range === "*" || range === "latest") return [[]];
  const sets = [];
  for (const orPart of range.split("||")) {
    let part = orPart.trim();
    if (part === "") continue;
    // hyphen range: "1.2.3 - 2.3.4"
    const hy = /^(\S+)\s+-\s+(\S+)$/.exec(part);
    let comparators = [];
    if (hy) {
      const lo = parsePartial(hy[1]);
      const hiRaw = parsePartial(hy[2]);
      if (!lo || !hiRaw) fail("invalid hyphen range: " + part);
      const loV = fullVersion(lo);
      comparators.push({ op: ">=", v: loV });
      if (hiRaw.minor === null) comparators.push({ op: "<", v: bumpMajor(fullVersion(hiRaw)) });
      else if (hiRaw.patch === null) comparators.push({ op: "<", v: bumpMinor(fullVersion(hiRaw)) });
      else comparators.push({ op: "<=", v: fullVersion(hiRaw) });
    } else {
      // allow comma as an AND separator in addition to whitespace
      part = part.replace(/,/g, " ");
      for (const tok of part.split(/\s+/)) {
        if (!tok) continue;
        comparators = comparators.concat(comparatorsFor(tok));
      }
    }
    sets.push(comparators);
  }
  return sets.length ? sets : [[]];
}

function testComparator(v, c) {
  const r = compareVersions(v, c.v);
  switch (c.op) {
    case ">": return r > 0;
    case ">=": return r >= 0;
    case "<": return r < 0;
    case "<=": return r <= 0;
    case "=": return r === 0;
    default: fail("unknown comparator " + c.op);
  }
}

export function satisfies(version, range) {
  const v = typeof version === "string" ? parseVersion(version) : version;
  if (!v) return false;
  for (const set of rangeToComparatorSets(range)) {
    if (set.every((c) => testComparator(v, c))) return true;
  }
  return false;
}

export function maxSatisfying(versions, range) {
  const matching = versions.filter((v) => satisfies(v, range));
  matching.sort(compareVersions);
  return matching[matching.length - 1] || null;
}

export { bumpMajor, bumpMinor, bumpPatch };
