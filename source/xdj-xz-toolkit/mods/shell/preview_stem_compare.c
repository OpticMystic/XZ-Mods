/* Renders one track's STEMS waveform twice on PLAY, MODERN, with the real drawing code: DECK 1 from the prepared
   stems' waveform (the XZ Mods app's analysis, builder/stem_waveforms.py), DECK 2 from the unit's own live analysis
   (audio/stem_wave.c) of the same stems, both at the same playhead. For looking at the two side by side.

     preview_stem_compare OUT_DIR NAME PREPARED LIVE ELAPSED_MS TOTAL_MS

   PREPARED and LIVE: columns x 3 bytes (drums, harmonics, vocal heights, 150 columns a second). Writes
   OUT_DIR/NAME-pads.ppm (stem pad row) and OUT_DIR/NAME-rowfull.ppm (stem buttons below, full lane). */
#include "four_deck_fixtures.h"
#include "shell_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LANE_CAP 32768u   /* shell_runtime.c WAVE_SCROLL_CAP */
#define OVERVIEW 1024u    /* shell_runtime.c WAVE_OVERVIEW */
static uint16_t frame[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];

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
static uint8_t *read_all(const char *path, uint32_t *columns) {
 FILE *f=fopen(path,"rb");if(!f){perror(path);exit(1);}
 fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);
 if(n<=0||n%3){fprintf(stderr,"%s: not columns x 3\n",path);exit(1);}
 uint8_t *b=malloc((size_t)n);
 if(!b||fread(b,1,(size_t)n,f)!=(size_t)n){perror(path);exit(1);}
 fclose(f);*columns=(uint32_t)(n/3);return b;
}
static void shot(const struct xz_shell *u, const struct xz_shell_model *m, const char *dir, const char *name) {
 if(!xz_shell_render(u,m,frame,XZ_SHELL_WIDTH)){fprintf(stderr,"render failed: %s\n",name);exit(1);}
 char path[1024];snprintf(path,sizeof path,"%s/%s.ppm",dir,name);
 FILE *f=fopen(path,"wb");if(!f){perror(path);exit(1);}
 fprintf(f,"P6\n%d %d\n255\n",XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT);
 for(size_t i=0;i<sizeof frame/sizeof *frame;i++){
  unsigned p=frame[i];
  unsigned char rgb[3]={(unsigned char)(((p>>11)&31)*255/31),(unsigned char)(((p>>5)&63)*255/63),(unsigned char)((p&31)*255/31)};
  fwrite(rgb,1,3,f);
 }
 fclose(f);
}

static struct xz_shell_column lane[2][LANE_CAP], over[2][OVERVIEW];

int main(int argc, char **argv) {
 if(argc!=7)return 2;
 uint32_t count[2];uint8_t *h[2]={read_all(argv[3],&count[0]),read_all(argv[4],&count[1])};
 uint32_t elapsed=(uint32_t)strtoul(argv[5],NULL,10),total=(uint32_t)strtoul(argv[6],NULL,10);
 uint32_t lane_n[2],over_n[2];
 for(int k=0;k<2;k++){
  uint32_t peak=band_peak(h[k],count[k]);
  lane_n[k]=bin(h[k],count[k],peak,lane[k],LANE_CAP);over_n[k]=bin(h[k],count[k],peak,over[k],OVERVIEW);
 }
 struct fx_track track;fx_track_build(&track,7);
 static const enum xz_shell_stem_layout layouts[]={XZ_SHELL_STEMS_PADS,XZ_SHELL_STEMS_BELOW_FULL};
 static const char *const names[]={"pads","rowfull"};
 for(int l=0;l<2;l++){
  struct xz_shell u;struct xz_shell_model m;
  xz_shell_init(&u);u.display.wave_color=XZ_SHELL_WAVE_STEMS;
  fx_model_full(&m,&track);
  m.stems_known=1;m.stems_on=1;m.stem_layout_known=1;m.stem_layout=layouts[l];m.clock_ms=700;
  m.capabilities|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN|XZ_SHELL_CAP_STEM_BYPASS;
  m.deck[0].master=0;m.deck[0].sync=0;m.deck[0].tempo_x100=0;
  m.deck[1]=m.deck[0];   /* the same deck twice: only the waveform differs */
  for(int d=0;d<2;d++){
   struct xz_shell_deck *k=&m.deck[d];
   k->title=d?"LIVE: ANALYSED ON THE UNIT":"PREPARED: THE APP'S WAVEFORM";k->artist="same stems";
   k->stems=(struct xz_shell_wave){lane[d],lane_n[d],total};
   k->wave=(struct xz_shell_wave){lane[d],lane_n[d],total};
   k->overview=(struct xz_shell_wave){over[d],over_n[d],total};
   k->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN);
   for(int i=0;i<3;i++)k->stem_gain[i]=XZ_SHELL_STEM_GAIN_MAX;
   k->stem_muted=0;k->total_ms=total;k->elapsed_ms=elapsed;k->loop.active=0;k->playing=1;
  }
  char name[256];snprintf(name,sizeof name,"%s-%s",argv[2],names[l]);shot(&u,&m,argv[1],name);
 }
 return 0;
}
