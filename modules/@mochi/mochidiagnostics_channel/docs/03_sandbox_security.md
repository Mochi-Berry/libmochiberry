# mochidiagnostics_channel — sandbox & security notes

Pure JavaScript module: it inherits the engine sandbox completely.

* it can only reach what the engine exposes to JavaScript
* it opens no sockets and no files by itself — any such capability comes
  from another module that is explicitly linked
* it has no native code path, so no buffer handling or memory-safety surface
  of its own

The module still declares its dependencies in `node_modules/manifest.json`
(`requires_native`), which is how the loader knows what else must be present.
