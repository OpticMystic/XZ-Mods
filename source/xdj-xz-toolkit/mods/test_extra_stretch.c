/* SPDX-License-Identifier: GPL-2.0-only */
#ifdef NDEBUG
#error "Stretch acceptance requires active assertions"
#endif
#include "audio/stretch.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static struct xz_stretch stretch;
static float output[44100*3*2];
static unsigned reads;
struct input { uint32_t rate; int silent, fail, started; int64_t next; unsigned backwards; };
static int source(void *context,int64_t first,uint32_t count,float *out) {
 struct input *in=context;reads++;
 assert(count<=XZ_STRETCH_SOURCE);
 if(in->fail)return -1;
 if(in->started&&first<in->next)in->backwards++;
 in->started=1;in->next=first+count;
 for(uint32_t i=0;i<count;i++)for(unsigned ch=0;ch<2;ch++){
  int64_t frame=first+i;
  out[i*2+ch]=frame<0||in->silent?0:(float)(.4*sin(6.283185307179586*(ch?660:440)*(double)frame/in->rate));
 }
 return 0;
}
static double frequency(unsigned channel,unsigned start,unsigned count) {
 unsigned crossings=0;double first=0,last=0;
 for(unsigned i=start+1;i<start+count;i++){
  double a=output[(i-1)*2+channel],b=output[i*2+channel];
  if(a<=0&&b>0){
   double at=(double)i-1-a/(b-a);
   if(!crossings)first=at;
   last=at;crossings++;
  }
 }
 assert(crossings>100);
 return (crossings-1)*44100.0/(last-first);
}

/* ---- Beats keep their time (reported: decks 3/4 with MASTER TEMPO sounded like they briefly sped up and slowed down).
   A 128 BPM track: kick on the beat, offbeat bass, a quiet chord and hats. Every kick of the output is found by its
   own shape and compared with an even grid at the new tempo. 0.7.0 moved kicks by up to 22 ms from beat to beat. */
#define BEAT_SECONDS 14
static float *beat_track;static int64_t beat_frames;static uint32_t beat_rate;
static double beat_period;           /* the reader repeats every this many source frames (a loop), 0 none */
static double kick(double t){
 if(t<0||t>.35)return 0;
 double phase=6.283185307179586*(45*t+(120.0-45)*(1-exp(-25*t))/25);
 return .55*(1-exp(-t*2000))*exp(-t/.12)*sin(phase);
}
static void make_beats(uint32_t rate){
 beat_rate=rate;beat_frames=(int64_t)(BEAT_SECONDS+2)*rate;
 free(beat_track);beat_track=calloc((size_t)beat_frames*2,sizeof(float));assert(beat_track);
 double beat=60.0/128;uint32_t lcg=12345;
 for(int64_t i=0;i<beat_frames;i++){
  double t=(double)i/rate,v=kick(fmod(t,beat)),off=fmod(t+beat/2,beat);
  if(off<.2)v+=.28*sin(6.283185307179586*55*t)*(1-exp(-off*400))*exp(-off/.15);
  v+=.05*(sin(6.283185307179586*110*t)+sin(6.283185307179586*138.59*t)+sin(6.283185307179586*164.81*t));
  lcg=lcg*1664525u+1013904223u;
  double hat_at=fmod(t+beat/4,beat/2),hat=hat_at<.03?.08*((lcg>>8)/8388608.0-1)*exp(-hat_at/.01):0;
  beat_track[i*2]=(float)(v+hat);beat_track[i*2+1]=(float)(v-hat*.5);
 }
}
static int beats_source(void *context,int64_t first,uint32_t count,float *out){
 (void)context;
 for(uint32_t i=0;i<count;i++){
  int64_t f=first+i;
  if(beat_period>0)f=(int64_t)fmod((double)f,beat_period);
  out[i*2]=f>=0&&f<beat_frames?beat_track[f*2]:0;out[i*2+1]=f>=0&&f<beat_frames?beat_track[f*2+1]:0;
 }
 return 0;
}
/* 9.9 MB, so on the heap: verify_extra_arm.py starts the test through ld-linux.so.3, which qemu-arm maps at 0x400000,
   and a BSS this size laid out from the executable's fixed base would cover the loader. */
