#!/usr/bin/env python3
import os, re, sys, json, subprocess, tempfile, collections
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.expanduser('~/workspace/test262-berry/repo')
MBJS = os.path.expanduser('~/workspace/mbjs')
HARNESS = {}
for n in os.listdir(os.path.join(ROOT,'harness')):
    if n.endswith('.js'):
        HARNESS[n] = open(os.path.join(ROOT,'harness',n), encoding='utf-8', errors='replace').read()

STUB = r'''
globalThis.$262 = {
  global: globalThis,
  createRealm: function(){ throw new Error('$262.createRealm not supported by host'); },
  detachArrayBuffer: function(buf){ try{ return buf.transfer ? buf.transfer() : buf; }catch(e){ return buf; } },
  evalScript: function(s){ return (0,eval)(s); },
  gc: function(){},
  IsHTMLDDA: undefined,
  agent: { start:function(){throw new Error('$262.agent not supported');}, broadcast:function(){}, getReport:function(){return null;}, sleep:function(){}, monotonicNow:function(){return Date.now();}, receiveBroadcast:function(){}, report:function(){}, leaving:function(){} },
  AbstractModuleSource: globalThis.AbstractModuleSource,
};
'''

def parse(src):
    m = re.search(r'/\*---(.*?)---\*/', src, re.S)
    meta = {'flags':[], 'includes':[], 'features':[], 'negative':None}
    if not m: return meta
    fm = m.group(1)
    for key in ('flags','includes','features'):
        mm = re.search(rf'^{key}:\s*\[(.*?)\]', fm, re.M|re.S)
        if mm:
            meta[key] = [x.strip().strip('\'"') for x in mm.group(1).replace('\n',' ').split(',') if x.strip()]
    nm = re.search(r'^negative:\s*\n\s+phase:\s*(\S+)\s*\n\s+type:\s*(\S+)', fm, re.M)
    if nm: meta['negative'] = {'phase':nm.group(1),'type':nm.group(2)}
    return meta

def run_one(path):
    rel = os.path.relpath(path, os.path.join(ROOT,'test'))
    area = rel.split(os.sep)[0]
    sub = os.sep.join(rel.split(os.sep)[:2])
    try:
        src = open(path, encoding='utf-8', errors='replace').read()
    except Exception as e:
        return rel, area, sub, 'skip', f'read: {e}', []
    meta = parse(src)
    flags = meta['flags']
    if 'CanBlockIsFalse' in flags:
        pass
    parts = []
    if 'onlyStrict' in flags:
        parts.append('"use strict";\n')
    if 'raw' not in flags:
        parts.append(STUB)
        for inc in ['sta.js','assert.js'] + meta['includes']:
            if inc in HARNESS: parts.append(HARNESS[inc])
        if 'async' in flags and 'doneprintHandle.js' not in meta['includes']:
            parts.append(HARNESS.get('doneprintHandle.js',''))
    parts.append(src)
    code = '\n;\n'.join(parts)
    suffix = '.mjs' if 'module' in flags else '.js'
    with tempfile.NamedTemporaryFile('w', suffix=suffix, delete=False, encoding='utf-8', dir=os.path.dirname(path), prefix='.berry-run-') as f:
        f.write(code); tmp = f.name
    try:
        cmd = [MBJS] + (['-m'] if 'module' in flags else ['-C']) + [tmp]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', timeout=10, cwd=os.path.dirname(path))
            out = (r.stdout or '') + (r.stderr or '')
            rc = r.returncode
        except subprocess.TimeoutExpired:
            return rel, area, sub, 'fail', 'timeout', meta['features']
    finally:
        os.unlink(tmp)
    neg = meta['negative']
    if neg:
        if rc == 0:
            return rel, area, sub, 'fail', f"negative {neg['type']} not thrown", meta['features']
        if neg['type'] in out or neg['phase'] in ('parse','early'):
            return rel, area, sub, 'pass', '', meta['features']
        return rel, area, sub, 'fail', f"wrong error, want {neg['type']}: {out.strip()[:160]}", meta['features']
    if 'async' in flags:
        if 'Test262:AsyncTestComplete' in out:
            return rel, area, sub, 'pass', '', meta['features']
        return rel, area, sub, 'fail', f"async incomplete rc={rc}: {out.strip()[:160]}", meta['features']
    if rc == 0:
        return rel, area, sub, 'pass', '', meta['features']
    return rel, area, sub, 'fail', out.strip().splitlines()[-1][:200] if out.strip() else f'rc={rc}', meta['features']

def main():
    only = sys.argv[1] if len(sys.argv)>1 else ''
    files = []
    for dp, dns, fns in os.walk(os.path.join(ROOT,'test')):
        for fn in fns:
            if fn.endswith('.js') and '_FIXTURE' not in fn:
                p = os.path.join(dp,fn)
                if only and only not in p: continue
                files.append(p)
    files.sort()
    print(f'total {len(files)}', flush=True)
    results = []
    with ThreadPoolExecutor(max_workers=8) as ex:
        for i, r in enumerate(ex.map(run_one, files, chunksize=64)):
            results.append(r)
            if (i+1) % 5000 == 0: print(i+1, flush=True)
    out = os.path.expanduser('~/workspace/test262-berry/results.json')
    json.dump([{'path':r[0],'area':r[1],'sub':r[2],'status':r[3],'msg':r[4],'features':r[5]} for r in results], open(out,'w'))
    for key_idx, name in ((1,'AREA'),(2,'SUB')):
        agg = collections.defaultdict(collections.Counter)
        for r in results: agg[r[key_idx]][r[3]] += 1
        print(f'== {name}')
        for k in sorted(agg):
            c = agg[k]; tot = sum(c.values())
            print(f"{k:45s} pass {c['pass']:6d} fail {c['fail']:6d} skip {c['skip']:4d} total {tot:6d} {100*c['pass']/tot:.1f}%")
    c = collections.Counter(r[3] for r in results)
    print('TOTAL', dict(c), f"{100*c['pass']/len(results):.2f}%")
    feat = collections.defaultdict(collections.Counter)
    for r in results:
        for f in r[5]: feat[f][r[3]] += 1
    print('== FEATURES (total>=20)')
    for k in sorted(feat, key=lambda k:-sum(feat[k].values())):
        cc = feat[k]; tot=sum(cc.values())
        if tot>=20: print(f"{k:45s} pass {cc['pass']:6d} fail {cc['fail']:6d} total {tot:6d} {100*cc['pass']/tot:.1f}%")

if __name__ == '__main__':
    main()
