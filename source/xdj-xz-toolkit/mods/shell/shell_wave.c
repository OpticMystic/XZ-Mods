#include "../key/music.h"
#include "../key/notation.h"
/* Waveforms, playhead extrapolation and key text, shared by every screen so a
   deck reads the same on the play screen, the status strips and the lists.

   Waveforms write RGB565 spans straight into the canvas: one palette lookup per
   colour mode, no division per pixel. Lanes sample the track by real-time
   tempo-scaled pixel, so an audio column lands on the same
   pixel phase every frame while the lane scrolls and nothing shimmers. */
#include "shell_internal.h"
#include "shell_axis.h"
#include "../ui/deck_colour.h"
#include "../xz_draw_slots.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define C565(c) ((uint16_t)((((c)>>8)&0xf800)|(((c)>>5)&0x7e0)|(((c)>>3)&31)))
static inline uint16_t c565(uint32_t c) { return C565(c); }

/* Front to back: high over mid over low, as the flagship's 3BAND draws. The played part of an overview greys out. */
static _Thread_local uint16_t band_ink[2][3]={{C565(SH_WAVE_LOW),C565(SH_WAVE_MID),C565(SH_WAVE_HIGH)},{C565(0x343434),C565(0x5c5c5c),C565(0x8c8c8c)}};
static _Thread_local uint32_t band_rgb[3]={SH_WAVE_LOW,SH_WAVE_MID,SH_WAVE_HIGH};
static _Thread_local uint16_t band_overlap=C565(0xa96b27);
static _Thread_local uint32_t preview_rgb[3]={SH_WAVE_LOW,SH_WAVE_MID,SH_WHITE};
void sh_wave_colors(const struct xz_shell_model *m){
 static const uint32_t standard[3]={SH_WAVE_LOW,SH_WAVE_MID,SH_WAVE_HIGH};
 band_overlap=c565(m->wave_band_rgb[0]||m->wave_band_rgb[1]?xz_blend(m->wave_band_rgb[1]?m->wave_band_rgb[1]:SH_WAVE_MID,SH_BLACK,80):0xa96b27);
 for(int i=0;i<3;i++){band_rgb[i]=m->wave_band_rgb[i]?m->wave_band_rgb[i]:standard[i];band_ink[0][i]=c565(band_rgb[i]);preview_rgb[i]=m->wave_band_rgb[i]?m->wave_band_rgb[i]:i==2?SH_WHITE:standard[i];}
}
const uint32_t *sh_wave_band_rgb(void){return preview_rgb;}
enum { SHADES=16 };
#define BLUE_CH(a,b,n) ((((unsigned)(a)*(256u-(n))+(unsigned)(b)*(n))>>8)&255u)
#define BLUE_E(i) C565((BLUE_CH(0x0a,0xc8,(i)*16u)<<16)|(BLUE_CH(0x46,0xe4,(i)*16u)<<8)|BLUE_CH(0xc8,0xff,(i)*16u))
static const uint16_t blue_lut[SHADES]={
 BLUE_E(0),BLUE_E(1),BLUE_E(2),BLUE_E(3),BLUE_E(4),BLUE_E(5),BLUE_E(6),BLUE_E(7),
 BLUE_E(8),BLUE_E(9),BLUE_E(10),BLUE_E(11),BLUE_E(12),BLUE_E(13),BLUE_E(14),BLUE_E(15)
};
#undef BLUE_E
#undef BLUE_CH
#define R24_1(i) ((i)?((1u<<24)+(unsigned)(i)-1u)/(unsigned)(i):0u)
#define R24_16(b) R24_1((b)+0),R24_1((b)+1),R24_1((b)+2),R24_1((b)+3),R24_1((b)+4),R24_1((b)+5),R24_1((b)+6),R24_1((b)+7), \
                  R24_1((b)+8),R24_1((b)+9),R24_1((b)+10),R24_1((b)+11),R24_1((b)+12),R24_1((b)+13),R24_1((b)+14),R24_1((b)+15)
static const uint32_t recip24[256]={
 R24_16(0x00),R24_16(0x10),R24_16(0x20),R24_16(0x30),R24_16(0x40),R24_16(0x50),R24_16(0x60),R24_16(0x70),
 R24_16(0x80),R24_16(0x90),R24_16(0xa0),R24_16(0xb0),R24_16(0xc0),R24_16(0xd0),R24_16(0xe0),R24_16(0xf0)
};
#undef R24_16
#undef R24_1
_Static_assert(sizeof recip24/sizeof *recip24==256,"recip24");
#define R16_1(i) ((i)?65536u/(uint32_t)(i):0u)
#define R16_16(b) R16_1((b)+0),R16_1((b)+1),R16_1((b)+2),R16_1((b)+3),R16_1((b)+4),R16_1((b)+5),R16_1((b)+6),R16_1((b)+7), \
                  R16_1((b)+8),R16_1((b)+9),R16_1((b)+10),R16_1((b)+11),R16_1((b)+12),R16_1((b)+13),R16_1((b)+14),R16_1((b)+15)
static const uint32_t recip16[766]={
 R16_16(  0),R16_16( 16),R16_16( 32),R16_16( 48),R16_16( 64),R16_16( 80),R16_16( 96),R16_16(112),
 R16_16(128),R16_16(144),R16_16(160),R16_16(176),R16_16(192),R16_16(208),R16_16(224),R16_16(240),
 R16_16(256),R16_16(272),R16_16(288),R16_16(304),R16_16(320),R16_16(336),R16_16(352),R16_16(368),
 R16_16(384),R16_16(400),R16_16(416),R16_16(432),R16_16(448),R16_16(464),R16_16(480),R16_16(496),
 R16_16(512),R16_16(528),R16_16(544),R16_16(560),R16_16(576),R16_16(592),R16_16(608),R16_16(624),
 R16_16(640),R16_16(656),R16_16(672),R16_16(688),R16_16(704),R16_16(720),R16_16(736),
 R16_1(752),R16_1(753),R16_1(754),R16_1(755),R16_1(756),R16_1(757),R16_1(758),
 R16_1(759),R16_1(760),R16_1(761),R16_1(762),R16_1(763),R16_1(764),R16_1(765)
};
#undef R16_16
#undef R16_1
_Static_assert(sizeof recip16/sizeof *recip16==766,"recip16");
/* BLUE: one blue per column, whitening with the share of highs. 24-bit ceil reciprocal matches
   high*(SHADES-1)/peak bit-identically for all 0<=high<=peak<=255 with zero division or atomic barrier per column. */
static inline uint16_t blue_shade(int high, int peak) {
 int t=peak>0?(int)((uint32_t)(high*(SHADES-1))*recip24[peak>255?255:peak]>>24):0;
 if(t>=SHADES)t=SHADES-1;
 return blue_lut[t];
}
/* 65536/v, so RGB scales a column to full brightness without dividing. */
static inline uint32_t reciprocal(int v) {
 return recip16[v<1?1:v>255?255:v];
}
/* RGB: lows red, mids green, highs blue, mixed into one colour per column. */
static uint16_t rgb_mix(int low, int mid, int high, int peak) {
 /* Most of the floor shared by all three bands comes off first, or busy
    columns would wash out to white. */
 int floor=sh_min(low,sh_min(mid,high))*5/8;
 low-=floor;mid-=floor;high-=floor;peak-=floor;
 uint32_t k=reciprocal(peak)*255u;
 uint32_t r=(uint32_t)low*k>>16,g=(uint32_t)mid*k>>16,b=(uint32_t)high*k>>16;
 return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
}

