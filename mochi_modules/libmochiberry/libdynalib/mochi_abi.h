/*
 * mochi_abi.h — Mochi Self-Describing ABI v1 (MBABI1)
 *
 * The contract every mochidinacy (dinac) native module carries inside its
 * own .dll / .so / .dylib:
 *
 *   1. a manifest symbol  `__mochi_abi_manifest`  returning a
 *      MochiModuleManifest that lists each exported function's name, native
 *      address, return type tag, argument count and argument type tags;
 *   2. (optional, emitted by dinac) `__mochi_abi_manifest_ex` returning the
 *      same v1 manifest as a prefix plus per-symbol typed call thunks, so a
 *      loader can call any symbol with zero JIT and zero libffi;
 *   3. all exported functions keep plain C ABI signatures, so C / C++ /
 *      Rust / dlopen / ctypes consumers use them without knowing MBABI.
 *
 * The struct layout below is frozen: it is part of the binary contract.
 * Every field is fixed width and pointers are the only machine-word sized
 * members, so 32-bit and 64-bit builds of the same architecture family agree.
 *
 * License: MIT (MochiBerry).
 */
#ifndef MOCHI_ABI_H
#define MOCHI_ABI_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* export decoration                                                    */
/* ------------------------------------------------------------------ */

/*
 * TinyCC (mcc on Windows, or mcc cross targets) accepts __declspec(dllexport)
 * for PE output only; ELF/Mach-O output exports non-static functions by
 * default, so no attribute is needed there.
 */
#ifndef MOCHI_ABI_API
# if defined(_WIN32) || defined(__CYGWIN__)
#  define MOCHI_ABI_API __declspec(dllexport)
# elif (defined(__GNUC__) || defined(__clang__)) && !defined(__TINYC__)
#  define MOCHI_ABI_API __attribute__((visibility("default")))
# else
#  define MOCHI_ABI_API
# endif
#endif

/* ------------------------------------------------------------------ */
/* constants                                                            */
/* ------------------------------------------------------------------ */

#define MOCHI_ABI_MAGIC   0x4D424131u /* "MBA1" in ASCII (little endian) */
#define MOCHI_ABI_VERSION 1u

#define MOCHI_ABI_MANIFEST_SYMBOL     "__mochi_abi_manifest"
#define MOCHI_ABI_MANIFEST_EX_SYMBOL  "__mochi_abi_manifest_ex"
#define MOCHI_ABI_IDENTITY_SYMBOL     "__mochi_abi_identity"

/* identity / section markers written by dinac */
#define MOCHI_ABI_IDENTITY_MAGIC      "MOCHI-IDENTITY/1"
#define MOCHI_ABI_ABIJSON_MAGIC       "MOCHI-ABI-JSON/1"
#define MOCHI_ABI_SECTION_NAME        ".mbabi"          /* PE + ELF       */
#define MOCHI_ABI_MACHO_SECTION       "__mochi"         /* Mach-O segment __DATA */
#define MOCHI_ABI_ELF_NOTE_SECTION    ".note.mochiberry"
#define MOCHI_ABI_ELF_NOTE_NAME       "MochiBerry"
#define MOCHI_ABI_ELF_NOTE_TYPE       0x4D420001u       /* NT_MOCHI_ABI   */
#define MOCHI_ABI_ELF_NOTE_TYPE_JSON  0x4D420002u       /* NT_MOCHI_JSON  */
#define MOCHI_ABI_ELF_NOTE_TYPE_IDENT 0x4D420003u       /* NT_MOCHI_IDENT */

/* symbol flags (MochiSymbolDesc.flags) */
#define MOCHI_SYM_FLAG_PURE       0x01u /* no side effects, safe to CSE    */
#define MOCHI_SYM_FLAG_ASYNC_SAFE 0x02u /* does not touch the JS heap      */
#define MOCHI_SYM_FLAG_THREADSAFE 0x04u

/* maximum arguments in a manifest entry */
#define MOCHI_ABI_ARG_MAX 16u

