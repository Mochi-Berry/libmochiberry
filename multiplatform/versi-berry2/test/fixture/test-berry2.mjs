import * as ev1 from '@mochi:events';
import * as ev2 from '@mochi/events';
import * as ev3 from 'node:events';
import * as ev4 from '@mochi:mochievents';
import * as ev5 from 'mbjs:mochievents';
import * as fs1 from '@mochi:fs';
import * as fs2 from '@mochi/fs';
import * as fs3 from 'node:fs';
import { rel } from './rel.js';
import { loadNative, exec, run, bytesToString } from './node_modules/src/index.js';

let pass=0, fail=0;
function ok(name, cond){ if(cond){pass++;console.log('PASS',name);}else{fail++;console.log('FAIL',name);} }

ok('singleton @mochi:events===@mochi/events', ev1===ev2);
ok('singleton @mochi:events===node:events', ev1===ev3);
ok('singleton @mochi:mochievents alias lama', ev1===ev4);
ok('singleton mbjs:mochievents', ev1===ev5);
ok('singleton fs 3 bentuk', fs1===fs2 && fs1===fs3);
fs1.marker.count++;
ok('singleton fs state bersama', fs3.marker.count===1);
ok('relative import', rel===42);
ok('process.exec', exec(['/bin/sh','-c','printf hi-berry2'])==='hi-berry2');
ok('process.run status', run(['/bin/sh','-c','exit 3']).status===3);
ok('bytesToString', bytesToString(new Uint8Array([104,105]))==='hi');

const net = await loadNative('mochinode_net', import.meta.url.replace('file://','').replace(/\/[^/]*$/,''));
ok('native loadNative .so', typeof net.httpServer==='function' || typeof (net.default&&net.default.httpServer)==='function');
const api = net.httpServer ? net : net.default;
const srv = api.httpServer(0);
ok('native httpServer ephemeral', typeof srv==='number' && srv>=0);
if (typeof api.httpServerPort==='function') ok('native httpServerPort>0', api.httpServerPort(srv)>0);
api.httpClose(srv);

let threw=false; try{ await import('@mochi:tidakada'); }catch(e){ threw=true; }
ok('@mochi:unknown throws', threw);
threw=false; try{ await import('@mochi:events/../secret'); }catch(e){ threw=true; }
ok('@mochi traversal throws', threw);

console.log(`RESULT ${pass} PASS ${fail} FAIL`);
if (fail) throw new Error('berry2 test failures: '+fail);