struct span_canvas { uint16_t *p; size_t stride; int x0, y0, x1, y1; };
static int clip(struct xz_canvas c, int x, int y, int w, int h, struct span_canvas *s) {
 if(!c.p)return 0;
 s->p=c.p;s->stride=c.stride;
 s->x0=sh_max(0,x);s->y0=sh_max(0,y);s->x1=sh_min(c.width,x+w);s->y1=sh_min(c.height,y+h);
 return s->x1>s->x0&&s->y1>s->y0;
}
static void vspan(const struct span_canvas *s, int x, int y0, int y1, uint16_t ink) {
 if(y0<s->y0)y0=s->y0;
 if(y1>s->y1)y1=s->y1;
 uint16_t *q=s->p+(size_t)y0*s->stride+(size_t)x;
 for(int y=y0;y<y1;y++,q+=s->stride)*q=ink;
}
static inline void band_max(const struct xz_shell_wave *w, uint32_t from, uint32_t to, int out[3]) {
 if(to<=from+1){
  const struct xz_shell_column *q=&w->columns[from];
  out[0]=q->low;out[1]=q->mid;out[2]=q->high;
  return;
 }
 if(to>w->count)to=w->count;
 int low=0,mid=0,high=0;
 for(const struct xz_shell_column *q=w->columns+from,*end=w->columns+to;q<end;q++){
  if(q->low>low)low=q->low;
  if(q->mid>mid)mid=q->mid;
  if(q->high>high)high=q->high;
 }
 out[0]=low;out[1]=mid;out[2]=high;
}
enum { SCALE_CACHE=4, OV_CACHE_W=400, OV_CACHE_H=48 };
struct ov_cache_key {
 const struct xz_shell_column *cols;
 uint32_t count,span_ms,hash,valid_hash;
 uint32_t colors[3];
 int w,h,top_pad,rail_after,mode,use_stems,stem_muted;
};
struct ov_cache_entry {
 int valid;
 struct ov_cache_key key;
 uint16_t unplayed[OV_CACHE_W*OV_CACHE_H];
 uint16_t played[OV_CACHE_W*OV_CACHE_H];
};
struct ov_cache_bank {
 struct ov_cache_entry deck[XZ_SHELL_DECKS];
};
struct wave_scale_cache {
 struct { int valid,size; int16_t table[256]; } entry[SCALE_CACHE];
 unsigned next_slot;
};
XZ_DRAW_SLOT_POOL(struct wave_scale_cache, wave_scale_cache)
XZ_DRAW_SLOT_POOL(struct ov_cache_bank, ov_cache_bank)
void sh_wave_prepare(void) { wave_scale_cache_prepare(1); ov_cache_bank_prepare(1); }
static void scale_table_fill(int size, int16_t *t) {
 if(size<=0){for(int v=0;v<256;v++)t[v]=(int16_t)(v*size/255);}
 else{
  int q=0,rem=0;t[0]=0;
  for(int v=1;v<256;v++){rem+=size;while(rem>=255){rem-=255;q++;}t[v]=(int16_t)q;}
 }
}
static const int16_t *scale_table_for(int size, int16_t fallback[256]) {
 struct wave_scale_cache *c=wave_scale_cache();
 if(!c){scale_table_fill(size,fallback);return fallback;}
 for(int i=0;i<SCALE_CACHE;i++)if(c->entry[i].valid&&c->entry[i].size==size)return c->entry[i].table;
 int slot=(int)(c->next_slot++&(SCALE_CACHE-1));
 scale_table_fill(size,c->entry[slot].table);
 c->entry[slot].size=size;c->entry[slot].valid=1;
 return c->entry[slot].table;
}

/* 65536/sum for the sum of three stems, 1..765. */
static inline uint32_t stem_reciprocal(int sum) {
 return recip16[sum<1?1:sum>765?765:sum];
}
/* Mirrored about cy, size px each way at full scale. Disjoint spans avoid 2x-3x vertical overdraw. */
static inline void column_centered_ink(const struct span_canvas *s, int x, int cy, const int16_t *scale, const int band[3], enum xz_shell_wave_color mode, const uint16_t ink[3], uint16_t overlap_ink) {
 if(mode==XZ_SHELL_WAVE_3BAND){
  if(!(band[0]|band[1]|band[2]))return;
  /* Detail gains are relative 1 : 0.75 : 0.15; preview stacking has its own scale. */
  int low=scale[band[0]],mid=scale[(band[1]*3+2)>>2],high=scale[((band[2]*3+10)*3277)>>16];
  int outer=sh_max(low,mid),overlap=sh_min(low,mid);
  int covered=-1;
  /* Detail bands share an axis: each height is independent. Highs draw in front. */
  if(band[2]){
   vspan(s,x,cy-high,cy+high+1,ink[2]);
   covered=high;
  }
  if(band[0]&&band[1]&&overlap>covered){
   if(covered<0)vspan(s,x,cy-overlap,cy+overlap+1,overlap_ink);
   else{
    vspan(s,x,cy-overlap,cy-covered,overlap_ink);
    vspan(s,x,cy+covered+1,cy+overlap+1,overlap_ink);
   }
   covered=overlap;
  }
  if((band[0]||band[1])&&outer>covered){
   uint16_t out_ink=ink[low>mid?0:1];
   if(covered<0)vspan(s,x,cy-outer,cy+outer+1,out_ink);
   else{
    vspan(s,x,cy-outer,cy-covered,out_ink);
    vspan(s,x,cy+covered+1,cy+outer+1,out_ink);
   }
  }
  return;
 }
 int peak=sh_max(band[0],sh_max(band[1],band[2]));
 if(!peak)return;
 int h=scale[peak];
 uint16_t col=mode==XZ_SHELL_WAVE_RGB?rgb_mix(band[0],band[1],band[2],peak):blue_shade(band[2],peak);
 vspan(s,x,cy-h,cy+h+1,col);
}
/* Rising from the baseline (bottom), height px at full scale. */
static inline void column_bottom_ink(const struct span_canvas *s, int x, int base, const int16_t *scale, const int band[3], enum xz_shell_wave_color mode, int played, const uint16_t inks[2][3]) {
 if(mode==XZ_SHELL_WAVE_3BAND){
  int sum=band[0]+band[1]+band[2];
  if(!sum)return;
  int outer=scale[sh_max(band[0],sh_max(band[1],band[2]))];
  uint32_t r=stem_reciprocal(sum)*(uint32_t)outer;
  int h2=(int)((uint32_t)band[2]*r>>16),mid=(int)((uint32_t)(band[1]+band[2])*r>>16);
  const uint16_t *k=inks[played?1:0];
  if(outer>mid)vspan(s,x,base-outer,base-mid,k[0]);
  if(mid>h2)vspan(s,x,base-mid,base-h2,k[1]);
  if(h2>0)vspan(s,x,base-h2,base,k[2]);
  return;
 }
 int peak=sh_max(band[0],sh_max(band[1],band[2]));
 if(!peak)return;
 uint16_t ink=played?inks[1][1]:mode==XZ_SHELL_WAVE_RGB?rgb_mix(band[0],band[1],band[2],peak):blue_shade(band[2],peak);
 vspan(s,x,base-scale[peak],base,ink);
}

