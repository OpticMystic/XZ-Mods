/* SPDX-License-Identifier: MIT */
/* The real vsync waiter and the presenter's wait and rest (verify_display_rest.py extracts them) over a model of the
   kernel: MXCFB_WAIT_FOR_VSYNC holds the framebuffer's lock until the next blank of a 61.6 Hz panel. A third thread
   is stock in CLASSIC: it takes that lock for every flip, as the driver does, and measures how long it waited. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef NDEBUG
#error display rest acceptance requires active assertions
#endif
#include "xz_mutex.h"
#include "xz_wake.h"
#include "xz_present_admit.h"
enum {VSYNC_UNAVAILABLE,VSYNC_PROBING,VSYNC_LOCKED};
static volatile uint32_t vsync_state=VSYNC_UNAVAILABLE,vsync_count,present_timer_ticks,present_late_admitted,present_late_admit_max_us;
static uint32_t display_rest;static volatile uint32_t display_rest_polls;
static uint32_t present_late_limit_us=XZ_PRESENT_LATE_DEFAULT_US;
static uint32_t xz_vsync_diag_v1[4096],xz_present_timing_control_v1[4];
#define XZ_VD_HDR 32
#define XZ_VD_CAP 64
#define XZ_VD_WORDS 8
static volatile int vsync_fb_fd=-1;
static uint32_t dp_render_owned,dp_waiter_requested=2,dp_waiter_applied=2,xz_pt_capture;
static struct {uint32_t tick,period;uint64_t wall,mono;int valid;} dp_blank;
static struct {uint32_t token;uint64_t target_wall_us;} dp_render_request;
static int dp_set_cpu(uint32_t cpu){(void)cpu;return 1;}
static uint32_t xz_dp_load(const uint32_t *p){return __atomic_load_n(p,__ATOMIC_ACQUIRE);}
static void display_home(int *cpu,int *priority){*cpu=0;*priority=1;} /* no real-time rights in a test: refused */
static void log_line(const char *s){(void)s;}
static uint64_t xz_pt_mono(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_nsec/1000u;}
#define xz_pt_wait_entry() ((void)0)
#define xz_pt_wait_register(...) ((void)0)
#define xz_pt_wait_observed(...) ((void)0)
#define xz_pt_wait_exit(x) ((void)0)
#define xz_pt_target_query(...) ((void)0)
/* The panel and the driver. */
#define PERIOD_US 16240u
#define MXCFB_WAIT_FOR_VSYNC 1
static pthread_mutex_t fb_lock=PTHREAD_MUTEX_INITIALIZER;
static uint32_t ioctls;static int stop;
static int fake_ioctl(int fd,int request,uint32_t *arg){
 (void)fd;assert(request==MXCFB_WAIT_FOR_VSYNC&&arg);
 pthread_mutex_lock(&fb_lock);__atomic_add_fetch(&ioctls,1,__ATOMIC_RELAXED);
 uint64_t now=xz_pt_mono(),until=(now/PERIOD_US+1)*PERIOD_US;
 usleep((useconds_t)(until-now));pthread_mutex_unlock(&fb_lock);
 if(__atomic_load_n(&stop,__ATOMIC_ACQUIRE)){errno=EIO;return -1;}
 return 0;
}
#define ioctl fake_ioctl
static int overlay;
static int overlay_is_active(void){return __atomic_load_n(&overlay,__ATOMIC_ACQUIRE);}
static uint64_t monotonic_us(void);
#include "display_rest_source.inc"
static uint32_t wallclock_ms(void){return (uint32_t)(monotonic_us()/1000u);}
/* framebuffer_presenter's loop (order checked against the source by the script). A presented blank: the overlay was up
   when presenter_wait returned. */
