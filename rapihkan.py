import os, subprocess, urllib.parse, textwrap
proxy=urllib.parse.urlparse(os.environ['https_proxy']); ph=f"{proxy.hostname}:{proxy.port}"
remote=r'''
import os, hashlib, json, shutil, datetime
UP=os.path.expanduser('~/uploads')
Q=os.path.expanduser('~/quarantine-uploads-ujung2-20261227')
pairs=[('mochimetal','mochimetal2'),('mochijsnative','mochijsnative2'),('mochilara','MochiLara2')]
def files(root):
    out={}
    for dp,dn,fn in os.walk(root):
        dn[:]=[d for d in dn if d!='.git']
        for f in fn:
            p=os.path.join(dp,f); rel=os.path.relpath(p,root)
            if not os.path.islink(p): out[rel]=p
    return out
def sha(b): return hashlib.sha256(b).hexdigest()
def norm(b): return b.replace(b'\r\n',b'\n')
# verify first, abort on any real diff
plan={}
for old,new in pairs:
    of,nf=files(os.path.join(UP,old)),files(os.path.join(UP,new))
    common=set(of)&set(nf); real=[]
    for rel in common:
        if norm(open(of[rel],'rb').read())!=norm(open(nf[rel],'rb').read()): real.append(rel)
    only_old=sorted(set(of)-set(nf)); only_new=sorted(set(nf)-set(of))
    plan[old]={'new':new,'common':len(common),'real_diff':real,'only_old':only_old,'only_new_count':len(only_new)}
    print(old,'->',new,'common',len(common),'real_diff',real,'only_old',only_old,'only_new',len(only_new))
    if real: raise SystemExit('ABORT real diff '+old)
if os.path.exists(Q): raise SystemExit('ABORT quarantine exists')
os.makedirs(Q)
manifest={'created_utc':datetime.datetime.now(datetime.timezone.utc).isoformat(),'retention_until':'2027-01-26','reason':'ujung-2 LF kanonis, folder lama CRLF isi sama (nol beda nyata)','pairs':plan,'copied':[],'quarantined':[]}
# copy only-old unique, CRLF->LF normalized, no overwrite
for old,new in pairs:
    for rel in plan[old]['only_old']:
        src=os.path.join(UP,old,rel); dst=os.path.join(UP,new,rel)
        assert not os.path.exists(dst), dst
        data=open(src,'rb').read(); ndata=norm(data)
        os.makedirs(os.path.dirname(dst),exist_ok=True)
        with open(dst,'xb') as f: f.write(ndata)
        shutil.copystat(src,dst)
        assert sha(norm(open(dst,'rb').read()))==sha(norm(data))
        manifest['copied'].append({'from':f'uploads/{old}/{rel}','to':f'uploads/{new}/{rel}','bytes_src':len(data),'bytes_dst':len(ndata),'sha256_normalized':sha(ndata)})
        print('COPIED',old,rel,len(data),'->',len(ndata))
# .gitattributes eol=lf in canonical if missing
for old,new in pairs:
    ga=os.path.join(UP,new,'.gitattributes')
    if not os.path.exists(ga):
        open(ga,'x').write('* text=auto eol=lf\n'); print('GITATTR added',new)
        manifest.setdefault('gitattributes_added',[]).append(new)
# manifest hashes of old folders (all files incl .git) before move
for old,new in pairs:
    root=os.path.join(UP,old); entries=[]
    for dp,dn,fn in os.walk(root):
        for f in fn:
            p=os.path.join(dp,f); rel=os.path.relpath(p,root)
            if os.path.islink(p): entries.append({'path':rel,'symlink':os.readlink(p)})
            else:
                b=open(p,'rb').read(); entries.append({'path':rel,'bytes':len(b),'sha256':sha(b)})
    manifest['quarantined'].append({'from':f'uploads/{old}','to':f'quarantine-uploads-ujung2-20261227/{old}','file_count':len(entries),'total_bytes':sum(e.get('bytes',0) for e in entries),'files':entries})
with open(os.path.join(Q,'MANIFEST.json'),'x') as f: json.dump(manifest,f,indent=1)
with open(os.path.join(Q,'ROLLBACK.txt'),'x') as f:
    f.write('Retensi sampai 2027-01-26. Rollback: mv folder berikut kembali ke ~/uploads/ (pastikan target kosong), hapus file copied di MANIFEST.json bila perlu.\n')
    for old,new in pairs: f.write(f'mv ~/quarantine-uploads-ujung2-20261227/{old} ~/uploads/{old}\n')
# move old folders
for old,new in pairs:
    shutil.move(os.path.join(UP,old),os.path.join(Q,old)); print('QUARANTINED',old)
# verify
for old,new in pairs:
    assert not os.path.exists(os.path.join(UP,old))
    assert os.path.isdir(os.path.join(Q,old))
    print('VERIFY',new,'files_excl_git',len(files(os.path.join(UP,new))),'quarantine',old,'ok')
print('MANIFEST',os.path.join(Q,'MANIFEST.json'))
print('COPIED_TOTAL',len(manifest['copied']))
'''
cmd=['ssh','-o','BatchMode=yes','-o','ConnectTimeout=15','-o',f'ProxyCommand=nc -X connect -x {ph} %h %p','-i',os.path.expanduser('~/.ssh/archana_mochiberry_vps'),'-p','20730','ubuntu@vps-eu1.sumopod.my.id','python3 -u -']
r=subprocess.run(cmd,input=remote,capture_output=True,text=True)
print(r.stdout); print(r.stderr); raise SystemExit(r.returncode)
