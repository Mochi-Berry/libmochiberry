#define _GNU_SOURCE
#include "../native/mochirountine.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ucontext.h>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
extern void mr_ctx_switch(void **old_sp, void *new_sp);
static double now_s(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static void *yield_fn(void *a){ long n=(long)(intptr_t)a; for(long i=0;i<n;i++) mr_yield(NULL); return NULL; }
static int cmp_d(const void *a,const void *b){ double x=*(const double*)a,y=*(const double*)b; return x<y?-1:x>y; }
static ucontext_t uc_main, uc_fib; static char uc_stack[64*1024]; static long uc_n;
static void uc_fn(void){ for(long i=0;i<uc_n;i++) swapcontext(&uc_fib,&uc_main); }
static void *raw_sp_a, *raw_sp_b; static long raw_n;
static void raw_fn_b(void){ for(long i=0;i<raw_n;i++) mr_ctx_switch(&raw_sp_b, raw_sp_a); }
#ifdef MR_FAST_AVAILABLE
static mr_fast *fast_ctx; static long fast_val;
static void fast_entry(void *arg){ long n=(long)(intptr_t)arg;
  for(long i=0;i<n;i++){ fast_val++; mr_fast_switch(&fast_ctx->sp, fast_ctx->caller_sp); } }
#define FAST_NF 64
static mr_fast *fast_fibs[FAST_NF];
static void fast_rr_entry(void *arg){ mr_fast *me=arg;
  for(;;) mr_fast_switch(&me->sp, me->caller_sp); }
#endif
static long rss_kb(void){ FILE*f=fopen("/proc/self/status","r"); char l[256]; long v=0;
  while(fgets(l,sizeof l,f)) { if(sscanf(l,"VmRSS: %ld",&v)==1) break; } fclose(f); return v; }
int main(void){
  const long N=2000000; double t0,t1;
  printf("backend=%s abi=%u\n",mr_backend(),mr_abi_version());
#if defined(__x86_64__)
  t0=now_s(); uint64_t c0=__rdtsc(); struct timespec ts={0,300000000}; nanosleep(&ts,NULL);
  /* TSC invariant != freq core: di VM ini TSC 1,198GHz, core ~2,85GHz
   * (add-chain dependen 1 siklus/add = 0,35ns). Tick TSC jangan disebut
   * siklus core; ns di bawah waktu nyata clock_gettime. */
  printf("tsc %.3f GHz (3ns = %.2f tick TSC; core lebih tinggi, ukur sendiri)\n",
         (__rdtsc()-c0)/(now_s()-t0)/1e9, (__rdtsc()-c0)/(now_s()-t0)/1e9*3);
#endif
  /* median 7 run, benchmark yang sama seperti laporan lama */
  double runs[7];
  for(int r=0;r<7;r++){
    mr_fiber *f=mr_fiber_create(yield_fn,(void*)(intptr_t)N,MR_STACK_SMALL);
    void *v; t0=now_s(); while(mr_resume(f,NULL,&v)==MR_OK){} t1=now_s();
    runs[r]=(t1-t0)*1e9/(2*N); mr_fiber_destroy(f);
    printf("  run%d %.1f ns/switch\n",r,runs[r]);
  }
  qsort(runs,7,sizeof(double),cmp_d);
  printf("mochirountine yield/resume median: %.1f ns/switch (min %.1f)\n",runs[3],runs[0]);
#if defined(__x86_64__)
  /* raw switch saja: call mr_ctx_switch pingpong dua stack, tanpa API/loop fiber */
  raw_n=N; char *stack=malloc(65536);
  uintptr_t top=((uintptr_t)stack+65536)&~(uintptr_t)15;
  uintptr_t *sp=(uintptr_t*)(top-56);
  sp[0]=sp[1]=sp[2]=sp[3]=sp[4]=sp[5]=0; sp[6]=(uintptr_t)raw_fn_b; raw_sp_b=sp;
  t0=now_s(); for(long i=0;i<N;i++) mr_ctx_switch(&raw_sp_a, raw_sp_b); t1=now_s();
  printf("raw mr_ctx_switch pingpong: %.1f ns/switch\n",(t1-t0)*1e9/(2*N));
#endif
#ifdef MR_FAST_AVAILABLE
  /* naked fast-path: pingpong panas + nilai tukar, median 7 */
  for(int r=0;r<7;r++){
    fast_val=0; fast_ctx=mr_fast_create(fast_entry,(void*)(intptr_t)N,MR_STACK_SMALL);
    t0=now_s(); for(long i=0;i<N;i++) mr_fast_switch(&fast_ctx->caller_sp, fast_ctx->sp); t1=now_s();
    runs[r]=(t1-t0)*1e9/(2*N);
    mr_fast_switch(&fast_ctx->caller_sp, fast_ctx->sp); /* entry return -> done */
    if(!fast_ctx->done || fast_val!=N) printf("  fast verify GAGAL val=%ld done=%d\n",fast_val,fast_ctx->done);
    mr_fast_destroy(fast_ctx);
  }
  qsort(runs,7,sizeof(double),cmp_d);
  printf("naked fast-path pingpong median: %.2f ns/switch (min %.2f)\n",runs[3],runs[0]);
  /* 64 fiber round-robin: stack lebih dingin, target bervariasi */
  for(int i=0;i<FAST_NF;i++){ fast_fibs[i]=mr_fast_create(fast_rr_entry,NULL,MR_STACK_TINY);
    fast_fibs[i]->arg=fast_fibs[i]; }
  for(int i=0;i<FAST_NF;i++) mr_fast_switch(&fast_fibs[i]->caller_sp, fast_fibs[i]->sp);
  { const long rounds=20000;
    for(int r=0;r<7;r++){
      t0=now_s();
      for(long k=0;k<rounds;k++)
        for(int i=0;i<FAST_NF;i++) mr_fast_switch(&fast_fibs[i]->caller_sp, fast_fibs[i]->sp);
      t1=now_s(); runs[r]=(t1-t0)*1e9/(2.0*FAST_NF*rounds);
    }
    qsort(runs,7,sizeof(double),cmp_d);
    printf("naked fast-path 64 fiber round-robin median: %.2f ns/switch\n",runs[3]);
  }
  for(int i=0;i<FAST_NF;i++) mr_fast_destroy(fast_fibs[i]);
#endif
  uc_n=1000000; getcontext(&uc_fib); uc_fib.uc_stack.ss_sp=uc_stack; uc_fib.uc_stack.ss_size=sizeof uc_stack; uc_fib.uc_link=NULL;
  makecontext(&uc_fib,uc_fn,0);
  t0=now_s(); for(long i=0;i<uc_n;i++) swapcontext(&uc_main,&uc_fib); t1=now_s();
  printf("ucontext swapcontext: %.1f ns/switch\n",(t1-t0)*1e9/(2*uc_n));
  long rss0=rss_kb(); const int M=10000; mr_fiber **fs=malloc(sizeof(void*)*M);
  t0=now_s(); for(int i=0;i<M;i++) fs[i]=mr_fiber_create(yield_fn,(void*)(intptr_t)1,MR_STACK_TINY); t1=now_s();
  long rss1=rss_kb();
  printf("spawn %d fiber: %.0f fiber/s; RSS delta %ld KiB = %.0f B/fiber (commit awal 16KiB, reservasi 1MiB virtual)\n",
         M,M/(t1-t0),(rss1-rss0),(rss1-rss0)*1024.0/M);
  void *v;
  for(int i=0;i<M;i++){ while(mr_resume(fs[i],NULL,&v)==MR_OK){} mr_fiber_destroy(fs[i]); }
  free(fs);
  size_t pooled,bytes; mr_pool_stats(&pooled,&bytes);
  printf("pool sesudah: %zu stack %zu MiB reservasi virtual (reuse, menyusut ke commit awal)\n",pooled,bytes>>20);
  return 0;
}