/* Columns per track pixel in 16.16 (at nominal 1x) or 32.32 (when tempo-scaled),
   and the columns pixel p shows: the ones whose start falls within half a pixel
   of p's centre, so a sound lands on the pixel its time rounds to, the same
   rounding the playhead and every marker use. */
struct lane_sampler { uint64_t centre,step,half; unsigned shift; };
static uint64_t sample_fixed(double value){return !(value>0)?0:value>=(double)UINT64_MAX?UINT64_MAX:(uint64_t)value;}
static struct lane_sampler lane_sampler(const struct xz_shell_wave *w,struct sh_wave_axis axis,int64_t first){
 struct lane_sampler s={0};
 uint32_t rate=axis.rate?axis.rate:10000u;
 if(first<0)first=0;
 if(rate==10000u){
  uint64_t cpp=((uint64_t)w->count*1000u<<16)/((uint64_t)w->span_ms*(uint64_t)axis.pps);
  s.step=cpp?cpp:1;s.shift=16;
  s.centre=(uint64_t)first>UINT64_MAX/s.step?UINT64_MAX:(uint64_t)first*s.step;
 }else{
  /* One division per lane. 32 fractional bits retain sparse data at very slow
     positive tempo; anchor before quantizing the step so long source offsets
     do not accumulate step-rounding error. No floating work in the pixel loop. */
  double step=(double)w->count*1000.*4294967296.*rate/((double)w->span_ms*axis.pps*10000.);
  s.step=sample_fixed(step);s.shift=32;s.centre=sample_fixed((double)first*step);
 }
 s.half=s.step/2;return s;
}
static inline void lane_range16(struct lane_sampler *s,uint64_t *from,uint64_t *to){
 *from=(s->centre>s->half?s->centre-s->half:0)>>16;
 *to=(UINT64_MAX-s->centre<s->half?UINT64_MAX:s->centre+s->half)>>16;
 s->centre=UINT64_MAX-s->centre<s->step?UINT64_MAX:s->centre+s->step;
}
static inline void lane_range32(struct lane_sampler *s,uint64_t *from,uint64_t *to){
 *from=(s->centre>s->half?s->centre-s->half:0)>>32;
 *to=(UINT64_MAX-s->centre<s->half?UINT64_MAX:s->centre+s->half)>>32;
 s->centre=UINT64_MAX-s->centre<s->step?UINT64_MAX:s->centre+s->step;
}
static inline void lane_range(struct lane_sampler *s,uint64_t *from,uint64_t *to){
 if(s->shift==16)lane_range16(s,from,to);
 else lane_range32(s,from,to);
}
static void wave_lane_axis(struct xz_canvas c, struct xz_shell_rect r, int amp, const struct xz_shell_wave *w, enum xz_shell_wave_color mode, int64_t first_px, struct sh_wave_axis axis) {
 struct span_canvas s;
 if(!w->columns||!w->count||!w->span_ms||axis.pps<=0||!clip(c,r.x,r.y,r.w,r.h,&s))return;
 int16_t scale_fb[256];
 const int16_t *scale=scale_table_for(amp,scale_fb);
 const uint16_t ink0[3]={band_ink[0][0],band_ink[0][1],band_ink[0][2]};
 const uint16_t ov_ink=band_overlap;
 int cy=r.y+r.h/2;
 int64_t source_start=sh_axis_px(axis,0),start=first_px+s.x0-r.x;
 if(start<source_start)start=source_start;
 struct lane_sampler sampler=lane_sampler(w,axis,start);
 int shift16=(sampler.shift==16);
 for(int x=s.x0;x<s.x1;x++){
  int64_t p=first_px+(x-r.x);
  if(p<source_start)continue;
  uint64_t from,to;
  if(shift16)lane_range16(&sampler,&from,&to);
  else lane_range32(&sampler,&from,&to);
  if(from>=w->count)break;
  int band[3];band_max(w,(uint32_t)from,(uint32_t)to,band);
  column_centered_ink(&s,x,cy,scale,band,mode,ink0,ov_ink);
 }
}
void sh_wave_lane(struct xz_canvas c, struct xz_shell_rect r, int amp, const struct xz_shell_wave *w, enum xz_shell_wave_color mode, int64_t first_px, int pps) {
 wave_lane_axis(c,r,amp,w,mode,first_px,(struct sh_wave_axis){.pps=pps,.rate=10000});
}
void sh_wave_overview(struct xz_canvas c, struct xz_shell_rect r, const struct xz_shell_wave *w, enum xz_shell_wave_color mode, int played_x) {
 struct span_canvas s;
 if(!w->columns||!w->count||r.w<=0||!clip(c,r.x,r.y,r.w,r.h,&s))return;
 int16_t scale_fb[256];
 const int16_t *scale=scale_table_for(r.h,scale_fb);
 const uint16_t inks[2][3]={{band_ink[0][0],band_ink[0][1],band_ink[0][2]},{band_ink[1][0],band_ink[1][1],band_ink[1][2]}};
 uint64_t cpp=((uint64_t)w->count<<16)/(uint64_t)r.w;
 if(!cpp)cpp=1;
 for(int x=s.x0;x<s.x1;x++){
  uint64_t from=((uint64_t)(x-r.x)*cpp)>>16,to=((uint64_t)(x-r.x+1)*cpp)>>16;
  if(from>=w->count)break;
  int band[3];band_max(w,(uint32_t)from,(uint32_t)to,band);
  column_bottom_ink(&s,x,r.y+r.h,scale,band,mode,x<played_x,inks);
 }
}

/* ---- 3-stem layer ----
   Stacked as the stems mod draws it: drums outermost, harmonics, vocal at the core. The column is as
   tall as its loudest stem and each layer as thick as that stem's share. Each layer reads like its stem
   button: a darker interior colour inside, a bright outline along its outer edge. The outline is the
   layer's edge row plus the climb from the previous column's edge, so it runs unbroken as the shape
   rises and falls, at a few pixels per column. A muted stem is a dim grey with no outline. */
struct stem_ink { uint16_t fill[3], stroke[3]; int outline[3]; };
static void stem_inks(const struct xz_shell_model *m, const struct xz_shell_deck *d, int played, struct stem_ink *k) {
 static const uint32_t played_rgb[3]={0x343434,0x5c5c5c,0x8c8c8c};
 for(int stem=0;stem<3;stem++){
  uint32_t bright=sh_stem_bright(m,stem);
  /* The middle layer holds the bass of a four-stem set too: it goes grey when neither sounds. */
  unsigned layer=stem==1&&sh_stem_count(d)==4?10u:1u<<stem;
  int muted=sh_has(d,XZ_SHELL_F_STEM_MUTE)&&(d->stem_muted&layer)==layer;
  if(played){k->fill[stem]=k->stroke[stem]=c565(played_rgb[stem]);k->outline[stem]=0;}
  else if(muted){k->fill[stem]=k->stroke[stem]=c565(0x2a2a2a);k->outline[stem]=0;}
  else{k->fill[stem]=c565(sh_stem_wave_fill(bright));k->stroke[stem]=c565(bright);k->outline[stem]=1;}
 }
}
/* The loudest source column of [from,to). A narrow transient must survive
   tempo-scaled low zoom just as it does in the original waveform. */