static uint32_t presented,missed,first_present;static uint64_t first_present_us;
static void *presenter(void *unused){
 (void)unused;uint64_t deadline=0;uint32_t presented_sequence=0;
 while(!__atomic_load_n(&stop,__ATOMIC_ACQUIRE)){
  if(!dp_state&&display_resting()){presented_sequence=0;continue;}
  presenter_wait(&deadline);
  int up=overlay_is_active();
  display_rest_note(up,wallclock_ms(),dp_state||xz_dp_load(&dp_waiter_requested)!=xz_dp_load(&dp_waiter_applied));
  if(!up)continue;
  uint32_t sequence=__atomic_load_n(&vsync_sequence,__ATOMIC_ACQUIRE);
  if(presented_sequence&&sequence-presented_sequence>1u)__atomic_add_fetch(&missed,sequence-presented_sequence-1u,__ATOMIC_RELAXED);
  presented_sequence=sequence;
  if(!__atomic_exchange_n(&first_present,1,__ATOMIC_ACQ_REL))__atomic_store_n(&first_present_us,xz_pt_mono(),__ATOMIC_RELEASE);
  __atomic_add_fetch(&presented,1,__ATOMIC_RELAXED);
 }
 return NULL;
}
/* Stock's CLASSIC flips: every 3 ms, off the panel's phase. */
static uint32_t flips,flips_late,flip_total_us,flip_max_us;
static void *stock(void *unused){
 (void)unused;
 while(!__atomic_load_n(&stop,__ATOMIC_ACQUIRE)){
  uint64_t t=xz_pt_mono();pthread_mutex_lock(&fb_lock);pthread_mutex_unlock(&fb_lock);uint32_t took=(uint32_t)(xz_pt_mono()-t);
  flips++;flip_total_us+=took;if(took>1500)flips_late++;if(took>flip_max_us)flip_max_us=took;
  usleep(3000);
 }
 return NULL;
}
static void rest_ms(unsigned ms){usleep(ms*1000u);}
int main(void){
 pthread_t w,p,s;overlay=1;vsync_state=VSYNC_PROBING;
 assert(!pthread_create(&w,NULL,vsync_waiter,(void *)(intptr_t)3)&&!pthread_create(&p,NULL,presenter,NULL)&&!pthread_create(&s,NULL,stock,NULL));
 /* MODERN: the cadence is proven and every blank is presented. */
 for(int i=0;i<100&&vsync_state!=VSYNC_LOCKED;i++)rest_ms(20);
 assert(vsync_state==VSYNC_LOCKED);rest_ms(100);
 presented=0;rest_ms(1000);uint32_t modern=presented;
 printf("overlay up: %u blanks presented a second, at rest %u\n",modern,display_rest);
 assert(modern>=50&&!display_rest&&!display_rest_polls&&xz_receiver_next_present_us_v1());
 /* CLASSIC: nothing changes for the first half second (a short gap in the overlay is no reason to stop). */
 __atomic_store_n(&overlay,0,__ATOMIC_RELEASE);rest_ms(300);assert(!display_rest);
 rest_ms(500);ioctls=0;display_rest_polls=0;flips=flips_late=flip_total_us=flip_max_us=0;rest_ms(1000);
 uint32_t in_ioctl=ioctls,looks=display_rest_polls,all=flips,late=flips_late,worst=flip_max_us;
 printf("CLASSIC: %u vsync ioctls a second, %u looks, %u stock flips, %u of them held over 1.5 ms by the waiter, longest %u us\n",in_ioctl,looks,all,late,worst);
 if(in_ioctl||looks>40){fprintf(stderr,"FAIL display rest: the display threads still run for every blank while stock publishes CLASSIC\n");exit(1);}
 assert(display_rest&&looks>=15&&all>100&&late<=all/50u);
 assert(!xz_receiver_next_present_us_v1()); /* no timeline from before the rest */
 /* The overlay again: the first blank within one look and two refreshes, then every blank, none counted missed. */
 uint32_t period=vsync_period_us;first_present=0;missed=0;uint64_t asked=xz_pt_mono();__atomic_store_n(&overlay,1,__ATOMIC_RELEASE);
 while(!__atomic_load_n(&first_present,__ATOMIC_ACQUIRE)&&xz_pt_mono()-asked<1000000u)rest_ms(1);
 uint64_t took=__atomic_load_n(&first_present_us,__ATOMIC_ACQUIRE)-asked;
 presented=0;rest_ms(1000);
 printf("overlay again: first blank after %llu us, then %u a second, %u missed, period %u -> %u us\n",(unsigned long long)took,presented,missed,period,(unsigned)vsync_period_us);
 assert(first_present&&took<XZ_DISPLAY_REST_POLL_US+2u*PERIOD_US+15000u);
 assert(presented>=50&&missed<=6&&vsync_state==VSYNC_LOCKED&&!display_rest);
 assert(vsync_period_us>PERIOD_US-600u&&vsync_period_us<PERIOD_US+600u&&xz_receiver_next_present_us_v1()>monotonic_us()-1000u);
 /* Up and down again faster than the rest begins: the waiter keeps running. */
 for(int i=0;i<4;i++){__atomic_store_n(&overlay,0,__ATOMIC_RELEASE);rest_ms(120);assert(!display_rest);__atomic_store_n(&overlay,1,__ATOMIC_RELEASE);rest_ms(60);}
 __atomic_store_n(&stop,1,__ATOMIC_RELEASE);pthread_join(p,NULL);pthread_join(s,NULL);pthread_join(w,NULL);
 puts("PASS display rest: no vsync ioctl and no held framebuffer lock while stock publishes CLASSIC, the blank taken up again for an overlay");
 return 0;
}
