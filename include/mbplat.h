/* mbplat.h - shim platform portable C99 header-only MochiBerry.
 * Menutup gap Linux/Unix: nama+ekstensi dynlib per platform, dlopen/LoadLibrary,
 * path separator, clock monotonik, random OS, stat file. Tanpa dependensi.
 * Windows: link kernel32 (default). POSIX: -ldl (glibc<2.34). Apple: dlopen di libSystem. */
#ifndef MBPLAT_H
#define MBPLAT_H
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(_WIN32)
#  define MBPLAT_WINDOWS 1
#  define MBPLAT_NAME "win32"
#  define MBPLAT_PATH_SEP '\\'
#  define MBPLAT_DYNLIB_EXT ".dll"
#elif defined(__APPLE__)
#  define MBPLAT_APPLE 1
#  define MBPLAT_NAME "darwin"
#  define MBPLAT_PATH_SEP '/'
#  define MBPLAT_DYNLIB_EXT ".dylib"
#elif defined(__linux__)
#  define MBPLAT_LINUX 1
#  define MBPLAT_NAME "linux"
#  define MBPLAT_PATH_SEP '/'
#  define MBPLAT_DYNLIB_EXT ".so"
#else
#  define MBPLAT_UNIX 1
#  define MBPLAT_NAME "unix"
#  define MBPLAT_PATH_SEP '/'
#  define MBPLAT_DYNLIB_EXT ".so"
#endif

#if defined(__x86_64__) || defined(_M_X64)
#  define MBPLAT_ARCH "x86_64"
#elif defined(__aarch64__) || defined(_M_ARM64)
#  define MBPLAT_ARCH "arm64"
#elif defined(__i386__) || defined(_M_IX86)
#  define MBPLAT_ARCH "x86"
#else
#  define MBPLAT_ARCH "unknown"
#endif

/* Nama file native kanonik: <name>_<arch><ext> mis. mochinode_net_x86_64.so
 * (pola uploads lama *_x86_64.dll dipertahankan, ekstensi ikut platform).
 * Return panjang, atau -1 bila buffer kurang. */
static inline int mbplat_native_filename(const char *name, char *out, size_t cap) {
    int n = snprintf(out, cap, "%s_%s%s", name, MBPLAT_ARCH, MBPLAT_DYNLIB_EXT);
    return (n < 0 || (size_t)n >= cap) ? -1 : n;
}
/* Normalisasi specifier loadNative("x.dll") -> nama dasar "x" (buang ext dikenal
 * + sufiks _arch bila ada), supaya script lama jalan di POSIX. */
