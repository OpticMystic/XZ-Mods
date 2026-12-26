/* SPDX-License-Identifier: MIT */
/* A large rekordbox stick (13,000 tracks, 400 playlists) in the runtime: the real scanner, library openers, worker
   thread, resolver and CLASSIC waveform loader; only the mounts are fixtures. argv[1]: a folder with
   stick/PIONEER/rekordbox/export.pdb (pdb/make_large_export.py). argv[2]: one section, or nothing for all.
     resolve    DECK 3/4 and the CLASSIC waveform open the one analysis file the library names, never one per track,
                and a track without analysis does not start a search of the stick again and again
     previews   previews and cue lists wanted before the analysis index exists are read once it does, not kept as none
     back       BACK to a place deep in a list draws its rows without another input
     tag        TAG TRACK deep in a list keeps its rows on screen
     playlists  ADD TO PLAYLIST offers every playlist, the last one included
   The two files that open analysis files (shell_analysis.c, ui/layered_wave_source.c) are compiled with fopen and time
   renamed to the counting ones here. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error requires assertions
#endif
#include "../shell_media.h"
#include "../shell_library.h"
#include "../shell_analysis.h"
#include "../plus_rows.h"
#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static unsigned analysis_opens;
FILE *large_browse_fopen(const char *path,const char *mode);
FILE *large_browse_fopen(const char *path,const char *mode){
 if(strstr(path,"/PIONEER/USBANLZ/")&&mode[0]=='r')__atomic_add_fetch(&analysis_opens,1,__ATOMIC_SEQ_CST);
 return fopen(path,mode);
}
static time_t time_offset;
time_t large_browse_time(time_t *t);
time_t large_browse_time(time_t *t){time_t now=time(NULL)+__atomic_load_n(&time_offset,__ATOMIC_SEQ_CST);if(t)*t=now;return now;}

static struct xz_shmedia mounted[2];
static pthread_mutex_t mounted_lock=PTHREAD_MUTEX_INITIALIZER;
static int fixture_refresh(const struct xz_shmedia_paths *paths,int slot,struct xz_shmedia_guard *guard,struct xz_shmedia *out){
 (void)xz_shmedia_refresh;(void)paths;pthread_mutex_lock(&mounted_lock);*out=mounted[slot];pthread_mutex_unlock(&mounted_lock);
 guard->bound=*out;return !!out->mount_id;
}
static int m1_race_mode;
static int test_shana_build_paths_hook(const char *root,const struct xz_shana_path *paths,size_t count,struct xz_shana **out);
#define xz_shmedia_refresh fixture_refresh
#define xz_shana_build_paths test_shana_build_paths_hook
#include "../shell_runtime.c"
#undef xz_shana_build_paths
#undef xz_shmedia_refresh
static int test_shana_build_paths_hook(const char *root,const struct xz_shana_path *paths,size_t count,struct xz_shana **out){
 int rc=xz_shana_build_paths(root,paths,count,out);
 int mode=__atomic_load_n(&m1_race_mode,__ATOMIC_ACQUIRE);
 if(mode==1){
  pthread_mutex_lock(&mutex);
  cue_want.slot=1;cue_want.id=1;cue_want.pending=1;
  pthread_mutex_unlock(&mutex);
 }else if(mode==2){
  pthread_mutex_lock(&mutex);
  preview_want.slot=1;preview_want.id[0]=1;preview_want.n=1;
  pthread_mutex_unlock(&mutex);
 }
 return rc;
}
void xz_log(const char *message){(void)message;}
int xz_read_memory(uint32_t address,void *out,size_t length){(void)address;(void)out;(void)length;return -1;}
int xz_usb_release_hidden(const char *point,unsigned long mount_id,unsigned long long dev){(void)point;(void)mount_id;(void)dev;return 0;}
void xz_extra_order_release(struct xz_extra_order *order){(void)order;}
int xz_native_four_mixer_order(void){return 0;}
void xz_native_skin_request_repaint(void){}
unsigned xz_native_browse_mode(void){return 0;}
int xz_extra_deck_input(const struct xz_extra_deck_event *event){(void)event;return 0;}
void xz_extra_order_retain(struct xz_extra_order *order){(void)order;}
struct xz_extra_order *xz_extra_order_create(int source,uint64_t media_generation,const uint32_t *ids,const uint8_t *kinds,
                                             uint32_t count,uint8_t track_kind){
 (void)source;(void)media_generation;(void)ids;(void)kinds;(void)count;(void)track_kind;return NULL;
}
int xz_oc_bundle(const char *source,char *folder,size_t capacity){(void)source;(void)folder;(void)capacity;return -1;}
int xz_extra_order_matches(const struct xz_extra_order *order,int source,uint64_t media_generation,uint32_t row,uint32_t track_id){(void)order;(void)source;(void)media_generation;(void)row;(void)track_id;return 0;}

static const char *base;
static char stick[1024];
static unsigned long next_mount=40;
static double wall_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e3+t.tv_nsec/1e6;}

/* ---- the stick ---- */
static size_t be(uint8_t *o,uint32_t v){o[0]=(uint8_t)(v>>24);o[1]=(uint8_t)(v>>16);o[2]=(uint8_t)(v>>8);o[3]=(uint8_t)v;return 4;}
static void put(const char *path,const void *data,size_t n){
 char d[2048];snprintf(d,sizeof d,"%s",path);
 for(char *s=d+1;*s;s++)if(*s=='/'){*s=0;mkdir(d,0755);*s='/';}
 int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC,0644);assert(fd>=0);assert(write(fd,data,n)==(ssize_t)n);close(fd);
}
static size_t head(uint8_t *o,const char *track){
 size_t n=28,u=strlen(track)+1;
 memset(o,0,28);memcpy(o,"PMAI",4);be(o+4,28);
 memcpy(o+n,"PPTH",4);be(o+n+4,16);be(o+n+8,(uint32_t)(16+u*2));be(o+n+12,(uint32_t)(u*2));n+=16;
 for(size_t i=0;i<u;i++){o[n++]=0;o[n++]=(uint8_t)track[i];}
 be(o+8,(uint32_t)n);return n;
}
static size_t bands(uint8_t *o,size_t n,const char *tag,uint32_t header,uint32_t count){
 memset(o+n,0,header);memcpy(o+n,tag,4);be(o+n+4,header);be(o+n+8,header+count*3);be(o+n+12,3);be(o+n+16,count);n+=header;
 for(uint32_t i=0;i<count*3;i++)o[n++]=(uint8_t)(20+i%60);
 be(o+8,(uint32_t)n);return n;
}
/* rekordbox's analysis of track at the path the library names: a DAT with one memory cue, a 2EX with both waveforms. */
static void analyse(const char *file,const char *track){
 static uint8_t o[16384];char path[2048];size_t n=head(o,track),list=n;
 memset(o+n,0,24);memcpy(o+n,"PCOB",4);be(o+n+4,24);be(o+n+8,24+56);o[n+19]=1;be(o+n+20,0xffffffffu);n+=24;
 memset(o+n,0,56);memcpy(o+n,"PCPT",4);be(o+n+4,28);be(o+n+8,56);be(o+n+16,4);be(o+n+20,0x10000);o[n+28]=1;be(o+n+32,12000);be(o+n+36,0xffffffffu);n+=56;
 (void)list;be(o+8,(uint32_t)n);
 snprintf(path,sizeof path,"%s%s",stick,file);put(path,o,n);
 n=head(o,track);n=bands(o,n,"PWV6",20,1200);n=bands(o,n,"PWV7",24,900);
 memcpy(strrchr(path,'.'),".2EX",5);put(path,o,n);
}
static void unplug(void){pthread_mutex_lock(&mounted_lock);memset(&mounted[0],0,sizeof mounted[0]);pthread_mutex_unlock(&mounted_lock);}
static void plug(int slot){
 pthread_mutex_lock(&mounted_lock);
 struct xz_shmedia *m=&mounted[slot];memset(m,0,sizeof *m);
 m->mount_id=++next_mount;m->root_inode=100+next_mount;m->attachment_inode=200+next_mount;m->root_device=(dev_t)(7+next_mount);
 snprintf(m->root,sizeof m->root,"%s",stick);snprintf(m->source,sizeof m->source,"/dev/sd%c1",(int)('a'+next_mount%20));
 snprintf(m->database,sizeof m->database,"%s/PIONEER/rekordbox/export.pdb",stick);assert(!stat(m->database,&m->file));
 pthread_mutex_unlock(&mounted_lock);
}

