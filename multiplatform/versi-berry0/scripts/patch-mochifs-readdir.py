import os,shutil,re
p=os.path.expanduser('~/uploads/mochifs/mochi_modules/src/mochifs.c'); s=open(p).read()
q=os.path.expanduser('~/uploads-quarantine-20261227/prepatch-backup/mochifs/mochi_modules/src/mochifs.c')
os.makedirs(os.path.dirname(q),exist_ok=True)
if not os.path.exists(q): shutil.copy2(p,q)
s=s.replace("    WIN32_FIND_DATAA fd;\n    HANDLE h;","#ifdef _WIN32\n    WIN32_FIND_DATAA fd;\n    HANDLE h;\n#endif")
old="""    pat = (char *)malloc(n + 3);"""
assert old in s
# wrap windows scan, add posix
start=s.index("    pat = (char *)malloc(n + 3);")
end=s.index("    append(&buf, &cap, &len, \"]\", 1);",start)
win=s[start:end]
posix="""#ifndef _WIN32
    {
        DIR *d = opendir(path);
        struct dirent *de;
        free(path);
        if (!d) return js_str(ctx, "[]", 2);
        append(&buf, &cap, &len, "[", 1);
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            append(&buf, &cap, &len, len == 1 ? "" : ",", len == 1 ? 0 : 1);
            append_json_string(&buf, &cap, &len, de->d_name);
        }
        closedir(d);
    }
#else
"""
s=s[:start]+posix+win+"#endif\n"+s[end:]
open(p,'w').write(s); print('ok')
