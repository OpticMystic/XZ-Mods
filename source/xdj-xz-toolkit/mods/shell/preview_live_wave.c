/* Renders the live STEMS waveform (audio/stem_wave.h) on PLAY, MODERN, to PPM files in argv[1].
   A synthetic 128 BPM track (kicks on the fixture's grid, bass, chords, a vocal line in the breaks) is cut into
   three stems; the stem layer comes from the unit's own analysis of them (stem_wave.c, block by block as the store
   fills) and the ordinary 3-band waveform from the same analysis of their mix. States, deck 1 asking for live stems:
     nothing-in    asked, the server reading: ordinary waveform, the bar
     part-in       usable at the playhead, 40 % built: ordinary waveform (the stem layer waits for the whole track)
     all-in        every block analysed: the stem layer in the lane and the overview
     server-lost   gone mid-job: ordinary waveform, the failure line
     track-changed a new track on deck 1: its own ordinary waveform, nothing of the old stems
   The alternative not taken (stems where known, ordinary elsewhere) is spliced from part-in and all-in by
   unit
ender_wave.py, for the comparison.
   in the pad row, BELOW HALF, BELOW FULL, HIDDEN and the four-deck view. Never device data. */
#include "four_deck_fixtures.h"
#include "shell_internal.h"
#include "../live_progress.h"
#include "live_wave_fixture.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LANE_CAP 32768u   /* shell_runtime.c WAVE_SCROLL_CAP */
#define OVERVIEW 1024u    /* shell_runtime.c WAVE_OVERVIEW */
static struct fx_track track;
static uint16_t frame[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
static const char *out_dir;
static struct xz_shell_column lane[LANE_CAP], overview[OVERVIEW], stems_lane[LANE_CAP], other_lane[LANE_CAP], other_over[OVERVIEW];
static uint32_t lane_n, overview_n, stems_n, other_n, other_over_n;

static void shot(const struct xz_shell *u, const struct xz_shell_model *m, const char *name) {
 if(!xz_shell_render(u,m,frame,XZ_SHELL_WIDTH)){fprintf(stderr,"render failed: %s\n",name);exit(1);}
 char path[1024];snprintf(path,sizeof path,"%s/%s.ppm",out_dir,name);
 FILE *f=fopen(path,"wb");if(!f){perror(path);exit(1);}
 fprintf(f,"P6\n%d %d\n255\n",XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT);
 for(size_t i=0;i<sizeof frame/sizeof *frame;i++){
  unsigned p=frame[i];
  unsigned char rgb[3]={(unsigned char)(((p>>11)&31)*255/31),(unsigned char)(((p>>5)&63)*255/63),(unsigned char)((p&31)*255/31)};
  fwrite(rgb,1,3,f);
 }
 fclose(f);
}

/* shell_runtime_core.c xz_shrt_band_peak / xz_shrt_bin_columns, copied: the preview links only the renderer. */
static uint32_t band_peak(const uint8_t *bands, uint32_t count) {
 uint32_t histogram[256]={0};
 for(uint32_t i=0;i<count;i++){unsigned m=bands[i*3];if(bands[i*3+1]>m)m=bands[i*3+1];if(bands[i*3+2]>m)m=bands[i*3+2];histogram[m]++;}
 uint64_t target=((uint64_t)count*995+999)/1000,seen=0;
 for(unsigned v=0;v<256;v++){seen+=histogram[v];if(seen>=target)return v?v:1;}
 return 255;
}
static uint32_t bin(const uint8_t *bands, uint32_t count, uint32_t peak, struct xz_shell_column *out, uint32_t bins) {
 uint32_t n=count<bins?count:bins;if(!peak)peak=1;
 for(uint32_t i=0;i<n;i++){
  uint32_t first=(uint32_t)((uint64_t)i*count/n),end=(uint32_t)((uint64_t)(i+1)*count/n);
  unsigned v[3]={0,0,0};
  for(uint32_t j=first;j<end;j++)for(int b=0;b<3;b++)if(bands[j*3+b]>v[b])v[b]=bands[j*3+b];
  unsigned s[3];for(int b=0;b<3;b++){s[b]=v[b]*255u/peak;if(s[b]>255)s[b]=255;}
  out[i]=(struct xz_shell_column){(uint8_t)s[0],(uint8_t)s[1],(uint8_t)s[2]};
 }
 return n;
}

struct live { int stage, moving, fill, whole; };
static void deck_live(struct xz_shell_deck *d, struct live l) {
 d->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_LIVE_NOTE);
 d->live=(struct xz_shell_live){(uint8_t)l.stage,(uint8_t)l.moving,(uint16_t)l.fill,(uint16_t)l.whole,-1,0,0};
 d->live_note[0]=0;d->live_note_level=0;
 const char *full,*brief;
 int level=xz_live_stage_words((unsigned)l.stage,0,0,&full,&brief);
 if(level){snprintf(d->live_note,sizeof d->live_note,"LIVE STEMS \xc2\xb7 %s",full);d->live_note_level=level;}
}

