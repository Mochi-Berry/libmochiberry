#include "../include/mbplat.h" /* pertama: feature-test macro POSIX */
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    char out[128], base[128];
    unsigned char rnd[32], zero[32] = {0};
    uint64_t t0 = mbplat_now_ms();
    assert(mbplat_native_basename("mochinode_net.dll", base, sizeof base) > 0);
    assert(strcmp(base, "mochinode_net") == 0);
    assert(mbplat_native_basename("lib/mochitls_x86_64.dll", base, sizeof base) > 0);
    assert(strcmp(base, "mochitls") == 0);
    assert(mbplat_native_filename(base, out, sizeof out) > 0);
    assert(strstr(out, MBPLAT_DYNLIB_EXT) != NULL);
    printf("platform=%s arch=%s file=%s\n", MBPLAT_NAME, MBPLAT_ARCH, out);
#if !defined(_WIN32)
    {   mbplat_lib h = mbplat_dlopen("libm.so.6");
        if (!h) h = mbplat_dlopen("libm.dylib");
        assert(h != NULL);
        assert(mbplat_dlsym(h, "cos") != NULL);
        assert(mbplat_dlsym(h, "simbol_tidak_ada_xyz") == NULL);
        assert(mbplat_dlclose(h) == 0); }
    assert(mbplat_dlopen("./tidak-ada-xyz.so") == NULL);
    assert(mbplat_dlerror() != NULL);
#endif
    assert(mbplat_random(rnd, sizeof rnd) == 0);
    assert(memcmp(rnd, zero, sizeof rnd) != 0);
    assert(mbplat_now_ms() >= t0);
    assert(mbplat_file_size(__FILE__) > 0);
    assert(mbplat_file_size("./tidak-ada-xyz") == -1);
    printf("PASS mbplat linux/unix port shim\n");
    return 0;
}
