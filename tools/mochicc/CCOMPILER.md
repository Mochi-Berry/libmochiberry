# Pohon ccompiler MochiCC — selaras versi-berry21

Dua pohon C native, bukan duplikat identik (0 file identik):

- `lib/default/ccompiler` (16 file): monolit parse.c/ir.c/emit_expr.c/
  emit_stmt.c/emit_helpers.c + aot.c/opt.c/arr.c. Mode default.
- `lib/aot/ccompiler` (38 file): refactor split-file dari monolit yang
  sama (parse_* / ir_* / emit_expr_* / emit_stmt_* / emit_buf/lines/
  coerce/print/cstr), tanpa aot.c/opt.c/arr.c. Mode AOT (mbjsc).

Peta monolit -> split:
parse.c -> parse_token/expr/decl/stmt; ir.c -> ir_env/type/shape/
params/escape; emit_expr.c -> emit_expr_core/bin/assign/data/closure/
array/call/dispatch; emit_stmt.c -> emit_stmt_prepass/decl/flow/
dispatch; emit_helpers.c -> emit_buf/lines/coerce/print/cstr.
Bersama tapi beda isi: cmochi.h, emit.c, emit_class.c, emit_ffi.c,
emit_internal.h, lex.c, main.c.

Keputusan: beda nyata jadi mode, bukan dipaksa satu pohon. JS codegen
sudah satu fisik (src/codegen, --aot flag); ccompiler native tetap dua
pohon dengan build masing-masing `make -C lib/default` / `lib/aot`.

Perbaikan versi-berry21 supaya dua-duanya build di Linux:
- default: sisa debug TLHOOK + baris terpotong di emit_stmt.c dibetulkan
  (ak = cmc_arr_prove, sama seperti jalur lokal), Makefile link -lm.
- aot: native_path MSYS (/tmp -> C:/tmp) hanya Windows, POSIX apa adanya.
Terbukti: dua-duanya build gcc Linux dan compile halo.js -> C.