static inline int mbplat_native_basename(const char *spec, char *out, size_t cap) {
    const char *base = spec, *p;
    size_t len;
    for (p = spec; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
    len = strlen(base);
    if (len > 4 && strcmp(base + len - 4, ".dll") == 0) len -= 4;
    else if (len > 3 && strcmp(base + len - 3, ".so") == 0) len -= 3;
    else if (len > 6 && strcmp(base + len - 6, ".dylib") == 0) len -= 6;
    {   const char *sufs[] = {"_x86_64", "_arm64", "_x86", "_aarch64"};
        size_t i; for (i = 0; i < 4; i++) { size_t sl = strlen(sufs[i]);
            if (len > sl && strncmp(base + len - sl, sufs[i], sl) == 0) { len -= sl; break; } } }
    if (len == 0 || len >= cap) return -1;
    memcpy(out, base, len); out[len] = 0; return (int)len;
}

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <bcrypt.h>
typedef HMODULE mbplat_lib;
static inline mbplat_lib mbplat_dlopen(const char *path) { return LoadLibraryA(path); }
static inline void *mbplat_dlsym(mbplat_lib h, const char *sym) { return (void *)GetProcAddress(h, sym); }
static inline int mbplat_dlclose(mbplat_lib h) { return h ? (FreeLibrary(h) ? 0 : -1) : 0; }
static inline const char *mbplat_dlerror(void) { return "LoadLibrary/GetProcAddress gagal"; }
static inline uint64_t mbplat_now_ms(void) { return (uint64_t)GetTickCount64(); }
static inline int mbplat_random(void *buf, size_t len) {
    return BCryptGenRandom(NULL, (PUCHAR)buf, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 ? 0 : -1;
}
#else
#  include <dlfcn.h>
#  include <time.h>
#  include <fcntl.h>
#  include <unistd.h>
#  include <errno.h>
#  if defined(__linux__)
#    include <sys/random.h>
#  endif
typedef void *mbplat_lib;
static inline mbplat_lib mbplat_dlopen(const char *path) { (void)dlerror(); return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
static inline void *mbplat_dlsym(mbplat_lib h, const char *sym) { return dlsym(h, sym); }
static inline int mbplat_dlclose(mbplat_lib h) { return h ? dlclose(h) : 0; }
static inline const char *mbplat_dlerror(void) { const char *e = dlerror(); return e ? e : "dlopen gagal"; }
static inline uint64_t mbplat_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
static inline int mbplat_random(void *buf, size_t len) {
    unsigned char *p = (unsigned char *)buf;
#if defined(__linux__)
    while (len > 0) { ssize_t r = getrandom(p, len, 0);
        if (r > 0) { p += r; len -= (size_t)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        break; }
    if (len == 0) return 0;
    p = (unsigned char *)buf; /* fallback urandom di bawah, isi ulang penuh */
#endif
    {   int fd = open("/dev/urandom", O_RDONLY);
        if (fd < 0) return -1;
        while (len > 0) { ssize_t r = read(fd, p, len);
            if (r > 0) { p += r; len -= (size_t)r; continue; }
            if (r < 0 && errno == EINTR) continue;
            close(fd); return -1; }
        close(fd); return 0; }
}
#endif

/* Ukuran file, -1 bila tidak ada. Case-sensitivity ikut filesystem platform. */
static inline long long mbplat_file_size(const char *path) {
    FILE *f = fopen(path, "rb"); long long n;
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    n = (long long)ftell(f); fclose(f); return n;
}

/* --- v2: path/mkdir/sleep/cpu/env (review SubQ) --- */
#if defined(_WIN32)
static inline int mbplat_mkdir_one(const char *p){ return CreateDirectoryA(p,NULL)||GetLastError()==ERROR_ALREADY_EXISTS?0:-1; }
static inline void mbplat_sleep_ms(unsigned ms){ Sleep(ms); }
static inline int mbplat_cpu_count(void){ SYSTEM_INFO si; GetSystemInfo(&si); return (int)si.dwNumberOfProcessors; }
static inline int mbplat_is_dir(const char *p){ DWORD a=GetFileAttributesA(p); return a!=INVALID_FILE_ATTRIBUTES&&(a&FILE_ATTRIBUTE_DIRECTORY); }
#else
#  include <sys/stat.h>
#  include <sys/types.h>
static inline int mbplat_mkdir_one(const char *p){ return mkdir(p,0777)==0||errno==EEXIST?0:-1; }
static inline void mbplat_sleep_ms(unsigned ms){
    struct timespec req,rem; req.tv_sec=ms/1000; req.tv_nsec=(long)(ms%1000)*1000000L;
    while(nanosleep(&req,&rem)!=0&&errno==EINTR) req=rem;
}
static inline int mbplat_cpu_count(void){ long n=sysconf(_SC_NPROCESSORS_ONLN); return n>0?(int)n:1; }
static inline int mbplat_is_dir(const char *p){ struct stat st; return stat(p,&st)==0&&S_ISDIR(st.st_mode); }
#endif
static inline int mbplat_path_join(const char *a,const char *b,char *out,size_t cap){
    size_t la,lb; int need;
    if(!a||!b||!out||cap==0) return -1;
    if(b[0]=='/'||b[0]=='\\'||(b[0]&&b[1]==':')){ /* b absolut menang */
        lb=strlen(b); if(lb>=cap) return -1; memcpy(out,b,lb+1); return (int)lb; }
    la=strlen(a); lb=strlen(b);
    need=la>0&&a[la-1]!='/'&&a[la-1]!='\\';
    if(la+(size_t)need+lb>=cap) return -1;
    memcpy(out,a,la); if(need) out[la++]=MBPLAT_PATH_SEP;
    memcpy(out+la,b,lb+1); return (int)(la+lb);
}
static inline int mbplat_mkdir_p(const char *path){
    char buf[1024]; size_t i,len;
    if(!path||strlen(path)>=sizeof(buf)) return -1;
    strcpy(buf,path); len=strlen(buf);
    for(i=1;i<=len;i++){
        if(buf[i]=='/'||buf[i]=='\\'||buf[i]==0){
            char save=buf[i]; buf[i]=0;
            if(buf[0]&&!(buf[1]==':'&&buf[2]==0)&&mbplat_mkdir_one(buf)!=0) return -1;
            if(!mbplat_is_dir(buf)) return -1; /* EEXIST tapi bukan dir = gagal */
            buf[i]=save;
        }
    }
    return 0;
}
static inline const char *mbplat_getenv(const char *name){ const char *v=getenv(name); return v?v:""; }
#endif /* MBPLAT_H */
