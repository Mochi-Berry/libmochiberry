/*
 * mbjs-mochijitty-llvm-stub.c — POSIX fallback for mochijitty's LLVM tier.
 *
 * mochijitty/src/mj_llvm.c is Windows-only in this build (LoadLibraryA +
 * GetProcAddress against LLVM-C.dll, #error elsewhere). On Linux/macOS the
 * provider still builds (mbcd/mj_load/mj_engine are POSIX-clean apart from
 * a missing <sys/mman.h> include, worked around in CMakeLists.txt), with
 * the LLVM tier reporting unavailable so mj_engine falls back cleanly.
 * Porting the ORC LLJIT loader to dlopen/dlsym is future work; until then
 * this stub keeps one codebase linking on every platform.
 */
#include <stddef.h>
#include <stdio.h>

int mj_llvm_available(void) { return 0; }

void *mj_llvm_compile_affine(unsigned long long start, unsigned long long k,
                             int strict, int idx_field, int acc_field,
                             int bound_field, int nfields,
                             char *err, size_t errsz)
{
    (void)start; (void)k; (void)strict; (void)idx_field; (void)acc_field;
    (void)bound_field; (void)nfields;
    if (err && errsz)
        snprintf(err, errsz, "mj_llvm: Windows-only in this build");
    return NULL;
}

void mj_llvm_shutdown(void) { }
