/* SPDX-License-Identifier: MIT */
/* A track's phrases on their way to the screen, from ANLZ0000.EXT to the drawn bar. Decks 1 and 2: the runtime's own
   worker step, hand-over, refresh, model and renderer (shell_runtime.c, shell_model.c, shell/). Decks 3 and 4: the
   held snapshot's array through the runtime's copy and mapping. Only the player's memory, the mount and the library row
   are fixtures. Another track, a track without the tag and an unloaded player all take the bar away. */
#ifdef NDEBUG
#error Phrase acceptance requires active assertions
#endif
#define _GNU_SOURCE
#include "../shell_media.h"
#include "../shell_library.h"
#include "../arcade/native_clock.h"
#include "../audio/native_reader.h"
#include "../ui/layout_cycle.h"
#include "phrase_fixture.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

static char root[512];
static const char *const tracks[3]={"/Contents/One.mp3","/Contents/Two.mp3","/Contents/None.mp3"}; /* ids 1..3 */
static uint32_t loaded_id[2];
static int fixture_mount(const struct xz_shmedia_paths *paths,int slot,struct xz_shmedia_guard *guard,struct xz_shmedia *out){
 (void)paths;(void)guard;memset(out,0,sizeof *out);if(slot)return 0;
 out->mount_id=7;out->root_inode=8;out->root_device=9;out->attachment_inode=10;out->attachment_device=11;
 snprintf(out->root,sizeof out->root,"%s",root);snprintf(out->database,sizeof out->database,"%s/export.pdb",root);return 1;
}
static const struct xz_shlib_track *fixture_track(const struct xz_shlib *lib,uint32_t id){
 static struct xz_shlib_track row[3];(void)lib;if(id<1||id>3)return NULL;
 row[id-1].id=id;row[id-1].file_path=id;return &row[id-1];
}
static const char *fixture_text(const struct xz_shlib *lib,uint32_t at){(void)lib;return at>=1&&at<=3?tracks[at-1]:"";}
static int fixture_source(xz126_read_fn read,void *context,uint32_t engine,unsigned deck,struct xz126_deck_source *out){
 (void)read;(void)context;(void)engine;if(deck>1||!loaded_id[deck])return -1;
 memset(out,0,sizeof *out);snprintf(out->path,sizeof out->path,"%s%s",root,tracks[loaded_id[deck]-1]);return 0;
}
#define xz_shmedia_refresh fixture_mount
#define xz_shmedia_refresh_folders fixture_mount
#define xz_shlib_track(lib,id) fixture_track(lib,id)
#define xz_shlib_text(lib,at) fixture_text(lib,at)
#define xz126_deck_source_read fixture_source
#include "../shell_runtime.c"
#undef xz126_deck_source_read
#undef xz_shlib_text
#undef xz_shlib_track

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
 (void)hold;for(int i=0;i<XZ_EXTRA_DECKS;i++){out->deck[i].wave.columns=NULL;out->deck[i].grid=NULL;out->deck[i].phrases=NULL;}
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
int xz_oc_bundle_with(const char *source,char *folder,size_t capacity,const struct xz_oc_open_options *options){(void)options;(void)source;(void)folder;(void)capacity;return -1;}
uint32_t xz_extra_decks_revision(void){return 0;}
uint32_t xz_extra_decks_control_revision(void){return 0;}
__attribute__((noipa)) int xz_read_memory(uint32_t at,void *out,size_t n){
 if(at==XZ126_PLAY_ENGINE_CELL&&n==4){uint32_t engine=0x02000000u;memcpy(out,&engine,4);return 0;}
 for(uint32_t d=0;d<2;d++)if(at==TOTAL_WK+0x1610u+d*0x60u&&n==16){
  uint32_t record[4]={6,0,0x0200,loaded_id[d]};if(!loaded_id[d])return -1;
  memcpy(out,record,16);return 0;
 }
 return -1;
}

