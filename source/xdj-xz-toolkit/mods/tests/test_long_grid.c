/* SPDX-License-Identifier: MIT */
/* The beat grid of a long set on decks 1 and 2 in MODERN, from the stock player's memory to the drawn lane: the real
   reader, hand-over, refresh, model and renderer (shell_runtime.c, shell_model.c, shell/); only the player's memory
   and the mounts are fixtures. A 4096 beat limit in the reader, the runtime's cache and the model each dropped the
   whole grid of a set past 23 minutes at 174 BPM. Checks: grids of 1 to 100,000 beats arrive complete, a longer one
   keeps its first 100,000, damaged ones are refused, the lane draws the beats at the playhead late in a set, another
   track clears the grid, decks 3 and 4 take the same lengths, every grid is freed by the time the shell stops and
   none by the frame thread, and (argument "threads") the same with the real worker, a loader and a frame thread. */
#ifdef NDEBUG
#error Long grid acceptance requires active assertions
#endif
#define _GNU_SOURCE
#include "../shell_media.h"
#include "../shell_library.h"
#include "../arcade/native_clock.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Every block shell_runtime.c takes from malloc, until it is freed. */
enum { BLOCKS=4096 };
static pthread_mutex_t blocks_lock=PTHREAD_MUTEX_INITIALIZER;
static void *blocks[BLOCKS];static unsigned live,most,frame_frees;
static __thread int on_frame; /* this thread is inside the runtime as the frame thread */
static void *test_malloc(size_t n){
 void *p=malloc(n);
 pthread_mutex_lock(&blocks_lock);
 for(unsigned i=0;i<BLOCKS;i++){if(blocks[i])continue;blocks[i]=p;break;}
 if(++live>most)most=live;
 assert(live<BLOCKS);pthread_mutex_unlock(&blocks_lock);return p;
}
static void test_free(void *p){
 if(p){
  pthread_mutex_lock(&blocks_lock);
  for(unsigned i=0;i<BLOCKS;i++)if(blocks[i]==p){blocks[i]=NULL;live--;frame_frees+=(unsigned)on_frame;break;}
  pthread_mutex_unlock(&blocks_lock);
 }
 free(p);
}
static unsigned live_blocks(void){pthread_mutex_lock(&blocks_lock);unsigned n=live;pthread_mutex_unlock(&blocks_lock);return n;}
static int fixture_mount(const struct xz_shmedia_paths *paths,int slot,struct xz_shmedia_guard *guard,struct xz_shmedia *out){
 (void)paths;(void)slot;(void)guard;memset(out,0,sizeof *out);return 0;
}
#define xz_shmedia_refresh fixture_mount
#define xz_shmedia_refresh_folders fixture_mount
#define malloc(n) test_malloc(n)
#define free(p) test_free(p)
#include "../shell_runtime.c"
#undef free
#undef malloc
#undef xz_shmedia_refresh_folders
#undef xz_shmedia_refresh

void xz_log(const char *message){(void)message;}
void xz_extra_order_release(struct xz_extra_order *order){(void)order;}
int xz_native_four_mixer_order(void){return 0;}
int xz_native_skin_on_owner_thread(void){return 0;}
void xz_native_skin_request_repaint(void){}
int xz_usb_release_hidden(const char *point,unsigned long mount_id,unsigned long long dev){(void)point;(void)mount_id;(void)dev;return 0;}
int xz_arcade_native_clock_valid(xz_arcade_memory_read read,void *context){(void)read;(void)context;return 1;}
int xz_native_position_clock_read_timed(xz_arcade_memory_read read,void *context,unsigned deck,struct xz_arcade_track_clock *clock,
                                        xz_arcade_observation_clock stamp,void *stamp_context){
 (void)read;(void)context;(void)deck;(void)stamp;(void)stamp_context;memset(clock,0,sizeof *clock);return 0;
}
static struct xz_extra_decks extra_sample;
int xz_extra_decks_snapshot_held(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){
 memset(hold,0,sizeof *hold);*out=extra_sample;return out->route_up;
}
void xz_extra_decks_release_analysis(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){
 (void)hold;for(int i=0;i<XZ_EXTRA_DECKS;i++){out->deck[i].wave.columns=NULL;out->deck[i].grid=NULL;}
}
unsigned xz_native_browse_mode(void){return 0;}
int xz_extra_deck_input(const struct xz_extra_deck_event *event){(void)event;return 0;}
void xz_extra_order_retain(struct xz_extra_order *order){(void)order;}
int xz_extra_order_matches(const struct xz_extra_order *order,int source,uint64_t media_generation,uint32_t row,uint32_t track_id){
 (void)order;(void)source;(void)media_generation;(void)row;(void)track_id;return 0;
}
struct xz_extra_order *xz_extra_order_create(int source,uint64_t media_generation,const uint32_t *ids,const uint8_t *kinds,
                                             uint32_t count,uint8_t track_kind){
 (void)source;(void)media_generation;(void)ids;(void)kinds;(void)count;(void)track_kind;return NULL;
}
struct xz_oc_open_options;
int xz_oc_bundle_with(const char *source,char *folder,size_t capacity, const struct xz_oc_open_options *options) { (void)options;(void)source;(void)folder;(void)capacity;return -1;}
uint32_t xz_extra_decks_revision(void){return 0;}
uint32_t xz_extra_decks_control_revision(void){return 0;}

