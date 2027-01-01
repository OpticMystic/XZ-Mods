#ifndef XZ_SHELL_AXIS_H
#define XZ_SHELL_AXIS_H
#include "shell_internal.h"
#include <limits.h>
/* Real-time track pixels: one wall-clock second spans pps pixels at the deck's
   own speed: that of the sound where it is known (DECK 1/2, whose tempo_x100 is
   only the slider's while SYNC plays another speed), else 10000 + tempo_x100. */
struct sh_wave_axis { int pps; uint32_t rate; };
static inline int64_t sh_axis_floor(int64_t a,int64_t b){int64_t q=a/b;return q-((a%b)!=0&&a<0);}
static inline int64_t sh_pitch_rate(const struct xz_shell_deck *d){
 if(!d)return 10000;
 return d->pitch_rate_ppm>0?(d->pitch_rate_ppm+50ll)/100:sh_has(d,XZ_SHELL_F_TEMPO)?10000ll+d->tempo_x100:10000;
}
static inline struct sh_wave_axis sh_axis(int pps,const struct xz_shell_deck *d){
 int64_t rate=sh_pitch_rate(d);
 return (struct sh_wave_axis){.pps=pps,.rate=rate>0?(uint32_t)rate:10000u};
}
/* Lower-bound search over sorted beat-grid timestamps. */
static inline uint32_t sh_axis_lower(const struct xz_shell_beat *g,uint32_t n,int32_t ms){
 if(!g)return 0;
 uint32_t lo=0,hi=n;
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(g[mid].ms<ms)lo=mid+1;else hi=mid;}
 return lo;
}
static inline int64_t sh_axis_px(struct sh_wave_axis a,int32_t ms){
 if(a.pps<=0)return 0;
 int64_t rate=a.rate?a.rate:10000u;
 return sh_axis_floor((int64_t)ms*a.pps*20+rate,rate*2);
}
/* Fractional native frame coordinates without overflowing at the signed-ms
   limits. Integer-ms inputs retain exactly the existing pixel rounding. */
static inline int64_t sh_axis_px_us(struct sh_wave_axis a,int64_t us){
 if(a.pps<=0)return 0;
 int64_t rate=a.rate?a.rate:10000u,ms=us/1000,rem=us%1000;
 int64_t p=ms*a.pps,q=p/rate,r=p%rate;
 return q*10+sh_axis_floor(r*1000+rem*a.pps+rate*50,rate*100);
}
static inline int32_t sh_axis_ms(struct sh_wave_axis a,int64_t px){
 if(a.pps<=0)return 0;
 if(px<=sh_axis_px(a,INT32_MIN))return INT32_MIN;
 if(px>=sh_axis_px(a,INT32_MAX))return INT32_MAX;
 int64_t rate=a.rate?a.rate:10000u;
 int64_t value=sh_axis_floor(px*rate,(int64_t)a.pps*10);
 return value<INT32_MIN?INT32_MIN:value>INT32_MAX?INT32_MAX:(int32_t)value;
}
void sh_deck_lane_axis(struct xz_canvas,struct xz_shell_rect,int amp,const struct xz_shell *,const struct xz_shell_model *,const struct xz_shell_deck *,int64_t first_px,struct sh_wave_axis);
#endif