/* ---- the stick ---- */
static void folder(const char *path){(void)mkdir(path,0700);}
static void file(const char *dir,const char *name,const uint8_t *data,size_t n){
 char path[1024];snprintf(path,sizeof path,"%s/%s",dir,name);FILE *f=fopen(path,"wb");assert(f&&fwrite(data,1,n,f)==n&&!fclose(f));
}
/* A DAT that names its track (PPTH, UTF-16BE), which the analysis lookup checks. */
static size_t dat(uint8_t *o,const char *track){
 size_t chars=strlen(track)+1,n=28+16+chars*2;memset(o,0,n);memcpy(o,"PMAI",4);pf_be32(o+4,28);pf_be32(o+8,(uint32_t)n);
 memcpy(o+28,"PPTH",4);pf_be32(o+32,16);pf_be32(o+36,(uint32_t)(16+chars*2));pf_be32(o+40,(uint32_t)(chars*2));
 for(size_t i=0;i<chars;i++)o[44+i*2+1]=(uint8_t)track[i];
 return n;
}
static struct xz_phrase two_want[3]={{1,65,XZ_PHRASE_HIGH_INTRO_1},{65,129,XZ_PHRASE_HIGH_UP_1},{129,257,XZ_PHRASE_HIGH_CHORUS_1}};
static void stick(void){
 static uint8_t o[4096],tag[2048];char path[1024],dir[1024];
 static const struct pf_entry two[3]={{1,1,1,0,0},{65,2,0,0,0},{129,5,1,0,0}};
 struct xz_shana_path rows[3];static char analysis_file_name[3][64];
 folder(root);snprintf(path,sizeof path,"%s/PIONEER",root);folder(path);snprintf(path,sizeof path,"%s/PIONEER/USBANLZ",root);folder(path);
 snprintf(path,sizeof path,"%s/PIONEER/USBANLZ/P001",root);folder(path);
 for(int i=0;i<3;i++){
  snprintf(dir,sizeof dir,"%s/0000000%d",path,i+1);folder(dir);
  file(dir,"ANLZ0000.DAT",o,dat(o,tracks[i]));
  size_t n=i==0?sizeof pf_real:i==1?pf_tag(tag,1,257,two,3,0):0;
  file(dir,"ANLZ0000.EXT",o,pf_ext(o,i==0?pf_real:tag,n));
  snprintf(analysis_file_name[i],sizeof analysis_file_name[i],"/PIONEER/USBANLZ/P001/0000000%d/ANLZ0000.DAT",i+1);
  rows[i]=(struct xz_shana_path){tracks[i],analysis_file_name[i]};
 }
 struct xz_shmedia media;assert(current_media(0,&media)&&media.generation);
 usb[0].media=media;usb[0].generation=media.generation;usb[0].lib=(struct xz_shlib *)(void *)&usb[0]; /* only fixture_track sees it */
 snprintf(usb[0].root,sizeof usb[0].root,"%s",root);
 snprintf(analysis[0].root,sizeof analysis[0].root,"%s",root);
 assert(!xz_shana_build_paths(root,rows,3,&analysis[0].index)&&xz_shana_count(analysis[0].index)==3);
}
/* ---- one deck through the worker ---- */
static void refresh(void){
 static uint32_t at=1000;struct xz_shell_runtime_frame_input in={0};
 pthread_mutex_lock(&mutex);refresh_locked(at+=33,&in);pthread_mutex_unlock(&mutex);
}
static void load_track(int d,uint32_t id){
 loaded_id[d]=id;refresh();
 if(!id)return;
 struct wave_request request=wave_job[d].request;uint32_t gen=wave_job[d].wanted,retry=0;
 assert(request.track_id==id&&request.media.generation==usb[0].generation);
 /* The waveform, grid and stems have their own tests: this job is past them. */
 wave_job[d].running_gen=gen;wave_job[d].stage=1;wave_job[d].grid_done=wave_job[d].stems_done=1;wave_job[d].cues_done=0;
 snprintf(wave_path[d],sizeof wave_path[d],"%s%s",root,tracks[id-1]);
 assert(wave_step(d,gen,mono_us(),&request,&retry)==1&&wave_job[d].cues_done);
 refresh();refresh();
}
static void expect(int d,const struct xz_phrase *want,uint32_t count,const char *what){
 const struct xz_shell_deck *k=&model.deck[d];
 if(k->phrase_count!=count||!k->phrases!=!count){fprintf(stderr,"RED %s: deck %d shows %u phrases, not %u\n",what,d+1,k->phrase_count,count);exit(1);}
 for(uint32_t i=0;i<count;i++)if(k->phrases[i].beat!=want[i].beat||k->phrases[i].end!=want[i].end||k->phrases[i].kind!=want[i].kind){
  fprintf(stderr,"RED %s: deck %d phrase %u\n",what,d+1,i);exit(1);
 }
}
/* The bar as drawn: how many pixels of its middle row are not black. */
static uint16_t frame[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
static int drawn(int d){
 static struct xz_shell_beat grid[257];
 for(int i=0;i<257;i++)grid[i]=(struct xz_shell_beat){i*500,(uint8_t)(i%4+1)};
 static struct xz_shell_model m;m=model;m.deck_count=4;m.layout_preference=(d<2?XZ_LAYOUT_TWO:XZ_LAYOUT_FOUR)+1;struct xz_shell_deck *k=&m.deck[d];
 k->known|=K(LOADED)|K(TOTAL)|K(ELAPSED)|K(GRID);k->loaded=1;k->total_ms=128000;k->elapsed_ms=0;k->elapsed_at_ms=0;k->grid=grid;k->grid_count=257;
 static struct xz_shell view;xz_shell_init(&view);assert(xz_shell_render(&view,&m,frame,XZ_SHELL_WIDTH));
 static struct xz_shell_model p;xz_shell_play_projection(&view,&m,&p);struct xz_shell_rect r=xz_shell_play_rect(&p,XZ_SHELL_R_OVERVIEW,d);int n=0;
 for(int x=r.x+1;x<r.x+r.w;x++)n+=frame[(r.y+r.h-3)*XZ_SHELL_WIDTH+x]!=0;
 return n>r.w*9/10;
}
int main(int argc,char **argv){
 (void)&xz_shmedia_refresh;assert(argc==2&&snprintf(root,sizeof root,"%s/stick",argv[1])<(int)sizeof root);
 storage=calloc(1,xz_shell_model_storage_size());assert(storage);
 xz_shell_init(&shell);guards=~0u;stick();
 for(int d=0;d<2;d++){
  load_track(d,1);expect(d,pf_real_phrases,11,"a masked export");assert(drawn(d));
  load_track(d,2);expect(d,two_want,3,"the next track");assert(drawn(d));
  /* Gone with the track, before the next one's file is read. */
  loaded_id[d]=3;refresh();expect(d,NULL,0,"a new track before its analysis");
  load_track(d,3);expect(d,NULL,0,"a track without the tag");assert(!drawn(d));
  load_track(d,1);expect(d,pf_real_phrases,11,"back again");
 }
 /* Phrases read for a track that is no longer wanted never arrive. */
 uint32_t old=wave_job[0].wanted;loaded_id[0]=2;refresh();
 assert(!post_phrases(0,old,pf_real_phrases,11));refresh();expect(0,NULL,0,"a late answer");
 puts("PASS decks 1 and 2: phrases from the stick's EXT through the worker to the drawn bar, and gone with the track");

 static struct xz_phrase held[2][11];extra_sample.route_up=1;
 for(int i=0;i<2;i++){
  struct xz_extra_deck *k=&extra_sample.deck[i];k->loaded=1;k->jog_content_epoch=1;k->total_ms=128000;
  memcpy(held[i],pf_real_phrases,sizeof held[i]);k->phrases=held[i];k->phrase_count=11;
 }
 refresh();
 memset(held,0xff,sizeof held); /* the player's array belongs to the hold: the screen keeps its own copy */
 for(int i=0;i<2;i++){expect(2+i,pf_real_phrases,11,"a software deck");assert(drawn(2+i));}
 /* Another load with as many phrases is copied again, one without them clears the bar. */
 for(int i=0;i<2;i++){for(int k=0;k<11;k++){held[i][k]=pf_real_phrases[k];held[i][k].kind=XZ_PHRASE_LOW_CHORUS;}extra_sample.deck[i].jog_content_epoch=2;}
 refresh();for(int i=0;i<2;i++)assert(model.deck[2+i].phrase_count==11&&model.deck[2+i].phrases[4].kind==XZ_PHRASE_LOW_CHORUS);
 extra_sample.deck[0].phrase_count=XZ_PHRASE_CAP+1;extra_sample.deck[1].phrases=NULL;refresh();
 for(int i=0;i<2;i++){expect(2+i,NULL,0,"a software deck without phrases");assert(!drawn(2+i));}
 puts("PASS decks 3 and 4: phrases copied from the held analysis, once per load, and cleared");
 xz_shana_free(analysis[0].index);analysis[0].index=NULL;usb[0].lib=NULL;
 for(int d=0;d<2;d++)free_wave(d);
 free(storage);storage=NULL;return 0;
}
