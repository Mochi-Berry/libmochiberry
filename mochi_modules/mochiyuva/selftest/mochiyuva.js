import * as yuva from '../node_modules/src/index.js';
import * as builtin from '../mochi_modules/script/index.js';

const ready = yuva.isNativeReady();
print(`MOCHIYUVA_NATIVE=${ready ? 'yes' : 'no'}`);

if (!ready) {
  print(`MOCHIYUVA_REASON=${yuva.nativeErrorText()}`);
}

const statusText = yuva.status();
print(`MOCHIYUVA_STATUS=${statusText}`);

if (ready) {
  print(`MOCHIYUVA_VERSION=${yuva.libuvVersion()}`);
  print(`MOCHIYUVA_SYMBOL_COUNT=${yuva.symbolCount()}`);
  print(`MOCHIYUVA_SYMBOL_FIRST=${yuva.symbolName(0)}`);
  print(`MOCHIYUVA_SYMBOL_META=${yuva.symbolMeta(0)}`);
  print(`MOCHIYUVA_INVOKE_VERSION=${yuva.invoke('version')}`);
  print(`MOCHIYUVA_INVOKE_VERSION_STRING=${yuva.invoke('uv_version_string')}`);
  print(`MOCHIYUVA_CONST_RUN=${yuva.constants.UV_RUN_NOWAIT}`);
  print(`MOCHIYUVA_GROUP_TIMER=${typeof yuva.uv.timer.start}`);
  print(`MOCHIYUVA_GROUP_LOOP=${typeof yuva.uv.loop.default}`);
  print(`MOCHIYUVA_GROUP_FS=${typeof yuva.uv.fs.open}`);
  print(`MOCHIYUVA_FLAT=${typeof yuva.flat.uv_version}`);
  print(`MOCHIYUVA_BUILTIN_COUNT=${builtin.symbolCount()}`);
  const loop = yuva.uv.loop.default();
  print(`MOCHIYUVA_LOOP=${loop > 0 ? 'yes' : 'no'}`);
  print(`MOCHIYUVA_RUN=${yuva.run(loop, yuva.constants.UV_RUN_NOWAIT)}`);
  print(`MOCHIYUVA_LOOP_CLOSE=${yuva.loopClose(loop)}`);
}

print('ALL_OK');