static const struct xz_shell_column *stem_pick(const struct xz_shell_wave *w, uint32_t from, uint32_t to, int detail) {
 if(to<=from)to=from+1;
 if(to>w->count)to=w->count;
 uint32_t step=!detail&&to-from>16?(to-from)>>4:1;
 const struct xz_shell_column *best=&w->columns[from];int loudest=-1;
 for(uint32_t i=from;i<to;i+=step){
  const struct xz_shell_column *q=&w->columns[i];
  int sum=q->low+q->mid+q->high;
  if(sum>loudest){loudest=sum;best=q;}
 }
 return best;
}
/* Layer boundaries, outward from the centre: vocal to core, harmonics to inner, drums to total. */
static void stem_heights(const struct xz_shell_column *q, const int16_t *scale, int *core, int *inner, int *total) {
 int sum=q->low+q->mid+q->high;
 *total=scale[sh_max(q->low,sh_max(q->mid,q->high))];
 uint32_t k=stem_reciprocal(sum)*(uint32_t)*total;
 *core=sum?(int)(q->high*k>>16):0;
 *inner=sum?(int)((q->mid+q->high)*k>>16):0;
}
/* One mirrored column: three fill spans each side, then each layer's outline from its edge to the
   previous column's edge (prev[layer], -1 when that layer was absent there). */
static void stem_column_centered(const struct span_canvas *s, int x, int cy, int core, int inner, int total, const struct stem_ink *k, int prev[3]) {
 int edge=sh_min(cy-s->y0,s->y1-1-cy);
 if(total>edge)total=edge;
 if(inner>total)inner=total;
 if(core>inner)core=inner;
 const int bound[4]={total,inner,core,0};
 for(int layer=0;layer<3;layer++){
  int outer=bound[layer],in=bound[layer+1];
  if(outer<=in){prev[layer]=-1;continue;}
  vspan(s,x,cy-outer,cy-in,k->fill[layer]);
  vspan(s,x,cy+in+1,cy+outer+1,k->fill[layer]);
 }
 for(int layer=0;layer<3;layer++){
  int outer=bound[layer],in=bound[layer+1];
  if(outer<=in)continue;
  int was=prev[layer];prev[layer]=outer;
  if(!k->outline[layer])continue;
  int lo=outer-1,hi=outer;
  if(was>=0){lo=sh_min(lo,was);hi=sh_max(hi,was);}
  lo=sh_max(lo,in+1);hi=sh_min(hi,edge);
  if(hi<lo)continue;
  vspan(s,x,cy-hi,cy-lo+1,k->stroke[layer]);
  vspan(s,x,cy+lo,cy+hi+1,k->stroke[layer]);
 }
}
static inline int stem_col_valid(const uint8_t *valid, uint32_t i) {
 return !valid||((valid[i>>3]>>(i&7u))&1u);
}
static const struct xz_shell_column *stem_pick_valid(const struct xz_shell_wave *w, const uint8_t *valid, uint32_t from, uint32_t to, int detail) {
 if(!valid)return stem_pick(w,from,to,detail);
 if(to<=from)to=from+1;
 if(to>w->count)to=w->count;
 uint32_t step=!detail&&to-from>16?(to-from)>>4:1;
 const struct xz_shell_column *best=NULL;int loudest=-1;
 uint32_t checked=0,ok=0;
 for(uint32_t i=from;i<to;i+=step){
  checked++;
  if(!stem_col_valid(valid,i))continue;
  ok++;
  const struct xz_shell_column *q=&w->columns[i];
  int sum=q->low+q->mid+q->high;
  if(sum>loudest){loudest=sum;best=q;}
 }
 if(detail)return ok==checked?best:NULL;
 return (ok&&ok*2>=checked)?best:NULL;
}
static void stem_lane(const struct xz_shell_model *m, const struct xz_shell_deck *d, struct xz_canvas c, struct xz_shell_rect r, int amp, int64_t first_px, struct sh_wave_axis axis) {
 const struct xz_shell_wave *w=&d->stems;
 const uint8_t *valid=d->stems_valid;
 struct span_canvas s;
 if(axis.pps<=0||!clip(c,r.x,r.y,r.w,r.h,&s))return;
 struct stem_ink k;stem_inks(m,d,0,&k);
 int16_t scale_fb[256];
 const int16_t *scale=scale_table_for(amp,scale_fb);
 const uint16_t ink0[3]={band_ink[0][0],band_ink[0][1],band_ink[0][2]};
 const uint16_t ov_ink=band_overlap;
 int cy=r.y+r.h/2,prev[3]={-1,-1,-1};
 int64_t source_start=sh_axis_px(axis,0),start=first_px+s.x0-r.x;
 if(start<source_start)start=source_start;
 struct lane_sampler sampler=lane_sampler(w,axis,start);
 int shift16=(sampler.shift==16);
 int have_fb=valid&&sh_has(d,XZ_SHELL_F_WAVE)&&d->wave.columns&&d->wave.count&&d->wave.span_ms;
 struct lane_sampler fb_sampler={0};
 if(have_fb)fb_sampler=lane_sampler(&d->wave,axis,start);
 for(int x=s.x0;x<s.x1;x++){
  int64_t p=first_px+(x-r.x);
  if(p<source_start)continue;
  uint64_t from,to;
  if(shift16)lane_range16(&sampler,&from,&to);
  else lane_range32(&sampler,&from,&to);
  uint64_t fb_from=0,fb_to=0;
  if(have_fb)lane_range(&fb_sampler,&fb_from,&fb_to);
  if(from>=w->count)break;
  const struct xz_shell_column *q=stem_pick_valid(w,valid,(uint32_t)from,(uint32_t)to,1);
  if(!q){
   prev[0]=prev[1]=prev[2]=-1;
   if(have_fb&&fb_from<d->wave.count){
    int band[3];band_max(&d->wave,(uint32_t)fb_from,(uint32_t)fb_to,band);
    column_centered_ink(&s,x,cy,scale,band,XZ_SHELL_WAVE_3BAND,ink0,ov_ink);
   }
   continue;
  }
  if(!q->low&&!q->mid&&!q->high){prev[0]=prev[1]=prev[2]=-1;continue;}
  int core,inner,total;stem_heights(q,scale,&core,&inner,&total);
  stem_column_centered(&s,x,cy,core,inner,total,&k,prev);
  /* The centre row takes the innermost stem that sounds. */
  int centre=q->high?2:q->mid?1:0;
  vspan(&s,x,cy,cy+1,k.outline[centre]&&total<=1?k.stroke[centre]:k.fill[centre]);
 }
}
/* The overview rises from the bottom: three fill spans and a one-pixel outline on each layer's top. */
static void stem_overview(const struct xz_shell_model *m, const struct xz_shell_deck *d, struct xz_canvas c, struct xz_shell_rect r, int played_x) {
 const struct xz_shell_wave *w=&d->stems;
 const uint8_t *valid=d->stems_valid;
 struct span_canvas s;
 if(r.w<=0||!clip(c,r.x,r.y,r.w,r.h,&s))return;
 struct stem_ink k[2];stem_inks(m,d,0,&k[0]);stem_inks(m,d,1,&k[1]);
 int16_t scale_fb[256];
 const int16_t *scale=scale_table_for(r.h,scale_fb);
 const uint16_t inks[2][3]={{band_ink[0][0],band_ink[0][1],band_ink[0][2]},{band_ink[1][0],band_ink[1][1],band_ink[1][2]}};
 uint64_t cpp=((uint64_t)w->count<<16)/(uint64_t)r.w;
 if(!cpp)cpp=1;
 int have_fb=valid&&sh_has(d,XZ_SHELL_F_OVERVIEW)&&d->overview.columns&&d->overview.count;
 uint64_t fb_cpp=0;
 if(have_fb){fb_cpp=((uint64_t)d->overview.count<<16)/(uint64_t)r.w;if(!fb_cpp)fb_cpp=1;}
 int base=r.y+r.h,prev[3]={-1,-1,-1};
 for(int x=s.x0;x<s.x1;x++){
  uint64_t from=((uint64_t)(x-r.x)*cpp)>>16,to=((uint64_t)(x-r.x+1)*cpp)>>16;
  if(from>=w->count)break;
  const struct xz_shell_column *q=stem_pick_valid(w,valid,(uint32_t)from,(uint32_t)to,0);
  if(!q){
   prev[0]=prev[1]=prev[2]=-1;
   if(have_fb){
    uint64_t fb_from=((uint64_t)(x-r.x)*fb_cpp)>>16,fb_to=((uint64_t)(x-r.x+1)*fb_cpp)>>16;
    if(fb_from<d->overview.count){
     int band[3];band_max(&d->overview,(uint32_t)fb_from,(uint32_t)fb_to,band);
     column_bottom_ink(&s,x,base,scale,band,XZ_SHELL_WAVE_3BAND,x<played_x,inks);
    }
   }
   continue;
  }
  int core,inner,total;stem_heights(q,scale,&core,&inner,&total);
  const struct stem_ink *ink=&k[x<played_x];
  const int bound[4]={total,inner,core,0};
  for(int layer=0;layer<3;layer++){
   int outer=bound[layer],in=bound[layer+1];
   if(outer<=in){prev[layer]=-1;continue;}
   vspan(&s,x,base-outer,base-in,ink->fill[layer]);
   int was=prev[layer];prev[layer]=outer;
   if(!ink->outline[layer])continue;
   int lo=outer,hi=outer;
   if(was>=0){lo=sh_min(lo,was);hi=sh_max(hi,was);}
   lo=sh_max(lo,in+1);
   if(hi>=lo)vspan(&s,x,base-hi,base-lo+1,ink->stroke[layer]);
  }
 }
}

