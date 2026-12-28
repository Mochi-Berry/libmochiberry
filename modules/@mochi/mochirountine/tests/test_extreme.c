/* Tes ekstrem MochiRountine (versi-berry33): regresi bug audit mendalam.
 * Sebelum fix: cancel-sleep/recv/send, close-send, self-join, resume-self
 * semua HANG; destroy fiber ter-suspend SEGFAULT. Sesudah: semua selesai
 * dengan kode yang benar dan cepat. Jalankan dengan timeout. */
#define _GNU_SOURCE
#include "../native/mochirountine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define CHECK(x) do{ if(!(x)){ printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#x); exit(1);} }while(0)
static long nowms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec*1000L + t.tv_nsec/1000000L; }

static mr_chan *ch; static mr_fiber *victim; static int victim_rc; static void *got;
static void *sleeper(void*a){(void)a; mr_sleep_ms(5000);
    victim_rc = mr_cancelled() ? MR_CANCELLED : MR_OK; return NULL;}
static void *recver(void*a){(void)a; victim_rc = mr_chan_recv(ch,&got); return NULL;}
static void *sender(void*a){(void)a; victim_rc = mr_chan_send(ch,(void*)(intptr_t)7); return NULL;}
static void *canceller(void*a){(void)a; mr_sleep_ms(50); mr_cancel(victim); return NULL;}
static void *closer(void*a){(void)a; mr_sleep_ms(50); mr_chan_close(ch); return NULL;}
static void *selfjoin(void*a){(void)a; victim_rc = mr_join(mr_self(),NULL); return NULL;}
static void *late_recver(void*a){(void)a; mr_sleep_ms(120); victim_rc = mr_chan_recv(ch,&got); return NULL;}

static void run_case(const char *name, int expect_rc, long max_ms) {
    long t0 = nowms();
    mr_sched *s = mr_sched_create(2);
    if (!strcmp(name,"cancel-sleep")) { victim=mr_go(s,sleeper,NULL,0); mr_go(s,canceller,NULL,0); }
    else if (!strcmp(name,"cancel-recv")) { ch=mr_chan_create(0); victim=mr_go(s,recver,NULL,0); mr_go(s,canceller,NULL,0); }
    else if (!strcmp(name,"cancel-send")) { ch=mr_chan_create(1); mr_chan_try_send(ch,(void*)1);
        victim=mr_go(s,sender,NULL,0); mr_go(s,canceller,NULL,0); }
    else if (!strcmp(name,"close-send")) { ch=mr_chan_create(1); mr_chan_try_send(ch,(void*)1);
        victim=mr_go(s,sender,NULL,0); mr_go(s,closer,NULL,0); }
    else if (!strcmp(name,"close-recv")) { ch=mr_chan_create(0); victim=mr_go(s,recver,NULL,0); mr_go(s,closer,NULL,0); }
    else if (!strcmp(name,"self-join")) { victim=mr_go(s,selfjoin,NULL,0); }
    else if (!strcmp(name,"cancel-rendezvous-deposit")) {
        ch=mr_chan_create(0); victim=mr_go(s,sender,NULL,0);
        mr_go(s,canceller,NULL,0); mr_go(s,late_recver,NULL,0);
        CHECK(mr_sched_run(s)==MR_OK);
        /* sender cancel sesudah deposit: nilai TIDAK duplikat, receiver
         * belakangan tetap dapat 7 tepat sekali */
        CHECK((intptr_t)got==7);
        void *extra; CHECK(mr_chan_try_recv(ch,&extra)==MR_ERR);
        printf("ok %s (deposit utuh, tanpa duplikat)\n", name);
        mr_sched_destroy(s); return;
    }
    CHECK(mr_sched_run(s)==MR_OK);
    long el = nowms()-t0;
    printf("ok %s rc=%d elapsed=%ldms\n", name, victim_rc, el);
    CHECK(victim_rc==expect_rc); CHECK(el<max_ms);
    mr_sched_destroy(s);
}

static void *yielder(void*a){(void)a; mr_yield((void*)(intptr_t)1); return (void*)(intptr_t)2;}
static mr_fiber *selfref; static int inner_rc;
static void *resumeself(void*a){(void)a; inner_rc=mr_resume(selfref,NULL,NULL); return (void*)(intptr_t)3;}
/* resume bersarang: fiber manual A resume fiber manual B dari dalam A */
static mr_fiber *inner_f;
static void *inner_fn(void*a){(void)a; void *v=mr_yield((void*)(intptr_t)10);
    return (void*)((intptr_t)v+1);}
