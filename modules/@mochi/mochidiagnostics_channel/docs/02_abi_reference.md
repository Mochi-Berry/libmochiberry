# mochidiagnostics_channel — surface reference

This module has **no native ABI**: there is no `mbjs_init_module` entry point
and no exported C function list. The public surface is the JavaScript export
map of `node_modules/src/index.js`.

The module's own `README.md` (in `node_modules/`) documents every exported
function with its signature and behaviour.

Rules that still apply:

* the package must be imported by name so the loader can pick the right layer
* the package must not import a `.dll`/`.so`/`.dylib` directly — native
  modules are loaded through their `mochi_modules/` layer
* exports are ESM (`import * as mod from 'mochidiagnostics_channel'`)