/* ---- the running shell ---- */
static void lock(void){pthread_mutex_lock(&mutex);}
static void unlock(void){pthread_mutex_unlock(&mutex);}
/* cond under the mutex, for at most limit ms. Nothing is sent to the shell meanwhile: what it shows, it shows by itself. */
#define SETTLES(cond,limit) ({double t0_=wall_ms();int ok_=0;for(;;){lock();ok_=!!(cond);unlock();if(ok_||wall_ms()-t0_>(limit))break;usleep(2000);}ok_;})
static void worker_start(void);
static void start(enum xz_shell_screen screen){
 lock();running=1;refreshed=1;xz_shell_init(&shell);xz_shell_browse_reset();browse_source=-1;
 for(int k=0;k<L_COUNT;k++)list_reset(&lists[k],k);
 memset(previews,0,sizeof previews);memset(cue_cache,0,sizeof cue_cache);cue_want.pending=0;preview_want.n=0;
 model.browse_preview=1;
 shell.stack[1]=shell.stack[0];shell.stack[1].screen=screen;shell.stack[1].cursor=shell.stack[1].scroll=0;shell.stack[1].focus=1;shell.depth=2;
 unlock();
 openers_start();worker_start();
 plug(0);
 lock();scan_soon=1;browse_source=0;xz_wake_set(&wake);unlock();
 assert(SETTLES(usb[0].lib,30000));
 lock();browse_source=0;fill_slots_locked();unlock();
}
static void worker_start(void){lock();running=1;unlock();assert(!pthread_create(&worker_thread,NULL,worker,NULL));worker_created=1;}
static void worker_stop(void){lock();running=0;xz_wake_set(&wake);unlock();pthread_join(worker_thread,NULL);worker_created=0;}
static void finish(void){
 unplug();lock();scan_soon=1;xz_wake_set(&wake);unlock();
 assert(SETTLES(!usb[0].lib,30000));
 worker_stop();openers_stop();drain_retired();
 for(int s=0;s<2;s++){analysis_drop(s);xz_shpl_free(&edits[s]);own_forget(s);}
}
static void event(struct xz_shell_event e){lock();fill_slots_locked();deliver_locked(&e,now_ms());unlock();}
static void turn(int n){event((struct xz_shell_event){XZ_SHELL_ENCODER_TURN,0,0,n,0,-1});}
static void push(void){event((struct xz_shell_event){XZ_SHELL_ENCODER_PUSH,0,0,0,0,-1});}
static void press(int key){event((struct xz_shell_event){XZ_SHELL_KEY,0,0,0,key,-1});}
static struct list_slot *top(void){return &lists[shown_list(NULL)];}
#define LISTED (top()->result&&top()->built==top()->wanted)
/* Every row the screen has room for is in the model it draws from. */
static int rows_shown(void){
 const struct xz_shell_browse_model *b=model.browse;
 if(!b||!((b->known>>XZ_SHELL_BF_TOTAL)&1)||!b->rows)return 0;
 int first=shell.stack[shell.depth-1].scroll,last=first+xz_shell_browse_rows_visible(&shell);
 if(last>b->total)last=b->total;
 return first<last&&b->window_start<=first&&b->window_start+b->window_count>=last;
}
static int cursor(void){lock();int c=shell.stack[shell.depth-1].cursor;unlock();return c;}

