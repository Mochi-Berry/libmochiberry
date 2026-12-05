"""Diagnose which part of the Atomics.waitAsync polyfill stalls test262.

Usage: python scripts/diag_waitasync.py
"""
import io, os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PRELUDE = os.path.join(ROOT, "test262_prelude.js")
BUILD = os.path.join(ROOT, "build")
RUNNER = os.path.join(ROOT, "build", "run-test262.exe")
CONF = os.path.join(ROOT, "test262_full.conf")

src = io.open(PRELUDE, encoding="utf-8", errors="surrogateescape").read()

A = "if (_waiters.length) _pollTimer = setTimeout(_pollWaiters, 1);"
B = "if (_pollTimer === undefined) _pollTimer = setTimeout(_pollWaiters, 1);"
D = 'Object.defineProperty(Atomics, "waitAsync", {'

for probe in (A, B, D):
    if probe not in src:
        print("MISSING PROBE:", probe)
        sys.exit(1)

variants = {
    "pa_notimer": src.replace(A, "if (false) {}").replace(B, "/* no timer */"),
    "pb_50ms": src.replace(A, A.replace("1);", "50);")).replace(B, B.replace("1);", "50);")),
    "pc_nodef": src.replace(D, "if (false) " + D),
    "pd_nowaitasync": src.replace(A, "if (false) {}").replace(B, "/* no timer */").replace(D, "if (false) " + D),
}

for name, code in variants.items():
    path = os.path.join(BUILD, name + ".js")
    io.open(path, "w", encoding="utf-8", newline="\n").write(code)
    print("varian", name, len(code), "bytes")

for name in variants:
    out = os.path.join(BUILD, "diag_" + name + ".out")
    cmd = [RUNNER, "-c", CONF, "-P", os.path.join(BUILD, name + ".js"), "-t", "1", "4900", "5000"]
    try:
        p = subprocess.run(cmd, cwd=ROOT, stdout=open(out, "wb"), stderr=subprocess.STDOUT, timeout=45)
        rc = p.returncode
    except subprocess.TimeoutExpired:
        rc = "TIMEOUT"
    text = io.open(out, encoding="utf-8", errors="replace").read().replace("\r", "\n")
    lines = [l for l in text.split("\n") if "###R" in l]
    last = lines[-1].replace("test262/test/", "")[:70] if lines else "(tidak ada)"
    print("%-18s rc=%-8s test=%-4d last=%s" % (name, rc, len(lines), last))
