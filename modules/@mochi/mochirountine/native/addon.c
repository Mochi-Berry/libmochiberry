/* N-API bridge: JS memanggil fiber native libMochiRountine.
 * Jujur: closure JS tidak jalan di fiber stack (butuh integrasi engine
 * mbjs/cmochicode); yang native di sini komputasi C di atas fiber. */
#define NAPI_VERSION 8
#include <node_api.h>
#include "mochirountine.h"
#include <stdint.h>
#include <stdlib.h>
static void *sum_fn(void *a) {
    long n = (long)(intptr_t)a, s = 0;
    for (long i = 0; i < n; i++) { s += i; if ((i & 4095) == 0) mr_yield(NULL); }
    return (void *)(intptr_t)s;
}
static napi_value native_parallel_sum(napi_env env, napi_callback_info info) {
    size_t argc = 2; napi_value argv[2];
    napi_get_cb_info(env, info, &argc, argv, NULL, NULL);
    int64_t total = 0, parts = 4;
    if (argc > 0) napi_get_value_int64(env, argv[0], &total);
    if (argc > 1) napi_get_value_int64(env, argv[1], &parts);
    mr_sched *s = mr_sched_create(0);
    mr_fiber **fs = malloc(sizeof(void *) * (size_t)parts);
    for (int64_t i = 0; i < parts; i++)
        fs[i] = mr_go(s, sum_fn, (void *)(intptr_t)(total / parts), MR_STACK_SMALL);
    mr_sched_run(s);
    int64_t acc = 0;
    for (int64_t i = 0; i < parts; i++) { void *r; mr_join(fs[i], &r); acc += (intptr_t)r; mr_fiber_destroy(fs[i]); }
    free(fs); mr_sched_destroy(s);
    napi_value out; napi_create_int64(env, acc, &out); return out;
}
static napi_value native_info(napi_env env, napi_callback_info info) {
    (void)info; napi_value obj, v;
    napi_create_object(env, &obj);
    napi_create_string_utf8(env, mr_backend(), NAPI_AUTO_LENGTH, &v);
    napi_set_named_property(env, obj, "backend", v);
    napi_create_uint32(env, mr_abi_version(), &v);
    napi_set_named_property(env, obj, "abiVersion", v);
    return obj;
}
static napi_value init(napi_env env, napi_value exports) {
    napi_value fn;
    napi_create_function(env, "nativeParallelSum", NAPI_AUTO_LENGTH, native_parallel_sum, NULL, &fn);
    napi_set_named_property(env, exports, "nativeParallelSum", fn);
    napi_create_function(env, "nativeInfo", NAPI_AUTO_LENGTH, native_info, NULL, &fn);
    napi_set_named_property(env, exports, "nativeInfo", fn);
    return exports;
}
NAPI_MODULE(NODE_GYP_MODULE_NAME, init)