#define BEATS_OUT_FLOATS ((size_t)44100*BEAT_SECONDS*2*2)
static float *beats_out;
/* Where the kick nearest guess starts, in output frames: template match, coarse then fine, parabolic peak. */
static float kick_shape[1400];
static double kick_match(long at,int stride){
 double acc=0;
 for(int n=0;n<1400;n+=stride)acc+=kick_shape[n]*(beats_out[(at+n)*2]+beats_out[(at+n)*2+1]);
 return acc;
}
static double find_kick(double guess,long frames){
 if(!kick_shape[1])for(int n=0;n<1400;n++)kick_shape[n]=(float)kick(n/44100.0);
 long lo=(long)guess-2200,hi=(long)guess+2200;
 if(lo<0)lo=0;
 if(hi+1400+8>=frames)return NAN;
 long at=lo;double best=-1e30;
 for(long s=lo;s<=hi;s+=4){double c=kick_match(s,8);if(c>best){best=c;at=s;}}
 long from=at-6<lo?lo:at-6,to=at+6>hi?hi:at+6;best=-1e30;
 for(long s=from;s<=to;s++){double c=kick_match(s,1);if(c>best){best=c;at=s;}}
 double y0=kick_match(at-1,1),y1=best,y2=kick_match(at+1,1),den=y0-2*y1+y2;
 return (double)at+(fabs(den)>1e-12?.5*(y0-y2)/den:0);
}
/* Kick times against the even grid: largest change from one beat to the next and overall spread, in ms. */
static void kick_timing(long frames,double tempo,double *step_ms,double *spread_ms){
 double beat_out=60.0/128/tempo*44100,err[256],mean=0;int m=0;
 for(int k=2;m<256;k++){
  double at=find_kick(k*beat_out,frames);
  if(!isfinite(at))break;
  err[m++]=(at-k*beat_out)/44.1;
 }
 assert(m>20);
 for(int i=0;i<m;i++)mean+=err[i]/m;
 double lo=1e9,hi=-1e9,worst=0;
 for(int i=0;i<m;i++){
  if(err[i]-mean<lo)lo=err[i]-mean;
  if(err[i]-mean>hi)hi=err[i]-mean;
  if(i&&fabs(err[i]-err[i-1])>worst)worst=fabs(err[i]-err[i-1]);
 }
 *step_ms=worst;*spread_ms=hi-lo;
}
/* exit_at > 0: the loop ends there, at the first block whose position is in the loop's first half (the player then
   plays on without a jump): the source is read again without the loop and the position goes on past OUT. */
