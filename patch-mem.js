const fs=require('fs');
const p='E:/bcf/mochiberry/mbjs-libc.c';
let s=fs.readFileSync(p,'utf8');
const old = "static MBJSValue mbjs_os_now(MBJSContext *ctx, MBJSValueConst this_val,\r\n                         int argc, MBJSValueConst *argv)\r\n{\r\n    return MBJS_NewInt64(ctx, mbjs__hrtime_ns() / 1000);\r\n}";
const neu = `static MBJSValue mbjs_os_now(MBJSContext *ctx, MBJSValueConst this_val,
                         int argc, MBJSValueConst *argv)
{
    return MBJS_NewInt64(ctx, mbjs__hrtime_ns() / 1000);
}

/* Return process/system memory in raw bytes (C99/baremetal-friendly).
 * JS side formats for display. Fields are integers (bytes/counts), never strings.
 *   rss/private/peakRss/pageFaultCount: current process (Windows: K32GetProcessMemoryInfo)
 *   systemTotal/systemFree/systemUsed:   OS physical memory (Windows: GlobalMemoryStatusEx)
 */
static MBJSValue mbjs_os_memoryInfo(MBJSContext *ctx, MBJSValueConst this_val,
                                    int argc, MBJSValueConst *argv)
{
    MBJSValue obj = MBJS_NewObject(ctx);
    if (MBJS_IsException(obj))
        return obj;

    MBJS_DefinePropertyValueStr(ctx, obj, "rss", MBJS_NewInt64(ctx, 0), MBJS_PROP_C_W_E);
    MBJS_DefinePropertyValueStr(ctx, obj, "peakRss", MBJS_NewInt64(ctx, 0), MBJS_PROP_C_W_E);
    MBJS_DefinePropertyValueStr(ctx, obj, "privateBytes", MBJS_NewInt64(ctx, 0), MBJS_PROP_C_W_E);
    MBJS_DefinePropertyValueStr(ctx, obj, "pageFaultCount", MBJS_NewInt64(ctx, 0), MBJS_PROP_C_W_E);
    MBJS_DefinePropertyValueStr(ctx, obj, "systemTotal", MBJS_NewInt64(ctx, 0), MBJS_PROP_C_W_E);
    MBJS_DefinePropertyValueStr(ctx, obj, "systemFree", MBJS_NewInt64(ctx, 0), MBJS_PROP_C_W_E);
    MBJS_DefinePropertyValueStr(ctx, obj, "systemUsed", MBJS_NewInt64(ctx, 0), MBJS_PROP_C_W_E);

#if defined(_WIN32)
    {
        typedef struct { DWORD cb; DWORD PageFaultCount; SIZE_T PeakWorkingSetSize;
                         SIZE_T WorkingSetSize; SIZE_T QuotaPeakPagedPoolUsage;
                         SIZE_T QuotaPagedPoolUsage; SIZE_T QuotaPeakNonPagedPoolUsage;
                         SIZE_T QuotaNonPagedPoolUsage; SIZE_T PagefileUsage;
                         SIZE_T PeakPagefileUsage; SIZE_T PrivateUsage; } MBJS_PMC_EX;
        typedef BOOL (WINAPI *MBJS_K32GetProcessMemoryInfoFn)(HANDLE, MBJS_PMC_EX *, DWORD);
        typedef BOOL (WINAPI *MBJS_GlobalMemoryStatusExFn)(void *);
        typedef struct { DWORD dwLength; DWORD dwMemoryLoad; unsigned long long ullTotalPhys;
                         unsigned long long ullAvailPhys; unsigned long long ullTotalPageFile;
                         unsigned long long ullAvailPageFile; unsigned long long ullTotalVirtual;
                         unsigned long long ullAvailVirtual; unsigned long long ullAvailExtendedVirtual; } MBJS_MEMSTATEX;

        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        MBJS_K32GetProcessMemoryInfoFn k32Get = NULL;
        if (k32)
            k32Get = (MBJS_K32GetProcessMemoryInfoFn)GetProcAddress(k32, "K32GetProcessMemoryInfo");
        if (!k32Get) {
            HMODULE psapi = GetModuleHandleA("psapi.dll");
            if (!psapi) psapi = LoadLibraryA("psapi.dll");
            if (psapi)
                k32Get = (MBJS_K32GetProcessMemoryInfoFn)GetProcAddress(psapi, "GetProcessMemoryInfo");
        }
        if (k32Get) {
            MBJS_PMC_EX pmc;
            memset(&pmc, 0, sizeof(pmc));
            pmc.cb = sizeof(pmc);
            if (k32Get(GetCurrentProcess(), &pmc, (DWORD)sizeof(pmc))) {
                MBJS_DefinePropertyValueStr(ctx, obj, "rss", MBJS_NewInt64(ctx, (int64_t)pmc.WorkingSetSize), MBJS_PROP_C_W_E);
                MBJS_DefinePropertyValueStr(ctx, obj, "peakRss", MBJS_NewInt64(ctx, (int64_t)pmc.PeakWorkingSetSize), MBJS_PROP_C_W_E);
                MBJS_DefinePropertyValueStr(ctx, obj, "privateBytes", MBJS_NewInt64(ctx, (int64_t)pmc.PrivateUsage), MBJS_PROP_C_W_E);
                MBJS_DefinePropertyValueStr(ctx, obj, "pageFaultCount", MBJS_NewInt64(ctx, (int64_t)pmc.PageFaultCount), MBJS_PROP_C_W_E);
            }
        }

        if (k32) {
            MBJS_GlobalMemoryStatusExFn gms = (MBJS_GlobalMemoryStatusExFn)GetProcAddress(k32, "GlobalMemoryStatusEx");
            if (gms) {
                MBJS_MEMSTATEX ms;
                memset(&ms, 0, sizeof(ms));
                ms.dwLength = (DWORD)sizeof(ms);
                if (gms(&ms)) {
                    unsigned long long used = 0;
                    if (ms.ullTotalPhys >= ms.ullAvailPhys)
                        used = ms.ullTotalPhys - ms.ullAvailPhys;
                    MBJS_DefinePropertyValueStr(ctx, obj, "systemTotal", MBJS_NewInt64(ctx, (int64_t)ms.ullTotalPhys), MBJS_PROP_C_W_E);
                    MBJS_DefinePropertyValueStr(ctx, obj, "systemFree", MBJS_NewInt64(ctx, (int64_t)ms.ullAvailPhys), MBJS_PROP_C_W_E);
                    MBJS_DefinePropertyValueStr(ctx, obj, "systemUsed", MBJS_NewInt64(ctx, (int64_t)used), MBJS_PROP_C_W_E);
                }
            }
        }
    }
#elif !defined(__wasi__)
    {
        struct rusage ru;
        if (getrusage(RUSAGE_SELF, &ru) == 0) {
#if defined(__APPLE__)
            int64_t rss = (int64_t)ru.ru_maxrss;
#else
            int64_t rss = (int64_t)ru.ru_maxrss * 1024;
#endif
            MBJS_DefinePropertyValueStr(ctx, obj, "rss", MBJS_NewInt64(ctx, rss), MBJS_PROP_C_W_E);
            MBJS_DefinePropertyValueStr(ctx, obj, "peakRss", MBJS_NewInt64(ctx, rss), MBJS_PROP_C_W_E);
        }
    }
#endif

    return obj;
}`;
if (!s.includes(old)) { console.error('old not found'); process.exit(1); }
fs.writeFileSync(p, s.replace(old, neu), 'utf8');
console.log('ok');
