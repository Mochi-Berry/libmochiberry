/*
 * tcc_compat.h - Win32 declarations missing from TinyCC 0.9.28's headers.
 *
 * Only included when the build compiler is TinyCC (__TINYC__); gcc/clang
 * get everything from the real Windows SDK / MinGW headers.
 */
#ifndef MOCHIBERRY_TCC_COMPAT_H
#define MOCHIBERRY_TCC_COMPAT_H

#if defined(_WIN32)

#include <windows.h>

/* Vista+ one-time init and condition variables (kernel32 declarations). */
#ifndef INIT_ONCE_STATIC_INIT
typedef union { PVOID Ptr; } INIT_ONCE;
typedef INIT_ONCE *PINIT_ONCE;
#define INIT_ONCE_STATIC_INIT { 0 }
typedef WINBOOL (WINAPI *PINIT_ONCE_FN)(PINIT_ONCE, PVOID, PVOID *);
WINBOOL WINAPI InitOnceExecuteOnce(PINIT_ONCE, PINIT_ONCE_FN, PVOID, PVOID *);
#endif

#ifndef MOCHIBERRY_TCC_CONDITION_VARIABLE
typedef struct { PVOID Ptr; } CONDITION_VARIABLE;
typedef CONDITION_VARIABLE *PCONDITION_VARIABLE;
#define MOCHIBERRY_TCC_CONDITION_VARIABLE
#endif
void WINAPI InitializeConditionVariable(PCONDITION_VARIABLE);
WINBOOL WINAPI SleepConditionVariableCS(PCONDITION_VARIABLE, PCRITICAL_SECTION, DWORD);
void WINAPI WakeConditionVariable(PCONDITION_VARIABLE);
void WINAPI WakeAllConditionVariable(PCONDITION_VARIABLE);

#ifndef ERROR_TIMEOUT
#define ERROR_TIMEOUT 1460L
#endif

#endif /* _WIN32 */
#endif /* MOCHIBERRY_TCC_COMPAT_H */