enum state { NOTHING_IN, PART_IN, ALL_IN, SERVER_LOST, TRACK_CHANGED, STATES };
static const char *const state_names[STATES]={"nothing-in","part-in","all-in","server-lost","track-changed"};

/* Deck 1 in the given state; deck 2 plays prepared stems throughout (its stem layer from the same analysis). */
static void decks(struct xz_shell_model *m, enum state s) {
 for(int d=0;d<2;d++){
  struct xz_shell_deck *k=&m->deck[d];
  k->wave=(struct xz_shell_wave){lane,lane_n,TRACK_S*1000u};
  k->overview=(struct xz_shell_wave){overview,overview_n,TRACK_S*1000u};
  k->stems=(struct xz_shell_wave){stems_lane,stems_n,TRACK_S*1000u};
  k->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN);
  for(int i=0;i<3;i++)k->stem_gain[i]=XZ_SHELL_STEM_GAIN_MAX;
  k->stem_muted=0;k->total_ms=TRACK_S*1000;
 }
 struct xz_shell_deck *k=&m->deck[0];
 static const struct live stages[STATES]={{XZ_LIVE_STAGE_READING,1,0,0},{XZ_LIVE_STAGE_USABLE,0,1000,400},{XZ_LIVE_STAGE_COMPLETE,0,1000,1000},
  {XZ_LIVE_STAGE_LOST,0,300,0},{XZ_LIVE_STAGE_STARTING,1,0,0}};
 deck_live(k,stages[s]);
 if(s!=ALL_IN)k->stems=(struct xz_shell_wave){NULL,0,0}; /* the stem layer only once all is in */
 if(s==TRACK_CHANGED){
  k->wave=(struct xz_shell_wave){other_lane,other_n,TRACK_S*1000u};
  k->overview=(struct xz_shell_wave){other_over,other_over_n,TRACK_S*1000u};
  k->title="Another Track (Original Mix)";
 }
 if(s!=ALL_IN&&s!=PART_IN)k->known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN));
}

int main(int argc, char **argv) {
 if(argc<2)return 2;
 out_dir=argv[1];
 fx_track_build(&track,7);
 size_t frames=(size_t)RATE*TRACK_S;
 int16_t *pcm[3];for(int k=0;k<3;k++)pcm[k]=malloc(frames*4);
 uint8_t *heights,*bands;uint32_t columns;
 synth(pcm,frames,0);analyse(pcm,frames,&heights,&bands,&columns);
 uint32_t peak=band_peak(bands,columns);
 lane_n=bin(bands,columns,peak,lane,LANE_CAP);overview_n=bin(bands,columns,peak,overview,OVERVIEW);
 stems_n=bin(heights,columns,band_peak(heights,columns),stems_lane,LANE_CAP);
 uint8_t *h2,*b2;uint32_t c2;
 synth(pcm,frames,1);rng=999;analyse(pcm,frames,&h2,&b2,&c2);
 uint32_t p2=band_peak(b2,c2);other_n=bin(b2,c2,p2,other_lane,LANE_CAP);other_over_n=bin(b2,c2,p2,other_over,OVERVIEW);
 static const enum xz_shell_stem_layout layouts[]={XZ_SHELL_STEMS_PADS,XZ_SHELL_STEMS_BELOW_HALF,XZ_SHELL_STEMS_BELOW_FULL,XZ_SHELL_STEMS_HIDDEN};
 static const char *const names[]={"pads","row","rowfull","hidden"};
 struct xz_shell u;struct xz_shell_model m;
 for(int l=0;l<4;l++)for(int s=0;s<STATES;s++){
  xz_shell_init(&u);u.display.wave_color=XZ_SHELL_WAVE_STEMS;
  fx_model_full(&m,&track);
  m.stems_known=1;m.stems_on=1;m.stem_layout_known=1;m.stem_layout=layouts[l];m.live_server=s==SERVER_LOST?3:2;m.clock_ms=700;
  m.capabilities|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN|XZ_SHELL_CAP_STEM_BYPASS;
  decks(&m,(enum state)s);
  char name[96];snprintf(name,sizeof name,"wave-modern-%s-%s",names[l],state_names[s]);shot(&u,&m,name);
 }
 for(int s=0;s<STATES;s++){
  xz_shell_init(&u);u.display.wave_color=XZ_SHELL_WAVE_STEMS;
  fx_model_four(&m,&track);fx_extra_decks_no_stems(&m);
  m.stems_known=1;m.stems_on=1;m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_BELOW_FULL;m.live_server=s==SERVER_LOST?3:2;m.clock_ms=700;m.wave_order=1;
  m.capabilities|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN|XZ_SHELL_CAP_STEM_BYPASS;
  decks(&m,(enum state)s);
  char name[96];snprintf(name,sizeof name,"wave-modern-four-%s",state_names[s]);shot(&u,&m,name);
 }
 return 0;
}
