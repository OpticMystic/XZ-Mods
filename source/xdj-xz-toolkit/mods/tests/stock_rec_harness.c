/* SPDX-License-Identifier: MIT */
/* Runs the player's own MASTER REC (firmware 1.26: mixerengine::WavWriter with its thread and Compressor) inside the real
 * rbp under qemu-arm, with the unit's libraries. Not built by build.py. Set up as tests/stock_load_harness.c says, then
 *   zig cc -target arm-linux-gnueabi.2.13 -mcpu=cortex_a9 -O1 -shared -fPIC -o /r/rec.so tests/stock_rec_harness.c \
 *       rec_rescue.c rec_flush.c -I. -ldl -lpthread -lm -Wl,-T,xz-relocations.ld
 *   chroot /r /bin/sh -c "LD_PRELOAD=/rec.so /rbp FOLDER SECONDS SPLIT_SECONDS [REALTIME [STALL_AFTER_WRITES STALL_MS]]"
 * It records a sawtooth of SECONDS into FOLDER (as fast as the recorder takes it, or at the speed of audio with
 * REALTIME 1), with a new file every SPLIT_SECONDS (0: the player's own three hours), and prints every word the
 * recorder says to its listener: 2 started, 3 stopped, 4 new file, -2 no room left, -4 a write failed.
 * H_KILL=1 ends the process by a kill while it records, which leaves RECTMP.WAV as a power cut does (as far as the
 * player goes). H_FIX=1 starts rec_rescue.c first. tests/stock_rec_check.py FOLDER reads the files back.
 * H_FLUSH_MS=n flushes the file being recorded every n ms with rec_flush.c (40 s at the speed of audio with a new
 * file every 15 s and H_FLUSH_MS=200: about 198 flushes, no error, the three files follow each other without a gap).
 * H_SERVICE=1 starts rec_flush.c's own thread as the player does (pieces, and a flush every ten seconds); H_GONE=n takes the file's name
 * away after n seconds, as a pulled stick does. H_OUT=1: a deck
 * is without stems all the time, so the recording waits three seconds of every interval and no longer.
 * H_WATCH=1 runs the lap count of recorder_state.c on the ring's real indices: with a write that stalls 30 s
 * (arguments 60 0 1 50 30000) one lap, and the file has two jumps; with 15 s none, and none. With H_FLUSH_MS=1000 as well the flusher stands
 * still in fsync for the 30 s (the harness holds fsync back while the write stalls) and the watch, another thread, still
 * reports the one lap.
 * The rescue: H_KILL=1 for 12 s, then again without H_KILL: with H_FIX=0 only the new REC001.WAV is left, with H_FIX=1
 * also RECOVERED01.WAV with the 12 s. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define F(addr, type) ((type)(uintptr_t)(addr))
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static double t0;
#define LOG(...) do{fprintf(stderr,"[%7.3f] ",now()-t0);fprintf(stderr,__VA_ARGS__);fputc('\n',stderr);}while(0)
static unsigned char *W;
static uint32_t w(uint32_t off){uint32_t v;memcpy(&v,W+off,4);return v;}
static volatile int last_code=999,codes;static volatile int new_files;
/* The recorder's listener: slot 14 (+0x38) is (this, code, text). 2 started, 3 stopped, 4 new file; negative: -2 no room, -3 ring full, -4 write error. */
static int listen(void *self,int code,const char *text){(void)self;last_code=code;codes++;if(code==4)__sync_fetch_and_add(&new_files,1);
  LOG("recorder says %d %s",code,(uintptr_t)text>0x10000?text:"");return 0;}
static int other(void){return 0;}
static void *vtable[24];
static struct { void **v; } listener={vtable};
static void *message(int kind,int a){
  void *m=F(0xe93c,void*(*)(unsigned))(40); /* the player's operator new */
  F(0x3540f8,void(*)(void*,int,int,int,void*))(m,0x1234,0,0,NULL);
  uint32_t *p=m;p[0]=0x3b6b38;p[6]=(uint32_t)kind;p[7]=(uint32_t)a;p[8]=0;p[9]=0;return m;}
static void post(int kind){F(0x3ca08,int(*)(void*,void*))(W+0x3c,message(kind,0));}
static volatile int stalling;
static int slow_after=-1,slow_ms,writes;
size_t fwrite(const void *p,size_t size,size_t n,FILE *f){
  static size_t (*real)(const void*,size_t,size_t,FILE*);if(!real)real=dlsym(RTLD_NEXT,"fwrite");
  if(f!=stderr&&f!=stdout){writes++;if(slow_after>=0&&writes>slow_after&&slow_ms){LOG("fwrite %d stalls for %d ms",writes,slow_ms);stalling=1;usleep((useconds_t)slow_ms*1000);stalling=0;slow_after=-1;}}
  return real(p,size,n,f);}
