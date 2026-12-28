/* SPDX-License-Identifier: MIT */
/* Runs the player's own track loading (firmware 1.26: PcmReader's constructor, load, waitForLoading, jumpPosition,
 * cancelLoadFile) inside the real rbp under qemu-arm, with the unit's libraries. Not built by build.py.
 *
 * In an xz-host-tests2 container started with --privileged --init: extract the firmware's rootfs.cramfs to /r
 * (fsck.cramfs --extract=/r), copy rbp to /r/rbp and a WAV or MP3 of more than 6 MiB to /r/media/usb2, mount proc
 * on /r/proc, then
 *   zig cc -target arm-linux-gnueabi.2.13 -mcpu=cortex_a9 -O1 -shared -fPIC -o /r/h.so tests/stock_load_harness.c \
 *       stock_thread.c -I. -ldl -lpthread -Wl,-T,xz-relocations.ld
 *   chroot /r /bin/sh -c "H_NO_8MB=1 H_FIX=0 LD_PRELOAD=/h.so /rbp /media/usb2/a.wav base"   # VERDICT hang in first wait
 *   chroot /r /bin/sh -c "H_NO_8MB=1 H_FIX=1 LD_PRELOAD=/h.so /rbp /media/usb2/a.wav base"   # VERDICT loaded
 * H_NO_8MB=1 refuses every pthread_create that asks for 8 MiB of stack or more, as the unit does when it has no such
 * piece of address space left; H_FIX=1 starts stock_thread.c. Other scenarios: jump-after N (a seek to frame N while
 * the load waits: above 1556510 the wait never ends), cancel-after D, cancel-during D MS, jump-during N MS.
 * H_SLOW_MS=n makes every fread of the player take n ms more. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#define F(addr, type) ((type)(uintptr_t)(addr))
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static double t0;
#define LOG(...) do{fprintf(stderr,"[%7.3f] ",now()-t0);fprintf(stderr,__VA_ARGS__);fputc('\n',stderr);}while(0)
#define STUB(n) static int stub##n(void *self,int a,int b,int c){if(getenv("H_CB"))LOG("callback slot %d (%x %x %x)",n,a,b,c);(void)self;return 0;}
STUB(0)STUB(1)STUB(2)STUB(3)STUB(4)STUB(5)STUB(6)STUB(7)STUB(8)STUB(9)STUB(10)STUB(11)STUB(12)STUB(13)STUB(14)STUB(15)
static void *vtable[16]={stub0,stub1,stub2,stub3,stub4,stub5,stub6,stub7,stub8,stub9,stub10,stub11,stub12,stub13,stub14,stub15};
static struct { void **vptr; } callback={vtable};
static unsigned char *R, track[0x694];
static uint32_t w(uint32_t off){uint32_t v;memcpy(&v,R+off,4);return v;}
static void ring(const char *what){
  LOG("%s: centre %u want %u ahead %u behind %u levels %u/%u err %d cancel{%d,%d,%d} loaded %u abort %u ready %u thread %x impl %x/%x",what,w(0x6c),w(0x80),w(0x84),w(0x88),w(0x94),w(0x98),
      (int)w(0x140d9f0),(int)w(0x10),(int)w(0x14),(int)w(0x18),R[0x9c],R[0x68],R[0x69],w(0x30),w(4),w(8));
}
static volatile int wait_result=12345, wait_done;
static int wait_a, wait_b;
static void *waiter(void *x){(void)x;
  int r=F(0x35c58,int(*)(void*,void*,int,int))(R,track,wait_a,wait_b);wait_result=r;wait_done=1;return NULL;}
static int timed_wait(const char *name,int a,int b,int seconds){
  pthread_t t;wait_a=a;wait_b=b;wait_done=0;double s=now();pthread_attr_t sa;pthread_attr_init(&sa);pthread_attr_setstacksize(&sa,1<<20);pthread_create(&t,&sa,waiter,NULL);
  for(int i=0;i<seconds*100&&!wait_done;i++){usleep(10000);if(i%200==199)ring(name);}
  if(!wait_done){ring(name);LOG("RESULT %s: STILL WAITING after %d s (HANG)",name,seconds);return 99999;}
  pthread_join(t,NULL);LOG("RESULT %s: returned %d after %.3f s",name,wait_result,now()-s);return wait_result;
}
static void cancel(int device,int node){
  int32_t rec[4]={device,node,120,(int32_t)(uintptr_t)(R+0x24)};
  F(0x3adac,void(*)(void*,void*,int))(R,rec,0);
}
struct late { int ms, kind, arg; };
static void *later(void *x){struct late *l=x;usleep((useconds_t)l->ms*1000);
  if(l->kind==1){LOG("other thread: cancel record device %d (as Player::load / stopReader)",l->arg);cancel(l->arg,0);}
  if(l->kind==2){LOG("other thread: jumpPosition(%d)",l->arg);F(0x34ef8,void(*)(void*,uint32_t))(R,(uint32_t)l->arg);}
  return NULL;}
extern int xz_stock_thread_start(void);
static void on_alarm(int s){(void)s;static const char m[]="VERDICT hang: no result after 25 s (PcmReader::load or a wait did not return)\n";if(write(2,m,sizeof m-1)){}_exit(12);}
/* The unit with no free piece of 8 MiB: pthread_create with the default stack (or one of 8 MiB and more) is refused. */
int pthread_create(pthread_t *t,const pthread_attr_t *a,void *(*e)(void*),void *arg){
  static int (*real)(pthread_t*,const pthread_attr_t*,void*(*)(void*),void*);
  if(!real)real=dlsym(RTLD_NEXT,"pthread_create");
  size_t stack=8u<<20;if(a)pthread_attr_getstacksize(a,&stack);
  const char *v=getenv("H_NO_8MB");
  if(v&&atoi(v)&&stack>=(8u<<20)){LOG("pthread_create refused: stack %u KiB (simulated: no 8 MiB piece)",(unsigned)(stack>>10));return EAGAIN;}
  int r=real(t,a,e,arg);if(v&&atoi(v))LOG("pthread_create with %u KiB: %d",(unsigned)(stack>>10),r);return r;}
