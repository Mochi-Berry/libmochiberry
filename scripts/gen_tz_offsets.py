"""Generate IANA zone offset entries + link aliases into mbjs.c.

Source: system tzdata (tzdata.zi Link lines + zoneinfo offsets for 2024).
Modern rules only: std/dst offsets plus a Sunday-rule class
(U=US, E=EU, I=Israel, A=AU Oct-Apr, N=NZ Sep-Apr, M=Apr-Oct).
Historical transitions are not modelled.
Run: python3 scripts/gen_tz_offsets.py
"""
import re
from datetime import datetime, timezone
from zoneinfo import ZoneInfo

ROOT = __file__.rsplit('/scripts/', 1)[0]
MBJS = ROOT + '/mbjs.c'
ZI = '/usr/share/zoneinfo/tzdata.zi'

links = {}
for line in open(ZI):
    if line.startswith('L '):
        _, target, alias = line.split()
        links[alias] = target

def primary(name):
    seen = set()
    while name in links and name not in seen:
        seen.add(name)
        name = links[name]
    return name

def offsets(name):
    zi = ZoneInfo(primary(name))
    vals = []
    for month in range(1, 13):
        dt = datetime(2024, month, 15, tzinfo=timezone.utc).astimezone(zi)
        vals.append(int(dt.utcoffset().total_seconds()))
    return vals

def rule_for(name, vals):
    if len(set(vals)) == 1:
        return vals[0], vals[0], '0'
    std, dst = min(vals), max(vals)
    up = next((i + 1 for i in range(12) if vals[i] == dst and vals[i - 1] == std), None)
    down = next((i + 1 for i in range(12) if vals[i] == std and vals[i - 1] == dst), None)
    if up == 3 and down == 11:
        rule = 'U'
    elif up == 3 and down == 10:
        rule = 'I' if 'jerusalem' in name.lower() else 'E'
    elif up == 9 and down == 4:
        rule = 'N' if name.startswith('Pacific/') else 'A'
    elif up == 10 and down in (3, 4):
        rule = 'A'
    elif up == 4 and down in (9, 10, 11):
        rule = 'M'
    elif up in (2, 3) and down in (10, 11):
        rule = 'U'
    else:
        rule = '0'
        std = dst = vals[0]
    return std, dst, rule

def main():
    s = open(MBJS).read()
    canon = re.findall(r'"([^"]+)"', re.search(
        r'intl_dtf_zone_canon\[\] = \{(.*?)\n\};', s, re.S).group(1))
    existing = set(re.findall(r'\{ "([^"]+)",', re.search(
        r'intl_dtf_zones\[\] = \{(.*?)\n\};', s, re.S).group(1)))
    entries, aliases = [], []
    for alias, target in links.items():
        aliases.append((alias.lower(), primary(alias)))
    for name in canon + [a for a in links if a not in canon]:
        lower = name.lower()
        prim = primary(name)
        if prim != name:
            aliases.append((lower, prim))
        if lower in existing:
            continue
        if lower.startswith('etc/gmt') and lower not in ('etc/gmt',):
            m = re.match(r'etc/gmt([+-])(\d+)$', lower)
            if m:
                off = -int(m.group(2)) * 3600 if m.group(1) == '+' else int(m.group(2)) * 3600
                entries.append((lower, off, off, '0'))
                continue
        try:
            std, dst, rule = rule_for(name, offsets(name))
        except Exception:
            continue
        entries.append((lower, std, dst, rule))
    zone_lines = ''.join(
        '    { "%s", %d, %d, %s },\n' % (n, a, b, ("'%s'" % r) if r != '0' else '0')
        for n, a, b, r in entries)
    marker = '    { "africa/accra", 0, 0, 0 },\n};'
    assert marker in s
    s = s.replace(marker, '    { "africa/accra", 0, 0, 0 },\n' + zone_lines + '};', 1)
    alias_lines = ''.join('    { "%s", "%s" },\n' % a for a in sorted(set(aliases)))
    alias_table = ('\n/* IANA link name (lowercase) -> primary identifier */\n'
                   'typedef struct IntlDtfZoneAlias {\n'
                   '    const char *alias;\n    const char *primary;\n'
                   '} IntlDtfZoneAlias;\n\n'
                   'static const IntlDtfZoneAlias intl_dtf_zone_aliases[] = {\n'
                   + alias_lines + '};\n')
    anchor = 'static const char *intl_dtf_zone_canon_find(const char *lower)'
    assert anchor in s
    s = s.replace(anchor, alias_table + '\n' + anchor, 1)
    open(MBJS, 'w').write(s)
    print('zones +%d aliases %d' % (len(entries), len(set(aliases))))

if __name__ == '__main__':
    main()