/* What the mods' runtime gives rec_rescue.c: its log, guarded reads and the entry hook (as runtime.c xz_hook_arm). */
#include <sys/mman.h>
extern int xz_rec_rescue_start(void);
int xz_read_memory(uint32_t address,void *out,size_t n){memcpy(out,(void*)(uintptr_t)address,n);return 0;}
void xz_log(const char *m){LOG("mods log: %s",m);}
void xz_shell_runtime_notice(const char *text){LOG("notice on the screen: %s",text);}
int xz_hook_arm(uint32_t address,const unsigned char expected[8],void *replacement,void **original){
  if(memcmp((void*)(uintptr_t)address,expected,8))return -1;
  uint32_t *tr=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);if(tr==MAP_FAILED)return -1;
  memcpy(tr,expected,8);tr[2]=0xe51ff004;tr[3]=address+8;__builtin___clear_cache((char*)tr,(char*)tr+16);
  if(mprotect(tr,4096,PROT_READ|PROT_EXEC))return -1;
  uintptr_t page=address&~(uintptr_t)4095;if(mprotect((void*)page,8192,PROT_READ|PROT_WRITE|PROT_EXEC))return -1;
  uint32_t patch[2]={0xe51ff004,(uint32_t)(uintptr_t)replacement};*original=tr;memcpy((void*)(uintptr_t)address,patch,8);
  __builtin___clear_cache((char*)(uintptr_t)address,(char*)(uintptr_t)address+8);return 0;}
/* rec_flush.c against the running recorder: the file is flushed every H_FLUSH_MS, as its thread does every 10 s. */
extern int xz_rec_flush_file(const char *path);
static char flush_path[512];static volatile int flush_stop,flushes,flush_errors,flush_longest_us;
static void *flush_loop(void *x){int ms=atoi((const char*)x);
  while(!flush_stop){usleep((useconds_t)ms*1000);double b=now();int r=xz_rec_flush_file(flush_path);int us=(int)((now()-b)*1e6);
    if(r&&r!=-ENOENT&&!flush_errors)LOG("first flush error %d on %s",r,flush_path);
    if(r&&r!=-ENOENT)flush_errors++;else if(!r)flushes++;if(us>flush_longest_us)flush_longest_us=us;}
  return NULL;}
/* What recorder_state.c says of the recorder, from the harness's own object: a new generation with every new file. */
#include "../recorder_state.h"
extern void xz_rec_flush_service(void);
static char service_folder[200];
int xz_oc_stems_out(void){return getenv("H_OUT")!=NULL;}
int xz_recorder_state(struct xz_recorder_state *out){
  memset(out,0,sizeof *out);if(!service_folder[0])return -1;
  out->known=1;out->recording=W[0x94]!=0;out->generation=1u+(uint32_t)new_files;
  if(out->recording)snprintf(out->file,sizeof out->file,"%s/REC%03u.WAV",service_folder,(unsigned)w(0xa8));
  return 0;}
uint32_t xz_recorder_lapped(uint32_t generation,uint32_t *at){(void)generation;*at=0;return 0;}
/* lap watch: the arithmetic of recorder_state.c on the real ring indices (Compressor +8 read, +0xc write), twice a second */
static volatile int watch_stop;
static void *lap_watch(void *x){(void)x;uint32_t comp=w(0x84);int32_t lr=0,lw=0;long long ahead=0;int seen=0,laps=0;
  while(!watch_stop){int32_t r,wr;memcpy(&r,(void*)(uintptr_t)(comp+8),4);memcpy(&wr,(void*)(uintptr_t)(comp+12),4);
    long long back=(((long long)wr-r)%1000000+1000000)%1000000;
    if(!seen){seen=1;ahead=back;}else{long long put=(((long long)wr-lw)%1000000+1000000)%1000000,taken=(((long long)r-lr)%1000000+1000000)%1000000;
      ahead+=put-taken;if(ahead>=1000000){laps++;uint32_t written=w(0x7c);LOG("lap watch: the ring is lapped (%d), %.2f s into the file",laps,written/44100.0);ahead=back;}else if(ahead<0)ahead=back;}
    lr=r;lw=wr;usleep(500000);}
  LOG("lap watch: %d laps seen",laps);return NULL;}
