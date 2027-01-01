/* CLASSIC's live STEMS waveform: the unit's own analysis of a synthetic track (shell/live_wave_fixture.h) drawn by
 * the production layered renderer (layered_wave.c) on the native 536x268 surface, as layered_wave_runtime.c hands
 * it over: the ordinary 3-band waveform while the live stems are not all in, the stem layer once they are.
 * usage: preview_live_wave_classic OUTPUT_DIR   (classic-wave-ordinary.ppm, classic-wave-stems.ppm) */
#include "layered_wave.h"
#include "layered_wave_source.h"
#include "themes.h"
#include "../shell/live_wave_fixture.h"
#include <stdio.h>
static uint16_t rgb565(uint32_t c){return (uint16_t)(((c>>19)&31)<<11|((c>>10)&63)<<5|((c>>3)&31));}
static uint16_t pixels[536*268];
static int draw(const char *dir,const char *name,const uint8_t *bands,uint32_t count,unsigned kind){
 const struct xz_theme_palette *p=xz_theme_palette(0);
 struct xz_layered_data data={bands,count,xz_wave_normalization(bands,count,kind),kind,{rgb565(p->stem[0]),rgb565(p->stem[1]),rgb565(p->stem[2])}};
 memset(pixels,0,sizeof pixels);
 /* Deck 1 at native zoom (1 column a column) at 82.5 s, deck 2 zoomed out (4 a column) at 41 s, as the shell
    fixture's decks. */
 static const unsigned at[2]={(unsigned)(82.5*150),(unsigned)(41.0*150)};
 for(unsigned deck=0;deck<2;deck++)for(unsigned x=0;x<536;x++){
  unsigned per=deck?4:1,first=at[deck]-268*per+x*per;
  if(first+per>count)continue;
  if(!xz_layered_column(pixels,536,536,268,x,65+deck*136,52,&data,first,first+per,0,0,NULL))return 4;
 }
 for(unsigned deck=0;deck<2;deck++)for(unsigned d=0;d<52;d++)
  memcpy(pixels+(65+deck*136+1+d)*536,pixels+(65+deck*136-d)*536,536*2);
 for(unsigned deck=0;deck<2;deck++)for(unsigned y=14;y<118;y++)pixels[(deck*136+y)*536+268]=0xffff;
 char path[1024];snprintf(path,sizeof path,"%s/%s.ppm",dir,name);
 FILE *f=fopen(path,"wb");if(!f)return 5;fprintf(f,"P6\n536 268\n255\n");
 for(unsigned i=0;i<536*268;i++){unsigned q=pixels[i];unsigned char b[3]={(unsigned char)(((q>>11)&31)*255/31),(unsigned char)(((q>>5)&63)*255/63),(unsigned char)((q&31)*255/31)};fwrite(b,1,3,f);}
 fclose(f);return 0;
}
int main(int argc,char **argv){
 if(argc!=2)return 2;
 size_t frames=(size_t)RATE*TRACK_S;
 int16_t *pcm[3];for(int k=0;k<3;k++)pcm[k]=malloc(frames*4);
 uint8_t *heights,*bands;uint32_t columns;
 synth(pcm,frames,0);analyse(pcm,frames,&heights,&bands,&columns);
 /* The ordinary waveform: analyse() and PWV7 are already in low, mid, high order. */
 int rc=draw(argv[1],"classic-wave-ordinary",bands,columns,XZ_LAYERED_THREE_BAND);
 if(!rc)rc=draw(argv[1],"classic-wave-stems",heights,columns,XZ_LAYERED_STEMS);
 return rc;
}
/* layered_wave_source.c's prepared-stems lookup is not used here. */
struct xz_oc_open_options;
int xz_oc_bundle_with(const char *source, char *folder, size_t capacity, const struct xz_oc_open_options *options) { (void)options; (void)source; (void)folder; (void)capacity; return -1; }