/* ---- the player's memory: engine -> deck -> reader -> analysis -> grid record -> beats, and the load records ---- */
enum { MOST=130000, CAP=100000 };
#define ENGINE 0x02000000u
#define RANGE 0x02000100u
#define PLAYER(d) (0x02010000u+(uint32_t)(d)*0x10000u)
#define BEATS(d) (0x04000000u+(uint32_t)(d)*0x01000000u)
static unsigned char native_beats[2][MOST*8];
static uint32_t native_count[2],native_offset,loaded_id[2];
static int put(void *out,size_t n,const void *value,size_t size){assert(n==size);memcpy(out,value,size);return 0;}
int xz_read_memory(uint32_t at,void *out,size_t n){
 uint32_t v;
 if(at==XZ126_PLAY_ENGINE_CELL){v=ENGINE;return put(out,n,&v,4);}
 if(at==ENGINE+12){uint32_t r[2]={RANGE,RANGE+8};return put(out,n,r,8);}
 for(uint32_t d=0;d<2;d++){
  if(at==TOTAL_WK+0x1610u+d*0x60u&&n==16){
   uint32_t record[4]={6,0,0x0200,loaded_id[d]};if(!loaded_id[d])return -1;
   return put(out,n,record,16);
  }
  if(at==RANGE+d*4){v=PLAYER(d);return put(out,n,&v,4);}
  if(at==PLAYER(d)+0xc8){v=PLAYER(d)+0x1000;return put(out,n,&v,4);}
  if(at==PLAYER(d)+0x1004){v=PLAYER(d)+0x2000;return put(out,n,&v,4);}
  if(at==PLAYER(d)+0x26a0){v=PLAYER(d)+0x3000;return put(out,n,&v,4);}
  if(at==PLAYER(d)+0x3000){
   unsigned char g[0x3c]={0};uint32_t present=1,begin=BEATS(d),end=begin+native_count[d]*8;
   memcpy(g+0x24,&present,4);memcpy(g+0x28,&native_offset,4);memcpy(g+0x34,&begin,4);memcpy(g+0x38,&end,4);
   return put(out,n,g,sizeof g);
  }
  if(at==BEATS(d)&&n<=native_count[d]*8){memcpy(out,native_beats[d],n);return 0;}
 }
 return -1;
}
/* 173 BPM, as the sets that lost their grid. */
static uint32_t beat_at(uint32_t i){return (uint32_t)((uint64_t)i*6000000u/17300u);}
static void native_grid(int d,uint32_t count){
 assert(count<=MOST);native_count[d]=count;
 for(uint32_t i=0;i<count;i++){
  uint16_t bar=(uint16_t)(i%4+1),bpm=17300;uint32_t ms=beat_at(i);unsigned char *e=native_beats[d]+i*8;
  memcpy(e,&bar,2);memcpy(e+2,&bpm,2);memcpy(e+4,&ms,4);
 }
}
static void refresh(void){
 static uint32_t at=1000;struct xz_shell_runtime_frame_input in={0};
 on_frame=1;refresh_locked(at+=33,&in);on_frame=0;
}
/* The worker's grid step (wave_step): read the grid and post it for the deck's current job. */
static int load(int d){
 struct xz_shell_beat *grid=NULL;uint32_t n=0;
 pthread_mutex_lock(&mutex);uint32_t gen=wave_job[d].wanted;pthread_mutex_unlock(&mutex);
 if(!read_grid((unsigned)d,&grid,&n)){assert(!grid&&!n);return 0;}
 post_parts(d,gen,PART_GRID,NULL,NULL,0,0,0,grid,n,NULL,NULL,0,0);return 1;
}
static void expect(int d,uint32_t count){
 const struct xz_shell_deck *k=&model.deck[d];uint32_t offset=d<2?native_offset:0;
 if(!(k->known&K(GRID))||!k->grid||k->grid_count!=count){
  fprintf(stderr,"RED deck %d: %u beats loaded, the shown grid has %u\n",d+1,count,k->grid?k->grid_count:0);exit(1);
 }
 for(uint32_t i=0;i<count;i++)assert(k->grid[i].ms==(int32_t)(beat_at(i)+offset)&&k->grid[i].beat_in_bar==i%4+1);
}
static void start(void){
 assert(!xz_shell_runtime_start());pthread_mutex_lock(&mutex);
 for(int d=0;d<2;d++){wave_job[d].wanted++;wave_job[d].done=wave_job[d].wanted;}
 pthread_mutex_unlock(&mutex);
}
/* ---- the drawn lane ---- */
static uint16_t frame[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
/* Beat marks along the bottom of deck 1's lane with the playhead at beat 'at'. */
static unsigned marks(uint32_t at){
 struct xz_shell_deck *k=&model.deck[0];
 k->known|=K(LOADED)|K(ELAPSED)|K(TOTAL)|K(TRACK_BPM);k->loaded=1;k->track_bpm_x100=17300;
 k->elapsed_ms=(int32_t)beat_at(at);k->elapsed_at_ms=0;k->total_ms=(int32_t)beat_at(native_count[0]);
 xz_shell_render(&shell,&model,frame,XZ_SHELL_WIDTH);
 struct xz_shell_rect r=xz_shell_play_rect(&model,XZ_SHELL_R_LANE,0);unsigned n=0;
 const uint16_t *row=frame+(r.y+r.h-1)*XZ_SHELL_WIDTH;int inside=0;
 for(int x=110;x<r.x+r.w-4;x++){int on=row[x]>>11>20;n+=(unsigned)(on&&!inside);inside=on;}
 return n;
}
static void lengths(void){
 static const uint32_t sizes[]={1,2,4095,4096,4097,10000,21000,CAP-1,CAP,CAP+1,MOST};
 enum { SIZES=sizeof sizes/sizeof *sizes };
 for(unsigned i=0;i<SIZES;i++)for(int k=0;k<2;k++){
  /* A long grid replaces a short one and the other way round, with another length on the other deck. */
  uint32_t n[2]={sizes[i],sizes[k?SIZES-1-i:i]};native_offset=k?25:0;
  for(int d=0;d<2;d++)native_grid(d,n[d]);
  for(int d=0;d<2;d++)if(!load(d)){fprintf(stderr,"RED deck %d: a grid of %u beats is refused\n",d+1,n[d]);exit(1);}
  pthread_mutex_lock(&mutex);refresh();refresh();
  for(int d=0;d<2;d++)expect(d,n[d]>CAP?CAP:n[d]);
  pthread_mutex_unlock(&mutex);
 }
 puts("PASS grids of 1 to 100,000 beats arrive complete on both decks; a longer one keeps its first 100,000");
}
static void drawn(void){
 native_offset=0;native_grid(0,10000);assert(load(0));
 pthread_mutex_lock(&mutex);refresh();refresh();
 unsigned early=marks(500),late=marks(9500);
 model.deck[0].known&=~K(GRID);model.deck[0].grid=NULL;model.deck[0].grid_count=0;
 unsigned none=marks(9500);refresh();pthread_mutex_unlock(&mutex);
 printf("beat marks in the lane: %u at beat 500, %u at beat 9,500, %u without a grid\n",early,late,none);
 assert(early>4&&late>4&&late+2>=early&&early+2>=late&&none<=1);
 puts("PASS a 10,000 beat set draws its beats at the playhead early and late");
}
static void damaged(void){
 struct xz_shell_beat *grid;uint32_t n;uint16_t bar=5;uint32_t back=0;
 native_grid(1,10000);memcpy(native_beats[1]+9000*8,&bar,2);assert(!read_grid(1,&grid,&n)&&!grid&&!n);
 native_grid(1,10000);memcpy(native_beats[1]+9000*8+4,&back,4);assert(!read_grid(1,&grid,&n)&&!grid&&!n);
 native_grid(1,0);assert(!read_grid(1,&grid,&n)&&!grid&&!n);
 native_grid(1,10000);native_offset=(uint32_t)-1;assert(!read_grid(1,&grid,&n)&&!grid&&!n);native_offset=0;
 puts("PASS a damaged grid is refused whole, past 4096 beats too");
}
static void another_track(void){
 pthread_mutex_lock(&mutex);loaded_id[0]=11;native_grid(0,10000);refresh();pthread_mutex_unlock(&mutex);
 assert(load(0));pthread_mutex_lock(&mutex);refresh();refresh();expect(0,10000);
 /* A grid read for the old track arrives after the new one was seen: it is never shown. */
 struct xz_shell_beat *late=NULL;uint32_t n=0,gen=wave_job[0].wanted;assert(read_grid(0,&late,&n));
 loaded_id[0]=12;refresh();
 assert(wave_job[0].wanted==gen+1&&!(model.deck[0].known&K(GRID))&&!model.deck[0].grid&&!model.deck[0].grid_count);
 pthread_mutex_unlock(&mutex);
 assert(!post_parts(0,gen,PART_GRID,NULL,NULL,0,0,0,late,n,NULL,NULL,0,0));
 pthread_mutex_lock(&mutex);refresh();assert(!(model.deck[0].known&K(GRID)));native_grid(0,5000);pthread_mutex_unlock(&mutex);
 /* A grid posted for the current track and overtaken before the frame thread took it. */
 assert(load(0));pthread_mutex_lock(&mutex);wave_job[0].wanted++;refresh();assert(!(model.deck[0].known&K(GRID)));pthread_mutex_unlock(&mutex);
 assert(load(0));pthread_mutex_lock(&mutex);refresh();refresh();expect(0,5000);loaded_id[0]=0;pthread_mutex_unlock(&mutex);
 puts("PASS another track clears the grid; a grid of the track before is never shown");
}
static void extra_decks(void){
 static struct xz_extra_beat beats[2][CAP];uint32_t n[2]={10000,CAP};
 pthread_mutex_lock(&mutex);extra_sample.route_up=1;
 for(int i=0;i<2;i++){
  for(uint32_t b=0;b<n[i];b++)beats[i][b]=(struct xz_extra_beat){(int32_t)beat_at(b),(uint8_t)(b%4+1),17300};
  struct xz_extra_deck *k=&extra_sample.deck[i];k->loaded=1;k->grid=beats[i];k->grid_count=n[i];k->known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_GRID);
  k->jog_content_epoch=1;k->total_ms=(int32_t)beat_at(n[i]);
 }
 refresh();
 for(int i=0;i<2;i++)expect(2+i,n[i]);
 memset(&extra_sample,0,sizeof extra_sample);refresh();pthread_mutex_unlock(&mutex);
 puts("PASS decks 3 and 4 show grids of 10,000 and 100,000 beats");
}
/* ---- a loader and a frame thread against the runtime's own worker ---- */
static int loading=1;
static void *loader(void *unused){
 (void)unused;
 for(int i=0;__atomic_load_n(&loading,__ATOMIC_ACQUIRE);i++){assert(load(i&1));usleep(200);}
 return NULL;
}
static void threads(void){
 native_grid(0,10000);native_grid(1,20000);
 pthread_mutex_lock(&mutex);loaded_id[0]=21;loaded_id[1]=22;pthread_mutex_unlock(&mutex);
 pthread_t thread;assert(!pthread_create(&thread,NULL,loader,NULL));unsigned shown=0;
 for(int i=0;i<600;i++){
  pthread_mutex_lock(&mutex);
  if(i%25==0)loaded_id[i/25&1]+=2; /* another track */
  refresh();
  for(int d=0;d<2;d++){
   const struct xz_shell_deck *k=&model.deck[d];if(!k->grid)continue;
   assert(k->grid_count==native_count[d]&&k->grid[0].ms==0&&k->grid[k->grid_count-1].ms==(int32_t)beat_at(k->grid_count-1));shown++;
  }
  pthread_mutex_unlock(&mutex);usleep(2000);
 }
 __atomic_store_n(&loading,0,__ATOMIC_RELEASE);pthread_join(thread,NULL);
 pthread_mutex_lock(&mutex);loaded_id[0]=loaded_id[1]=0;pthread_mutex_unlock(&mutex);
 printf("threads: a grid shown %u times, at most %u blocks held\n",shown,most);assert(shown>100);
 puts("PASS loader, frame thread and worker share the grids");
}
int main(int argc,char **argv){
 (void)&xz_shmedia_refresh;start();
 if(argc>1&&!strcmp(argv[1],"threads"))threads();
 else{
  lengths();drawn();damaged();another_track();extra_decks();
  /* Let go of by the decks, freed by the worker while the shell runs: at most the one each deck shows is left. */
  for(int i=0;i<200&&live_blocks()>2;i++)usleep(20000);
  assert(live_blocks()<=2&&"WORKER_FREES_RETIRED_GRIDS");
  xz_shell_runtime_stop();assert(!live_blocks()&&"STOP_FREES_EVERY_GRID");
  start();assert(load(0));pthread_mutex_lock(&mutex);refresh();refresh();expect(0,5000);pthread_mutex_unlock(&mutex);
  assert(load(1)); /* posted and never taken by the frame thread */
 }
 xz_shell_runtime_stop();assert(!live_blocks()&&"STOP_FREES_EVERY_GRID");
 assert(!frame_frees&&"FRAME_THREAD_FREES_NO_GRID");
 puts("PASS every grid is freed by the worker or at stop, none by the frame thread");
 return 0;
}
