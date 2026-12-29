/* The STEMS waveform of DECK 3/4: from the file of the track's set to the lane, through the real shell runtime, its
   worker's reader and the real renderer. The same columns as decks 1 and 2 get, for an OverCue set and a four-stem set. */
#ifdef NDEBUG
#error Stem waveform tests require active assertions
#endif
#define _GNU_SOURCE
#include "shell_media.h"
#define xz_shmedia_table_refresh fixture_table_refresh
#include "shell_library.h"
#include "audio/overcue.h"
#define xz_shlib_track(lib,id) fixture_track(lib,id)
#define xz_shlib_text(lib,at) fixture_text(lib,at)
static void fixture_table_refresh(const struct xz_shmedia_paths *,const char *,struct xz_shmedia_table *,xz_shmedia_hidden_fn,void *,xz_shmedia_single_fn,xz_shmedia_single_fn);
static const struct xz_shlib_track *fixture_track(const struct xz_shlib *,uint32_t);
static const char *fixture_text(const struct xz_shlib *,uint32_t);
#include "shell_runtime.c"
#undef xz_shlib_track
#undef xz_shlib_text
#include <assert.h>
#include <sys/stat.h>
static struct xz_extra_decks sample;
static _Alignas(16) unsigned char library[65536]; /* an empty library: the rows come from fixture_track */
static char stick[512];static int mounted=1;
static struct xz_shlib_track row[4];static const char *const file[4]={"","/Contents/a/overcue.wav","/Contents/a/four.wav","/Contents/a/none.wav"};
void xz_log(const char *s){(void)s;}
/* The stem loader for a root the shell does not index; this stick is indexed. */
int xz_oc_bundle_with(const char *source,char *folder,size_t cap,const struct xz_oc_open_options *o){(void)source;(void)folder;(void)cap;(void)o;return -1;}
static unsigned selected_lookups;
int xz_oc_wave_folder(const char *source,int after,char folder[4096],const struct xz_oc_open_options *o){
 folder[0]=0;assert(o&&o->cached_hash_only); /* this worker never reads a whole track */
 if(o->cancelled&&o->cancelled(o->context))return 0;
 selected_lookups++;
 const char *p=strstr(source,"/Contents/");if(!p||strstr(p,"none.wav"))return 0;
 size_t root=(size_t)(p-source);int four=strstr(p,"four.wav")!=NULL&&!after;
 if(after&&!strstr(p,"four.wav"))return 0;
 snprintf(folder,4096,four?"%.*s/XZ_STEMS/00112233445566aa":"%.*s/CDJMODS/stems/0123456789abcdef",(int)root,source);return four?4:3;
}
void xz_native_skin_request_repaint(void){}
int xz_native_skin_on_owner_thread(void){return 0;}
int xz_native_four_mixer_order(void){return 0;}
void xz_extra_order_release(struct xz_extra_order *o){assert(!o);}
int xz_read_memory(uint32_t a,void *p,size_t n){(void)a;(void)p;(void)n;return -1;}
int xz_native_position_clock_read_timed(xz_arcade_memory_read r,void *p,unsigned d,struct xz_arcade_track_clock *c,xz_arcade_observation_clock stamp,void *ctx){
 (void)r;(void)p;(void)d;(void)stamp;(void)ctx;memset(c,0,sizeof *c);return 0;}
int xz_extra_decks_snapshot(struct xz_extra_decks *out){*out=sample;return sample.route_up;}
int xz_extra_decks_snapshot_held(struct xz_extra_decks *out,struct xz_extra_analysis_hold *h){memset(h,0,sizeof *h);return xz_extra_decks_snapshot(out);}
void xz_extra_decks_release_analysis(struct xz_extra_decks *out,struct xz_extra_analysis_hold *h){(void)out;(void)h;}
uint32_t xz_extra_decks_revision(void){return sample.snapshot_revision;}
uint32_t xz_extra_decks_control_revision(void){return sample.control_revision;}
/* The stick: one drive in slot 0, mounted or pulled. */
static void fixture_table_refresh(const struct xz_shmedia_paths *system,const char *hub,struct xz_shmedia_table *t,xz_shmedia_hidden_fn hidden,void *context,
                           xz_shmedia_single_fn probe,xz_shmedia_single_fn folders){
 (void)system;(void)hub;(void)hidden;(void)context;(void)probe;(void)folders;
 memset(&t->slot[0],0,sizeof t->slot[0]);t->slot[0].active=mounted;
 if(mounted){t->slot[0].media.mount_id=7;snprintf(t->slot[0].media.root,sizeof t->slot[0].media.root,"%s",stick);snprintf(t->slot[0].media.database,sizeof t->slot[0].media.database,"db");}
}
static const struct xz_shlib_track *fixture_track(const struct xz_shlib *lib,uint32_t id){assert(lib);return id>=1&&id<=3?&row[id]:NULL;}
static const char *fixture_text(const struct xz_shlib *lib,uint32_t at){(void)lib;return at<4?file[at]:"";}

