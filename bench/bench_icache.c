#define _POSIX_C_SOURCE 199309L
#include "../include/mb_icache.h"
#include <stdio.h>
#include <time.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
int main(void){int shape;int32_t slots[64];for(int i=0;i<64;i++)slots[i]=i;mb_icache c;mb_icache_init(&c);mb_icache_install(&c,&shape,7);volatile long s=0;double a=now();for(long i=0;i<200000000L;i++){int32_t v;if(mb_icache_lookup(&c,&shape,slots,64,&v))s+=v;}double b=now();printf("icache 200M %.1f ms sum=%ld hits=%u\n",(b-a)*1000,s,c.hits);return 0;}
