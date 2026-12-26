import os,hashlib,json,shutil,sys
ROOT=os.path.expanduser('~/uploads'); Q=os.path.expanduser('~/uploads-quarantine-20261227')
FOLDERS="cmochicode cmochicode-aot docs dynalib events express fs include libwasmyberry mochiasync_hooks mochiberry_atomics mochiberry_tostring mochibuffer mochicrypto mochidiagnostics_channel mochievents mochifetch mochifs mochiglobals mochihttp mochihttps mochijsnative mochijsnative_stub mochilara mochimetal mochimodule mochineon-arm mochinet mochinode mochinode_dynalib mochinode_net mochinode_sqlite mochios mochiossil mochipath mochiperf_hooks mochiprocess mochisand_shell mochisandbox mochistream mochitimers mochitls mochiurl mochiutil mochiwasmy mochiworker_threads mochiws mochiyuva mochizlib sevm shm takegawa wasmyberry".split()
def h(p):
 x=hashlib.sha256()
 with open(p,'rb') as f:
  for c in iter(lambda:f.read(1<<20),b''): x.update(c)
 return x.hexdigest()
apply=len(sys.argv)>1 and sys.argv[1]=='apply'
stats=dict(identical=0,different=0,orphan=0,git_skipped=0,bytes=0); rows=[]
for fo in FOLDERS:
 base=os.path.join(ROOT,fo)
 if not os.path.isdir(base): continue
 for dp,dn,fn in os.walk(base):
  for name in fn:
   if ' (1)' not in name: continue
   p=os.path.join(dp,name); rel=os.path.relpath(p,ROOT)
   if '/.git/' in '/'+rel: stats['git_skipped']+=1; continue
   orig=os.path.join(dp,name.replace(' (1)','',1))
   if not os.path.isfile(orig): stats['orphan']+=1; rows.append([rel,'orphan']); continue
   if h(p)!=h(orig): stats['different']+=1; rows.append([rel,'different']); continue
   stats['identical']+=1; stats['bytes']+=os.path.getsize(p)
   if apply:
    dest=os.path.join(Q,rel); os.makedirs(os.path.dirname(dest),exist_ok=True)
    shutil.move(p,dest); rows.append([rel,'quarantined'])
print(json.dumps(stats))
for r in rows[:20]: print(r)
if apply:
 os.makedirs(Q,exist_ok=True)
 with open(os.path.join(Q,'manifest-dedup.json'),'w') as f: json.dump({'stats':stats,'rows':rows},f,indent=1)
