#ifdef NDEBUG
#error Axis tests require assertions
#endif
#include "shell_axis.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static int64_t old_px(int pps,int32_t ms){int64_t n=(int64_t)ms*pps+500;int64_t q=n/1000;return q-(n<0&&n%1000);}
static uint16_t before[800*80],after[800*80];
int main(void){
 struct xz_shell_deck d={0};
 int rates[]={0,1,7,123,5000,10000,10667,12345,20000,INT32_MAX};
 int32_t positions[]={INT32_MIN,-100000,-501,-1,0,1,469,500,123456,INT32_MAX};
 int pps_values[]={32,48,64,96,128,192,256};
 for(unsigned z=0;z<7;z++){
  int pps=pps_values[z];
  assert(sh_axis(pps,NULL).rate==10000u&&sh_axis_lower(NULL,4,0)==0);
  assert(sh_axis_px((struct sh_wave_axis){0,10000u},500)==0&&sh_axis_px_us((struct sh_wave_axis){-1,10000u},500000)==0);
  assert(sh_axis_ms((struct sh_wave_axis){0,10000u},48)==0);
  d.known=0;
  struct sh_wave_axis unknown=sh_axis(pps,&d);assert(unknown.rate==10000);
  d.known=XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO);
  d.tempo_x100=-10000;assert(sh_axis(pps,&d).rate==10000u);
  d.tempo_x100=INT32_MIN;assert(sh_axis(pps,&d).rate==10000u);
  d.tempo_x100=INT32_MAX;assert(sh_axis(pps,&d).rate==(uint32_t)(10000ll+INT32_MAX));
  struct sh_wave_axis max_rate={.pps=pps,.rate=UINT32_MAX};
  assert(sh_axis_px_us(max_rate,(int64_t)INT32_MIN*1000-999)<=sh_axis_px(max_rate,INT32_MIN));
  assert(sh_axis_px_us(max_rate,(int64_t)INT32_MAX*1000+999)>=sh_axis_px(max_rate,INT32_MAX));
  assert(sh_axis_ms(max_rate,sh_axis_px(max_rate,INT32_MAX)-1)<INT32_MAX);
  for(unsigned r=0;r<sizeof rates/sizeof rates[0];r++){
   d.tempo_x100=rates[r]-10000;struct sh_wave_axis a=sh_axis(pps,&d);
   assert(a.rate==(rates[r]>0?(uint32_t)rates[r]:10000u));
   for(unsigned i=0;i<sizeof positions/sizeof positions[0];i++){
    int32_t ms=positions[i];int64_t px=sh_axis_px(a,ms);
    if(a.rate==10000)assert(px==old_px(pps,ms));
    /* Microsecond path preserves exact integer-ms rounding without overflow. */
    assert(sh_axis_px_us(a,(int64_t)ms*1000)==px);
    int32_t back=sh_axis_ms(a,px);int64_t error=(int64_t)back-ms;if(error<0)error=-error;
    assert(error<=(int64_t)a.rate*1000/(pps*10000)+2);
    for(int delta=-800;delta<=800;delta+=400)(void)sh_axis_ms(a,px+delta);
   }
  }
 }
 /* Fractional multiplier uses the full rational scale, with no SYNC input.
   120->128 is approximated by the published nominal fader precision 10667. */
 struct sh_wave_axis a={.pps=96,.rate=10667},b={.pps=96,.rate=10000};
 assert(sh_axis_px(a,500)==45&&sh_axis_px(b,469)==45);
 int64_t sa=sh_axis_px(a,26000)-sh_axis_px(a,10000),sb=sh_axis_px(b,24375)-sh_axis_px(b,9375);assert(sa==sb);
 assert(sh_axis_px((struct sh_wave_axis){.pps=96,.rate=12345},100000)!=old_px(78,100000));
 /* Half-time / double-time (89 BPM vs 178 BPM): identical real-time scroll speed
    and exact 1:2 beat alignment at every zoom level, both nominal and pitched. */
 for(unsigned z=0;z<7;z++){
  int pps=pps_values[z];
  struct xz_shell_deck d89={.known=XZ_SHELL_KNOWN(XZ_SHELL_F_TRACK_BPM)|XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO),.track_bpm_x100=8900,.tempo_x100=0};
  struct xz_shell_deck d178={.known=XZ_SHELL_KNOWN(XZ_SHELL_F_TRACK_BPM)|XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO),.track_bpm_x100=17800,.tempo_x100=0};
  int pitch_tests[]={-600,0,350,800};
  for(unsigned p=0;p<sizeof pitch_tests/sizeof pitch_tests[0];p++){
   d89.tempo_x100=d178.tempo_x100=pitch_tests[p];
   struct sh_wave_axis a89=sh_axis(pps,&d89),a178=sh_axis(pps,&d178);
   assert(a89.rate==a178.rate);
   for(int beat=0;beat<=64;beat++){
    int32_t ms89=(int32_t)(((int64_t)beat*6000000+4450)/8900);
    int32_t ms178=(int32_t)(((int64_t)(2*beat)*6000000+8900)/17800);
    assert(sh_axis_px(a89,ms89)==sh_axis_px(a178,ms178));
   }
  }
  /* 89 BPM pitched +1.12% (~90 BPM) vs 180 BPM at 0%: 1 beat of 89 aligns with 2 beats of 180. */
  d89.tempo_x100=112;d178.track_bpm_x100=18000;d178.tempo_x100=0;
  struct sh_wave_axis a89p=sh_axis(pps,&d89),a180=sh_axis(pps,&d178);
  int32_t one_89=(int32_t)((6000000+4450)/8900),two_180=(int32_t)((2*6000000+9000)/18000);
  assert(sh_axis_px(a89p,one_89)==sh_axis_px(a180,two_180));
 }
 /* Different beat phase remains different, and unrelated 100 BPM spacing is 57.6 px. */
 assert(sh_axis_px(b,250)!=sh_axis_px(b,0));assert(sh_axis_px(b,600)==58);
 /* Cue and loop geometry use the same forward/inverse mapping. */
 int32_t cue=123456,loop_in=120000,loop_out=124000;
 assert(sh_axis_px(a,loop_in)<sh_axis_px(a,cue)&&sh_axis_px(a,cue)<sh_axis_px(a,loop_out));
 assert(sh_axis_ms(a,sh_axis_px(a,cue))>=cue-6&&sh_axis_ms(a,sh_axis_px(a,cue))<=cue+6);
 /* Existing preview API and normalized 1x entry have identical source sampling. */
 struct xz_shell_column columns[1000];memset(columns,0,sizeof columns);for(int i=0;i<1000;i++)columns[i].low=(uint8_t)(i%256);
 d=(struct xz_shell_deck){.known=XZ_SHELL_KNOWN(XZ_SHELL_F_WAVE),.wave={.columns=columns,.count=1000,.span_ms=10000}};
 struct xz_shell u={0};struct xz_shell_model m={0};struct xz_shell_rect rect={0,0,800,80};
 for(int mode=0;mode<3;mode++){
  u.display.wave_color=mode;memset(before,0,sizeof before);memset(after,0,sizeof after);
  sh_deck_lane((struct xz_canvas){.p=before,.stride=800,.width=800,.height=80},rect,39,&u,&m,&d,0,96);
  sh_deck_lane_axis((struct xz_canvas){.p=after,.stride=800,.width=800,.height=80},rect,39,&u,&m,&d,0,(struct sh_wave_axis){.pps=96,.rate=10000});
  assert(!memcmp(before,after,sizeof before));
 }
 /* A real source impulse and its marker share the scaled axis (within the
    existing column quantization), including the stem rendering path. */
 memset(columns,0,sizeof columns);columns[50].low=columns[50].high=255;
 for(int stem=0;stem<2;stem++){
  u.display.wave_color=stem?XZ_SHELL_WAVE_STEMS:XZ_SHELL_WAVE_3BAND;
  d.known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE);d.stems=d.wave;
  memset(after,0,sizeof after);
  sh_deck_lane_axis((struct xz_canvas){.p=after,.stride=800,.width=800,.height=80},rect,39,&u,&m,&d,0,(struct sh_wave_axis){.pps=96,.rate=20000});
  int first=-1,last=-1;for(int x=0;x<800;x++)for(int y=0;y<80;y++)if(after[y*800+x]){if(first<0)first=x;last=x;break;}
  assert(first>=23&&first<=25&&last<=26);
 }
 /* Slow positive tempo with sparse columns must not quantize columns/pixel
    up to 1/65536 and draw a completely different source region. */
 d.wave.span_ms=600000;d.stems=d.wave;u.display.wave_color=XZ_SHELL_WAVE_3BAND;
 memset(after,0,sizeof after);struct sh_wave_axis slow={.pps=96,.rate=1};
 int64_t marker=sh_axis_px(slow,30000);
 sh_deck_lane_axis((struct xz_canvas){.p=after,.stride=800,.width=800,.height=80},rect,39,&u,&m,&d,marker-400,slow);
 assert(after[40*800+400]!=0||after[40*800+401]!=0);
 /* Huge first_px saturates cleanly past w->count in both 16.16 and 32.32 samplers. */
 memset(before,0,sizeof before);memset(after,0,sizeof after);
 sh_deck_lane_axis((struct xz_canvas){.p=after,.stride=800,.width=800,.height=80},rect,39,&u,&m,&d,INT64_MAX,(struct sh_wave_axis){.pps=96,.rate=10000});
 assert(!memcmp(before,after,sizeof before));
 sh_deck_lane_axis((struct xz_canvas){.p=after,.stride=800,.width=800,.height=80},rect,39,&u,&m,&d,INT64_MAX,(struct sh_wave_axis){.pps=96,.rate=12345});
 assert(!memcmp(before,after,sizeof before));
 puts("PASS real-time pitch-scaled axis: nominal/fader rates, 89 vs 178 BPM 1:2 alignment, 120->128 match, bounds, cue/loop/seek and source sampling");return 0;
}
