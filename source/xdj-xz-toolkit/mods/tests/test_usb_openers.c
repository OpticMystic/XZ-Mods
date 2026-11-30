/* GitHub #8, source-only: each USB slot's library opens on its own thread, so the worker's scan never waits behind an
   open. The real runtime scanner and openers; the media and a slow ("big") open are fixtures: an open of a big
   export waits at a gate until the test lets it go, and stops when the runtime cancels it.
   Scenarios: big stick first, big stick second, removal during an open, re-insert during an open, two big sticks.
   argv[1]: a folder with big0/, big1/ and small/, each holding PIONEER/rekordbox/export.pdb. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error USB openers require assertions
#endif
#include "../shell_media.h"
#include "../shell_library.h"
#include <assert.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
static struct xz_shmedia mounted[2];
static uint32_t clock_ms=1000;
static int gate_closed[2], inflight, max_inflight, cancelled_seen, real_opens;
static int fixture_time(struct timeval *t,void *unused) { uint32_t clock_now=__atomic_load_n(&clock_ms,__ATOMIC_SEQ_CST);
 (void)unused;t->tv_sec=clock_now/1000;t->tv_usec=(clock_now%1000)*1000;return 0;
}
static int fixture_refresh(const struct xz_shmedia_paths *paths,int slot,struct xz_shmedia_guard *guard,struct xz_shmedia *out) {
 (void)paths;*out=mounted[slot];guard->bound=*out;return !!out->mount_id;
}
static int fixture_open_cancellable(const char *path,size_t arena,const int *cancel,struct xz_shlib **out) {
 int g=strstr(path,"/big0/")?0:strstr(path,"/big1/")?1:-1;
 int now=__atomic_add_fetch(&inflight,1,__ATOMIC_SEQ_CST),seen=__atomic_load_n(&max_inflight,__ATOMIC_SEQ_CST);
 while(now>seen&&!__atomic_compare_exchange_n(&max_inflight,&seen,now,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)){}
 if(g>=0)while(__atomic_load_n(&gate_closed[g],__ATOMIC_ACQUIRE)){
  if(cancel&&__atomic_load_n(cancel,__ATOMIC_ACQUIRE)){
   __atomic_add_fetch(&cancelled_seen,1,__ATOMIC_SEQ_CST);__atomic_sub_fetch(&inflight,1,__ATOMIC_SEQ_CST);*out=NULL;return -1;
  }
  usleep(1000);
 }
 __atomic_add_fetch(&real_opens,1,__ATOMIC_SEQ_CST);
 int rc=xz_shlib_open_cancellable(path,arena,cancel,out);
 __atomic_sub_fetch(&inflight,1,__ATOMIC_SEQ_CST);
 return rc;
}
#define gettimeofday fixture_time
#define xz_shmedia_refresh fixture_refresh
#define xz_shlib_open_cancellable fixture_open_cancellable
#include "../shell_runtime.c"
#undef xz_shlib_open_cancellable
#undef xz_shmedia_refresh
#undef gettimeofday
void xz_log(const char *message){(void)message;}
int xz_read_memory(uint32_t address,void *out,size_t length){(void)address;(void)out;(void)length;return -1;}
int xz_usb_release_hidden(const char *point,unsigned long mount_id,unsigned long long dev){(void)point;(void)mount_id;(void)dev;return 0;}
void xz_extra_order_release(struct xz_extra_order *order){(void)order;}
int xz_native_four_mixer_order(void){return 0;}

#define LOAD(v) __atomic_load_n(&(v),__ATOMIC_SEQ_CST)
static const char *base;
static unsigned long next_mount=40;
static double wall_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e3+t.tv_nsec/1e6;}
static void plug(int slot,const char *which) {
 struct xz_shmedia *m=&mounted[slot];memset(m,0,sizeof *m);
 m->mount_id=++next_mount;m->root_inode=100+next_mount;m->attachment_inode=200+next_mount;m->root_device=(dev_t)(7+next_mount);
 snprintf(m->root,sizeof m->root,"%s/%s",base,which);
 snprintf(m->database,sizeof m->database,"%s/%s/PIONEER/rekordbox/export.pdb",base,which);
 snprintf(m->source,sizeof m->source,"/dev/sd%c1",(int)('a'+next_mount%20));
 assert(!stat(m->database,&m->file));
}
static void unplug(int slot){memset(&mounted[slot],0,sizeof mounted[slot]);}
/* One worker scan, as the worker runs it once a second; it must return at once whatever the openers do. */
static double worst_scan_ms;
static void scan(void){double t=wall_ms();__atomic_add_fetch(&clock_ms,1000,__ATOMIC_SEQ_CST);scan_usb();double took=wall_ms()-t;if(took>worst_scan_ms)worst_scan_ms=took;if(took>50)fprintf(stderr,"slow scan %.1f ms: status %d/%d libs %d/%d\n",took,usb[0].status,usb[1].status,!!usb[0].lib,!!usb[1].lib);}
static int status_of(int slot){pthread_mutex_lock(&mutex);int s=usb[slot].status;pthread_mutex_unlock(&mutex);return s;}
static enum xz_shell_device_status shown(int slot){
 pthread_mutex_lock(&mutex);fill_source();enum xz_shell_device_status s=source_model.device[slot].status;pthread_mutex_unlock(&mutex);return s;
}
/* Scans until the condition holds (real time for the openers to work), at most limit_ms. */
#define SCAN_UNTIL(cond,limit_ms) do{double t0_=wall_ms();while(!(cond)&&wall_ms()-t0_<(limit_ms)){usleep(20000);scan();}}while(0)
static int list_rows(int slot){
 struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=XZ_SHELL_CAT_TRACK;
 struct xz_shlib_list *l=NULL;if(xz_shlib_build(usb[slot].lib,&r,&l))return -1;int n=l->total;xz_shlib_list_free(l);return n;
}
static int idle_openers(void){pthread_mutex_lock(&open_lock);int idle=opener[0].job==OPEN_IDLE&&opener[1].job==OPEN_IDLE;pthread_mutex_unlock(&open_lock);return idle;}
static void reset(void){
 unplug(0);unplug(1);__atomic_store_n(&gate_closed[0],0,__ATOMIC_RELEASE);__atomic_store_n(&gate_closed[1],0,__ATOMIC_RELEASE);
 SCAN_UNTIL(idle_openers()&&!usb[0].lib&&!usb[1].lib,3000);
 assert(idle_openers()&&!usb[0].lib&&!usb[1].lib&&status_of(0)==USB_NONE&&status_of(1)==USB_NONE);
 drain_retired();__atomic_store_n(&max_inflight,0,__ATOMIC_SEQ_CST);
}
int main(int argc,char **argv) {
 assert(argc==2);base=argv[1];(void)&xz_shmedia_refresh;
 openers_start();assert(opener[0].created&&opener[1].created);
 /* 1. Big stick first: USB 1 opens (held at the gate) while USB 2's small stick comes READY and lists build. */
 __atomic_store_n(&gate_closed[0],1,__ATOMIC_RELEASE);
 plug(0,"big0");plug(1,"small");
 scan();
 assert(status_of(0)==USB_LOADING&&shown(0)==XZ_SHELL_DEVICE_LOADING&&"BIG_STICK_SHOWS_LOADING");
 SCAN_UNTIL(usb[1].lib,3000);
 assert(usb[1].lib&&status_of(1)==USB_READY&&shown(1)==XZ_SHELL_DEVICE_READY&&"SMALL_STICK_READY_WHILE_BIG_OPENS");
 assert(list_rows(1)==4&&status_of(0)==USB_LOADING&&!usb[0].lib);
 __atomic_store_n(&gate_closed[0],0,__ATOMIC_RELEASE);
 SCAN_UNTIL(usb[0].lib,15000);
 assert(usb[0].lib&&status_of(0)==USB_READY&&list_rows(0)>1000);
 puts("PASS big stick first: USB 1 LOADING while USB 2 is READY and lists build; USB 1 READY when its open ends");
 reset();
 /* 2. Big stick second: the ready stick keeps its library and lists while the big one opens. */
 plug(0,"small");scan();SCAN_UNTIL(usb[0].lib,3000);assert(usb[0].lib);
 struct xz_shlib *kept=usb[0].lib;uint32_t kept_gen=usb[0].generation;
 __atomic_store_n(&gate_closed[1],1,__ATOMIC_RELEASE);
 plug(1,"big1");scan();
 for(int i=0;i<5;i++)scan();
 assert(status_of(1)==USB_LOADING&&usb[0].lib==kept&&usb[0].generation==kept_gen&&list_rows(0)==4&&"READY_STICK_UNTOUCHED");
 __atomic_store_n(&gate_closed[1],0,__ATOMIC_RELEASE);
 SCAN_UNTIL(usb[1].lib,15000);assert(usb[1].lib&&status_of(1)==USB_READY&&usb[0].lib==kept);
 puts("PASS big stick second: USB 2 LOADING, USB 1 keeps its library and lists; USB 2 READY when its open ends");
 reset();
 /* 3. Removal during an open: noticed at the next scan (NOT CONNECTED at once), the open is abandoned. */
 __atomic_store_n(&gate_closed[0],1,__ATOMIC_RELEASE);
 plug(0,"big0");scan();SCAN_UNTIL(LOAD(inflight)==1,2000);assert(status_of(0)==USB_LOADING&&LOAD(inflight)==1);
 int before=LOAD(cancelled_seen);
 unplug(0);scan();
 assert(status_of(0)==USB_NONE&&shown(0)==XZ_SHELL_DEVICE_NOT_CONNECTED&&!usb[0].lib&&"REMOVAL_NOTICED_AT_NEXT_SCAN");
 SCAN_UNTIL(idle_openers(),2000);
 assert(idle_openers()&&cancelled_seen==before+1&&inflight==0&&"OPEN_ABANDONED_WHEN_STICK_LEFT");
 puts("PASS removal during an open: NOT CONNECTED at the next scan, the open abandoned at once");
 reset();
 /* 4. Re-insert during an open: the old mount's open is abandoned, the new mount opens and comes READY. */
 __atomic_store_n(&gate_closed[0],1,__ATOMIC_RELEASE);
 plug(0,"big0");scan();SCAN_UNTIL(LOAD(inflight)==1,2000);
 before=LOAD(cancelled_seen);int opens_before=LOAD(real_opens);
 plug(0,"big0");scan(); /* the same stick, a new mount */
 uint32_t new_gen=__atomic_load_n(&media_published[0],__ATOMIC_ACQUIRE);
 SCAN_UNTIL(LOAD(cancelled_seen)==before+1&&LOAD(inflight)==1,3000);
 assert(LOAD(cancelled_seen)==before+1&&status_of(0)==USB_LOADING&&"OLD_MOUNT_ABANDONED_NEW_ONE_OPENING");
 __atomic_store_n(&gate_closed[0],0,__ATOMIC_RELEASE);
 SCAN_UNTIL(usb[0].lib,15000);
 assert(usb[0].lib&&usb[0].generation==new_gen&&real_opens==opens_before+1&&status_of(0)==USB_READY);
 puts("PASS re-insert during an open: the old mount's open abandoned, the new mount READY");
 reset();
 /* 5. Two big sticks: both open at the same time on their own threads, both READY. */
 __atomic_store_n(&gate_closed[0],1,__ATOMIC_RELEASE);__atomic_store_n(&gate_closed[1],1,__ATOMIC_RELEASE);
 plug(0,"big0");plug(1,"big1");scan();
 SCAN_UNTIL(LOAD(inflight)==2,2000);
 assert(LOAD(inflight)==2&&status_of(0)==USB_LOADING&&status_of(1)==USB_LOADING&&"BOTH_OPEN_AT_ONCE");
 __atomic_store_n(&gate_closed[0],0,__ATOMIC_RELEASE);__atomic_store_n(&gate_closed[1],0,__ATOMIC_RELEASE);
 SCAN_UNTIL(usb[0].lib&&usb[1].lib,20000);
 assert(usb[0].lib&&usb[1].lib&&max_inflight==2&&list_rows(0)>1000&&list_rows(1)>1000);
 puts("PASS two big sticks: both open at once on their own threads, both READY");
 printf("worst worker scan while openers worked: %.1f ms\n",worst_scan_ms);
 assert(worst_scan_ms<250&&"SCAN_NEVER_WAITS_BEHIND_AN_OPEN");
 reset();
 openers_stop();
 for(int s=0;s<2;s++){analysis_drop(s);xz_shpl_free(&edits[s]);}
 drain_retired();
 puts("PASS USB openers: no scan waits behind an open");
 return 0;
}