/* What the mods' runtime gives stock_thread.c. */
int xz_read_memory(uint32_t address,void *out,size_t n){memcpy(out,(void*)(uintptr_t)address,n);return 0;}
void xz_log(const char *m){LOG("mods log: %s",m);}
static int test_main(int argc,char **argv,char **envp){(void)envp;
  setvbuf(stderr,NULL,_IOLBF,0);t0=now();
  signal(SIGALRM,on_alarm);alarm(25);
  if(getenv("H_FIX")&&atoi(getenv("H_FIX"))){int r=xz_stock_thread_start();LOG("fix: xz_stock_thread_start() = %d",r);}
  if(argc<3){fprintf(stderr,"usage: rbp FILE SCENARIO [ARG] [MS]\n");_exit(2);}
  const char *scenario=argv[2];int arg=argc>3?atoi(argv[3]):0,ms=argc>4?atoi(argv[4]):0;
  R=memalign(4096,0x140e000);memset(R,0,0x140e000);
  F(0x34f64,void(*)(void*,int,void*))(R,0,&callback);
  memset(track,0,sizeof track);snprintf((char*)track,0x300,"%s",argv[1]);track[0x319]=3;track[0x318]=0;
  LOG("scenario %s arg %d ms %d file %s",scenario,arg,ms,argv[1]);
  pthread_t lt;struct late l={ms,0,arg};
  if(!strcmp(scenario,"cancel-during"))l.kind=1; /* from another thread, ms after load() begins */
  if(!strcmp(scenario,"jump-during"))l.kind=2;
  if(l.kind){pthread_attr_t sa;pthread_attr_init(&sa);pthread_attr_setstacksize(&sa,1<<20);pthread_create(&lt,&sa,later,&l);}
  int twice=!strcmp(scenario,"reload")||!strcmp(scenario,"reload-cancel");
  for(int pass=0;pass<(twice?2:1);pass++){
    double s=now();int r=F(0x34ba0,int(*)(void*,void*))(R,track);
    LOG("PcmReader::load returned %d after %.3f s",r,now()-s);ring("after load");
    if(r){_exit(3);}
    if(!strcmp(scenario,"cancel-after")||(pass==1&&!strcmp(scenario,"reload-cancel"))){LOG("cancel record device %d right after load returned",arg);cancel(arg,0);ring("after cancel");}
    if(!strcmp(scenario,"jump-after")){LOG("jumpPosition(%d) right after load returned",arg);F(0x34ef8,void(*)(void*,uint32_t))(R,(uint32_t)arg);}
    int a=timed_wait("first wait (no cancel check)",1,0,pass==0&&twice?30:12);
    if(a==99999){LOG("VERDICT hang in first wait");_exit(10);}
    if(a){LOG("VERDICT first wait ended with %d",a);_exit(0);}
    int b=timed_wait("second wait (cancel check)",1,1,12);
    if(b==99999){LOG("VERDICT hang in second wait");_exit(11);}
    LOG("pass %d: second wait %d",pass,b);
    if(twice&&pass==0){usleep(300000);ring("before reload");}
  }
  LOG("VERDICT loaded");_exit(0);
}
int __libc_start_main(int (*main)(int,char**,char**),int argc,char **argv,void (*init)(void),void (*fini)(void),void (*rtld_fini)(void),void *stack_end){
  (void)main;
  int (*real)(int (*)(int,char**,char**),int,char**,void (*)(void),void (*)(void),void (*)(void),void*)=dlsym(RTLD_NEXT,"__libc_start_main");
  return real(test_main,argc,argv,init,fini,rtld_fini,stack_end);
}
/* Slow stick: every fread of the player sleeps H_SLOW_MS first (LocalInputStream::read uses fread). */
size_t fread(void *p,size_t size,size_t n,FILE *f){
  static size_t (*real)(void*,size_t,size_t,FILE*);static int slow=-1;
  if(!real)real=dlsym(RTLD_NEXT,"fread");
  if(slow<0){const char *e=getenv("H_SLOW_MS");slow=e?atoi(e):0;}
  if(slow)usleep((useconds_t)slow*1000);
  return real(p,size,n,f);
}
