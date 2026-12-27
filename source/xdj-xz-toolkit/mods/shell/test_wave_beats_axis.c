#ifdef NDEBUG
#error Beat axis acceptance requires assertions
#endif
#include "shell_axis.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct xz_shell_beat beats[65537];
static unsigned checks;
#define CHECK(e) do {assert(e);checks++;}while(0)
static int64_t magnitude(int64_t x){return x<0?-x:x;}
static void properties(void){
 const int zooms[]={32,48,64,96,128,192,256};
 const int originals[]={8900,12000,15000,17800};
 for(int original=0;original<4;original++){
  int bpm=originals[original];
  for(int i=0;i<65537;i++){
   int64_t ms=123+((int64_t)i*6000000+bpm/2)/bpm;
   beats[i]=(struct xz_shell_beat){(int32_t)ms,(uint8_t)(1+i%4)};
  }
  /* Pitch each source BPM to 120 BPM effective tempo. */
  int tempo=(int)((120000000LL+bpm/2)/bpm)-10000;
  struct xz_shell_deck d={.known=XZ_SHELL_KNOWN(XZ_SHELL_F_GRID)|XZ_SHELL_KNOWN(XZ_SHELL_F_TRACK_BPM)|XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO),
   .grid=beats,.grid_count=65537,.track_bpm_x100=bpm,.tempo_x100=tempo};
  for(int z=0;z<7;z++){
   struct sh_wave_axis a=sh_axis(zooms[z],&d);
   int ppb=zooms[z]/2;
   for(int where=0;where<4;where++){
    int index=(int[]){0,30,32481,65535}[where];
    int32_t head=beats[index].ms;
    CHECK(sh_axis_lower(beats,65537,head)==(uint32_t)index);
    if(index+1<65537){
     int64_t span_px=sh_axis_px(a,beats[index+1].ms)-sh_axis_px(a,beats[index].ms);
     CHECK(magnitude(span_px-ppb)<=1);
    }
    for(int i=0;i<5;i++){
     int32_t ms=(int32_t[]){INT32_MIN,-4000,0,123,INT32_MAX}[i];
     int64_t px=sh_axis_px(a,ms);
     CHECK(px>=sh_axis_px(a,INT32_MIN)&&px<=sh_axis_px(a,INT32_MAX));
     CHECK(sh_axis_px_us(a,(int64_t)ms*1000)==px);
     CHECK(sh_axis_ms(a,INT64_MIN)==INT32_MIN&&sh_axis_ms(a,INT64_MAX)==INT32_MAX);
    }
    /* SYNC / master / display BPM / total_ms flags never change the axis. */
    struct sh_wave_axis base=a;
    d.known|=XZ_SHELL_KNOWN(XZ_SHELL_F_BPM)|XZ_SHELL_KNOWN(XZ_SHELL_F_TOTAL)|XZ_SHELL_KNOWN(XZ_SHELL_F_MASTER)|XZ_SHELL_KNOWN(XZ_SHELL_F_SYNC)|XZ_SHELL_KNOWN(XZ_SHELL_F_SYNC_STATUS);
    for(int mode=0;mode<5;mode++){
     d.master=(mode==0);d.sync=mode&1;d.sync_status=(enum xz_shell_sync_status)mode;
     d.bpm_x100=9000+1000*mode;d.total_ms=INT32_MAX-mode;
     struct sh_wave_axis next=sh_axis(zooms[z],&d);
     CHECK(next.rate==base.rate&&sh_axis_px(next,head+123)==sh_axis_px(base,head+123));
    }
   }
  }
 }
}
static void invalid_and_missing(void){
 /* Missing tempo, zero/negative effective rate, or absent/malformed grid all keep clean 1x real-time scale. */
 struct xz_shell_deck d={0};
 for(int i=0;i<10000;i++){
  int32_t ms=i*1931-500000;struct sh_wave_axis a=sh_axis(96,&d);
  int64_t n=(int64_t)ms*96+500;CHECK(sh_axis_px(a,ms)==sh_axis_floor(n,1000));
 }
 d.known=XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO)|XZ_SHELL_KNOWN(XZ_SHELL_F_TRACK_BPM);
 d.track_bpm_x100=17800;d.tempo_x100=-10000;
 struct sh_wave_axis stopped=sh_axis(96,&d);
 CHECK(stopped.rate==10000u&&sh_axis_px(stopped,500)==48&&sh_axis_ms(stopped,48)==500);
 d.tempo_x100=-50000;
 CHECK(sh_axis(96,&d).rate==10000u);
}
int main(void){properties();invalid_and_missing();printf("PASS realtime beat axis checks=%u lower_search/pitch_rate/us_parity/master_sync_invariance/bounds\n",checks);return 0;}
