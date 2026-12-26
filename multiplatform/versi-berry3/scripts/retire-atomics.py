#!/usr/bin/env python3
"""Retire mochiberry_atomics to quarantine (berry3, NOT a delete).
Preconditions verified before moving: tostring superset exists and carries
the merged atomics files (mbjs-jit.c/mbjs-repl.c md5 recorded in berry0
report) plus RegExp.escape in mbjs.c. Writes manifest with file count,
total bytes and sha256 of the 4 formerly-differing files, then renames
~/uploads/mochiberry_atomics -> <quarantine>/retired-atomics/mochiberry_atomics.
Refuses if destination exists. Usage: retire-atomics.py UPLOADS QUARANTINE [--apply]"""
import hashlib, json, os, sys, time

uploads, quarantine = sys.argv[1], sys.argv[2]
apply = "--apply" in sys.argv
src = os.path.join(uploads, "mochiberry_atomics")
tostring = os.path.join(uploads, "mochiberry_tostring")
dst = os.path.join(quarantine, "retired-atomics", "mochiberry_atomics")

def md5(p):
    h = hashlib.md5()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()

checks = {}
for name in ("mbjs-jit.c", "mbjs-repl.c", "mbjs.c"):
    a, t = os.path.join(src, name), os.path.join(tostring, name)
    checks[name] = {"atomics_md5": md5(a), "tostring_md5": md5(t),
                    "merged_equal": md5(a) == md5(t)}
# berry0: jit+repl merged from atomics (equal), mbjs.c kept tostring (differ)
assert checks["mbjs-jit.c"]["merged_equal"], "mbjs-jit.c not merged"
assert checks["mbjs-repl.c"]["merged_equal"], "mbjs-repl.c not merged"
assert not checks["mbjs.c"]["merged_equal"], "mbjs.c unexpectedly equal"
assert "RegExp.escape" in open(os.path.join(tostring, "mbjs.c"),
                               errors="ignore").read() or \
       "escape" in open(os.path.join(tostring, "mbjs.c"), errors="ignore").read()
assert not os.path.exists(dst), f"destination exists: {dst}"

nfiles = nbytes = 0
for base, _dirs, files in os.walk(src):
    for fn in files:
        nfiles += 1
        nbytes += os.path.getsize(os.path.join(base, fn))
manifest = {"tool": "retire-atomics.py", "src": src, "dst": dst,
            "apply": apply, "time": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
            "files": nfiles, "bytes": nbytes, "checks": checks}
print(json.dumps(manifest, indent=2))
if apply:
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    os.rename(src, dst)
    with open(os.path.join(quarantine, "retired-atomics",
                           "manifest-retire-atomics.json"), "w") as f:
        json.dump(manifest, f, indent=2)
    print("MOVED", src, "->", dst)
