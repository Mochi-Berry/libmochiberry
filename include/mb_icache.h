#ifndef MB_ICACHE_H
#define MB_ICACHE_H
#include <stdint.h>
#include <stddef.h>
/* Portable C99 monomorphic inline-cache prototype for TurboJet Tier-2 design.
   Shape identity + slot are guarded; any mismatch deopts to caller fallback. */
typedef struct { const void *shape; uint32_t slot; uint32_t hits; uint32_t misses; } mb_icache;
static inline void mb_icache_init(mb_icache *c){c->shape=0;c->slot=0;c->hits=0;c->misses=0;}
static inline int mb_icache_lookup(mb_icache *c,const void *shape,const int32_t *slots,size_t n,int32_t *out){
 if(c->shape==shape && c->slot<n){c->hits++;*out=slots[c->slot];return 1;}
 c->misses++;return 0;
}
static inline void mb_icache_install(mb_icache *c,const void *shape,uint32_t slot){c->shape=shape;c->slot=slot;}
/* Guarded int32 array load: bounds + element-kind tag checked before load. */
static inline int mb_array_i32_load(const int32_t *a,size_t len,size_t idx,uint8_t kind,int32_t *out){
 if(kind!=1 || idx>=len) return 0;
 *out=a[idx]; return 1;
}
#endif