/* A stick that stands still does so for everybody: while the recorder's write stalls, fsync of the same file waits too. */
int fsync(int fd){static int (*real)(int);if(!real)real=dlsym(RTLD_NEXT,"fsync");while(stalling)usleep(10000);return real(fd);}
static void on_alarm(int s){(void)s;static const char m[]="VERDICT harness timeout\n";if(write(2,m,sizeof m-1)){}_exit(12);}
static int test_main(int argc,char **argv,char **envp){(void)envp;
  setvbuf(stderr,NULL,_IOLBF,0);t0=now();signal(SIGALRM,on_alarm);
  if(argc<4){fprintf(stderr,"usage: rbp DIR SECONDS SPLIT_SECONDS [realtime] [stall_after_writes stall_ms] \n");_exit(2);}
  double seconds=atof(argv[2]);int split=atoi(argv[3]),realtime=argc>4&&atoi(argv[4]);
  if(argc>6){slow_after=atoi(argv[5]);slow_ms=atoi(argv[6]);}
  alarm((unsigned)(seconds*(realtime?1.3:1)+120));
  if(getenv("H_FIX")&&atoi(getenv("H_FIX"))){int r=xz_rec_rescue_start();LOG("fix: xz_rec_rescue_start() = %d",r);}
  for(int i=0;i<24;i++)vtable[i]=(void*)other;vtable[14]=(void*)listen;
  W=F(0xe93c,void*(*)(unsigned))(0x140);
  F(0x7d610,void(*)(void*))(W);
  memcpy(W+0xa0,&(void*){&listener},4);
  uint32_t limit;memcpy(&limit,(void*)0x10e9ff0,4);
  LOG("stock: a new file every %u frames (%.1f s), room kept free %llu bytes",limit,limit/44100.0,(unsigned long long)w(0xb0)|((unsigned long long)w(0xb4)<<32));
  if(split>0){limit=(uint32_t)split*44100u;memcpy((void*)0x10e9ff0,&limit,4);LOG("for this run: a new file every %d s",split);}
  /* the folder: juce::String at +0x88 */
  void *s[1];F(0x3486d0,void(*)(void*,const char*))(s,argv[1]);F(0x348594,void*(*)(void*,void*))(W+0x88,s);
  W[0x136]=0;
  post(0);usleep(300000);
  LOG("after prepare: state %u can record %u error %u file number %u, free %llu",w(0x98),W[0x95],W[0x135],w(0xa8),(unsigned long long)w(0xb8)|((unsigned long long)w(0xbc)<<32));
  post(1);usleep(300000);
  if(getenv("H_WATCH")){pthread_t wt;pthread_create(&wt,NULL,lap_watch,NULL);}
  if(getenv("H_SERVICE")){snprintf(service_folder,sizeof service_folder,"%s",argv[1]);xz_rec_flush_service();}
  int gone=getenv("H_GONE")?atoi(getenv("H_GONE")):0;
  if(getenv("H_FLUSH_MS")){pthread_t ft;snprintf(flush_path,sizeof flush_path,"%s/RECTMP.WAV",argv[1]);pthread_create(&ft,NULL,flush_loop,getenv("H_FLUSH_MS"));}
  LOG("after start: recording %u state %u",W[0x94],w(0x98));
  if(!W[0x94]){LOG("VERDICT did not start");_exit(3);}
  /* the audio thread: 64 frames at a time; a sawtooth that never repeats within a file, well below the limiter */
  static float block[64][2];uint64_t frame=0,total=(uint64_t)(seconds*44100);double begin=now();
  uint32_t compressor=w(0x84);
  while(frame<total&&W[0x94]){
    if(gone&&now()-begin>gone){char name[300];snprintf(name,sizeof name,"%s/RECTMP.WAV",argv[1]);LOG("the file's name goes: %d",unlink(name));gone=0;}
    for(int i=0;i<64;i++,frame++){float v=(float)((frame%20011u)/20011.0*0.2-0.1);block[i][0]=v;block[i][1]=-v;}
    F(0x7dce0,int(*)(void*,void*,int))(W,block,64);
    F(0x27144,void(*)(void*))(W+0x3c); /* as the audio thread: hand the pooled messages over */
    if(realtime){double due=begin+frame/44100.0,n=now();if(due>n)usleep((useconds_t)((due-n)*1e6));}
    else{uint32_t backlog;memcpy(&backlog,(void*)(uintptr_t)(compressor+16),4);if(backlog>200000u)usleep(2000);}
  }
  LOG("fed %llu frames (%.1f s of audio) in %.1f s; recording %u",(unsigned long long)frame,frame/44100.0,now()-begin,W[0x94]);
  if(getenv("H_FLUSH_MS")){flush_stop=1;LOG("flushed %d times while it recorded, %d errors, the longest %d us",flushes,flush_errors,flush_longest_us);}
  if(getenv("H_WATCH")){watch_stop=1;usleep(600000);}
  if(getenv("H_KILL")){LOG("VERDICT killed while recording (power loss as far as the player goes)");kill(getpid(),SIGKILL);}
  if(W[0x94]){post(2);for(int i=0;i<1000&&last_code!=3&&last_code>-1;i++)usleep(10000);}
  usleep(getenv("H_SERVICE")?1500000:300000); /* its last word on the recording */
  LOG("VERDICT ended: last word of the recorder %d, %d words",last_code,codes);_exit(0);
}
int __libc_start_main(int (*main)(int,char**,char**),int argc,char **argv,void (*init)(void),void (*fini)(void),void (*rtld_fini)(void),void *stack_end){
  (void)main;
  int (*real)(int (*)(int,char**,char**),int,char**,void (*)(void),void (*)(void),void (*)(void),void*)=dlsym(RTLD_NEXT,"__libc_start_main");
  return real(test_main,argc,argv,init,fini,rtld_fini,stack_end);
}