/* ---- sections ---- */
static struct xz_shlib *whole; /* the stick's library, for the test's own look */
static char source_of[2][2048];
static void test_resolve(void){
 /* 500 analysed tracks besides the two played here: what a search of the stick has to open. */
 for(uint32_t i=0;i<500;i++){const struct xz_shlib_track *t=xz_shlib_track_at(whole,i);analyse(xz_shlib_text(whole,t->analysis_path),xz_shlib_text(whole,t->file_path));}
 const struct xz_shlib_track *have=xz_shlib_track_at(whole,321),*none=xz_shlib_track_at(whole,9000);
 snprintf(source_of[0],sizeof source_of[0],"%s%s",stick,xz_shlib_text(whole,have->file_path));
 snprintf(source_of[1],sizeof source_of[1],"%s%s",stick,xz_shlib_text(whole,none->file_path));
 plug(0);
 struct xz_extra_track t;analysis_opens=0;
 assert(!xz_extra_resolve_track(1,have->id,&t)&&t.anlz_dir[0]&&strstr(t.anlz_dir,"/PIONEER/USBANLZ/P"));
 printf("  deck 3/4 LOAD: %u analysis files opened\n",analysis_opens);
 assert(analysis_opens<=2&&"RESOLVE_OPENS_ONE_ANALYSIS");
 analysis_opens=0;
 assert(!xz_extra_resolve_track(1,none->id,&t)&&!t.anlz_dir[0]&&analysis_opens<=2&&"UNANALYSED_RESOLVE_SEARCHES_NOTHING");
 struct xz_wave_load w;analysis_opens=0;
 assert(!xz_wave_load_three_band(source_of[0],&w)&&w.count==900);xz_wave_load_free(&w);
 printf("  CLASSIC waveform: %u analysis files opened\n",analysis_opens);
 assert(analysis_opens<=3&&"CLASSIC_WAVE_OPENS_ITS_OWN_ANALYSIS");
 analysis_opens=0;
 for(int i=0;i<20;i++){assert(xz_wave_load_three_band(source_of[1],&w));time_offset+=20;} /* its worker asks again every 3 s */
 printf("  CLASSIC, a track without analysis asked for over 400 s: %u analysis files opened\n",analysis_opens);
 assert(analysis_opens<=40&&"UNANALYSED_TRACK_SEARCHES_AGAIN");
 /* A file no library lists: searched for once; again only after the stick's analysis changed, and then found. */
 char stray[2048],track[]="/Contents/Not/In The Library.mp3";snprintf(stray,sizeof stray,"%s%s",stick,track);
 analysis_opens=0;assert(xz_wave_load_three_band(stray,&w));unsigned once=analysis_opens;
 for(int i=0;i<20;i++){time_offset+=20;assert(xz_wave_load_three_band(stray,&w));}
 printf("  CLASSIC, a file outside the library over 400 s: %u analysis files opened, %u by its first search\n",analysis_opens,once);
 assert(once>=500&&analysis_opens==once&&"UNCHANGED_STICK_IS_NOT_SEARCHED_AGAIN");
 analyse("/PIONEER/USBANLZ/PFFFF/0000BEEF/ANLZ0000.DAT",track);time_offset+=20;
 assert(!xz_wave_load_three_band(stray,&w)&&w.count==900);xz_wave_load_free(&w);
 xz_wave_index_reset();
 unplug();own_forget(0);
 puts("PASS analysis by the library's own path: one file per deck, no repeated search of the stick");
}
static void test_previews(void){
 /* PLAYLIST is open when the stick comes, so BROWSE's list (whose build used to start the index) is never made. */
 start(XZ_SHELL_PLAYLIST);
 assert(SETTLES(LISTED,20000));
 lock();for(int d=0;d<2&&top()->result->kind[0]==XZ_SHELL_ROW_FOLDER;d++){
  struct xz_shell_action a={XZ_SHELL_ACT_BROWSE,-1,(int32_t)top()->result->id[0],XZ_SHELL_BROWSE_OPEN};
  uint32_t gen=top()->wanted;execute_locked(&a,1,now_ms());assert(top()->wanted!=gen);
  /* the tracks of the playlist about to be shown are analysed */
  if(d==1){uint32_t *ids,n;assert(!xz_shlib_playlist_tracks(whole,(uint32_t)a.value,&ids,&n)&&n>=30);
   for(uint32_t i=0;i<n;i++){const struct xz_shlib_track *t=xz_shlib_track(whole,ids[i]);analyse(xz_shlib_text(whole,t->analysis_path),xz_shlib_text(whole,t->file_path));}
   free(ids);}
  unlock();assert(SETTLES(LISTED,20000));lock();
 }
 assert(top()->result->kind[0]==XZ_SHELL_ROW_TRACK);fill_slots_locked();uint32_t first=top()->result->id[0];unlock();
 int ready=SETTLES(preview_find(0,first)&&preview_find(0,first)->state>0&&cue_find(0,first)&&cue_find(0,first)->state>0&&!preview_want.n,10000);
 lock();int none=0,shown=0;
 for(int i=0;i<PREVIEW_CACHE;i++)none+=previews[i].state<0;
 for(int i=0;i<browse.window_count;i++)shown+=(rows[i].known>>XZ_SHELL_RF_PREVIEW)&1;
 printf("  %d of %d rows with a preview, %d kept as none, cue list %d\n",shown,browse.window_count,none,cue_find(0,first)?cue_find(0,first)->n:-1);
 assert(ready&&!none&&shown==browse.window_count&&"PREVIEWS_WAIT_FOR_THE_INDEX");
 assert(cue_find(0,first)->n==1);unlock();
 /* A new index: what the older one did not know is asked again; what was read stays. The index is the worker's own, so
    it is built here with the worker stopped. */
 worker_stop();
 uint32_t gone=xz_shlib_track_at(whole,12000)->id;
 previews[PREVIEW_CACHE-1]=(struct preview){.slot=0,.state=-1,.id=gone,.used=preview_clock};
 analysis_build(0,"test");
 assert(!preview_find(0,gone)&&preview_find(0,first)&&cue_find(0,first)&&"A_NEW_INDEX_ASKS_AGAIN");
 /* Slot switch on cue_want or preview_want while analysis_ready_locked(0) drops mutex must not read NULL
    analysis[1].index or cache a false-negative state = -1 for slot 1. */
 for(int pass=1;pass<=2;pass++){
  lock();
  for(int k=0;k<L_COUNT;k++)list_reset(&lists[k],k);
  usb[1].lib=usb[0].lib;
  analysis_drop(0);analysis_drop(1);
  snprintf(analysis[0].root,sizeof analysis[0].root,"%s",stick);
  analysis[0].pending=1;
  if(pass==1){cue_want.slot=0;cue_want.id=1;cue_want.pending=1;preview_want.n=0;}
  else{cue_want.pending=0;preview_want.slot=0;preview_want.id[0]=1;preview_want.n=1;}
  unlock();
  __atomic_store_n(&m1_race_mode,pass,__ATOMIC_RELEASE);
  worker_start();
  assert(SETTLES(analysis[0].index!=NULL,20000));
  usleep(5000);
  worker_stop();
  __atomic_store_n(&m1_race_mode,0,__ATOMIC_RELEASE);
  lock();
  assert(analysis[0].index!=NULL&&analysis[1].index==NULL);
  if(pass==1){
   assert(cue_find(1,1)==NULL&&"CUE_SLOT_SWITCH_NO_EARLY_NONE");
   assert(cue_want.pending==1&&cue_want.slot==1);
  }else{
   assert(preview_find(1,1)==NULL&&"PREVIEW_SLOT_SWITCH_NO_EARLY_NONE");
   assert(preview_want.n==1&&preview_want.slot==1);
  }
  cue_want.pending=0;preview_want.n=0;usb[1].lib=NULL;
  unlock();
 }
 worker_start();
 finish();
 puts("PASS previews and cue lists wait for the analysis index; none is never kept from before it");
}
/* BROWSE's ARTIST list, the cursor deep in it. */
static int deep_artists(void){
 start(XZ_SHELL_BROWSE);
 lock();struct xz_shell_action a={XZ_SHELL_ACT_BROWSE,-1,XZ_SHELL_CAT_ARTIST,XZ_SHELL_BROWSE_CATEGORY};execute_locked(&a,1,now_ms());unlock();
 assert(SETTLES(LISTED&&top()->result->category==XZ_SHELL_CAT_ARTIST&&top()->result->total>1500,20000));
 turn(1000);assert(cursor()==1000&&SETTLES(rows_shown(),1000));
 return 1000;
}
static void test_back(void){
 for(int touch=0;touch<2;touch++){
  int at=deep_artists();
  push();assert(SETTLES(LISTED&&top()->result->depth==1,20000)&&cursor()==0);
  if(!touch)press(XZ_SHELL_KEY_BACK);
  else{
   lock();struct xz_shell_rect r=xz_shell_browse_rect(&shell,&model,XZ_SHELL_BR_BACK,0);unlock();
   event((struct xz_shell_event){XZ_SHELL_TOUCH_DOWN,r.x+r.w/2,r.y+r.h/2,0,0,-1});
   event((struct xz_shell_event){XZ_SHELL_TOUCH_UP,r.x+r.w/2,r.y+r.h/2,0,0,-1});
  }
  assert(SETTLES(LISTED&&top()->result->depth==0,20000));
  printf("  BACK by %s: row %d, window %d..%d, screen from %d\n",touch?"touch":"key",cursor(),browse.window_start,browse.window_start+browse.window_count,shell.stack[1].scroll);
  assert(cursor()==at&&"BACK_RETURNS_TO_ITS_ROW");
  assert(SETTLES(rows_shown(),1000)&&"BACK_DRAWS_ITS_ROWS");
  finish();
 }
 puts("PASS BACK deep in a list returns to its row and draws it without another input");
}
static void test_tag(void){
 start(XZ_SHELL_BROWSE);
 lock();struct xz_shell_action a={XZ_SHELL_ACT_BROWSE,-1,XZ_SHELL_CAT_TRACK,XZ_SHELL_BROWSE_CATEGORY};execute_locked(&a,1,now_ms());unlock();
 assert(SETTLES(LISTED&&top()->result->category==XZ_SHELL_CAT_TRACK&&top()->result->total==13000,20000));
 turn(6000);assert(cursor()==6000&&SETTLES(rows_shown(),1000));
 lock();uint32_t id=top()->result->id[6000];uint32_t gen=top()->wanted;unlock();
 lock();deliver_key_locked(XZ_SHELL_KEY_TAG_TRACK,-1,now_ms());unlock();
 int blank=0;double t0=wall_ms();
 while(wall_ms()-t0<20000){lock();int done=top()->wanted!=gen&&LISTED;blank+=!rows_shown();unlock();if(done)break;usleep(500);}
 int shown=SETTLES(rows_shown(),1000);
 lock();int tagged=xz_shpl_list_has(&edits[0],XZ_SHPL_TAG_LIST,id);unlock();
 printf("  TAG TRACK at row 6000: tagged %d, looks without rows while the list was made again %d, rows after it %d\n",tagged,blank,shown);
 assert(tagged&&cursor()==6000&&shown&&"TAG_TRACK_DRAWS_ITS_ROWS");
 assert(!blank&&"TAG_TRACK_KEEPS_ITS_ROWS");
 finish();
 puts("PASS TAG TRACK deep in a list keeps the rows on screen");
}
static void test_playlists(void){
 uint32_t playlists=0,last=0;struct xz_shpl_set no;xz_shpl_init(&no);
 static struct xz_shlib_playlist_ref all[2000];playlists=(uint32_t)xz_shlib_playlist_refs(whole,&no,all,2000);last=all[playlists-1].id;
 assert(playlists==400);
 start(XZ_SHELL_BROWSE);
 assert(SETTLES(LISTED&&model.browse&&model.browse->playlist_count>0,20000));
 lock();int offered=model.browse->playlist_count;uint32_t end=model.browse->playlists[offered-1].id;
 assert(!strcmp(model.browse->playlists[offered-1].name,all[offered-1].name));unlock();
 printf("  %d of %u playlists offered\n",offered,playlists);
 assert(offered==(int)playlists&&end==last&&"EVERY_PLAYLIST_IS_OFFERED");
 /* an edit builds the list again */
 lock();struct xz_shell_playlist_edit e={XZ_SHELL_PL_CREATE,0,0,-1,-1,"One more"};
 pl_queue[(pl_head+pl_count++)%PL_QUEUE]=(__typeof__(pl_queue[0])){0,e};xz_wake_set(&wake);unlock();
 assert(SETTLES(model.browse->playlist_count==(int)playlists+1&&!strcmp(model.browse->playlists[playlists].name,"One more"),20000));
 finish();
 puts("PASS ADD TO PLAYLIST offers all 400 playlists, and a new one");
}
int main(int argc,char **argv){
 setvbuf(stdout,NULL,_IONBF,0);assert(argc>=2);base=argv[1];snprintf(stick,sizeof stick,"%s/stick",base);
 const char *only=argc>2?argv[2]:NULL;char pdb[1100];snprintf(pdb,sizeof pdb,"%s/PIONEER/rekordbox/export.pdb",stick);
 assert(!xz_shlib_open(pdb,(size_t)3u<<20,&whole)&&xz_shlib_track_count(whole)==13000);
 static const struct { const char *name; void (*run)(void); } section[]={
  {"resolve",test_resolve},{"previews",test_previews},{"back",test_back},{"tag",test_tag},{"playlists",test_playlists}};
 int ran=0;
 for(size_t i=0;i<sizeof section/sizeof *section;i++)if(!only||!strcmp(only,section[i].name)){section[i].run();ran++;}
 assert(ran);xz_shlib_free(whole);
 return 0;
}
