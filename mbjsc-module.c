/*
 * mbjs command line compiler
 *
 * Copyright (c) 2018-2026 Fabrice Bellard
 * Copyright (c) 2023-2026 Ben Noordhuis
 * Copyright (c) 2023-2026 Saúl Ibarra Corretgé
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <inttypes.h>
#include <string.h>
#include <assert.h>
#include <errno.h>

#include "cutils.h"
#include "mbjs-libc.h"
#include "mbjs-llvm.h"
#include "mbjs-opt.h"
#include "mbjs-superset.h"

#include "mbjsc.h"

static int mbjs_module_dummy_init(MBJSContext *ctx, MBJSModuleDef *m)
{
    /* should never be called when compiling JS code */
    abort();
    return -1; // pacify compiler
}

void find_unique_cname(char *cname, size_t cname_size)
{
    char cname1[1024];
    int suffix_num;
    size_t len, max_len;
    assert(cname_size >= 32);
    /* find a C name not matching an existing module C name by
       adding a numeric suffix */
    len = strlen(cname);
    max_len = cname_size - 16;
    if (len > max_len)
        cname[max_len] = '\0';
    suffix_num = 1;
    for(;;) {
        snprintf(cname1, sizeof(cname1), "%s_%d", cname, suffix_num);
        if (!namelist_find(&cname_list, cname1))
            break;
        suffix_num++;
    }
    mbjs__pstrcpy(cname, cname_size, cname1);
}

enum {
    JSC_IMPORT_JS,
    JSC_IMPORT_JSON,
    JSC_IMPORT_TEXT,
    JSC_IMPORT_BYTES,
};

static int jsc_import_type(MBJSContext *ctx, MBJSValueConst attributes)
{
    MBJSValue str;
    const char *cstr;
    size_t len;
    int res;

    if (MBJS_IsUndefined(attributes))
        return JSC_IMPORT_JS;
    str = MBJS_GetPropertyStr(ctx, attributes, "type");
    if (MBJS_IsException(str))
        return -1;
    if (!MBJS_IsString(str)) {
        MBJS_FreeValue(ctx, str);
        return JSC_IMPORT_JS;
    }
    cstr = MBJS_ToCStringLen(ctx, &len, str);
    MBJS_FreeValue(ctx, str);
    if (!cstr)
        return -1;
    if (len == 4 && !memcmp(cstr, "json", len))
        res = JSC_IMPORT_JSON;
    else if (len == 4 && !memcmp(cstr, "text", len))
        res = JSC_IMPORT_TEXT;
    else if (len == 5 && !memcmp(cstr, "bytes", len))
        res = JSC_IMPORT_BYTES;
    else {
        MBJS_ThrowTypeError(ctx, "unsupported module type: '%s'", cstr);
        res = -1;
    }
    MBJS_FreeCString(ctx, cstr);
    return res;
}

/* Materialize a non-JS module as a tiny JS module: JSON gets the parsed
 * literal, text a default string, bytes a default Uint8Array. This keeps
 * mbjsc's module-blob output format unchanged (one bytecode function per
 * module) while matching the runtime loader's text/bytes/json behaviour. */
static char *jsc_attr_module_source(int type, const uint8_t *buf, size_t len,
                                     size_t *out_len)
{
    char *out;
    size_t cap, p = 0;
    size_t i;

    if (type == JSC_IMPORT_BYTES)
        cap = len * 5 + 96;
    else if (type == JSC_IMPORT_TEXT)
        cap = len * 2 + 64;
    else
        cap = len + 64;
    out = (char *)malloc(cap);
    if (!out)
        return NULL;
    if (type == JSC_IMPORT_JSON) {
        memcpy(out + p, "export default (", 16);
        p += 16;
        memcpy(out + p, buf, len);
        p += len;
        memcpy(out + p, ");\n", 3);
        p += 3;
    } else if (type == JSC_IMPORT_TEXT) {
        memcpy(out + p, "export default \"", 16);
        p += 16;
        for (i = 0; i < len; i++) {
            unsigned char c = buf[i];
            if (c == '\\') { out[p++] = '\\'; out[p++] = '\\'; }
            else if (c == '"') { out[p++] = '\\'; out[p++] = '"'; }
            else if (c == '\n') { out[p++] = '\\'; out[p++] = 'n'; }
            else if (c == '\r') { out[p++] = '\\'; out[p++] = 'r'; }
            else if (c == '\t') { out[p++] = '\\'; out[p++] = 't'; }
            else if (c < 0x20) {
                p += (size_t)snprintf(out + p, cap - p, "\\x%02x", c);
            } else {
                out[p++] = (char)c;
            }
        }
        memcpy(out + p, "\";\n", 3);
        p += 3;
    } else {
        memcpy(out + p, "export default new Uint8Array([", 31);
        p += 31;
        for (i = 0; i < len; i++) {
            p += (size_t)snprintf(out + p, cap - p, "%s%u", i ? "," : "",
                                   (unsigned)buf[i]);
        }
        memcpy(out + p, "]);\n", 4);
        p += 4;
    }
    out[p] = 0;
    *out_len = p;
    return out;
}

