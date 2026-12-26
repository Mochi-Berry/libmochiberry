#!/usr/bin/env python3
"""Canonical shim layout (berry3): <folder>/src/index.js is the entry,
re-exporting the legacy <folder>/node_modules/src/index.js (compat bridge,
nothing moved/deleted). Root package.json "main" -> "./src/index.js".
Idempotent; skips *2/mochiide2, folders without legacy entry, and folders
whose src/ already exists with different content. Backs up package.json
and writes a JSON manifest of every change.
Usage: canonical-shim.py UPLOADS_ROOT MANIFEST_JSON [--apply]"""
import json, os, shutil, sys, time

root, manifest_path = sys.argv[1], sys.argv[2]
apply = "--apply" in sys.argv
BRIDGE = ("// Canonical entry (berry3). Legacy layout kept as compat bridge:\n"
          "export * from '../node_modules/src/index.js';\n"
          "import def from '../node_modules/src/index.js';\n"
          "export default def;\n")
changes = []
for name in sorted(os.listdir(root)):
    folder = os.path.join(root, name)
    if not os.path.isdir(folder) or name.endswith("2"):
        continue
    legacy = os.path.join(folder, "node_modules/src/index.js")
    if not os.path.isfile(legacy):
        continue
    canon = os.path.join(folder, "src/index.js")
    entry = {"folder": name}
    if os.path.isfile(canon):
        entry["src"] = "exists-same" if open(canon).read() == BRIDGE else "exists-different-skip"
        if entry["src"] != "exists-same":
            changes.append(entry); continue
    else:
        entry["src"] = "create"
        if apply:
            os.makedirs(os.path.dirname(canon), exist_ok=True)
            with open(canon, "w") as f:
                f.write(BRIDGE)
    pkg_path = os.path.join(folder, "package.json")
    try:
        pkg = json.load(open(pkg_path))
    except Exception as e:
        entry["package"] = f"unreadable:{type(e).__name__}"
        changes.append(entry); continue
    if pkg.get("main") != "./src/index.js":
        entry["package"] = f"main {pkg.get('main')!r} -> './src/index.js'"
        if apply:
            shutil.copy2(pkg_path, pkg_path + ".berry3-backup")
            pkg["main"] = "./src/index.js"
            with open(pkg_path, "w") as f:
                json.dump(pkg, f, indent=2); f.write("\n")
    else:
        entry["package"] = "already-canonical"
    changes.append(entry)

manifest = {"tool": "canonical-shim.py", "root": root, "apply": apply,
            "time": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "changes": changes}
with open(manifest_path, "w") as f:
    json.dump(manifest, f, indent=2)
created = sum(1 for c in changes if c["src"] == "create")
print(f"folders={len(changes)} src_create={created} apply={apply} manifest={manifest_path}")
for c in changes:
    print(c["folder"], c["src"], c.get("package", ""))
