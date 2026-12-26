import os,shutil
ROOT=os.path.expanduser('~/uploads'); Q=os.path.expanduser('~/uploads-quarantine-20261227/prepatch-backup')
def patch(rel,pairs):
 p=os.path.join(ROOT,rel); s=open(p).read(); orig=s
 for a,b in pairs: s=s.replace(a,b)
 if s!=orig:
  d=os.path.join(Q,rel); os.makedirs(os.path.dirname(d),exist_ok=True)
  if not os.path.exists(d): shutil.copy2(p,d)
  open(p,'w').write(s); print('patched',rel)
 else: print('nochange',rel)
patch('mochinode/node_modules/src/index.js',[
 ("const exts = ext ? [ext[0]] : ['.dll', '.so', '.dylib', '.lbrct'];",
  "const _plat=(typeof process!=='undefined'&&process&&process.platform)||globalThis.__MOCHI_PLATFORM__||'linux'; const exts = ext ? [ext[0]] : _plat==='win32'?['.dll']:(_plat==='darwin'||_plat==='ios')?['.dylib','.lbrct']:['.so','.lbrct'];")])
patch('mochios/node_modules/src/index.js',[
 ("export const platform = () => os.platform || 'win32';","export const platform = () => os.platform || globalThis.__MOCHI_PLATFORM__ || 'linux';"),
 ("export const arch = () => globalThis.process?.arch || 'x64';","export const arch = () => globalThis.__MOCHI_ARCH__ || globalThis.process?.arch || 'x64';"),
 ("export const tmpdir = () => (envString('TEMP') || envString('TMP') || envString('TMPDIR') || '.')",
  "export const tmpdir = () => (envString('TMPDIR') || envString('TEMP') || envString('TMP') || (platform()==='win32'?'.':'/tmp'))"),
 ("export const homedir = () => (envString('USERPROFILE') || envString('HOME') || '.')",
  "export const homedir = () => (envString('HOME') || envString('USERPROFILE') || '.')"),
 ("export const type = () => os.platform === 'win32' ? 'Windows_NT' : 'Unknown';",
  "export const type = () => ({win32:'Windows_NT',linux:'Linux',darwin:'Darwin',ios:'Darwin'})[platform()] || 'Unknown';"),
 ("export const machine = () => 'unknown';","export const machine = () => arch();")])
patch('mochipath/node_modules/src/index.js',[
 ("export const sep = '/';\nexport const delimiter = ';';",
  "const _isWin=(globalThis.__MOCHI_PLATFORM__||globalThis.process?.platform)==='win32';\nexport const sep = _isWin ? '\\\\' : '/';\nexport const delimiter = _isWin ? ';' : ':';"),
 ("return String(globalThis.__MOCHI_PLATFORM__ || 'win32');","return String(globalThis.__MOCHI_PLATFORM__ || 'linux');")])
patch('mochiprocess/node_modules/src/index.js',[
 ("export const platform = String(globalThis.__MOCHI_PLATFORM__ || 'win32');",
  "export const platform = String(globalThis.__MOCHI_PLATFORM__ || os.platform || 'linux');"),
 ("  const { dynalib } = await import('../dynalib/index.js');\n  const mod = dynalib('kernel32.dll', null, null, null);",
  "  if (platform !== 'win32') { if (typeof os.getpid==='function') realPid=os.getpid(); throw 0; }\n  const { dynalib } = await import('../dynalib/index.js');\n  const mod = dynalib('kernel32.dll', null, null, null);"),
 ("export const execPath = globalThis.__MOCHI_EXEC_PATH__ || 'mbjs.exe';",
  "export const execPath = globalThis.__MOCHI_EXEC_PATH__ || (platform==='win32'?'mbjs.exe':'mbjs');")])