static void put32(FILE *f,uint32_t v){for(int i=3;i>=0;i--)fputc((int)(v>>(i*8)&255),f);}
enum { COLUMNS=150*40 };
/* One stem's detail file as builder/stem_waveforms.py writes it. */
static void wave_file(const char *folder,const char *stem,int seed){
 char path[1024];snprintf(path,sizeof path,"%s/stems-%s-waveform.2EX",folder,stem);
 FILE *f=fopen(path,"wb");assert(f);
 fwrite("PMAI",1,4,f);put32(f,28);put32(f,28+24+COLUMNS*3);for(int i=0;i<4;i++)put32(f,0);
 fwrite("PWV7",1,4,f);put32(f,24);put32(f,24+COLUMNS*3);put32(f,3);put32(f,COLUMNS);put32(f,0);
 for(int i=0;i<COLUMNS*3;i++)fputc((i/3*seed+i%3*17)%90,f);
 assert(!fclose(f));
}
static void text_file(const char *path,const char *text){FILE *f=fopen(path,"w");assert(f);fputs(text,f);assert(!fclose(f));}
static void make_stick(const char *root){
 char path[1024];snprintf(stick,sizeof stick,"%s",root);
 const char *const dirs[]={"Contents","Contents/a","CDJMODS","CDJMODS/stems","CDJMODS/stems/0123456789abcdef","XZ_STEMS","XZ_STEMS/00112233445566aa"};
 for(size_t i=0;i<sizeof dirs/sizeof *dirs;i++){snprintf(path,sizeof path,"%s/%s",root,dirs[i]);assert(!mkdir(path,0755));}
 const char *const stem[3]={"drums","harmonics","vocal"};
 for(int s=0;s<3;s++){
  snprintf(path,sizeof path,"%s/CDJMODS/stems/0123456789abcdef",root);wave_file(path,stem[s],s*2+3);
  snprintf(path,sizeof path,"%s/XZ_STEMS/00112233445566aa",root);wave_file(path,stem[s],s*4+7);
 }
 snprintf(path,sizeof path,"%s/CDJMODS/index.json",root);
 text_file(path,"{\"schema\":\"overcue-index/1\",\"tracks\":{\"1\":{\"file_path\":\"/Contents/a/overcue.wav\",\"bundle\":\"0123456789abcdef\"},"
  "\"2\":{\"file_path\":\"/Contents/a/four.wav\",\"bundle\":\"0123456789abcdef\"}}}");
 snprintf(path,sizeof path,"%s/XZ_STEMS/index.json",root); /* the track that has both plays, and shows, its four-stem set */
 text_file(path,"{\"schema\":\"xz-raw4-index/1\",\"tracks\":{\"2\":{\"file_path\":\"/Contents/a/four.wav\",\"bundle\":\"00112233445566aa\"}}}");
}
static void load(int deck,uint32_t id,uint32_t revision){
 struct xz_extra_deck *k=&sample.deck[deck];memset(k,0,sizeof *k);if(!id)return;
 k->loaded=1;k->track_id=id;k->source=1;k->total_ms=40000;k->elapsed_ms=9000;k->elapsed_at_ms=1;
 k->known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_ELAPSED)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL);
 k->timeline.media_generation=usb[0].generation;k->timeline.load_revision=revision;k->jog_content_epoch=revision;
}
/* One refresh of the model thread, and how many jobs the worker found after it. */
static void refresh(void){pthread_mutex_lock(&mutex);extra_refresh_locked(1);pthread_mutex_unlock(&mutex);}
static int work(void){int n=0;pthread_mutex_lock(&mutex);while(extra_stem_step())n++;pthread_mutex_unlock(&mutex);return n;}
static const struct xz_shell_deck *deck(int i){return &model.deck[2+i];}
static int has_wave(int i){return !!(deck(i)->known&K(STEM_WAVE));}
static void same_as_native(int i,const char *track){
 char path[1024];snprintf(path,sizeof path,"%s%s",stick,track);uint32_t n,span,split[4];
 struct xz_shell_column *native=stem_columns(path,&n,&span,split,NULL,NULL);
 assert(native&&has_wave(i)&&deck(i)->stems.count==n&&deck(i)->stems.span_ms==span&&span==40000&&!deck(i)->stems_valid);
 assert(!memcmp(deck(i)->stems.columns,native,n*sizeof *native));free(native);
}
int main(int argc,char **argv){
 assert(argc==2);make_stick(argv[1]);
 for(uint32_t i=1;i<4;i++)row[i].file_path=i;
 /* The worker's view of the stick: its library is open and its stem map is built. */
 usb[0].lib=(struct xz_shlib *)(void *)library;assert(current_media(0,&usb[0].media));usb[0].generation=usb[0].media.generation;usb[0].status=USB_READY;
 snprintf(usb[0].root,sizeof usb[0].root,"%s",stick);snprintf(analysis[0].root,sizeof analysis[0].root,"%s",stick);
 xz_shell_init(&shell);sample.route_up=1;
 load(0,1,1);load(1,2,1);refresh();
 assert(model.deck_count==4&&!has_wave(0)&&!has_wave(1)); /* asked for, not there yet: the ordinary wave draws */
 assert(work()==2);refresh();
 same_as_native(0,file[1]);same_as_native(1,file[2]);
 assert(memcmp(deck(0)->stems.columns,deck(1)->stems.columns,300));
 puts("PASS DECK 3/4 show the same stem columns decks 1 and 2 do, from an OverCue set and from a four-stem set");
 /* It stays through every refresh, and nothing is read again for it. */
 for(int i=0;i<5;i++){sample.snapshot_revision++;refresh();assert(!work()&&has_wave(0)&&has_wave(1));}
 /* The next track: the old picture goes at once, never under the new one; one without a set gets none. */
 load(0,3,2);refresh();assert(!has_wave(0)&&has_wave(1)&&work()==1);refresh();assert(!has_wave(0)&&!work());
 /* Two loads before the worker looks: only the last one's is shown. */
 load(0,1,3);refresh();load(0,2,4);refresh();assert(work()==1);refresh();same_as_native(0,file[2]);
 /* Instant Doubles and swaps: each deck its own. */
 load(1,1,5);refresh();work();refresh();same_as_native(1,file[1]);same_as_native(0,file[2]);
 puts("PASS a new track, no set, quick loads and doubles: always this track's picture, or none");
 /* The stick is pulled: the deck plays on from RAM and keeps its picture. Another stick with the same track numbers
    gives a deck of the old one nothing. */
 mounted=0;usb[0].lib=NULL;usb[0].generation=0;sample.snapshot_revision++;refresh();assert(has_wave(0)&&!work());
 mounted=1;media_table.slot[0].active=0;__atomic_store_n(&media_published[0],0,__ATOMIC_RELAXED);assert(current_media(0,&usb[0].media));
 uint32_t old=sample.deck[0].timeline.media_generation;usb[0].generation=usb[0].media.generation;assert(usb[0].generation!=old);
 usb[0].lib=(struct xz_shlib *)(void *)library;refresh();assert(has_wave(0)&&!work());
 /* A pull while the worker still has to read: no picture, no harm. */
 load(1,2,6);refresh();mounted=0;assert(work()==1);refresh();assert(!has_wave(1));mounted=1;
 /* Unloaded, and the cable out. */
 load(0,0,0);refresh();assert(!has_wave(0));
 sample.route_up=0;refresh();assert(model.deck_count==2);work();
 puts("PASS a pulled stick keeps the picture of what plays on; another stick, an unload and the cable leave none");
 for(int i=0;i<XZ_EXTRA_DECKS;i++)free(extra_stem_job[i].ready);
 xz_shana_free(analysis[0].index);xz_shana_stems_free(analysis[0].stems);
 assert(selected_lookups>0);
 return 0;
}
