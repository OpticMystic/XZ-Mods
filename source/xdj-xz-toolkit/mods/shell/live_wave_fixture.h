/* SPDX-License-Identifier: MIT */
#ifndef XZ_LIVE_WAVE_FIXTURE_H
#define XZ_LIVE_WAVE_FIXTURE_H
/* A synthetic 128 BPM track in three stems and the unit's own analysis of it (audio/stem_wave.h), for the live
   STEMS waveform previews (shell/preview_live_wave.c, ui/preview_live_wave_classic.c). Never device data. */
#include "../audio/stem_wave.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define RATE 44100u
#define TRACK_S 372u
static uint32_t rng=12345;
static float noise(void){rng=rng*1664525u+1013904223u;return (float)((rng>>8)&0xffff)/32768.0f-1.0f;}
/* Three stems of a club track on the fixture's grid: drums (kick, hats), harmonics (bass, chords), vocal. Sections as
   fx_section: intro, build, drop, break, build, drop, outro, eight bars each. seed varies the second track. */
static void synth(int16_t *pcm[3], size_t frames, unsigned seed) {
 const double beat=60.0/128.0,bar=4*beat;
 for(size_t i=0;i<frames;i++){
  double t=(double)i/RATE;int b=(int)(t/bar),section=(b/8)%7;
  int drop=section==2||section==5,brk=section==3,intro=section==0||section==6;
  double tb=fmod(t,beat),tq=fmod(t,beat/2);
  float kick=(!brk)?(float)(sin(2*M_PI*(50+80*exp(-tb*35))*tb)*exp(-tb*9)):0;
  float hat=(drop||section==1||section==4)?noise()*(float)exp(-tq*90)*0.25f:0;
  float bass=(!intro&&!brk)?(float)(0.35*sin(2*M_PI*(seed?49.0:43.65)*t)*(0.6+0.4*sin(2*M_PI*t/beat))):0;
  float chord=(float)((0.12+0.1*brk)*(sin(2*M_PI*349.2*t)+sin(2*M_PI*415.3*t)+sin(2*M_PI*523.3*t))*(0.6+0.4*sin(2*M_PI*t/(2*bar))));
  float vox=(brk||(drop&&b%2))?(float)(0.3*sin(2*M_PI*(392+60*sin(2*M_PI*t*0.7))*t)*(0.5+0.5*sin(2*M_PI*t/beat*0.5))):0;
  float s[3]={0.8f*kick+hat,bass+chord,vox};
  for(int k=0;k<3;k++){float v=s[k]*14000.0f;if(v>32767)v=32767;if(v<-32768)v=-32768;pcm[k][2*i]=pcm[k][2*i+1]=(int16_t)v;}
 }
}

/* The unit's analysis: stem heights (columns x 3) from the three stems, block by block, and the ordinary 3-band
   waveform from their mix. */
static void analyse(int16_t *pcm[3], size_t frames, uint8_t **heights, uint8_t **bands, uint32_t *columns) {
 struct xz_stem_wave_live l;memset(&l,0,sizeof l);
 if(xz_stem_wave_live_reset(&l,1,RATE,frames,"/preview"))exit(3);
 struct xz_stem_wave_work *w=xz_stem_wave_work_new(RATE);
 size_t most=(size_t)XZ_STEM_WAVE_BLOCK*l.step+2u*xz_stem_wave_context(RATE);
 int16_t *span[3];for(int k=0;k<3;k++)span[k]=malloc(most*4);
 float *mono=malloc(most*sizeof *mono);
 *bands=calloc(l.columns,3);
 uint8_t detail[XZ_STEM_WAVE_BLOCK*3];
 for(uint32_t b=0;b<l.blocks;b++){
  int64_t first;size_t n;xz_stem_wave_live_span(&l,b,&first,&n);
  for(int k=0;k<3;k++)for(size_t i=0;i<n;i++){int64_t f=first+(int64_t)i;int ok=f>=0&&(size_t)f<frames;
   span[k][2*i]=ok?pcm[k][2*f]:0;span[k][2*i+1]=ok?pcm[k][2*f+1]:0;}
  xz_stem_wave_live_add(&l,w,b,(const int16_t *const *)span,mono);
  for(size_t i=0;i<n;i++)mono[i]=((float)span[0][2*i]+span[1][2*i]+span[2][2*i]+span[0][2*i+1]+span[1][2*i+1]+span[2][2*i+1])/65536.0f;
  uint32_t cols=(uint32_t)((n-2u*xz_stem_wave_context(RATE))/l.step);
  xz_stem_wave_analyse(w,mono,cols,detail);
  memcpy(*bands+(size_t)b*XZ_STEM_WAVE_BLOCK*3,detail,(size_t)cols*3);
 }
 *heights=malloc((size_t)l.columns*3);memcpy(*heights,l.bands,(size_t)l.columns*3);*columns=l.columns;
 for(int k=0;k<3;k++)free(span[k]);
 free(mono);xz_stem_wave_work_free(w);xz_stem_wave_live_free(&l);
}

#endif
