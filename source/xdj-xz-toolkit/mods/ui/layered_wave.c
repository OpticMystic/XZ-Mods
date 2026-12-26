/* SPDX-License-Identifier: MIT */
#include "layered_wave.h"
static uint16_t rgb(unsigned r,unsigned g,unsigned b){return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));}
/* CDJ-3000 3-band colours: blue lows outside, amber mids, white highs at the core. */
#define LOW_BODY rgb(32,83,217)
#define MID_BODY rgb(242,170,60)
#define HIGH_CORE rgb(255,255,255)
static uint16_t band_colors[3];
void xz_layered_band_configure(const uint32_t colors[3]){
 for(unsigned i=0;i<3;i++){
  uint32_t c=colors?colors[i]:0;
  __atomic_store_n(&band_colors[i],rgb(c>>16,(c>>8)&255,c&255),__ATOMIC_RELAXED);
 }
}
void xz_layered_band_colors(uint16_t out[3]){
 for(unsigned i=0;i<3;i++)out[i]=__atomic_load_n(&band_colors[i],__ATOMIC_RELAXED);
}
uint64_t xz_layered_path_hash(const char *path){
 uint64_t h=UINT64_C(14695981039346656037);
 for(;*path;path++){unsigned char c=(unsigned char)*path;if(c>='A'&&c<='Z')c+=32;h^=c;h*=UINT64_C(1099511628211);}
 return h;
}
int xz_layered_pixel(const struct xz_layered_data *data,const struct xz_layered_col *col,unsigned d){
 if(!data||!col||!col->valid)return -1;
 /* Stacked, outermost first: h[0] is the total, h[1] the inner two layers, h[2] the core. */
 const uint8_t *h=col->h;
 int layer=d<h[2]?2:d<h[1]?1:d<h[0]?0:-1;
 if(layer<0)return -1;
 if(data->kind==XZ_LAYERED_STEMS){
  /* Each stem dims gently (up to 16%) toward its outer edge, so every boundary has a soft
   * brightness step. Similar-brightness neighbours (harmonics beside vocals) then separate
   * as clearly as drums beside harmonics, without an outline. */
  uint16_t c=data->colors[layer];
  unsigned below=layer==2?0:h[layer+1],span=h[layer]>below?h[layer]-below:1;
  unsigned f=256u-41u*(d-below)/span;
  /* Vocals and harmonics are the closest pair in brightness: ease the vocal core a little
   * darker over its last two rows where it meets harmonics (35%, then 50%). */
  if(layer==2&&h[1]>h[2]&&h[2]>=4&&d+2>=h[2])f=d+1==h[2]?128u:166u;
  return (uint16_t)((((c>>11)&31)*f>>8)<<11|(((c>>5)&63)*f>>8)<<5|((c&31)*f>>8));
 }
 return data->colors[layer]?data->colors[layer]:layer==2?HIGH_CORE:layer==1?MID_BODY:LOW_BODY;
}
unsigned xz_layered_span_pixels(const struct xz_layered_data *data,const struct xz_layered_col *col,uint16_t *out,unsigned limit){
 if(!data||!col||!col->valid||!out||!limit)return 0;
 const unsigned top[3]={col->h[0],col->h[1],col->h[2]};
 unsigned n=top[0]<limit?top[0]:limit,d=0;
 for(int layer=2;layer>=0&&d<n;layer--){
  unsigned below=d,end=top[layer]<n?top[layer]:n;
  unsigned span=top[layer]>below?top[layer]-below:0;
  if(!span||end<=below)continue;
  if(data->kind==XZ_LAYERED_STEMS){
   uint16_t c=data->colors[layer];
   int eased=layer==2&&top[1]>top[2]&&top[2]>=4;
   unsigned r=(c>>11)&31,g=(c>>5)&63,b=c&31,step=0,carry=0;
   for(;d<end;d++){
    unsigned f=256u-step;
    if(eased&&d+2>=top[2])f=d+1==top[2]?128u:166u;
    out[d]=(uint16_t)((r*f>>8)<<11|(g*f>>8)<<5|(b*f>>8));
    for(carry+=41u;carry>=span;carry-=span)step++;
   }
  }else{
   uint16_t c=data->colors[layer]?data->colors[layer]:layer==2?HIGH_CORE:layer==1?MID_BODY:LOW_BODY;
   for(;d<end;d++)out[d]=c;
  }
 }
 return n;
}
/* Exact 32-bit ceil reciprocals for 2 <= norm <= 1020: for all 0 <= num <= 765*255 = 195075,
 * num * ((2^32 + norm - 1) % norm) <= 195075 * 1019 = 198781425 < 2^32, so (uint64_t)num * recip >> 32
 * equals num / norm bit-identically across the entire waveform domain without software division on Cortex-A9. */