/* ---- a deck's waveforms in the chosen colour ---- */
int sh_stem_wave_ready(const struct xz_shell_deck *d) {
 return sh_has(d,XZ_SHELL_F_STEM_WAVE)&&d->stems.columns&&d->stems.count&&d->stems.span_ms;
}
void sh_deck_lane_axis(struct xz_canvas c, struct xz_shell_rect r, int amp, const struct xz_shell *u, const struct xz_shell_model *m, const struct xz_shell_deck *d, int64_t first_px, struct sh_wave_axis axis) {
 enum xz_shell_wave_color mode=sh_deck_wave_color(u,d);
 if(mode==XZ_SHELL_WAVE_STEMS){
  if(sh_stem_wave_ready(d)){stem_lane(m,d,c,r,amp,first_px,axis);return;}
  mode=XZ_SHELL_WAVE_3BAND;
 }
 if(sh_has(d,XZ_SHELL_F_WAVE))wave_lane_axis(c,r,amp,&d->wave,mode,first_px,axis);
}
void sh_deck_overview(struct xz_canvas c, struct xz_shell_rect r, const struct xz_shell *u, const struct xz_shell_model *m, const struct xz_shell_deck *d, int played_x) {
 enum xz_shell_wave_color mode=sh_deck_wave_color(u,d);
 if(mode==XZ_SHELL_WAVE_STEMS){
  if(sh_stem_wave_ready(d)){stem_overview(m,d,c,r,played_x);return;}
  mode=XZ_SHELL_WAVE_3BAND;
 }
 if(sh_has(d,XZ_SHELL_F_OVERVIEW))sh_wave_overview(c,r,&d->overview,mode,played_x);
}
static uint32_t ov_wave_fingerprint(const struct xz_shell_wave *w) {
 uint32_t h=2166136261u^w->count;
 if(!w->columns||!w->count)return h;
 uint32_t step=w->count<=16u?1u:(w->count>>4);
 if(!step)step=1u;
 for(uint32_t i=0;i<w->count;i+=step){
  const struct xz_shell_column *q=&w->columns[i];
  uint32_t v=(uint32_t)q->low|((uint32_t)q->mid<<8)|((uint32_t)q->high<<16);
  h=(h^v)*16777619u;
 }
 const struct xz_shell_column *q=&w->columns[w->count-1];
 uint32_t v=(uint32_t)q->low|((uint32_t)q->mid<<8)|((uint32_t)q->high<<16);
 return (h^v)*16777619u;
}
static uint32_t ov_valid_fingerprint(const uint8_t *valid, uint32_t count) {
 if(!valid||!count)return 0;
 size_t bytes=((size_t)count+7u)>>3,i=0;
 uint32_t h=2166136261u^(uint32_t)bytes;
 for(;i+4u<=bytes;i+=4u){
  uint32_t word;memcpy(&word,valid+i,4);
  h=(h^word)*16777619u;
 }
 for(;i<bytes;i++)h=(h^valid[i])*16777619u;
 return h?h:1u;
}
static void ov_render_state(uint16_t *dst, struct xz_shell_rect box, int top_pad, int rail_after, int theme,
                            const struct xz_shell *u, const struct xz_shell_model *m, const struct xz_shell_deck *d, int played_rel) {
 struct xz_canvas tmp={dst,(size_t)box.w,box.w,box.h,theme};
 xz_rect(tmp,0,0,box.w,box.h,SH_BLACK);
 if(!rail_after)xz_rect(tmp,0,box.h-1,box.w,1,SH_RAIL);
 sh_deck_overview(tmp,(struct xz_shell_rect){0,top_pad,box.w,box.h-(top_pad||rail_after?1:0)},u,m,d,played_rel);
 if(rail_after)xz_rect(tmp,0,box.h-1,box.w,1,SH_RAIL);
}
static void ov_blit_split(struct xz_canvas c, struct xz_shell_rect box, const uint16_t *played, const uint16_t *unplayed, int split) {
 if(!c.p)return;
 int x0=box.x<0?-box.x:0,y0=box.y<0?-box.y:0;
 int x1=box.x+box.w>c.width?c.width-box.x:box.w,y1=box.y+box.h>c.height?c.height-box.y:box.h;
 if(x0>=x1||y0>=y1)return;
 int cut=split<x0?x0:split>x1?x1:split;
 size_t left_bytes=(size_t)(cut-x0)*sizeof(uint16_t),right_bytes=(size_t)(x1-cut)*sizeof(uint16_t);
 for(int yy=y0;yy<y1;yy++){
  uint16_t *dst=c.p+(size_t)(box.y+yy)*c.stride+(size_t)box.x;
  size_t off=(size_t)yy*(size_t)box.w;
  if(left_bytes)memcpy(dst+x0,played+off+x0,left_bytes);
  if(right_bytes)memcpy(dst+cut,unplayed+off+cut,right_bytes);
 }
}
void sh_deck_overview_box(struct xz_canvas c, struct xz_shell_rect box, int top_pad, int rail_after,
                          const struct xz_shell *u, const struct xz_shell_model *m, int deck, int draw, int played_x) {
 const struct xz_shell_deck *d=(m&&deck>=0&&deck<XZ_SHELL_DECKS)?&m->deck[deck]:NULL;
 enum xz_shell_wave_color wmode=d?sh_deck_wave_color(u,d):XZ_SHELL_WAVE_BLUE;
 int use_stems=draw&&d&&wmode==XZ_SHELL_WAVE_STEMS&&sh_stem_wave_ready(d);
 int have_ov=draw&&d&&(use_stems||(sh_has(d,XZ_SHELL_F_OVERVIEW)&&d->overview.columns&&d->overview.count));
 int cacheable=have_ov&&(unsigned)deck<XZ_SHELL_DECKS&&box.w>0&&box.w<=OV_CACHE_W&&box.h>1&&box.h<=OV_CACHE_H;
 struct ov_cache_bank *bank=cacheable?ov_cache_bank():NULL;
 if(bank){
  const struct xz_shell_wave *w=use_stems?&d->stems:&d->overview;
  struct ov_cache_key key={0};
  key.cols=w->columns;key.count=w->count;key.span_ms=w->span_ms;key.hash=ov_wave_fingerprint(w);
  key.valid_hash=use_stems?ov_valid_fingerprint(d->stems_valid,w->count):0;
  key.w=box.w;key.h=box.h;key.top_pad=top_pad;key.rail_after=rail_after;
  key.mode=(int)wmode;key.use_stems=use_stems;
  if(use_stems){
   key.stem_muted=sh_has(d,XZ_SHELL_F_STEM_MUTE)?(d->stem_muted&15)|(sh_stem_count(d)==4?16:0):0;
   for(int i=0;i<3;i++)key.colors[i]=sh_stem_bright(m,i);
  }else{
   for(int i=0;i<3;i++)key.colors[i]=m->wave_band_rgb[i];
  }
  struct ov_cache_entry *e=&bank->deck[deck];
  if(!e->valid||memcmp(&e->key,&key,sizeof key)!=0){
   ov_render_state(e->unplayed,box,top_pad,rail_after,c.theme,u,m,d,0);
   ov_render_state(e->played,box,top_pad,rail_after,c.theme,u,m,d,box.w);
   e->key=key;e->valid=1;
  }
  int split=played_x<=box.x?0:played_x>=box.x+box.w?box.w:played_x-box.x;
  ov_blit_split(c,box,e->played,e->unplayed,split);
  return;
 }
 xz_rect(c,box.x,box.y,box.w,box.h,SH_BLACK);
 if(!rail_after)xz_rect(c,box.x,box.y+box.h-1,box.w,1,SH_RAIL);
 if(draw&&d)sh_deck_overview(c,(struct xz_shell_rect){box.x,box.y+top_pad,box.w,box.h-(top_pad||rail_after?1:0)},u,m,d,played_x);
 if(rail_after)xz_rect(c,box.x,box.y+box.h-1,box.w,1,SH_RAIL);
}

