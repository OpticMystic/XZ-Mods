/* SPDX-License-Identifier: MIT */
/* Device Library Plus in MODERN, through the real runtime scanner and library openers (shell_runtime.c); only the
   mounts are fixtures. argv[1]: a folder of generated sticks (onelib/make_pair.py): export/ (Device Library only),
   same/, more/ (Plus lists 500 tracks the export lacks), alone/ (Plus only), wrongkey/ (a Plus file that does not
   unlock). Checks: the export's library comes READY first and alone; the same-tracks stick keeps that very library;
   the merged library replaces it once; decks 1/2 refuse a Plus-only row with words, take an export row, and decks
   3/4 resolve a Plus-only row to its file; a rewritten export (stock writes HISTORY) is not checked again; a Plus
   check stops when the stick leaves; a broken Plus file leaves the export's library alone. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error requires assertions
#endif
#include "../shell_media.h"
#include "../shell_library.h"
#include "../onelib/onelib.h"
#include "../plus_rows.h"
#include <assert.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
static struct xz_shmedia mounted[2];
static uint32_t clock_ms=1000;
static int plus_reads, plus_gate, plus_gate_cancelled;
static int fixture_time(struct timeval *t,void *unused) { uint32_t clock_now=__atomic_load_n(&clock_ms,__ATOMIC_SEQ_CST);
 (void)unused;t->tv_sec=clock_now/1000;t->tv_usec=(clock_now%1000)*1000;return 0;
}
static int fixture_refresh(const struct xz_shmedia_paths *paths,int slot,struct xz_shmedia_guard *guard,struct xz_shmedia *out) {
 (void)paths;*out=mounted[slot];guard->bound=*out;return !!out->mount_id;
}
static int fixture_plus_read(const char *path, const int *cancel, struct xz_shlib_plus **out, struct xz_shlib_plus_info *info) {
 __atomic_add_fetch(&plus_reads,1,__ATOMIC_SEQ_CST);
 while(__atomic_load_n(&plus_gate,__ATOMIC_ACQUIRE)){
  if(cancel&&__atomic_load_n(cancel,__ATOMIC_ACQUIRE)){
   __atomic_add_fetch(&plus_gate_cancelled,1,__ATOMIC_SEQ_CST);*out=NULL;if(info)memset(info,0,sizeof *info);return XZ_OL_CANCELLED;
  }
  usleep(1000);
 }
 return xz_shlib_plus_read(path,cancel,out,info);
}
#define gettimeofday fixture_time
#define xz_shmedia_refresh fixture_refresh
#define xz_shlib_plus_read fixture_plus_read
#include "../shell_runtime.c"
#undef xz_shlib_plus_read
#undef xz_shmedia_refresh
#undef gettimeofday
void xz_log(const char *message){(void)message;}
/* The database seam (plus_rows_hook.c) is ARM-only; its readiness is the test's to set. */
static int seam_up;
int xz_plus_seam_ready(void){return __atomic_load_n(&seam_up,__ATOMIC_ACQUIRE);}
/* The row stock would be given for (slot, id): path and numbers as MODERN's library has them. */
static int row_is(int slot,uint32_t id,const struct xz_shlib *lib) {
 struct xz_plus_answer an;const struct xz_shlib_track *t=xz_shlib_track(lib,id);
 if(!t||xz_plus_rows_find(XZ_PLUS_T_CONTENT,slot,id,&an))return 0;
 const char *p=xz_shlib_text(lib,t->file_path);size_t i=0;
 for(;p[i];i++)if(an.path[i]!=(uint16_t)(unsigned char)p[i])return 0;
 return an.path[i]==0&&an.ints[XZ_PLUS_COL_TEMPO]==t->bpm_x100&&an.ints[XZ_PLUS_COL_SECONDS]==t->duration_ms/1000u&&
        an.ints[XZ_PLUS_COL_FILE_TYPE]==1&&an.ints[XZ_PLUS_COL_ANALYSED]==XZ_PLUS_ANALYSED&&an.slot==slot;
}
int xz_read_memory(uint32_t address,void *out,size_t length){(void)address;(void)out;(void)length;return -1;}
int xz_usb_release_hidden(const char *point,unsigned long mount_id,unsigned long long dev){(void)point;(void)mount_id;(void)dev;return 0;}
void xz_extra_order_release(struct xz_extra_order *order){(void)order;}
int xz_native_four_mixer_order(void){return 0;}
void xz_native_skin_request_repaint(void){}
unsigned xz_native_browse_mode(void){return 0;}
int xz_extra_deck_input(const struct xz_extra_deck_event *event){(void)event;return 0;}
void xz_extra_order_retain(struct xz_extra_order *order){(void)order;}
int xz_extra_order_matches(const struct xz_extra_order *order,int source,uint64_t media_generation,uint32_t row,uint32_t track_id){(void)order;(void)source;(void)media_generation;(void)row;(void)track_id;return 0;}