/* status codes shared by thunks and the portable dispatcher */
#define MOCHI_FFI_OK        0
#define MOCHI_FFI_E_ARGC   (-1)  /* argument count does not match          */
#define MOCHI_FFI_E_SIG    (-2)  /* invalid type tag / null pointer        */
#define MOCHI_FFI_E_LIMIT  (-3)  /* too many arguments for generic dispatch */

/* ------------------------------------------------------------------ */
/* type tags                                                            */
/* ------------------------------------------------------------------ */

typedef enum MochiTypeTag {
    MB_TYPE_VOID    = 0x00,
    MB_TYPE_BOOL    = 0x01,
    MB_TYPE_I8      = 0x02,
    MB_TYPE_U8      = 0x03,
    MB_TYPE_I16     = 0x04,
    MB_TYPE_U16     = 0x05,
    MB_TYPE_I32     = 0x06,
    MB_TYPE_U32     = 0x07,
    MB_TYPE_I64     = 0x08,
    MB_TYPE_U64     = 0x09,
    MB_TYPE_F32     = 0x0A,
    MB_TYPE_F64     = 0x0B,
    MB_TYPE_STR     = 0x0C,  /* const char * (UTF-8, NUL terminated)   */
    MB_TYPE_PTR     = 0x0D,  /* void * / TypedArray data pointer       */
    MB_TYPE_MBVAL   = 0x0E,  /* MochiBerry tagged value, 64-bit slot   */
    MB_TYPE__COUNT  = 0x0F
} MochiTypeTag;

/* ------------------------------------------------------------------ */
/* manifest (frozen v1 layout)                                          */
/* ------------------------------------------------------------------ */

typedef struct MochiSymbolDesc {
    const char    *name;        /* exported JS name, e.g. "benchLoop"   */
    void          *fn_ptr;      /* native function address (C ABI)      */
    uint8_t        ret_type;    /* MochiTypeTag                         */
    uint8_t        arg_count;   /* number of parameters (<= 16)         */
    uint8_t        flags;       /* MOCHI_SYM_FLAG_*                     */
    uint8_t        _reserved;   /* alignment padding, must be 0         */
    const uint8_t *arg_types;   /* arg_count MochiTypeTag bytes         */
} MochiSymbolDesc;

typedef struct MochiModuleManifest {
    uint32_t               magic;        /* MOCHI_ABI_MAGIC              */
    uint16_t               abi_version;  /* MOCHI_ABI_VERSION            */
    uint16_t               symbol_count; /* entries in symbols[]         */
    const char            *module_name;  /* package name, e.g. "fast_hash" */
    const MochiSymbolDesc *symbols;      /* symbol table in .rodata      */
} MochiModuleManifest;

/* Required entry point: returns the static manifest of this module. */
typedef const MochiModuleManifest *(*MochiManifestFn)(void);

/* ------------------------------------------------------------------ */
/* value slot used by thunks and the libffi-less dispatcher             */
/* ------------------------------------------------------------------ */

/*
 * Calling convention for MochiValue (shared by generated thunks and by
 * mochi_ffi_call()):
 *
 *   argument tag        field written by caller     what the callee sees
 *   ------------------  --------------------------  ----------------------
 *   BOOL                u64 (0 / 1)                 bool / _Bool
 *   I8..I64             i64 (sign extended)         int8_t..int64_t
 *   U8..U64, MBVAL      u64                         uint8_t..uint64_t
 *   F32, F64            f64 (numeric value)         float / double
 *   PTR                 ptr                         void *
 *   STR                 str                         const char *
 *
 *   result tag          field read by caller
 *   ------------------  --------------------------
 *   BOOL, U8..U64, MBVAL u64 (narrow unsigned already zero extended)
 *   I8..I64             i64 (narrow signed already sign extended)
 *   F32, F64            f64 (numeric value; F32 widened to double)
 *   PTR                 ptr
 *   STR                 str
 *   VOID                (untouched)
 */
typedef union MochiValue {
    uint64_t    u64;
    int64_t     i64;
    double      f64;
    float       f32;
    void       *ptr;
    const char *str;
    uint64_t    mbval;
} MochiValue;