void sh_deck_lane(struct xz_canvas c, struct xz_shell_rect r, int amp, const struct xz_shell *u, const struct xz_shell_model *m, const struct xz_shell_deck *d, int64_t first_px, int pps) {
 sh_deck_lane_axis(c,r,amp,u,m,d,first_px,(struct sh_wave_axis){.pps=pps,.rate=10000});
}
double xz_shell_elapsed_precise(const struct xz_shell_model *m, int deck) {
 if(!m||deck<0||deck>=sh_deck_count(m))return -1;
 const struct xz_shell_deck *d=&m->deck[deck];
 if(!sh_has(d,XZ_SHELL_F_ELAPSED))return -1;
 double e=d->elapsed_ms+d->elapsed_fraction_ms;
 int timeline=sh_has(d,XZ_SHELL_F_MOTION);
 int moving=timeline?d->moving:sh_has(d,XZ_SHELL_F_PLAYING)&&d->playing;
 int rate_known=sh_has(d,XZ_SHELL_F_PLAYBACK_RATE);
 if(moving&&d->elapsed_at_ms&&(!timeline||rate_known)){
  uint32_t dt=m->clock_ms-d->elapsed_at_ms;
  if(dt<=0x7fffffffu){
   uint32_t limit=(timeline||rate_known)?XZ_SHELL_TIMELINE_EXTRAPOLATE_MS:XZ_SHELL_EXTRAPOLATE_MAX_MS;
   if(timeline||rate_known)limit=d->playback_projection_age_ms<limit?limit-d->playback_projection_age_ms:0;
   if(dt>limit)dt=limit;
   int64_t rate=rate_known?d->playback_rate_ppm:1000000+(int64_t)(sh_has(d,XZ_SHELL_F_TEMPO)?d->tempo_x100:0)*100;
   if(!rate_known&&rate<0)rate=0;
   double advanced=e+(double)dt*rate/1000000.;
   const struct xz_shell_loop *l=&d->loop;
   if(sh_has(d,XZ_SHELL_F_LOOP)&&l->active&&l->out_ms>l->in_ms&&e>=l->in_ms&&e<l->out_ms&&
      (advanced>=l->out_ms||advanced<l->in_ms)){
    double span=(double)l->out_ms-l->in_ms,offset=fmod(advanced-l->in_ms,span);
    advanced=l->in_ms+(offset<0?offset+span:offset);
   }
   e=advanced;
  }
 }
 double minimum=deck<2?-XZ_SHELL_PREROLL_LIMIT_MS:0;
 if(e<minimum)e=minimum;
 if(sh_has(d,XZ_SHELL_F_TOTAL)&&d->total_ms>0&&e>d->total_ms)e=d->total_ms;
 return e;
}
int32_t xz_shell_elapsed_now(const struct xz_shell_model *m,int deck){return (int32_t)xz_shell_elapsed_precise(m,deck);}
int64_t sh_elapsed_us(const struct xz_shell_model *m,int deck){
 double precise=xz_shell_elapsed_precise(m,deck);
 return (int64_t)(precise*1000.+(precise<0?-.5:.5));
}
int64_t sh_elapsed_us_pos(const struct xz_shell_model *m,int deck){
 return (int64_t)(xz_shell_elapsed_precise(m,deck)*1000.+.5);
}