#define LOAD(v) __atomic_load_n(&(v),__ATOMIC_SEQ_CST)
static const char *base;
static unsigned long next_mount=40;
static double wall_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e3+t.tv_nsec/1e6;}
/* As xz_shmedia_candidate fills it: export.pdb first, else Plus as the database; Plus and its WAL beside it. */
static void plug(int slot,const char *which) {
 struct xz_shmedia *m=&mounted[slot];memset(m,0,sizeof *m);
 m->mount_id=++next_mount;m->root_inode=100+next_mount;m->attachment_inode=200+next_mount;m->root_device=(dev_t)(7+next_mount);
 snprintf(m->root,sizeof m->root,"%s/%s",base,which);
 snprintf(m->source,sizeof m->source,"/dev/sd%c1",(int)('a'+next_mount%20));
 char wal[1100];
 snprintf(m->plus,sizeof m->plus,"%s/%s/PIONEER/rekordbox/exportLibrary.db",base,which);
 if(stat(m->plus,&m->plus_file))m->plus[0]=0;
 else{snprintf(wal,sizeof wal,"%s-wal",m->plus);if(stat(wal,&m->plus_wal))memset(&m->plus_wal,0,sizeof m->plus_wal);}
 snprintf(m->database,sizeof m->database,"%s/%s/PIONEER/rekordbox/export.pdb",base,which);
 if(stat(m->database,&m->file)){assert(m->plus[0]);memcpy(m->database,m->plus,sizeof m->database);m->file=m->plus_file;}
}
static void unplug(int slot){memset(&mounted[slot],0,sizeof mounted[slot]);}
static void scan(void){__atomic_add_fetch(&clock_ms,1000,__ATOMIC_SEQ_CST);scan_usb();}
#define SCAN_UNTIL(cond,limit_ms) do{double t0_=wall_ms();while(!(cond)&&wall_ms()-t0_<(limit_ms)){usleep(20000);scan();}}while(0)
static int status_of(int slot){pthread_mutex_lock(&mutex);int s=usb[slot].status;pthread_mutex_unlock(&mutex);return s;}
static struct xz_shlib *lib_of(int slot){pthread_mutex_lock(&mutex);struct xz_shlib *l=usb[slot].lib;pthread_mutex_unlock(&mutex);return l;}
static int plus_state(int slot){int s;uint32_t a,b,c;plus_status(slot,&s,&a,&b,&c);return s;}
static int list_rows(int slot){
 struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=XZ_SHELL_CAT_TRACK;
 struct xz_shlib_list *l=NULL;if(xz_shlib_build(usb[slot].lib,&r,&l))return -1;int n=l->total;xz_shlib_list_free(l);return n;
}
static int idle_openers(void){pthread_mutex_lock(&open_lock);int idle=opener[0].job==OPEN_IDLE&&opener[1].job==OPEN_IDLE;pthread_mutex_unlock(&open_lock);return idle;}
static int plus_settled(int slot){int s=plus_state(slot);return s!=PLUS_CHECKING;}
static void reset(void){
 unplug(0);unplug(1);__atomic_store_n(&plus_gate,0,__ATOMIC_RELEASE);
 SCAN_UNTIL(idle_openers()&&!usb[0].lib&&!usb[1].lib&&plus_settled(0)&&plus_settled(1),5000);
 assert(idle_openers()&&!usb[0].lib&&!usb[1].lib);
 drain_retired();
}
/* LOAD from the browsed stick to deck (0..1), as the shell's action arrives; returns the notice it left ("" none) and
   whether a load was queued. */
