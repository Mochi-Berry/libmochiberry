#!/usr/bin/env python3
"""berry3: teach mochinode loadNative/resolveNativePath the uploads layout
<ancestor>/<name>/mochi_modules/lib/<name>_<arch>.<ext> (and node_modules
variant), which the berry0-2 search roots never matched.
Usage: patch-loader-native-layout.py INDEX_JS (in place, idempotent)"""
import pathlib, sys
p = pathlib.Path(sys.argv[1])
s = p.read_text()
if "berry3 native layout" in s:
    print("already patched"); raise SystemExit(0)
helper = '''
/* berry3 native layout: uploads/<name>/mochi_modules/lib/<name>_<arch>.<ext> */
function berry3NativeCandidates(base, exts, from) {
    if (!/^[A-Za-z0-9_-]+$/.test(base)) return []; /* no traversal */
    const out = [];
    let dir = from;
    for (;;) {
        for (const e of exts) {
            out.push(join(dir, base, 'mochi_modules', 'lib', base + '_' + nativeArch() + e));
            out.push(join(dir, base, 'mochi_modules', 'lib', base + e));
            out.push(join(dir, base, 'node_modules', 'lib', base + '_' + nativeArch() + e));
        }
        const parent = dirname(dir);
        if (parent === dir || parent === '/' || parent === '') break;
        dir = parent;
    }
    return out;
}
'''
anchor = "export async function loadNative(name, fromDir) {"
assert anchor in s
s = s.replace(anchor, helper + "\n" + anchor, 1)
old = """    throw new Error("mochinode: native module '" + raw + "' not found");"""
new = """    for (const cand of berry3NativeCandidates(base, exts, from))
        if (fileExists(cand)) return await import(cand);

    throw new Error("mochinode: native module '" + raw + "' not found");"""
assert old in s
s = s.replace(old, new, 1)
old2 = """            const plugin = join(root, base + e);
            if (fileExists(plugin)) return plugin;
        }
    }
    return null;"""
new2 = """            const plugin = join(root, base + e);
            if (fileExists(plugin)) return plugin;
        }
    }
    for (const cand of berry3NativeCandidates(base, exts, from))
        if (fileExists(cand)) return cand;
    return null;"""
assert old2 in s
s = s.replace(old2, new2, 1)
p.write_text(s)
print("patched", p)
