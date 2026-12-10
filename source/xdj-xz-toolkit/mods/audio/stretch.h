/* SPDX-License-Identifier: GPL-2.0-only
 * Worker-owned stereo WSOLA. Roelands/Verhelst, Eurospeech 1993:
 * https://www.isca-archive.org/eurospeech_1993/roelands93_eurospeech.html
 * Fixed memory and bounded correlation search; no allocation or device calls.
 * The reader supplies source-rate PCM; one shared alignment preserves stereo.
 *
 * Onsets keep their time. Plain WSOLA lets every splice land anywhere in its +-11.6 ms search, and the best match
 * is nearly always the old grain's own continuation, so the content drifts to one edge of the search and then jumps
 * to the other: on drums that moved beats by up to 23 ms from one beat to the next, heard as the track briefly
 * speeding up and slowing down. Now, where an onset is due in a hop, the old grain plays on when it brings the onset
 * within 1 ms of its time; otherwise a short crossfade just before the onset switches to the alignment that puts it
 * on time, where the onset masks the splice. Elsewhere the search runs as before (steady tones stay seamless) but
 * may not pull a coming onset early into the hop. */
#ifndef XZ_EXTRA_STRETCH_H
#define XZ_EXTRA_STRETCH_H
#include <math.h>
#include <stdint.h>
#include <string.h>

#define XZ_STRETCH_HOP 1024u
#define XZ_STRETCH_SEARCH 512u
#define XZ_STRETCH_INPUT (XZ_STRETCH_HOP * 2 + XZ_STRETCH_SEARCH * 2)
#define XZ_STRETCH_SOURCE 8192u
#define XZ_STRETCH_BLOCK 32u          /* onset detector resolution */
#define XZ_STRETCH_HISTORY 16u        /* blocks (11.6 ms) of level an onset must rise above */
#define XZ_STRETCH_GAP 4u             /* ending this many blocks (2.9 ms) before the block that rises */
#define XZ_STRETCH_ONSETS 24u
#define XZ_STRETCH_GUARD 48u          /* a splice ends this many frames before the onset */
#define XZ_STRETCH_FADE 256u          /* crossfade into an onset's alignment */
#define XZ_STRETCH_TOLERANCE 44.0     /* an onset this close to its time (1 ms) needs no splice */
#define XZ_STRETCH_REFINE 16u         /* alignment search around an onset's exact time */
#define XZ_STRETCH_RISE_HIGH 4.0f     /* high band energy: 6 dB over the mean of the last 11.6 ms */
#define XZ_STRETCH_RISE_FULL 3.0f     /* full band peak: 9.5 dB, over what a swell in a sustained sound reaches */
struct xz_stretch {
 float source[XZ_STRETCH_SOURCE * 2];
 float input[XZ_STRETCH_INPUT * 2];
 float tail[XZ_STRETCH_HOP * 2], output[XZ_STRETCH_HOP * 2];
 unsigned cursor, primed;
 int64_t source_first;
 uint32_t source_count;
 double tail_source;   /* source frame the tail's first frame plays (valid while primed) */
 double pitch_step;    /* source frames per output frame at the original speed, last grain */
 double offset, drift; /* last grain: content against its nominal place, output frames; and 1 - tempo */
 double faded;         /* last grain: the tail's offset, faded out over output frames fade_start..fade_end */
 unsigned fade_start, fade_end;
 double seed;          /* reset_keeping: the offset the next grain starts from */
 int seeded;
 double period;        /* the caller's reader repeats every period source frames (an active loop); 0 none */
 float onset[XZ_STRETCH_ONSETS];
 double known[XZ_STRETCH_ONSETS];   /* onsets found so far and not yet played, as source frames */
 unsigned known_count;
};
typedef int (*xz_stretch_reader)(void *,int64_t,uint32_t,float *);
static void xz_stretch_reset(struct xz_stretch *s) {
 s->cursor = XZ_STRETCH_HOP; s->primed = 0; s->source_count = 0; s->seeded = 0; s->known_count = 0;
}
/* A jump that lands where the heard audio already is (a loop exit, a landing inside a loop): take the content offset
   before the jump's reset and seed the next grain with it, so the audio carries on instead of skipping by up to the
   search width. */