/* ---- four-deck status strip ----
   Under the non-play screens of the four-deck view each deck gets a quarter: the player badge, then three
   rows between it and the BPM box (the track title, REMAIN or TIME with the time, a mini overview), and
   the BPM box (orange digits and MASTER for the master deck). Numerals use the text face; a quarter has
   no room for the numeral faces. Row tops are from the quarter's top; the overview ends 4 px above its
   bottom on every screen, so BROWSE's taller strip gives it the extra height. */
enum { Q_BADGE_W=48, Q_TEXT_X=58, Q_BPM_W=52, Q_TITLE_Y=2, Q_TIME_Y=15, Q_OVERVIEW_Y=31 };
struct xz_shell_rect sh_strip_cell(const struct xz_shell_model *m, struct xz_shell_rect band, int deck) {
 int count=m?sh_deck_count(m):2,w=band.w/count;
 return (struct xz_shell_rect){band.x+sh_strip_column(count,deck)*w,band.y,w,band.h};
}
static void quarter(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, struct xz_shell_rect q, int deck) {
 const struct xz_shell_deck *d=&m->deck[deck];
 int seam=sh_strip_column(4,deck)?1:0;
 int x=q.x+seam,w=q.w-seam-1,y=q.y+1,h=q.h-1;
 char text[24];
 xz_rect(c,x,y,w,h,SH_CHROME);
 int bx=x+4,by=y+3,bh=h-6;
 enum sh_side side=sh_side_of(m,deck);
 uint32_t accent=sh_deck_accent(u,d,SH_BLUE),tile=side==SH_SIDE_DRIVES?accent:SH_RAIL;
 xz_rect(c,bx,by,Q_BADGE_W,bh,tile);
 /* The deck's number in its badge (deck_colour.h), as on the four-deck play strips; under it, the side's
    fill, the side mark and the USB stick stripe say who drives the deck and where its track came from. */
 xz_rect(c,bx,by,Q_BADGE_W,22,xz_deck_box_fill(deck,1,tile));xz_rect(c,bx,by+22,Q_BADGE_W,1,SH_BLACK);
 if(side!=SH_SIDE_DRIVES&&accent!=SH_BLUE)xz_rect(c,bx,by+23,3,bh-23,accent);
 snprintf(text,sizeof text,"%d",deck+1);
 sh_num(c,bx+(Q_BADGE_W-sh_num_width(SH_NUM_MID,text))/2,by+1,text,SH_NUM_MID,xz_deck_box_ink(deck,1,tile));
 sh_side_mark(c,bx+Q_BADGE_W/2,by+23+(bh-23)/2,32,16,5,deck,side);
 if(u->deck==deck)xz_border(c,bx,by,Q_BADGE_W,bh,SH_WHITE);
 int loaded_known=sh_has(d,XZ_SHELL_F_LOADED),loaded=loaded_known&&d->loaded;
 if(loaded_known&&!loaded){sh_text_center(c,(x+Q_TEXT_X+x+w-4)/2,y+(h-SH_CAP_TEXT)/2-3,"Not Loaded.",SH_TEXT,SH_RED);return;}
 /* REMAIN / TIME and the time on one line */
 int mode_known=1;enum xz_shell_time_mode mode=XZ_SHELL_TIME_REMAIN;
 if(sh_has(d,XZ_SHELL_F_TIME_MODE))mode=d->time_mode;
 else if(sh_setting(m,XZ_SHELL_SET_TIME_MODE))mode=m->settings.time_mode;
 else mode_known=0;
 const char *caption=mode==XZ_SHELL_TIME_ELAPSED?"TIME":"REMAIN";
 int tx=x+Q_TEXT_X,px=x+w-4-Q_BPM_W;
 /* The title on top, cut to the overview's width as the four-deck play tiles cut theirs: "---" while the deck
    or its title is not known yet. */
 if(loaded&&sh_has(d,XZ_SHELL_F_TITLE)&&d->title)sh_text_fit(c,tx,y+Q_TITLE_Y,px-6-tx,d->title,SH_SMALL,SH_WHITE);
 else sh_text(c,tx,y+Q_TITLE_Y,"---",SH_SMALL,SH_DIM);
 sh_text(c,tx,y+Q_TIME_Y+5,caption,SH_SMALL,mode_known?SH_WHITE:SH_DIM);
 int32_t e=loaded?xz_shell_elapsed_now(m,deck):-1,shown=-1;
 int have_elapsed=loaded&&sh_has(d,XZ_SHELL_F_ELAPSED);
 int timed=have_elapsed&&sh_has(d,XZ_SHELL_F_TOTAL)&&d->total_ms>0;
 if(mode==XZ_SHELL_TIME_ELAPSED&&have_elapsed)shown=e;
 else if(mode==XZ_SHELL_TIME_REMAIN&&timed)shown=(int64_t)d->total_ms-e>INT32_MAX?INT32_MAX:d->total_ms-e;
 int time_known=mode==XZ_SHELL_TIME_ELAPSED?have_elapsed:timed;
 if(time_known){
  int32_t s=(shown<0?-shown:shown)/1000,min=s/60,sec=s%60;
  if(min>99){min=99;sec=59;}
  snprintf(text,sizeof text,"%s%02d:%02d",shown<0?"-":"",(int)min,(int)sec);
 }
 else snprintf(text,sizeof text,"--:--");
 int time_x=tx+sh_text_width(c,"REMAIN",SH_SMALL)+3,tw=sh_text_width(c,text,SH_TEXT);
 if(time_x+tw>px-2){
  int alt_x=tx+sh_text_width(c,caption,SH_SMALL)+3;
  if(alt_x+tw<=px-2)sh_text(c,alt_x,y+Q_TIME_Y,text,SH_TEXT,time_known?SH_WHITE:SH_DIM);
  else sh_text(c,alt_x,y+Q_TIME_Y+5,text,SH_SMALL,time_known?SH_WHITE:SH_DIM);
 }else sh_text(c,time_x,y+Q_TIME_Y,text,SH_TEXT,time_known?SH_WHITE:SH_DIM);
 /* BPM box at the right edge, the mini overview under the time */
 int master=sh_has(d,XZ_SHELL_F_MASTER)&&d->master;
 uint32_t ink=master?SH_RED:SH_WHITE;
 xz_border(c,px,by,Q_BPM_W,bh,master?SH_RED:SH_WHITE);
 sh_text(c,px+4,by+3,master?"MASTER":"BPM",SH_SMALL,ink);
 if(loaded&&sh_has(d,XZ_SHELL_F_BPM)){
  int32_t b=sh_max(0,sh_min(d->bpm_x100,99999));
  snprintf(text,sizeof text,"%d.%d",(int)(b/100),(int)((b/10)%10));
  sh_text_right(c,px+Q_BPM_W-4,by+bh-18,text,SH_TEXT,ink);
 }else sh_text_right(c,px+Q_BPM_W-4,by+bh-18,"---.-",SH_TEXT,SH_DIM);
 struct xz_shell_rect ov={tx,y+Q_OVERVIEW_Y,px-6-tx,h-4-Q_OVERVIEW_Y};
 int ph=timed?ov.x+(int)((int64_t)sh_max(0,sh_min(e,d->total_ms))*(ov.w-1)/d->total_ms):-1;
 if(timed&&deck<2){int64_t us=sh_elapsed_us_pos(m,deck);if(us<0)us=0;ph=ov.x+(int)(us*(ov.w-1)/((int64_t)d->total_ms*1000));}
 sh_deck_overview_box(c,ov,0,1,u,m,deck,loaded,ph);
 if(ph>=0)xz_rect(c,ph,ov.y,1,ov.h,SH_PLAYHEAD);
}
int sh_deck_quarters(const struct xz_shell *u, const struct xz_shell_model *m, struct xz_canvas c, struct xz_shell_rect band) {
 if(sh_deck_count(m)!=4)return 0;
 xz_rect(c,band.x,band.y,band.w,band.h,SH_BLACK);
 for(int deck=0;deck<4;deck++)quarter(u,m,c,sh_strip_cell(m,band,deck),deck);
 return 1;
}

