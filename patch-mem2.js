const fs=require('fs');
const p='E:/bcf/mochiberry/mbjs-libc.c';
let s=fs.readFileSync(p,'utf8');
const old = "    return obj;\r\n}\r\n\r\nstatic uint64_t mbjs__hrtime_ms(void)";
const neu = `    return obj;
}

static MBJSValue mbjs_os_gc(MBJSContext *ctx, MBJSValueConst this_val,
                            int argc, MBJSValueConst *argv)
{
    MBJS_RunGC(MBJS_GetRuntime(ctx));
    return MBJS_UNDEFINED;
}

static MBJSValue mbjs_os_setGCThreshold(MBJSContext *ctx, MBJSValueConst this_val,
                                        int argc, MBJSValueConst *argv)
{
    int64_t v = 0;
    if (argc > 0 && MBJS_ToInt64(ctx, &v, argv[0]))
        return MBJS_EXCEPTION;
    if (v < 0) v = 0;
    MBJS_SetGCThreshold(MBJS_GetRuntime(ctx), (size_t)v);
    return MBJS_UNDEFINED;
}

static uint64_t mbjs__hrtime_ms(void)`;
if(!s.includes(old)){console.error('not found'); process.exit(1);}
fs.writeFileSync(p,s.replace(old,neu));
console.log('ok');