#define NR1(i) ((i)>=2?(uint32_t)(((UINT64_C(1)<<32)+(uint64_t)(i)-1u)/(uint64_t)(i)):0u)
#define NR16(b) NR1((b)+0),NR1((b)+1),NR1((b)+2),NR1((b)+3),NR1((b)+4),NR1((b)+5),NR1((b)+6),NR1((b)+7), \
                NR1((b)+8),NR1((b)+9),NR1((b)+10),NR1((b)+11),NR1((b)+12),NR1((b)+13),NR1((b)+14),NR1((b)+15)
static const uint32_t norm_recip32[1021]={
 NR16(  0),NR16( 16),NR16( 32),NR16( 48),NR16( 64),NR16( 80),NR16( 96),NR16(112),
 NR16(128),NR16(144),NR16(160),NR16(176),NR16(192),NR16(208),NR16(224),NR16(240),
 NR16(256),NR16(272),NR16(288),NR16(304),NR16(320),NR16(336),NR16(352),NR16(368),
 NR16(384),NR16(400),NR16(416),NR16(432),NR16(448),NR16(464),NR16(480),NR16(496),
 NR16(512),NR16(528),NR16(544),NR16(560),NR16(576),NR16(592),NR16(608),NR16(624),
 NR16(640),NR16(656),NR16(672),NR16(688),NR16(704),NR16(720),NR16(736),NR16(752),
 NR16(768),NR16(784),NR16(800),NR16(816),NR16(832),NR16(848),NR16(864),NR16(880),
 NR16(896),NR16(912),NR16(928),NR16(944),NR16(960),NR16(976),NR16(992),
 NR1(1008),NR1(1009),NR1(1010),NR1(1011),NR1(1012),NR1(1013),NR1(1014),
 NR1(1015),NR1(1016),NR1(1017),NR1(1018),NR1(1019),NR1(1020)
};
#undef NR16
#undef NR1
_Static_assert(sizeof norm_recip32/sizeof *norm_recip32==1021,"norm_recip32");
int xz_layered_heights(const struct xz_layered_data *data,uint32_t first,uint32_t end,unsigned extent,struct xz_layered_col *out){
 out->valid=0;
 if(!data||!data->bands||!data->normalization||!extent||extent>255||first>=data->count||end>data->count||end<first)return 0;
 if(end==first)end=first+1;
 /* Rekordbox's own overall waveform height follows low+mid+high at equal weight, so the
  * bands stack: each layer is as thick as its band. Zoomed out, the loudest sample wins. */
 const uint8_t *b=data->bands+(size_t)first*3;unsigned best=0;
 for(uint32_t i=first;i<end;i++){
  const uint8_t *s=data->bands+(size_t)i*3;unsigned total=s[0]+s[1]+s[2];
  if(total>best){best=total;b=s;}
 }
 /* Bytes are outermost-first for stems (drums, harmonics, vocals) and low/mid/high for 3-band. */
 unsigned core=b[2],inner=b[1]+core,total=b[0]+inner;
 unsigned v[3]={total,inner,core};
 uint32_t norm=data->normalization;
 if(norm==1u){
  for(unsigned i=0;i<3;i++){unsigned px=v[i]*extent;out->h[i]=(uint8_t)(px>extent?extent:px);}
 }else if(norm<=1020u){
  uint32_t recip=norm_recip32[norm];
  for(unsigned i=0;i<3;i++){unsigned px=(unsigned)(((uint64_t)(v[i]*extent)*recip)>>32);out->h[i]=(uint8_t)(px>extent?extent:px);}
 }else{
  for(unsigned i=0;i<3;i++){unsigned px=v[i]*extent/norm;out->h[i]=(uint8_t)(px>extent?extent:px);}
 }
 out->valid=1;return 1;
}
/* The background's 52 rows, brightest at the centre line, v rows from the edge: grey rgb(v,v,v) or blue rgb(0,v,2v). */
#define GROUND1(v) {(uint16_t)((((v)>>3)<<11)|(((v)>>2)<<5)|((v)>>3)),(uint16_t)((((v)>>2)<<5)|((v)>>2))}
#define GROUND4(v) GROUND1(v),GROUND1((v)+1),GROUND1((v)+2),GROUND1((v)+3)
#define GROUND16(v) GROUND4(v),GROUND4((v)+4),GROUND4((v)+8),GROUND4((v)+12)
static const uint16_t ground[56][2]={GROUND16(0),GROUND16(16),GROUND16(32),GROUND4(48),GROUND4(52)};
int xz_layered_column(uint16_t *pixels,size_t stride,unsigned width,unsigned height,
 unsigned x,unsigned center,unsigned extent,const struct xz_layered_data *data,
 uint32_t first,uint32_t end,unsigned flags,unsigned mono,struct xz_layered_col *out){
 if(out)out->valid=0;
 if(!pixels||!data||!data->bands||!data->normalization||data->normalization>1020||
    !width||stride<width||x>=width||center>=height||!extent||extent>center+1||extent>52||
    first>=data->count||end>data->count||end<first||end-first>4096)return 0;
 if(end==first)end=first+1;
 struct xz_layered_col col;
 if(!xz_layered_heights(data,first,end,extent,&col))return 0;
 /* The pixels of xz_layered_pixel over the background, one run per layer: this is called for every waveform column
    of every frame from inside the player's own draw (1072 a frame in CLASSIC), and a call, the layer search and, for
    stems, a division for each of its 52 pixels cost that frame milliseconds on a processor without a divide
    instruction. The heights are stacked (xz_layered_heights), so the core, the inner layer and the outer layer are
    the rows 0..h[2], h[2]..h[1], h[1]..h[0] and the background the rest. ui/test_layered_column.c holds the
    per-pixel form and compares every pixel. */
 const unsigned top[3]={col.h[0],col.h[1],col.h[2]};
 size_t at=(size_t)center*stride+x; /* row centre-d */
 unsigned d=0;
 for(int layer=2;layer>=0;layer--){
  unsigned below=d,rows=top[layer]>below?top[layer]-below:0; /* below: where this layer starts, as in xz_layered_pixel */
  if(!rows)continue;
  if(data->kind==XZ_LAYERED_STEMS){
   uint16_t c=data->colors[layer];
   int eased=layer==2&&top[1]>top[2]&&top[2]>=4;
   unsigned r=(c>>11)&31,g=(c>>5)&63,b=c&31,step=0,carry=0; /* step = 41*(d-below)/rows, kept without dividing */
   for(;d<top[layer];d++,at-=stride){
    unsigned f=256u-step;
    if(eased&&d+2>=top[2])f=d+1==top[2]?128u:166u;
    pixels[at]=(uint16_t)((r*f>>8)<<11|(g*f>>8)<<5|(b*f>>8));
    for(carry+=41u;carry>=rows;carry-=rows)step++;
   }
  }else{
   uint16_t c=data->colors[layer]?data->colors[layer]:layer==2?HIGH_CORE:layer==1?MID_BODY:LOW_BODY;
   for(;d<top[layer];d++,at-=stride)pixels[at]=c;
  }
 }
 if(flags&14){
  uint16_t c=flags&10?0xb300:0x3186;
  for(;d<extent;d++,at-=stride)pixels[at]=c;
 }else for(const uint16_t (*g)[2]=&ground[extent-d];d<extent;d++,at-=stride)pixels[at]=(*g--)[mono==0];
 if(out)*out=col;
 return 1;
}