static int load(int slot,int deck,uint32_t id,char *notice,size_t cap) {
 pthread_mutex_lock(&mutex);
 browse_source=slot;model.capabilities|=XZ_SHELL_CAP_LOAD;model.deck[deck].caps_off&=~XZ_SHELL_CAP_LOAD;
 notice_text[0]=0;unsigned before=queue.count;
 struct xz_shell_action a;memset(&a,0,sizeof a);a.kind=XZ_SHELL_ACT_LOAD;a.deck=deck;a.id=(int32_t)id;a.value=1;
 execute_locked(&a,1,1000);
 int queued=queue.count>before;
 snprintf(notice,cap,"%s",notice_text);
 xz_shrt_queue_drop_source(&queue,(uint8_t)(2+slot));
 pthread_mutex_unlock(&mutex);
 return queued;
}
int main(int argc,char **argv) {
 assert(argc==2);base=argv[1];(void)&xz_shmedia_refresh;
 openers_start();assert(opener[0].created&&opener[1].created);
 char notice[80];
 /* 1. Device Library only: the export alone, no Plus work. */
 plug(0,"export");scan();SCAN_UNTIL(usb[0].lib,5000);
 assert(usb[0].lib&&status_of(0)==USB_READY&&list_rows(0)==300&&plus_state(0)==PLUS_NONE&&LOAD(plus_reads)==0);
 puts("PASS Device Library only: READY, 300 tracks, Device Library Plus never read");
 reset();
 /* 2. Both, the same tracks: READY with the export's library; the check finds nothing; that very library stays. */
 plug(0,"same");scan();SCAN_UNTIL(usb[0].lib,5000);
 struct xz_shlib *first=lib_of(0);assert(first&&list_rows(0)==300);
 SCAN_UNTIL(plus_state(0)==PLUS_SAME,15000);
 for(int i=0;i<5;i++)scan();
 assert(plus_state(0)==PLUS_SAME&&lib_of(0)==first&&list_rows(0)==300&&xz_shlib_plus_count(first)==0);
 int reads=LOAD(plus_reads);
 /* the same stick again (a new mount): opened again, the verdict holds, Plus is not read again */
 plug(0,"same");scan();SCAN_UNTIL(lib_of(0)!=first&&lib_of(0)&&status_of(0)==USB_READY,5000);
 assert(lib_of(0)!=first&&list_rows(0)==300&&LOAD(plus_reads)==reads&&plus_state(0)==PLUS_SAME);
 puts("PASS both, same tracks: READY at the export's open, the same library kept after the check; the stick plugged again is not checked again");
 reset();
 /* 3. Both, different tracks: the export first, then the merged library (800 rows) on the same mount. */
 plug(0,"more");scan();SCAN_UNTIL(usb[0].lib,5000);
 first=lib_of(0);assert(first&&xz_shlib_plus_count(first)==0);
 /* MODERN's analysis index of the stick (waveform, grid and cues of decks 1-4), built from the export's 300 rows */
 analysis_build(0,"test");assert(analysis[0].index&&xz_shana_count(analysis[0].index)==300);
 uint32_t generation=usb[0].generation;
 SCAN_UNTIL(lib_of(0)!=first&&lib_of(0),20000);
 struct xz_shlib *merged=lib_of(0);
 assert(merged&&status_of(0)==USB_READY&&list_rows(0)==800&&xz_shlib_plus_count(merged)==500&&plus_state(0)==PLUS_MERGED);
 assert(usb[0].generation==generation&&"THE_SAME_MOUNT");
 /* the merged library replaced the export's: an index of the 300 export rows is not kept (the Plus-only tracks had no
    waveform, grid or cues on any deck); the next build holds all 800 */
 assert(!analysis[0].index||xz_shana_count(analysis[0].index)==800);
 analysis_build(0,"test");assert(analysis[0].index&&xz_shana_count(analysis[0].index)==800&&analysis[0].tracks==800);
 puts("PASS the analysis index follows the merged library: 300 export rows, then 800 once Device Library Plus is merged");
 /* loads: an export row on deck 1 is queued; a Plus-only row is given to stock's database seam and queued on deck 1 and
    deck 2 (refused with words only while the seam is not armed); deck 3 resolves the Plus row */
 uint32_t export_id=1,plus_id=XZ_SHLIB_PLUS_BASE+700+7;
 assert(xz_shlib_track(merged,export_id)&&xz_shlib_track(merged,plus_id));
 assert(load(0,0,export_id,notice,sizeof notice)==1&&!notice[0]);
 assert(load(0,0,plus_id,notice,sizeof notice)==0&&!strcmp(notice,PLUS_ONLY_NOTICE)&&!row_is(0,plus_id,merged));
 printf("PASS seam not armed: deck 1 refuses a Device Library Plus track with words: \"%s\"\n",notice);
 __atomic_store_n(&seam_up,1,__ATOMIC_RELEASE);
 assert(load(0,0,plus_id,notice,sizeof notice)==1&&!notice[0]&&row_is(0,plus_id,merged));
 assert(load(0,1,plus_id+1,notice,sizeof notice)==1&&!notice[0]&&row_is(0,plus_id+1,merged));
 assert(load(0,0,export_id,notice,sizeof notice)==1&&!notice[0]);
 puts("PASS decks 1 and 2 load Device Library Plus tracks: each row is given to stock first (path, BPM, length, file type), then the LOAD is queued");
 struct xz_extra_track resolved;
 assert(!xz_extra_resolve_track(1,plus_id,&resolved)&&strstr(resolved.path,"/Contents/")&&strstr(resolved.path,"Track ")&&resolved.track_id==plus_id);
 assert(!xz_extra_resolve_track(1,export_id,&resolved));
 printf("PASS decks 3/4 resolve a Device Library Plus track to its file (%s)\n",strrchr(resolved.path,'/')?"path ok":"?");
 reads=LOAD(plus_reads);
 plug(0,"more");scan();SCAN_UNTIL(lib_of(0)&&lib_of(0)!=merged&&xz_shlib_plus_count(lib_of(0))==500,20000);
 assert(xz_shlib_plus_count(lib_of(0))==500&&list_rows(0)==800&&LOAD(plus_reads)==reads+1&&opener[0].cache.verdict==0);
 puts("PASS both, different tracks: READY with the export's 300, then 800 once each; plugged again, read again (Plus tracks are not kept), 800 again");
 reset();
 assert(xz_plus_rows_count()==0);
 puts("PASS the stick leaves: the rows given to stock for it go");
 /* 4. Plus only: Plus is the stick's library. */
 plug(1,"alone");scan();SCAN_UNTIL(usb[1].lib,15000);
 assert(usb[1].lib&&status_of(1)==USB_READY&&list_rows(1)==400&&xz_shlib_plus_count(usb[1].lib)==400&&plus_state(1)==PLUS_ALONE);
 assert(load(1,0,XZ_SHLIB_PLUS_BASE+1+7,notice,sizeof notice)==1&&!notice[0]&&row_is(1,XZ_SHLIB_PLUS_BASE+1+7,usb[1].lib));
 puts("PASS Device Library Plus only: READY, 400 tracks, deck 1 loads them (row given to stock for USB 2)");
 reset();
 /* 5. A Plus file that does not unlock: the export's library stays, the failure is kept (no retry until it changes). */
 plug(0,"wrongkey");scan();SCAN_UNTIL(usb[0].lib,5000);first=lib_of(0);
 SCAN_UNTIL(plus_state(0)<0,15000);
 for(int i=0;i<3;i++)scan();
 assert(plus_state(0)==XZ_OL_LOCKED&&lib_of(0)==first&&list_rows(0)==300);
 reads=LOAD(plus_reads);plug(0,"wrongkey");scan();SCAN_UNTIL(lib_of(0)!=first&&lib_of(0),5000);
 for(int i=0;i<3;i++)scan();
 assert(LOAD(plus_reads)==reads&&list_rows(0)==300);
 puts("PASS wrong key: the export's 300 tracks stay, Plus reported locked and not retried until it changes");
 reset();
 /* 6. The stick leaves during the Plus check: the check stops, nothing is installed afterwards. */
 __atomic_store_n(&plus_gate,1,__ATOMIC_RELEASE);
 for(int s=0;s<2;s++)plus_cache_drop(&opener[s].cache);
 plug(0,"more");scan();SCAN_UNTIL(usb[0].lib&&plus_state(0)==PLUS_CHECKING,5000);
 assert(usb[0].lib&&plus_state(0)==PLUS_CHECKING);
 int stopped=LOAD(plus_gate_cancelled);
 unplug(0);scan();
 SCAN_UNTIL(LOAD(plus_gate_cancelled)==stopped+1,3000);
 for(int i=0;i<3;i++)scan();
 assert(LOAD(plus_gate_cancelled)==stopped+1&&!usb[0].lib&&status_of(0)==USB_NONE);
 puts("PASS removal during the Plus check: the check stops, nothing installed");
 reset();
 /* 7. Stock rewrites the export while the Plus check runs (it does right after a stick mounts, unit r177): the check goes
    on and the merged library is installed for the rewritten export. */
 __atomic_store_n(&plus_gate,1,__ATOMIC_RELEASE);
 for(int s=0;s<2;s++)plus_cache_drop(&opener[s].cache);
 plug(0,"more");scan();SCAN_UNTIL(usb[0].lib&&plus_state(0)==PLUS_CHECKING,5000);
 assert(usb[0].lib&&plus_state(0)==PLUS_CHECKING);
 {
  struct timespec times[2]={{2000000000,0},{2000000000,0}};
  assert(!utimensat(AT_FDCWD,mounted[0].database,times,0)&&!stat(mounted[0].database,&mounted[0].file));
 }
 for(int i=0;i<3;i++)scan();
 __atomic_store_n(&plus_gate,0,__ATOMIC_RELEASE);
 SCAN_UNTIL(lib_of(0)&&xz_shlib_plus_count(lib_of(0))==500,20000);
 assert(xz_shlib_plus_count(lib_of(0))==500&&list_rows(0)==800&&plus_state(0)==PLUS_MERGED&&status_of(0)==USB_READY);
 puts("PASS export rewritten during the Plus check: the check goes on, 800 tracks once each");
 reset();
 openers_stop();
 for(int s=0;s<2;s++){analysis_drop(s);xz_shpl_free(&edits[s]);}
 pthread_mutex_lock(&resolver_lock);for(int s=0;s<2;s++)if(own[s].lib||own[s].index)own_drop(s);pthread_mutex_unlock(&resolver_lock);
 drain_retired();
 puts("PASS Device Library Plus in MODERN");
 return 0;
}
