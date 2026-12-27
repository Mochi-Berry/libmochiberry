# Inventaris uploads -> tree libmochiberry (2026-12-27)

51 folder uploads belum masuk tree sebagai folder utuh; yang masuk baru
extract terpilih. Klasifikasi + kelayakan masuk tree:

## Modul @mochi (shim JS) -> layak modules/@mochi/<nama>
mochibuffer mochievents mochifetch mochiglobals mochihttp mochihttps
mochinet mochios mochipath mochistream mochitimers mochiurl mochiutil
mochiworker_threads mochiasync_hooks mochidiagnostics_channel mochimodule
mochiperf_hooks mochiprocess express
Syarat: package.json name @mochi/<nama>, alias @mochi:/@mochi//node: tetap.

## Modul native -> layak mochi_modules/<nama> (sumber C + manifest)
mochicrypto mochifs mochiossil mochitls mochinode mochinode_dynalib
mochinode_net mochinode_sqlite mochisandbox mochiwasmy mochiws mochiyuva
mochizlib mochijsnative mochijsnative_stub mochimetal mochineon-arm
libwasmyberry wasmyberry dynalib
Syarat: build POSIX+Win32, .so/.dll hasil build tidak masuk tree.

## Alat -> layak tools/<nama>, di-dispatch @mochi/cli
cmochicode cmochicode-aot takegawa kori (mochiide tetap repo sendiri,
di-dispatch saja). Pin di tools/mochi-cli/tools.json.

## Tetap repo sendiri / bukan tree
sevm mochilara mochisand_shell (app/framework), mochiberry_tostring
(engine basis), docs include (bukan modul), kori (repo Archana).
