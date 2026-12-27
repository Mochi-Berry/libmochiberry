/* berry3: mochinode_dynalib JIT trampoline emits x86-64 machine code only
 * (GP-register shuffle, SysV/MS64). Fail at compile time with a clear
 * message on other arches instead of producing a broken .so/.dylib.
 * Include at the top of mochinode_dynalib.c. */
#pragma once
#if !defined(__x86_64__) && !defined(_M_X64)
#  error "mochinode_dynalib: x86-64 only (JIT trampoline); arm64/aarch64 not implemented yet"
#endif
#if defined(__APPLE__) && defined(__aarch64__)
#  error "mochinode_dynalib: Apple Silicon arm64 not implemented yet (x86-64 trampoline)"
#endif