static inline int xz_stretch_carry(const struct xz_stretch *s, double *offset) {
 if (!s->primed) return 0;
 /* the stream that is louder at the cursor: the tail before the middle of the crossfade, the new grain after it */
 double base = s->cursor * 2 < s->fade_start + s->fade_end ? s->faded : s->offset;
 *offset = base + (double)s->cursor * s->drift;
 return isfinite(*offset);
}
static inline void xz_stretch_seed(struct xz_stretch *s, double offset) { s->seeded = 1; s->seed = offset; }
/* The last source frame the rendered and pending audio reaches, or -1 before the first grain. */
static inline double xz_stretch_horizon(const struct xz_stretch *s) {
 return s->primed ? s->tail_source + (double)XZ_STRETCH_HOP * s->pitch_step : -1;
}
/* The reader's mapping changed under the cached source (a loop engaged): read again, keep the audio continuous. */
static inline void xz_stretch_reread(struct xz_stretch *s) { s->source_count = 0; s->known_count = 0; }
static float xz_stretch_score(const struct xz_stretch *s,unsigned candidate,unsigned stride) {
 float dot=0,a=0,b=0;
 for(unsigned n=0;n<XZ_STRETCH_HOP;n+=stride)for(unsigned ch=0;ch<2;ch++){
  float x=s->tail[n*2+ch],y=s->input[(candidate+n)*2+ch];
  dot+=x*y;a+=x*x;b+=y*y;
 }
 if(a<1e-12f||b<1e-12f)return 0;
 float distance=fabsf((float)candidate-(float)XZ_STRETCH_SEARCH);
 return dot/sqrtf(a*b)-distance*1e-7f;
}
static float xz_stretch_score_span(const struct xz_stretch *s,unsigned candidate,unsigned from,unsigned to) {
 float dot=0,a=0,b=0;
 for(unsigned n=from;n<to;n++)for(unsigned ch=0;ch<2;ch++){
  float x=s->tail[n*2+ch],y=s->input[(candidate+n)*2+ch];
  dot+=x*y;a+=x*x;b+=y*y;
 }
 if(a<1e-12f||b<1e-12f)return 0;
 return dot/sqrtf(a*b);
}
/* Onsets in the input, as output frames after the grain's nominal start (input index - SEARCH), earliest first.
   An onset is a block whose full band peak triples over the highest peak of the 11.6 ms before it (a peak envelope
   that long holds steady on a sustained tone down to 43 Hz), or whose high band (first difference) energy quadruples
   over that stretch's mean: in a dense mix the peak hardly moves, but each drum hit still lifts the top end. */