static long render_beats_exit(double tempo,double loop_frames,long exit_at){
 double step=(double)beat_rate/44100*tempo,position=0;
 long total=(long)(BEAT_SECONDS/tempo*44100*.97);
 if(total>44100L*BEAT_SECONDS*2)total=44100L*BEAT_SECONDS*2;
 beat_period=loop_frames;stretch.period=loop_frames;
 xz_stretch_reset(&stretch);
 for(long done=0;done<total;){
  unsigned n=(unsigned)(total-done<256?total-done:256);
  if(exit_at>0&&beat_period>0&&done>=exit_at&&position<loop_frames/2){
   beat_period=0;stretch.period=0;xz_stretch_reread(&stretch);
  }
  assert(xz_stretch_render(&stretch,position,step,beat_rate,beats_source,NULL,beats_out+done*2,n));
  position+=n*step;done+=n;
  if(beat_period>0&&position>=loop_frames)position-=loop_frames;   /* the player wraps its position at OUT */
 }
 assert(exit_at<=0||beat_period==0);
 beat_period=0;stretch.period=0;
 return total;
}
static long render_beats(double tempo,double loop_frames){return render_beats_exit(tempo,loop_frames,0);}
static void test_beats(void){
 const double tempos[]={.84,.94,.97,1,1.03,1.06,1.16};
 for(unsigned r=0;r<2;r++){
  make_beats(r?48000:44100);
  for(unsigned t=0;t<sizeof tempos/sizeof *tempos;t++){
   double step_ms,spread_ms;
   kick_timing(render_beats(tempos[t],0),tempos[t],&step_ms,&spread_ms);
   printf("beats rate=%u tempo=%.2f worst beat-to-beat %.2f ms spread %.2f ms\n",beat_rate,tempos[t],step_ms,spread_ms);
   assert(step_ms<3&&spread_ms<4);
  }
 }
 /* A four-beat loop: the position wraps at OUT and the stretcher follows the wrap with the loop length. */
 make_beats(44100);
 for(unsigned t=0;t<3;t++){
  double tempo=t==0?.94:t==1?1.06:1.16,step_ms,spread_ms;
  kick_timing(render_beats(tempo,4*60.0/128*44100),tempo,&step_ms,&spread_ms);
  printf("loop tempo=%.2f worst beat-to-beat %.2f ms spread %.2f ms\n",tempo,step_ms,spread_ms);
  assert(step_ms<3&&spread_ms<4);
 }
 /* Leaving the loop mid-pass, as the player does when nothing in flight went round it: the beats go on in time. */
 for(unsigned t=0;t<3;t++){
  double tempo=t==0?.94:t==1?1.06:1.16,step_ms,spread_ms,loop=4*60.0/128*44100;
  kick_timing(render_beats_exit(tempo,loop,(long)(2.2*loop/tempo)),tempo,&step_ms,&spread_ms);
  printf("loop exit tempo=%.2f worst beat-to-beat %.2f ms spread %.2f ms\n",tempo,step_ms,spread_ms);
  assert(step_ms<3&&spread_ms<4);
 }
 /* A jump to where the audio already is (a loop exit) carries the content offset: no skip at the restart. Steady
    noise (no slow swells), so no onset asks for a correction near the restart and the content offset is unambiguous. */
 {uint32_t lcg=99;float low=0;
  for(int64_t i=0;i<beat_frames;i++){lcg=lcg*1664525u+1013904223u;low+=.3f*((float)((lcg>>8)/8388608.0-1)-low);
   beat_track[i*2]=beat_track[i*2+1]=.5f*low;}}
 for(unsigned t=0;t<2;t++){
  double tempo=t?1.06:.94;
  double worst=0;unsigned measured=0;
  for(unsigned trial=0;trial<16;trial++){
   double position=0;
   long cut=44100+trial*2777;
   xz_stretch_reset(&stretch);
   for(long done=0;done<cut+4096;){
    unsigned n=(unsigned)(done<cut&&cut-done<256?cut-done:256);
    if(done==cut){
     double carry;assert(xz_stretch_carry(&stretch,&carry));
     xz_stretch_reset(&stretch);xz_stretch_seed(&stretch,carry);
    }
    assert(xz_stretch_render(&stretch,position,tempo,44100,beats_source,NULL,beats_out+done*2,n));
    position+=n*tempo;done+=n;
   }
   /* the content offset (source frames against the nominal place) of the 10 ms before and after the restart; within
    a grain the content runs at the original speed, so the offset grows by 1 - tempo per frame */
   double lag[2],match[2];
   for(unsigned side=0;side<2;side++){
    long from=side?cut:cut-441;double best=-2;
    for(int l=-1100;l<=1100;l++){
     double c=0,a=0,b=0;
     for(long n=0;n<441;n++){
      double at=from*tempo+l+n,f=floor(at),x=beats_out[(from+n)*2];   /* a grain plays at the original speed */
      double y=beat_track[(long)f*2]+(at-f)*(beat_track[(long)f*2+2]-beat_track[(long)f*2]);
      c+=x*y;a+=x*x;b+=y*y;
     }
     c/=sqrt(a*b)+1e-12;
     if(c>best){best=c;lag[side]=l;}
    }
    match[side]=best;
   }
   /* Measured where one stream plays before the restart; inside a splice the stretcher moves to the new grain
      anyway, restart or not. */
   if(match[0]<.9)continue;
   assert(match[1]>.9);
   double skip=fabs(lag[1]-lag[0]-441*(1-tempo))/44.1;
   if(skip>worst)worst=skip;
   measured++;
  }
  /* An offset that drifted past the search window is clamped to it: at most HOP * |1 - tempo| frames, 1.4 ms here.
     Before, every restart went back to the nominal place: skips up to 11.6 ms. */
  printf("restart tempo=%.2f worst content skip %.2f ms over %u restarts\n",tempo,worst,measured);
  assert(measured>=10&&worst<2);
 }
 free(beat_track);beat_track=NULL;
}
/* A steady bass stays steady: the level over one 55 Hz period never dips more than 0.5 dB. */
static void test_steady_bass(void){
 make_beats(44100);
 for(int64_t i=0;i<beat_frames;i++)beat_track[i*2]=beat_track[i*2+1]=(float)(.5*sin(6.283185307179586*55*i/44100.0));
 const double tempos[]={.84,.94,1.06,1.16};
 for(unsigned t=0;t<4;t++){
  long frames=render_beats(tempos[t],0);
  double low=1e9,high=-1e9;
  for(long a=44100;a+802<frames;a+=100){
   double e=0;for(int n=0;n<802;n++)e+=beats_out[(a+n)*2]*beats_out[(a+n)*2];
   double db=10*log10(e/802+1e-20);if(db<low)low=db;if(db>high)high=db;
  }
  printf("bass tempo=%.2f level range %.3f dB\n",tempos[t],high-low);
  assert(high-low<.5);
 }
 free(beat_track);beat_track=NULL;
}
int main(void) {
 const double speeds[]={.1,.5,.84,1,1.16,2};
 clock_t began=clock();
 for(unsigned r=0;r<3;r++)for(unsigned t=0;t<sizeof speeds/sizeof *speeds;t++){
  struct input in={.rate=r==0?32000:r==1?44100:96000};
  double step=(double)in.rate/44100*speeds[t],position=0;
  xz_stretch_reset(&stretch);
  for(unsigned done=0;done<44100*3;){
   unsigned n=44100*3-done;if(n>256)n=256;
   assert(xz_stretch_render(&stretch,position,step,in.rate,source,&in,output+done*2,n));
   position+=n*step;done+=n;
  }
  assert(fabs(position-3.0*in.rate*speeds[t])<.001);
  assert(in.backwards==0); /* Overlap reuse keeps the decoder sequential. */
  for(unsigned ch=0;ch<2;ch++){
   double energy=0;
   for(unsigned i=44100;i<44100*3;i++){
    float x=output[i*2+ch];assert(isfinite(x)&&fabsf(x)<=.401f);energy+=x*x;
   }
   energy/=88200;
   double hz=frequency(ch,44100,88200),wanted=ch?660:440;
   printf("rate=%u tempo=%.2f channel=%u hz=%.3f energy=%.5f\n",in.rate,speeds[t],ch,hz,energy);
   assert(fabs(hz-wanted)<1.5&&energy>.05&&energy<.1);
   if(speeds[t]==1){
    double error=0;
    for(unsigned i=44100;i<44100*3;i++){
     double d=output[i*2+ch]-.4*sin(6.283185307179586*wanted*i/44100.0);
     error+=d*d;
    }
    assert(sqrt(error/88200)<.003);
   }
  }
 }
 struct input silent={.rate=44100,.silent=1};
 xz_stretch_reset(&stretch);
 assert(xz_stretch_render(&stretch,10000,1,44100,source,&silent,output,256));
 for(unsigned i=0;i<512;i++)assert(output[i]==0); /* A reset never carries old-track audio. */
 xz_stretch_reset(&stretch);silent.fail=1;
 assert(!xz_stretch_render(&stretch,10000,1,44100,source,&silent,output,256));
 assert(!xz_stretch_render(&stretch,0,NAN,44100,source,&silent,output,256));
 double cpu=(double)(clock()-began)/CLOCKS_PER_SEC;
 beats_out=malloc(BEATS_OUT_FLOATS*sizeof *beats_out);assert(beats_out);
 test_beats();test_steady_bass();
 free(beats_out);beats_out=NULL;
 printf("PASS pitch-preserving stereo, duration tags, silence/reset, bounded reads=%u; host CPU %.3fs for 54s audio; beats even, loop wraps, restarts, steady bass\n",
        reads,cpu);
 return 0;
}
