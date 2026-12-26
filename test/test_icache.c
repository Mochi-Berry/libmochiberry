#include "../include/mb_icache.h"
#include <assert.h>
#include <stdio.h>
int main(void){int shapeA,shapeB;int32_t slots[]={10,20,30};int32_t v=0;mb_icache c;mb_icache_init(&c);
 assert(!mb_icache_lookup(&c,&shapeA,slots,3,&v)); mb_icache_install(&c,&shapeA,1);
 assert(mb_icache_lookup(&c,&shapeA,slots,3,&v)&&v==20);
 assert(!mb_icache_lookup(&c,&shapeB,slots,3,&v)); /* deopt */
 assert(mb_array_i32_load(slots,3,2,1,&v)&&v==30);
 assert(!mb_array_i32_load(slots,3,3,1,&v));
 assert(!mb_array_i32_load(slots,3,0,2,&v));
 printf("PASS mb_icache hits=%u misses=%u\n",c.hits,c.misses);return 0;}