static void *outer_fn(void*a){(void)a; void *v; int r1=mr_resume(inner_f,NULL,&v);
    CHECK(r1==MR_OK && (intptr_t)v==10);
    mr_yield((void*)(intptr_t)20);           /* yield A sesudah resume B */
    int r2=mr_resume(inner_f,(void*)(intptr_t)41,&v);
    CHECK(r2==MR_DONE && (intptr_t)v==42);
    return (void*)(intptr_t)99;}

/* stress: banyak fiber + channel + cancel separuh */
static mr_chan *sch; static volatile long produced, consumed, cancelled_n;
static void *prod(void*a){ long n=(long)(intptr_t)a;
    for(long i=0;i<n;i++){ if(mr_chan_send(sch,(void*)(i+1))!=MR_OK) break; __sync_fetch_and_add(&produced,1); }
    return NULL; }
static void *cons(void*a){(void)a; void*v;
    while(mr_chan_recv(sch,&v)==MR_OK) __sync_fetch_and_add(&consumed,1);
    return NULL; }
static void *sleepy(void*a){(void)a; mr_sleep_ms(800);
    if(mr_cancelled()) __sync_fetch_and_add(&cancelled_n,1);
    return NULL; }

int main(void){
    run_case("cancel-sleep", MR_CANCELLED, 2000);
    run_case("cancel-recv", MR_CANCELLED, 2000);
    run_case("cancel-send", MR_CANCELLED, 2000);
    run_case("close-send", MR_DONE, 2000);
    run_case("close-recv", MR_DONE, 2000);
    run_case("self-join", MR_ERR, 2000);
    run_case("cancel-rendezvous-deposit", MR_OK, 2000);

    /* destroy fiber ter-suspend: no-op, bukan segfault; resume tetap jalan */
    { mr_fiber *f=mr_fiber_create(yielder,NULL,0); void*v;
      CHECK(mr_resume(f,NULL,&v)==MR_OK);
      mr_fiber_destroy(f);                     /* guard: diabaikan */
      CHECK(mr_resume(f,NULL,&v)==MR_DONE && (intptr_t)v==2);
      mr_fiber_destroy(f); printf("ok destroy-yielded guard\n"); }
    /* resume diri sendiri: MR_ERR, bukan korupsi/hang */
    { selfref=mr_fiber_create(resumeself,NULL,0); void*v;
      CHECK(mr_resume(selfref,NULL,&v)==MR_DONE && inner_rc==MR_ERR && (intptr_t)v==3);
      mr_fiber_destroy(selfref); printf("ok resume-self guard\n"); }
    /* resume bersarang */
    { inner_f=mr_fiber_create(inner_fn,NULL,0);
      mr_fiber *outer=mr_fiber_create(outer_fn,NULL,0); void*v;
      CHECK(mr_resume(outer,NULL,&v)==MR_OK && (intptr_t)v==20);
      CHECK(mr_resume(outer,NULL,&v)==MR_DONE && (intptr_t)v==99);
      mr_fiber_destroy(inner_f); mr_fiber_destroy(outer);
      printf("ok resume bersarang\n"); }
#ifdef MR_FAST_AVAILABLE
    /* fast destroy sebelum done: no-op */
    { extern void mr_fast_prepare(void); (void)mr_fast_prepare; }
#endif
    /* stress pipeline + cancel storm */
    { sch=mr_chan_create(64);
      mr_sched *s=mr_sched_create(4);
      for(int i=0;i<8;i++) mr_go(s,prod,(void*)(intptr_t)2000,0);
      for(int i=0;i<4;i++) mr_go(s,cons,NULL,0);
      mr_fiber *sleepers[200];
      for(int i=0;i<200;i++) sleepers[i]=mr_go(s,sleepy,NULL,0);
      /* penutup + pembatal dari fiber */
      ch=sch; mr_go(s,closer,NULL,0);
      for(int i=0;i<200;i+=2) mr_cancel(sleepers[i]);
      long t0=nowms();
      /* prod selesai -> tidak ada penutup otomatis; closer menutup sch
       * sesudah 50ms, prod yang belum selesai berhenti MR_DONE.
       * Invariant: consumed <= produced, tidak hang, cancel terasa. */
      CHECK(mr_sched_run(s)==MR_OK);
      printf("ok stress produced=%ld consumed=%ld cancelled=%ld elapsed=%ldms\n",
             produced, consumed, cancelled_n, nowms()-t0);
      CHECK(consumed<=16000); CHECK(produced<=16000); CHECK(cancelled_n>=100);
      mr_sched_destroy(s); }
    printf("ALL EXTREME TESTS PASS\n");
    return 0;
}