MBJSModuleDef *jsc_module_loader2(MBJSContext *ctx,
                                    const char *module_name, void *opaque,
                                    MBJSValueConst attributes)
{
    MBJSModuleDef *m;
    namelist_entry_t *e;
    int type;

    /* check if it is a declared C or system module */
    e = namelist_find(&cmodule_list, module_name);
    if (e) {
        /* add in the static init module list */
        namelist_add(&init_module_list, e->name, e->short_name, 0);
        /* create a dummy module */
        m = MBJS_NewCModule(ctx, module_name, mbjs_module_dummy_init);
    } else if (mbjs__has_suffix(module_name, ".so")) {
        MBJS_ThrowReferenceError(ctx, "%s: dynamically linking to shared libraries not supported",
        module_name);
        return NULL;
    } else {
        size_t buf_len;
        uint8_t *buf;
        MBJSValue func_val;
        char cname[1000];

        type = jsc_import_type(ctx, attributes);
        if (type < 0)
            return NULL;
        if (type == JSC_IMPORT_JS) {
            if (mbjs__has_suffix(module_name, ".json"))
                type = JSC_IMPORT_JSON;
            else if (mbjs__has_suffix(module_name, ".txt"))
                type = JSC_IMPORT_TEXT;
            else if (mbjs__has_suffix(module_name, ".bin"))
                type = JSC_IMPORT_BYTES;
        }

        buf = mbjs_load_file(ctx, &buf_len, module_name);
        if (!buf) {
            MBJS_ThrowReferenceError(ctx, "could not load module filename '%s'",
                                   module_name);
            return NULL;
        }

        /* compile the module */
        if (type == JSC_IMPORT_JS) {
            func_val = MBJS_Eval(ctx, (char *)buf, buf_len, module_name,
                               MBJS_EVAL_TYPE_MODULE | MBJS_EVAL_FLAG_COMPILE_ONLY);
            mbjs_free(ctx, buf);
        } else {
            size_t src_len = 0;
            char *src = jsc_attr_module_source(type, buf, buf_len, &src_len);
            mbjs_free(ctx, buf);
            if (!src)
                return NULL;
            func_val = MBJS_Eval(ctx, src, src_len, module_name,
                               MBJS_EVAL_TYPE_MODULE | MBJS_EVAL_FLAG_COMPILE_ONLY);
            free(src);
        }
        if (MBJS_IsException(func_val))
            return NULL;
        get_c_name(cname, sizeof(cname), module_name);
        if (namelist_find(&cname_list, cname)) {
            find_unique_cname(cname, sizeof(cname));
        }
        /* Only the embeddable-C output (-e) carries dependency module blobs.
         * Raw (-b) and .mbcc output must contain exactly one program: the
         * engine resolves imported modules through the runtime module loader
         * (json/text/bytes are inferred from the attribute or file suffix). */
        if (output_type == OUTPUT_C_MAIN)
            output_object_code(ctx, outfile, func_val, cname, true);

        /* the module is already referenced, so we must free it */
        m = MBJS_VALUE_GET_PTR(func_val);
        MBJS_FreeValue(ctx, func_val);
    }
    return m;
}

MBJSModuleDef *jsc_module_loader(MBJSContext *ctx,
                              const char *module_name, void *opaque)
{
    return jsc_module_loader2(ctx, module_name, opaque, MBJS_UNDEFINED);
}
