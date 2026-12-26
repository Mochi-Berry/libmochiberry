import os,re,shutil
ROOT=os.path.expanduser('~/uploads'); Q=os.path.expanduser('~/uploads-quarantine-20261227/prepatch-backup')
def backup(p):
 rel=os.path.relpath(p,ROOT); d=os.path.join(Q,rel); os.makedirs(os.path.dirname(d),exist_ok=True)
 if not os.path.exists(d): shutil.copy2(p,d)
# runtime.h
n=0
for dp,dn,fn in os.walk(ROOT):
 if os.path.basename(dp).endswith('2'): continue
 for name in fn:
  if name!='mbjs_runtime.h': continue
  p=os.path.join(dp,name); s=open(p).read()
  if 'GetModuleHandleA' not in s or 'dlopen(NULL' in s: continue
  backup(p)
  s=s.replace("#ifdef _WIN32\n#include <windows.h>\n#endif","#ifdef _WIN32\n#include <windows.h>\n#else\n#include <dlfcn.h>\n#endif")
  s=s.replace("    HMODULE host = GetModuleHandleA(NULL);",
"#ifdef _WIN32\n    void *host = (void *)GetModuleHandleA(NULL);\n#else\n    void *host = dlopen(NULL, RTLD_NOW | RTLD_GLOBAL); /* Linux host: -rdynamic, Apple: -Wl,-export_dynamic */\n#endif")
  s=s.replace("        *tab[i].slot = (void *)GetProcAddress(host, tab[i].name);",
"#ifdef _WIN32\n        *tab[i].slot = (void *)GetProcAddress((HMODULE)host, tab[i].name);\n#else\n        *tab[i].slot = dlsym(host, tab[i].name);\n#endif")
  open(p,'w').write(s); n+=1; print('runtime',os.path.relpath(p,ROOT))
print('runtime patched',n)
# dll hardcode in loadNative('x.dll')
pat=re.compile(r"(loadNative\(\s*['\"])([A-Za-z0-9_./-]+)\.dll(['\"])")
m=files=0
for dp,dn,fn in os.walk(ROOT):
 dn[:]=[d for d in dn if d not in ('.git',)]
 for name in fn:
  if not name.endswith('.js'): continue
  p=os.path.join(dp,name); rel=os.path.relpath(p,ROOT)
  if rel.split('/')[0].endswith('2'): continue
  try: s=open(p,encoding='utf-8',errors='strict').read()
  except: continue
  s2,c=pat.subn(r"\1\2\3",s)
  if c: backup(p); open(p,'w').write(s2); m+=c; files+=1
print('dll stripped',m,'in',files,'files')
