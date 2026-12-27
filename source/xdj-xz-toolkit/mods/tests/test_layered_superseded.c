/* SPDX-License-Identifier: MIT */
/* The waveform worker of decks 1 and 2 (ui/layered_wave_runtime.c) while it looks for a track's stems by content: a
   deck that moves on ends the search, and the next track is not kept waiting. */
#ifdef NDEBUG
#error The superseded load requires active assertions
#endif
#define _POSIX_C_SOURCE 200809L
#include <sys/time.h>
static long clock_ms=100000;
static int test_gettimeofday(struct timeval *t,void *zone){(void)zone;t->tv_sec=clock_ms/1000;t->tv_usec=clock_ms%1000*1000;return 0;}
#define gettimeofday test_gettimeofday
#include "../ui/layered_wave_runtime.c"
#include <assert.h>
/* What deck 1 holds, by the number of blocks the search has read. */
static int track_number,unreadable,search_blocks,searches,blocks_read,three_bands;
static void (*event)(int block);
int xz_ui_runtime_native_wave_visible(void){return 1;}
int xz_shell_runtime_owns(void){return 0;}
int xz_read_memory(uint32_t at,void *out,size_t n){
 if(at!=XZ126_PLAY_ENGINE_CELL||n!=4)return -1;
 *(uint32_t*)out=0x10000;return 0;
}
int xz126_deck_source_read(xz126_read_fn read,void *context,uint32_t engine,unsigned deck,struct xz126_deck_source *out){
 (void)read;(void)context;(void)engine;memset(out,0,sizeof *out);
 if(deck||unreadable)return -1;
 out->player=0x20000;out->file_frames=44100;
 snprintf(out->path,sizeof out->path,"/media/usb2/sda2/Contents/track-%d.wav",track_number);return 0;
}
int xz_pc_stems_native_source(unsigned d,struct xz_pc_stem_source *out){(void)d;memset(out,0,sizeof *out);return 0;}
void xz_pc_wave_state(void){}
int xz_pc_wave_native_stamp(unsigned s,struct xz_pc_wave_stamp *out){(void)s;(void)out;return 0;}
int xz_pc_wave_load(unsigned a,struct xz_wave_load *b,unsigned *c,uint32_t *d,uint32_t *e){(void)a;(void)b;(void)c;(void)d;(void)e;return -1;}
int xz_pc_wave_current(unsigned a,unsigned b,uint32_t c,uint32_t d,uint32_t e){(void)a;(void)b;(void)c;(void)d;(void)e;return 0;}
/* A track without stems, read block by block, 10 ms each, as overcue_file.c hashes it. */
int xz_wave_load_stems_with(const char *p,struct xz_wave_load *out,int (*cancelled)(void *),void *context){
 (void)p;memset(out,0,sizeof *out);searches++;
 for(blocks_read=0;blocks_read<search_blocks;){
  blocks_read++;clock_ms+=10;
  if(event)event(blocks_read);
  if(cancelled&&cancelled(context))return -1;
 }
 return -1;
}
int xz_wave_load_three_band(const char *p,struct xz_wave_load *out){
 (void)p;three_bands++;out->bands=calloc(3,1);assert(out->bands);out->count=out->normalization=1;out->kind=XZ_LAYERED_THREE_BAND;return 0;
}
void xz_wave_load_free(struct xz_wave_load *out){free(out->bands);memset(out,0,sizeof *out);}
uint32_t xz_wave_normalization(const uint8_t *b,uint32_t n,unsigned k){(void)b;(void)n;(void)k;return 1;}
uint32_t xz_wave_normalization_masked(const uint8_t *b,uint32_t n,unsigned k,const uint8_t *d,uint32_t c,uint32_t w){(void)b;(void)n;(void)k;(void)d;(void)c;(void)w;return 1;}
int xz_hook_arm(uint32_t a,const unsigned char g[8],void *f,void **o){(void)a;(void)g;(void)f;(void)o;return -1;}
void xz_log(const char *message){(void)message;}
static void next_track(int block){if(block==20)track_number++;}
static void other_mode(int block){if(block==20)mode=XZ_WAVE_THREE_BAND;}
static void rebound(int block){unreadable=block>=20&&block<120;}
static void gone(int block){if(block==20)unreadable=1;}
static int shows(int track){char want[64];snprintf(want,sizeof want,"track-%d.wav",track);return live[0]&&strstr(live[0]->path,want)!=NULL;}
static void step(void){clock_ms+=250;worker_step(now_ms());}
int main(void){
 started=1;mode=XZ_WAVE_STEMS;search_blocks=3000; /* 30 s */
 event=next_track;step();
 assert(blocks_read==20&&three_bands==0&&!live[0]);
 event=NULL;search_blocks=5;step(); /* the very next pass, no retry wait */
 assert(searches==2&&three_bands==1&&shows(1));
 /* The look changes: the search ends, and STEMS chosen again is not held back by the ended one. */
 track_number=5;search_blocks=3000;event=other_mode;step();
 assert(searches==3&&blocks_read==20);
 mode=XZ_WAVE_STEMS;event=NULL;search_blocks=5;step();
 assert(searches==4&&shows(5));
 /* The player rebinds its reader for a second: the search goes on. */
 track_number=6;search_blocks=300;event=rebound;step();
 assert(searches==5&&blocks_read==300&&shows(6));
 /* The track was unloaded: the search ends after the time an unreadable deck keeps its waveform. */
 track_number=7;search_blocks=3000;event=gone;step();
 assert(blocks_read>=20+SOURCE_LOST_MS/10&&blocks_read<=22+SOURCE_LOST_MS/10);
 for(unsigned i=0;i<RETIRE_SLOTS;i++)if(retired[i].p)prepared_free(retired[i].p);
 prepared_free(live[0]);
 puts("PASS a superseded stem search ends within a block and the next track loads at once");return 0;
}