static unsigned xz_stretch_onsets(struct xz_stretch *s) {
 enum { BLOCKS = XZ_STRETCH_INPUT / XZ_STRETCH_BLOCK };
 float full[BLOCKS], high[BLOCKS];
 for (unsigned b = 0; b < BLOCKS; b++) {
  float f = 0, h = 0;
  for (unsigned i = b * XZ_STRETCH_BLOCK; i < (b + 1) * XZ_STRETCH_BLOCK; i++) for (unsigned ch = 0; ch < 2; ch++) {
   float x = s->input[i * 2 + ch], d = i ? x - s->input[(i - 1) * 2 + ch] : 0;
   if (fabsf(x) > f) f = fabsf(x);
   h += d * d;
  }
  full[b] = f; high[b] = h;
 }
 unsigned count = 0, quiet = 0;
 /* The history ends GAP blocks back, so an attack that takes a few blocks to build still stands out, and the onset
    is the first sample (high band: first 8-frame run) over the history: the same source frame whatever the block
    alignment of this grain. */
 for (unsigned b = XZ_STRETCH_HISTORY + XZ_STRETCH_GAP; b < BLOCKS && count < XZ_STRETCH_ONSETS; b++) {
  if (quiet) { quiet--; continue; }
  float f = 0, h = 0;
  for (unsigned k = b - XZ_STRETCH_GAP - XZ_STRETCH_HISTORY; k < b - XZ_STRETCH_GAP; k++) {
   if (full[k] > f) f = full[k];
   h += high[k];
  }
  h /= XZ_STRETCH_HISTORY;
  int by_full = full[b] > XZ_STRETCH_RISE_FULL * f + .01f;
  int by_high = high[b] > XZ_STRETCH_RISE_HIGH * h + 4e-5f * XZ_STRETCH_BLOCK;
  if (!by_full && !by_high) continue;
  float over_full = 1.25f * f + .005f, over_high = 8.f * (2.f * h / XZ_STRETCH_BLOCK) + 8 * 4e-5f;
  unsigned at = b * XZ_STRETCH_BLOCK;
  float run = 0, energy[8] = {0};
  for (unsigned i = (b - XZ_STRETCH_GAP) * XZ_STRETCH_BLOCK; i < (b + 1) * XZ_STRETCH_BLOCK; i++) {
   float e = 0, x = 0;
   for (unsigned ch = 0; ch < 2; ch++) {
    float v = s->input[i * 2 + ch], d = i ? v - s->input[(i - 1) * 2 + ch] : 0;
    e += d * d; if (fabsf(v) > x) x = fabsf(v);
   }
   run += e - energy[i & 7]; energy[i & 7] = e;
   if (by_full && x > over_full) { at = i; break; }
   if (by_high && run > over_high) { at = i >= 7 ? i - 7 : 0; break; }
  }
  s->onset[count++] = (float)at - (float)XZ_STRETCH_SEARCH;
  quiet = XZ_STRETCH_HISTORY;
 }
 return count;
}
static int xz_stretch_grain(struct xz_stretch *s,double position,double step,uint32_t rate,
                            xz_stretch_reader read,void *context) {
 double pitch_step=(double)rate/44100.0,tempo=step/pitch_step;
 int64_t first=(int64_t)floor(position-XZ_STRETCH_SEARCH*pitch_step);
 double last=position+(XZ_STRETCH_INPUT-XZ_STRETCH_SEARCH-1)*pitch_step;
 uint64_t count=(uint64_t)((int64_t)floor(last)-first)+2;
 if(count>XZ_STRETCH_SOURCE)return 0;
 uint32_t kept=0;
 if(s->source_count&&first>=s->source_first&&(uint64_t)(first-s->source_first)<s->source_count){
  uint32_t consumed=(uint32_t)(first-s->source_first);
  kept=s->source_count-consumed;
  memmove(s->source,s->source+consumed*2,kept*2*sizeof(float));
 }
 if(count>kept&&read(context,first+kept,(uint32_t)count-kept,s->source+kept*2))return 0;
 s->source_first=first;s->source_count=kept>count?kept:(uint32_t)count;
 for(unsigned i=0;i<XZ_STRETCH_INPUT;i++){
  double at=position+((int)i-(int)XZ_STRETCH_SEARCH)*pitch_step-(double)first;
  unsigned n=(unsigned)at;float fraction=(float)(at-n);
  for(unsigned ch=0;ch<2;ch++)
   s->input[i*2+ch]=s->source[n*2+ch]+fraction*(s->source[(n+1)*2+ch]-s->source[n*2+ch]);
 }
 /* Where the tail's content sits against this grain's nominal start, in output frames (mod an active loop). After a
    seeded reset the tail is the audio that would have run on at the carried offset, so the first hop continues it. */
 int have_tail=(int)s->primed;
 double tail_delta=0;
 if(!have_tail&&s->seeded){
  double at=XZ_STRETCH_SEARCH+s->seed,most=XZ_STRETCH_INPUT-XZ_STRETCH_HOP;
  unsigned from=(unsigned)lround(at<0?0:at>most?most:at);
  memcpy(s->tail,s->input+from*2,XZ_STRETCH_HOP*2*sizeof(float));
  have_tail=1;tail_delta=(double)from-XZ_STRETCH_SEARCH;
 }else if(have_tail){
  tail_delta=(s->tail_source-position)/pitch_step;
  if(s->period>0){
   double period=s->period/pitch_step;
   tail_delta=fmod(tail_delta,period);
   if(tail_delta>=period/2)tail_delta-=period;
   if(tail_delta<-period/2)tail_delta+=period;
  }
 }
 /* The first onset not yet played: due in this hop (case A) or later (case B: keep it out of this hop). */
 int due=0,later=0;double q=0,n_star=0,n_tail=INFINITY;
 int locking=tempo>0&&(s->period<=0||s->period/pitch_step>=4.0*XZ_STRETCH_HOP);
 unsigned onsets=locking?xz_stretch_onsets(s):0;
 /* An onset is remembered from the first grain that sees it, so it keeps its time even when a later grain's view of
    it falls short of the thresholds; one within 3 ms of a known onset is the same onset. Played ones are dropped. */
 for(unsigned k=0;k<onsets;k++){
  double source=position+s->onset[k]*pitch_step;
  int known=0;
  for(unsigned j=0;j<s->known_count&&!known;j++)known=fabs(s->known[j]-source)<132*pitch_step;
  if(!known&&s->known_count<XZ_STRETCH_ONSETS)s->known[s->known_count++]=source;
 }
 double period=s->period>0?s->period/pitch_step:0;
 unsigned kept_onsets=0;
 for(unsigned j=0;j<s->known_count;j++){
  double at=(s->known[j]-position)/pitch_step;
  if(period>0){at=fmod(at,period);if(at<-(double)XZ_STRETCH_SEARCH)at+=period;}
  double star=at/tempo,in_tail=have_tail?at-tail_delta:INFINITY;
  if(have_tail?in_tail<0:star<0)continue;           /* played */
  s->known[kept_onsets++]=s->known[j];
  if((!due&&!later)||at<q){
   q=at;n_star=star;n_tail=in_tail;
   /* One due in the next hop's first frames (no room there to fade before it) is placed now, through this grain's
      tail: the next hop then finds it on time and carries on. */
   due=(n_star<n_tail?n_star:n_tail)<XZ_STRETCH_HOP+(have_tail?XZ_STRETCH_GUARD+32.0:0.0);later=!due;
  }
 }
 s->known_count=kept_onsets;
 unsigned chosen=XZ_STRETCH_SEARCH,start=0,end=XZ_STRETCH_HOP;
 if(due){
  /* with a tail, room to fade out of it before the onset; without one the grain starts clean */
  double soonest=have_tail?XZ_STRETCH_GUARD+32.0:0.0,target=n_star<soonest?soonest:n_star;
  if(have_tail&&fabs(n_tail-n_star)<=XZ_STRETCH_TOLERANCE&&fabs(tail_delta)<=XZ_STRETCH_SEARCH){
   chosen=(unsigned)lround(XZ_STRETCH_SEARCH+tail_delta);   /* the old grain brings it on time: no splice */
  }else{
   double delta=q-target;
   if(delta<-(double)XZ_STRETCH_SEARCH)delta=-(double)XZ_STRETCH_SEARCH;
   if(delta>(double)XZ_STRETCH_SEARCH)delta=(double)XZ_STRETCH_SEARCH;
   chosen=(unsigned)lround(XZ_STRETCH_SEARCH+delta);
   if(have_tail){
    double cut=(n_tail<target?n_tail:target)-XZ_STRETCH_GUARD;
    if(cut<32)cut=32;
    if(cut>XZ_STRETCH_HOP)cut=XZ_STRETCH_HOP;
    end=(unsigned)cut;start=end>XZ_STRETCH_FADE?end-XZ_STRETCH_FADE:0;
    if(end-start>=16){
     unsigned low=chosen>XZ_STRETCH_REFINE?chosen-XZ_STRETCH_REFINE:0,high=chosen+XZ_STRETCH_REFINE;
     if(high>XZ_STRETCH_SEARCH*2)high=XZ_STRETCH_SEARCH*2;
     float best=xz_stretch_score_span(s,chosen,start,end);
     for(unsigned candidate=low;candidate<=high;candidate++){
      float score=xz_stretch_score_span(s,candidate,start,end);
      if(score>best){best=score;chosen=candidate;}
     }
    }
   }
  }
 }else{
  unsigned ceiling=XZ_STRETCH_SEARCH*2;
  if(later){
   /* the onset stays out of this hop, with room to splice before it, unless the grain plays it on time */
   double clear=q-XZ_STRETCH_HOP-XZ_STRETCH_GUARD,on_time=q-n_star+XZ_STRETCH_TOLERANCE;
   double most=XZ_STRETCH_SEARCH+(clear>on_time?clear:on_time);
   if(most<0)most=0;
   if(most<ceiling)ceiling=(unsigned)most;
  }
  if(chosen>ceiling)chosen=ceiling;
  if(have_tail){
   float best=xz_stretch_score(s,chosen,8);
   unsigned coarse=chosen;
   for(unsigned candidate=0;candidate<=ceiling;candidate+=8){
    float score=xz_stretch_score(s,candidate,8);
    if(score>best){best=score;coarse=candidate;}
   }
   chosen=coarse;
   unsigned low=chosen>7?chosen-7:0,high=chosen+7;
   if(high>ceiling)high=ceiling;
   best=xz_stretch_score(s,chosen,4);
   for(unsigned candidate=low;candidate<=high;candidate++){
    float score=xz_stretch_score(s,candidate,4);
    if(score>best){best=score;chosen=candidate;}
   }
  }
 }
 for(unsigned n=0;n<XZ_STRETCH_HOP;n++){
  float weight=n>=end?1.f:n<start?0.f:((float)(n-start)+.5f)/(float)(end-start);
  for(unsigned ch=0;ch<2;ch++){
   float value=s->input[(chosen+n)*2+ch];
   s->output[n*2+ch]=have_tail?s->tail[n*2+ch]+weight*(value-s->tail[n*2+ch]):value;
   s->tail[n*2+ch]=s->input[(chosen+n+XZ_STRETCH_HOP)*2+ch];
  }
 }
 s->offset=(double)chosen-XZ_STRETCH_SEARCH;s->drift=1.0-tempo;
 s->faded=have_tail?tail_delta:s->offset;s->fade_start=have_tail?start:0;s->fade_end=have_tail?end:0;
 s->tail_source=position+(s->offset+XZ_STRETCH_HOP)*pitch_step;s->pitch_step=pitch_step;
 s->cursor=0;s->primed=1;s->seeded=0;return 1;
}
static int xz_stretch_render(struct xz_stretch *s,double position,double step,uint32_t rate,
                             xz_stretch_reader read,void *context,float *out,unsigned frames) {
 if(!s||!read||!out||rate<32000||rate>96000||!isfinite(position)||!isfinite(step)||
    position<0||position>UINT32_MAX||step<=0||step>24||frames>1024)return 0;
 for(unsigned done=0;done<frames;){
  if(s->cursor==XZ_STRETCH_HOP&&!xz_stretch_grain(s,position+done*step,step,rate,read,context))return 0;
  unsigned count=XZ_STRETCH_HOP-s->cursor;
  if(count>frames-done)count=frames-done;
  memcpy(out+done*2,s->output+s->cursor*2,count*2*sizeof(float));
  s->cursor+=count;done+=count;
 }
 return 1;
}
#endif