/* Key notation. Alphanumeric numbers step a fifth (7 semitones) per number;
   8A is A minor, 8B is C major. 7 is its own inverse modulo 12. */
/* Pitch class 0..11 and minor flag, or 0 when the text is neither notation. */
static int parse_key(const char *s, int *pc, int *minor) {
 if(!s)return 0;
 if(s[0]>='1'&&s[0]<='9'){
  int n=s[0]-'0',i=1;
  if(s[1]>='0'&&s[1]<='9'){n=n*10+s[1]-'0';i=2;}
  char l=s[i];
  if(n<1||n>12||(l!='A'&&l!='B'&&l!='a'&&l!='b')||s[i+1])return 0;
  *minor=l=='A'||l=='a';
  *pc=((n-1-(*minor?4:7)+24)%12)*7%12;
  return 1;
 }
 static const int letters[7]={9,11,0,2,4,5,7};
 if(s[0]<'A'||s[0]>'G')return 0;
 int p=letters[s[0]-'A'],i=1;
 if(s[i]=='#'){p++;i++;}
 else if(s[i]=='b'){p--;i++;}
 else if(!strncmp(s+i,"\xe2\x99\xaf",3)){p++;i+=3;}
 else if(!strncmp(s+i,"\xe2\x99\xad",3)){p--;i+=3;}
 *minor=0;
 if(!strcmp(s+i,"m")||!strcmp(s+i,"min"))*minor=1;
 else if(s[i]&&strcmp(s+i,"maj"))return 0;
 *pc=(p+12)%12;
 return 1;
}
const char *sh_key_text(const char *key, enum xz_shell_key_display mode, char *buffer, size_t cap) {
 int pc,minor;
 if(!key||mode==XZ_SHELL_KEY_AS_DECK||!parse_key(key,&pc,&minor)||cap<4)return key;
 char formatted[8];xz_key_notation_format(pc,minor,mode==XZ_SHELL_KEY_ALPHANUMERIC,formatted);
 if(strlen(formatted)+1>cap)return key;
 memcpy(buffer,formatted,strlen(formatted)+1);return buffer;
}

/* ---- key traffic light ----
   On the key wheel (1A..12B) a key sits one number from its neighbours and
   shares its number with its relative. */
enum xz_shell_key_match xz_shell_key_match(const char *key, const char *master_key) {
 int pc,minor,mpc,mminor;
 if(!parse_key(key,&pc,&minor)||!parse_key(master_key,&mpc,&mminor))return XZ_SHELL_KEY_MATCH_UNKNOWN;
 enum xz_key_match match=xz_key_match((struct xz_playing_key){.key={pc,minor}},
  (struct xz_playing_key){.key={mpc,mminor}});
 return match==XZ_KEY_COMPATIBLE?XZ_SHELL_KEY_MATCH_GREEN:XZ_SHELL_KEY_MATCH_NONE;
}
const char *xz_shell_master_key(const struct xz_shell_model *m) {
 if(!m)return NULL;
 for(int d=0;d<sh_deck_count(m);d++){
  const struct xz_shell_deck *k=&m->deck[d];
  if((!sh_has(k,XZ_SHELL_F_KEY_PROOF)||k->key_proof>=0)&&sh_has(k,XZ_SHELL_F_MASTER)&&k->master&&sh_has(k,XZ_SHELL_F_KEY)&&k->key&&(!sh_has(k,XZ_SHELL_F_LOADED)||k->loaded))return k->key;
 }
 return NULL;
}
int xz_shell_key_master_read(const struct xz_shell_model *m, struct xz_shell_key_master *out) {
 *out=(struct xz_shell_key_master){.deck=-1};
 int answered=0;
 for(int d=0;m&&d<sh_deck_count(m);d++){
  const struct xz_shell_deck *k=&m->deck[d];
  if(!sh_has(k,XZ_SHELL_F_MASTER))continue;
  answered=1;
  if(!k->master||(sh_has(k,XZ_SHELL_F_LOADED)&&!k->loaded))continue;
  out->deck=d;
  if(sh_has(k,XZ_SHELL_F_KEY)&&k->key&&strlen(k->key)<sizeof out->key){
   memcpy(out->key,k->key,strlen(k->key)+1);
   out->proven=!sh_has(k,XZ_SHELL_F_KEY_PROOF)||k->key_proof>=0;
   out->cents=out->proven&&sh_has(k,XZ_SHELL_F_KEY_ORIGINAL)?k->key_cents:0;
  }
  break;
 }
 return answered;
}
static uint32_t match_ink(const char *key,int cents,const char *master,int master_cents,uint32_t plain){
 if(xz_shell_key_match(key,master)!=XZ_SHELL_KEY_MATCH_GREEN)return plain;
 return abs(cents-master_cents)>25?SH_KEY_AMBER:SH_KEY_GREEN;
}
uint32_t sh_key_ink_cents(const struct xz_shell_model *m,const char *key,int cents,int matches_master,uint32_t plain){
 if(m&&m->mods_settings_known&&!m->browse_traffic)return plain;
 const char *master=xz_shell_master_key(m);
 if(!master)return matches_master?SH_GREEN:plain;
 int residual=0;
 for(int d=0;d<sh_deck_count(m);d++)if(sh_has(&m->deck[d],XZ_SHELL_F_MASTER)&&m->deck[d].master&&
    sh_has(&m->deck[d],XZ_SHELL_F_KEY_ORIGINAL))residual=m->deck[d].key_cents;
 return match_ink(key,cents,master,residual,plain);
}

uint32_t sh_key_ink(const struct xz_shell_model *m,const char *key,int matches_master,uint32_t plain){
 if(m&&m->mods_settings_known&&!m->browse_traffic)return plain;
 struct xz_shell_key_master read;const struct xz_shell_key_master *k=&read;
 if(m&&m->key_master_known)k=&m->key_master;else xz_shell_key_master_read(m,&read);
 if(!k->key[0])return matches_master?SH_GREEN:plain;
 return match_ink(key,0,k->key,k->cents,plain);
}