/* ------------------------------------------------------------------ */
/* optional extended manifest with typed call thunks                    */
/* ------------------------------------------------------------------ */

/*
 * A thunk performs one exact, typed indirect call:
 *
 *     return ((R (*)(A0, A1, ...))fn_ptr)((A0)args[0]..., ...);
 *
 * dinac emits one thunk per exported symbol from the exact C signature, so
 * the compiler itself marshals registers / stack / FP registers. That makes
 * the call path 100% C99 (no JIT page, no libffi, no W^X), works on every
 * architecture the C compiler supports, and costs one indirect call plus
 * the argument unpacking. `argc` is checked against the signature.
 */
typedef int (*MochiCallThunk)(void *fn_ptr, const MochiValue *args,
                              uint32_t argc, MochiValue *out);

#define MOCHI_DISPATCH_MAGIC   0x4D424431u /* "MBD1" */
#define MOCHI_DISPATCH_VERSION 1u

typedef struct MochiDispatchTable {
    uint32_t              magic;    /* MOCHI_DISPATCH_MAGIC            */
    uint16_t              version;  /* MOCHI_DISPATCH_VERSION          */
    uint16_t              count;    /* entries in thunks[]             */
    const MochiCallThunk *thunks;   /* parallel to manifest.symbols[]  */
} MochiDispatchTable;

/*
 * Extended manifest. `v1` MUST stay the first member: a loader that only
 * knows MochiModuleManifest can treat a MochiModuleManifestEx* as a plain
 * v1 manifest. New readers resolve `__mochi_abi_manifest_ex` (optional) and
 * use `thunks` when present; otherwise they fall back to the portable
 * generic dispatcher.
 */
typedef struct MochiModuleManifestEx {
    MochiModuleManifest        v1;
    uint32_t                   thunk_count;
    uint32_t                   reserved;
    const MochiCallThunk      *thunks;
} MochiModuleManifestEx;

/* optional entry point returning the extended manifest */
typedef const MochiModuleManifestEx *(*MochiManifestExFn)(void);

/* ------------------------------------------------------------------ */
/* libffi-less dispatcher API (implemented in mochi_ffi.c)              */
/* ------------------------------------------------------------------ */

/*
 * Call any C function through a dynamic signature using only portable C99.
 *
 *   fn_ptr     target function address
 *   ret_type   MochiTypeTag of the return value
 *   arg_types  arg_count tags
 *   arg_count  must be <= MOCHI_FFI_MAX_ARGS (8 by default)
 *   args       arg_count MochiValue slots following the convention above
 *   out        receives the result (may be NULL when ret_type == VOID)
 *
 * Returns MOCHI_FFI_OK, MOCHI_FFI_E_ARGC, MOCHI_FFI_E_SIG or
 * MOCHI_FFI_E_LIMIT. The implementation dispatches over a generated table
 * of register-class-correct typed call sites (integer args as uint64_t,
 * floating args as double with f32 bit patterns kept in the low half), so
 * the C compiler emits the right calls for x86-64 SysV, x86-64 MS64,
 * AArch64 AAPCS64, RISC-V and 32-bit targets alike.
 */
#ifndef MOCHI_FFI_MAX_ARGS
# define MOCHI_FFI_MAX_ARGS 8
#endif

int mochi_ffi_call(void *fn_ptr, uint8_t ret_type,
                   const uint8_t *arg_types, uint32_t arg_count,
                   const MochiValue *args, MochiValue *out);

/* Signature string helpers: "u64", "u64(u64)", "u32(ptr, u64, u32)". */
int  mochi_ffi_parse_sig(const char *sig, uint8_t *ret_type,
                         uint8_t *arg_types, uint32_t *arg_count);
int  mochi_ffi_format_sig(uint8_t ret_type, const uint8_t *arg_types,
                          uint32_t arg_count, char *buf, size_t cap);
const char *mochi_ffi_type_name(uint8_t tag);

#ifdef __cplusplus
}
#endif

#endif /* MOCHI_ABI_H */
