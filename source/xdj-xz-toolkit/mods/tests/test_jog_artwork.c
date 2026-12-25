/* SPDX-License-Identifier: MIT
 * JOG DISPLAY MODE and the cover on the jog displays, DECK 3 and 4. The real serializer hook, publisher and packet
 * code run against a small model of the display: what it was told to show, not what the adapter thinks it sent.
 * Build this TU with jog_display.c and jog_display_wave.c, not a second jog_display_runtime.c. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error Jog artwork tests require assertions
#endif
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
/* The serializer must not allocate, free or sleep: every such call in the runtime is counted per thread. */
static _Thread_local unsigned slow_calls;
static void *test_malloc(size_t n){slow_calls++;return malloc(n);}
static void test_free(void *p){slow_calls++;free(p);}
static int test_sleep(const struct timespec *a,struct timespec *b){slow_calls++;return nanosleep(a,b);}
#define malloc test_malloc
#define free test_free
#define nanosleep test_sleep
#include "../jog_display_runtime.c"
#undef malloc
#undef free
#undef nanosleep

static unsigned checks;
#define CHECK(x) do { checks++;assert(x); } while(0)
static uint64_t sim_now=10000,media[2]={71,72};
static uint32_t content[2]={1,1};
static struct xz_ds_selection selection={.epoch={1,1},.deck={1,2},.route_up=1,.route_epoch=3};
static unsigned native_layout[2];
static uint16_t native_sequence[2];
static void (*hook)(void *);
static unsigned char objects[2][0x200];
static uint64_t now(void){return sim_now;}
static uint32_t control(void){return 4u|(selection.deck[0]==3?1u:0u)|(selection.deck[1]==4?2u:0u);}
uint32_t xz_extra_decks_control_revision(void){return control();}
uint32_t xz_extra_decks_epoch(void){return selection.route_epoch;}
uint32_t xz_extra_decks_jog_content_epoch(int side){return (unsigned)side<2?content[side]:0;}
uint64_t xz_extra_source_generation(int source){return source>=1&&source<=2?media[source-1]:0;}
/* As runtime.c answers: one try of the lock every deck key takes. busy_reads also refuses single reads of a frame. */
static pthread_mutex_t selector=PTHREAD_MUTEX_INITIALIZER;
static unsigned busy_reads,read_number;
static _Atomic unsigned refused;
int xz_runtime_deck_selection_snapshot(struct xz_ds_selection *out){
 if((busy_reads>>read_number++&1u)||pthread_mutex_trylock(&selector)){atomic_fetch_add(&refused,1);return 0;}
 *out=selection;pthread_mutex_unlock(&selector);return 1;
}
int xz_hook_arm(uint32_t a,const unsigned char g[8],void *r,void **p){(void)a;(void)g;(void)r;(void)p;return -1;}

/* Stock's side: INFO, or once per 'native_art' frame the next packet of the stock deck's own cover. */
static uint8_t native_jpeg[2][400];
static unsigned native_art_next[2]={~0u,~0u};
static void original(void *self){
 uint32_t channel;memcpy(&channel,(uint8_t *)self+0x64,4);unsigned side=channel-1;
 uint8_t *f=(uint8_t *)self+0x104,p[64]={0};memset(f,0,XZ_JD_FRAME);
 f[4]=f[5]=0xff;f[7]=(uint8_t)(0x82u|(native_layout[side]<<4));f[0x4e]=0x40;f[0x53]=(uint8_t)(channel<<4);
 unsigned n=++native_sequence[side];f[8]=(uint8_t)n;f[9]=(uint8_t)(n>>8);
 if(!xz_jd_art_packet(native_jpeg[side],sizeof native_jpeg[side],side+1,native_art_next[side],p)){p[0]=(uint8_t)(channel<<4);p[1]=0x21;p[12]=57;}
 else native_art_next[side]++;
 for(unsigned i=0;i<64;i++)f[12+i]=p[i^3u];
 uint32_t crc=xz_jd_crc(f);memcpy(f+144,&crc,4);
}

/* ---- the display ---- */
static struct screen { unsigned deck,switches,art_packets,layout,art_next,art_count,art_done,art_bytes,since_info,worst_gap,clears; uint8_t art[XZ_JD_ART_MAX_BYTES+64],info[64]; } screen[2];
static void show(unsigned side){
 const uint8_t *f=objects[side]+0x104;struct screen *s=&screen[side];uint8_t p[64];
 uint32_t crc;memcpy(&crc,f+144,4);CHECK(crc==xz_jd_crc(f));
 for(unsigned i=0;i<64;i++)p[i]=f[12+(i^3u)];
 CHECK((p[0]>>4)==side+1);CHECK((f[7]&0xcfu)==0x82u);              /* only the layout bits are ours */
 s->layout=(f[7]>>4)&3u;CHECK(s->layout<=2);
 /* A frame of the other deck of this side: the picture shown so far belongs to nobody now. */
 if(s->deck!=(f[0x53]>>4)){s->deck=f[0x53]>>4;s->switches++;s->art_done=s->art_count=s->art_next=0;}
 s->since_info++;
 if(p[1]==0x21){memcpy(s->info,p,64);if(s->since_info>s->worst_gap)s->worst_gap=s->since_info;s->since_info=0;}
 if(p[1]!=0x33)return;
 s->art_packets++;
 unsigned number=p[2]|((unsigned)p[3]<<8),count=p[4]|((unsigned)p[5]<<8);
 if(number==1){
  s->art_bytes=p[6]|((unsigned)p[7]<<8)|((unsigned)p[8]<<16);s->art_done=0;s->art_next=1;s->art_count=count;
  if(!s->art_bytes){CHECK(count==1);s->clears++;s->art_count=0;return;}
  memcpy(s->art,p+9,55);
 }else{CHECK(number==s->art_next&&count==s->art_count);memcpy(s->art+number*58u-61u,p+6,58);}
 s->art_next=number+1;if(number==count)s->art_done=1;
}
static struct xz_extra_deck deck[2];
static uint32_t published_at[2];
static void tick(unsigned side){
 sim_now+=2;
 if((uint32_t)sim_now-published_at[side]>=50u){
  published_at[side]=(uint32_t)sim_now;deck[side].timeline.at_ms=(uint32_t)sim_now;
  xz_jog_display_runtime_publish_deck((int)side,&deck[side],(uint32_t)sim_now);
 }
 unsigned before=slow_calls;read_number=0;hook(objects[side]);CHECK(slow_calls==before);
 show(side);
}
static void ticks(unsigned side,unsigned n){while(n--)tick(side);}
static void load(unsigned side,int source){
 struct xz_extra_deck d={0};d.loaded=1;d.source=source;d.track_id=9;d.total_ms=180000;d.elapsed_ms=30000;d.cue_ms=65793; /* 0x010101 */
 d.jog_content_epoch=++content[side];d.tempo_range=10;
 d.known=XZ_EXTRA_KNOWN(XZ_EXTRA_F_TIMELINE)|XZ_EXTRA_KNOWN(XZ_EXTRA_F_CUE);
 d.timeline.source_frame=44100ull*30u;d.timeline.source_rate=44100;d.timeline.route_epoch=selection.route_epoch;
 d.timeline.load_revision=content[side];d.timeline.media_generation=media[source-1];d.timeline.flags=XZ_EXTRA_TIMELINE_ANCHOR;
 deck[side]=d;published_at[side]=0;
}
static void choose(unsigned side,int extra){selection.deck[side]=(int)side+(extra?3:1);selection.epoch[side]++;published_at[side]=0;}
static struct xz_jog_art_key key_of(unsigned side){
 return (struct xz_jog_art_key){deck[side].jog_content_epoch,deck[side].source,deck[side].timeline.media_generation};
}
static uint8_t cover[2][30000];
static void give(unsigned side,const uint8_t *bytes,uint32_t n){struct xz_jog_art_key k=key_of(side);CHECK(!xz_jog_display_runtime_set_artwork((int)side,&k,bytes,n));}
static int has(unsigned side,const uint8_t *bytes,uint32_t n){return screen[side].art_done&&screen[side].art_bytes==n&&!memcmp(screen[side].art,bytes,n);}
static uint32_t cue_shown(unsigned side){const uint8_t *p=screen[side].info;return p[0x1f]|((uint32_t)p[0x20]<<8)|((uint32_t)p[0x21]<<16);}
static void begin(void){
 static const struct xz_jog_display_test_ops ops={original,now,control};
 for(unsigned i=0;i<2;i++){uint32_t ch=i+1;memcpy(objects[i]+0x64,&ch,4);screen[i]=(struct screen){0};native_layout[i]=0;native_art_next[i]=~0u;selection.deck[i]=(int)i+1;}
 for(int i=0;i<2;i++)(void)xz_jog_display_runtime_set_artwork(i,NULL,NULL,0);
 xz_jog_display_runtime_test_install(&ops,&hook);xz_jog_display_runtime_set_mode(-1);
 ticks(0,8);ticks(1,8);
}
#define SENT 1800u /* frames that carry any cover in this file, INFO in between */

static void policy(void){
 for(int setting=-1;setting<=3;setting++)for(unsigned native=0;native<4;native++)for(int art=0;art<2;art++){
  enum xz_jd_layout want=native==1?XZ_JD_LAYOUT_SIMPLE:native==2&&art?XZ_JD_LAYOUT_ARTWORK:XZ_JD_LAYOUT_INFO;
  if(XZ_JD_AUTO_PREFERS_ARTWORK&&setting==XZ_JD_SETTING_AUTO)want=art?XZ_JD_LAYOUT_ARTWORK:XZ_JD_LAYOUT_INFO;
  CHECK(xz_jd_layout_for(native,setting,art)==want);
 }
 puts(XZ_JD_AUTO_PREFERS_ARTWORK?"PASS policy: AUTO prefers ARTWORK (alternative build)":"PASS policy: stock's choice for every setting, INFO for ARTWORK without a cover");
}
static void packets(void){
 static uint8_t in[XZ_JD_ART_MAX_BYTES],out[XZ_JD_ART_MAX_BYTES+64];uint8_t p[64];
 for(unsigned i=0;i<sizeof in;i++)in[i]=(uint8_t)(i*31u+7u);
 static const uint32_t sizes[]={1,54,55,56,113,114,26448,XZ_JD_ART_MAX_BYTES};
 for(unsigned s=0;s<sizeof sizes/sizeof *sizes;s++){
  uint32_t n=sizes[s];unsigned count=xz_jd_art_packets(n);CHECK(count&&count<=XZ_JD_ART_PACKETS);
  for(unsigned i=0;i<count;i++){
   CHECK(xz_jd_art_packet(in,n,2,i,p)&&p[0]==0x20&&p[1]==0x33&&(p[2]|p[3]<<8)==(int)i+1&&(p[4]|p[5]<<8)==(int)count);
   memcpy(out+(i?i*58u-3u:0),p+(i?6:9),i?58:55);
  }
  CHECK(!memcmp(in,out,n));CHECK(!xz_jd_art_packet(in,n,1,count,p));
 }
 CHECK(!xz_jd_art_packets(0)&&!xz_jd_art_packets(XZ_JD_ART_MAX_BYTES+1)&&!xz_jd_art_packets(UINT32_MAX));
 CHECK(!xz_jd_art_packet(in,8,0,0,p)&&!xz_jd_art_packet(in,8,3,0,p)&&!xz_jd_art_packet(NULL,8,1,0,p));
 puts("PASS packets: the file rebuilds from its packets at every edge size, larger files refused");
}
static void modes(void){
 for(unsigned side=0;side<2;side++)for(unsigned native=0;native<3;native++)for(int with=0;with<2;with++){
  begin();native_layout[side]=native;load(side,(int)side+1);if(with)give(side,cover[side],sizeof cover[side]);
  choose(side,1);screen[side].worst_gap=0;
  for(unsigned i=0;i<SENT;i++){
   tick(side);
   if(screen[side].layout==XZ_JD_LAYOUT_ARTWORK)CHECK(screen[side].art_done); /* never half a cover */
  }
  CHECK((objects[side][0x104+0x53]>>4)==side+3);
  CHECK(screen[side].layout==(native==2&&!with?XZ_JD_LAYOUT_INFO:native));
  CHECK(with?has(side,cover[side],sizeof cover[side]):!screen[side].art_done&&!screen[side].art_count);
  CHECK(screen[side].worst_gap<=8);
  CHECK(cue_shown(side)==(screen[side].layout?65793u:0xffffffu));
  /* The setting changes while the track is loaded: the layout follows, the cover is not sent again. */
  unsigned clears=screen[side].clears;native_layout[side]=(native+1)%3;ticks(side,20);
  CHECK(screen[side].layout==(native_layout[side]==2&&!with?XZ_JD_LAYOUT_INFO:native_layout[side])&&screen[side].clears==clears);
  CHECK(cue_shown(side)==(screen[side].layout?65793u:0xffffffu));
 }
 puts("PASS modes: INFO, SIMPLE, ARTWORK on both sides, with and without a cover, changed while loaded");
}
static void auto_follows_stock(void){
 for(unsigned side=0;side<2;side++){
  begin();xz_jog_display_runtime_set_mode(XZ_JD_SETTING_AUTO);load(side,1);give(side,cover[side],sizeof cover[side]);
  choose(side,1);native_layout[side]=XZ_JD_LAYOUT_SIMPLE;ticks(side,SENT);
  CHECK(has(side,cover[side],sizeof cover[side])&&screen[side].layout==(XZ_JD_AUTO_PREFERS_ARTWORK?2:1));
  native_layout[side]=XZ_JD_LAYOUT_INFO;ticks(side,8);CHECK(screen[side].layout==(XZ_JD_AUTO_PREFERS_ARTWORK?2:0));
 }
 puts("PASS AUTO: SIMPLE and INFO change with stock's BROWSE state, frame by frame");
}
static void wrong_or_late(void){
 for(unsigned side=0;side<2;side++){
  begin();native_layout[side]=2;load(side,1);choose(side,1);ticks(side,40);
  struct xz_jog_art_key good=key_of(side),bad[3]={good,good,good};bad[0].content--;bad[1].source=2;bad[2].media_generation++;
  for(unsigned i=0;i<3;i++){
   CHECK(!xz_jog_display_runtime_set_artwork((int)side,&bad[i],cover[0],500));ticks(side,60);
   CHECK(!screen[side].art_count&&screen[side].layout==XZ_JD_LAYOUT_INFO);
  }
  give(side,cover[side],5000);ticks(side,SENT);CHECK(has(side,cover[side],5000)&&screen[side].layout==2);
  /* The writer owns the slot for a moment: nothing is lost, cleared or sent again. */
  unsigned clears=screen[side].clears;
  give(side,cover[side],6000);ticks(side,30);unsigned at=screen[side].art_next;CHECK(!screen[side].art_done&&at>1);
  CHECK(!atomic_flag_test_and_set(&jd_art_slot[side].busy));ticks(side,30);CHECK(screen[side].art_next==at&&atomic_flag_test_and_set(&jd_art_slot[side].busy));
  atomic_flag_clear(&jd_art_slot[side].busy);ticks(side,SENT);CHECK(has(side,cover[side],6000)&&screen[side].clears==clears);
  /* The display is cleared for the same load (a new route, a withdrawn waveform): its cover is sent again. */
  deck[side].timeline.load_revision+=100;published_at[side]=0;ticks(side,30);CHECK(screen[side].clears==++clears&&!screen[side].art_done);
  ticks(side,SENT);CHECK(has(side,cover[side],6000)&&screen[side].layout==2);
  /* The cover is withdrawn: gone from the display, INFO comes back. */
  CHECK(!xz_jog_display_runtime_set_artwork((int)side,NULL,NULL,0));ticks(side,12);
  CHECK(!screen[side].art_done&&!screen[side].art_count&&screen[side].clears==clears+1&&screen[side].layout==XZ_JD_LAYOUT_INFO);
 }
 struct xz_jog_art_key k=key_of(0);
 CHECK(xz_jog_display_runtime_set_artwork(2,&k,cover[0],9)&&xz_jog_display_runtime_set_artwork(-1,&k,cover[0],9));
 CHECK(xz_jog_display_runtime_set_artwork(0,&k,cover[0],XZ_JD_ART_MAX_BYTES+1)&&xz_jog_display_runtime_set_artwork(0,NULL,cover[0],9));
 CHECK(xz_jog_display_runtime_set_artwork(0,&k,NULL,9));k.content=0;CHECK(xz_jog_display_runtime_set_artwork(0,&k,cover[0],9));
 CHECK(!jd_art_slot[0].jpeg&&!jd_art_slot[1].jpeg);
 puts("PASS identity: earlier load, other stick, busy slot, withdrawal, refused arguments");
}
static void switching(void){
 for(unsigned side=0;side<2;side++){
  begin();for(unsigned i=0;i<sizeof native_jpeg[side];i++)native_jpeg[side][i]=(uint8_t)(i^(side+90));
  native_layout[side]=2;native_art_next[side]=0;ticks(side,40);CHECK(has(side,native_jpeg[side],sizeof native_jpeg[side])&&screen[side].layout==2);
  load(side,1);give(side,cover[side],sizeof cover[side]);
  for(unsigned round=0;round<2;round++){
   choose(side,1);ticks(side,6);CHECK(!screen[side].art_done);        /* the stock deck's cover leaves at once */
   ticks(side,SENT);CHECK(has(side,cover[side],sizeof cover[side])&&screen[side].layout==2&&(objects[side][0x104+0x53]>>4)==side+3);
   choose(side,0);
   for(unsigned i=0;i<60;i++){tick(side);CHECK(screen[side].layout==2);} /* stock keeps its layout while it is restored */
   CHECK(has(side,native_jpeg[side],sizeof native_jpeg[side])&&(objects[side][0x104+0x53]>>4)==side+1);
  }
  /* The other side was never touched. */
  CHECK(!screen[side^1].art_count&&screen[side^1].layout==0);
 }
 puts("PASS switching: 1/3 and 2/4 back and forth, each deck with its own cover");
}
static void unload_and_reload(void){
 for(unsigned side=0;side<2;side++){
  begin();native_layout[side]=2;load(side,1);give(side,cover[side],sizeof cover[side]);choose(side,1);ticks(side,SENT);
  CHECK(has(side,cover[side],sizeof cover[side]));
  /* Next track, its cover still being read: the last one must not stay. */
  load(side,1);ticks(side,12);CHECK(!screen[side].art_done&&!screen[side].art_count&&screen[side].layout==0);
  give(side,cover[side^1],7000);ticks(side,SENT);CHECK(has(side,cover[side^1],7000)&&screen[side].layout==2);
  /* Unloaded. */
  struct xz_extra_deck kept=deck[side];deck[side].loaded=0;published_at[side]=0;ticks(side,12);
  CHECK(!screen[side].art_count&&screen[side].layout==0&&screen[side].info[0x13]==0);
  CHECK(!xz_jog_display_runtime_set_artwork((int)side,NULL,NULL,0)&&!jd_art_slot[side].jpeg);
  /* USB STOP: the stick's generation ends while the deck still reports its track. */
  deck[side]=kept;content[side]=kept.jog_content_epoch;give(side,cover[side],9000);published_at[side]=0;ticks(side,SENT);CHECK(has(side,cover[side],9000));
  media[0]++;ticks(side,60);CHECK(!screen[side].art_count&&screen[side].layout==0);media[0]--;
 }
 /* Stop frees what is held, and nothing is accepted afterwards. */
 give(1,cover[0],100);xz_jog_display_runtime_stop();CHECK(!jd_art_slot[0].jpeg&&!jd_art_slot[1].jpeg);
 struct xz_jog_art_key k=key_of(1);CHECK(xz_jog_display_runtime_set_artwork(1,&k,cover[0],100)==-1&&!jd_art_slot[1].jpeg);
 puts("PASS unload: next track, unload, USB STOP and stop leave no picture and no memory");
}
/* Transport: every press takes the selector's lock while frames go on. The cover is sent once and stays. */
enum act { CUED,PLAY,PAUSE,HOT_CUE,SCRATCH };
static void act(unsigned side,enum act a){
 struct xz_extra_deck *d=&deck[side];int moving=a==PLAY||(a==HOT_CUE&&d->playing);
 if(a==SCRATCH){d->held_playing=d->playing||d->held_playing;d->platter_contact=1;}else d->held_playing=d->platter_contact=0;
 d->playing=a==PLAY||(a==HOT_CUE&&d->playing);
 if(a==CUED||a==HOT_CUE){d->elapsed_ms=a==CUED?d->cue_ms:90000;d->timeline.source_frame=(uint64_t)d->elapsed_ms*441u/10u;}
 if(a==SCRATCH){d->elapsed_ms-=35;d->timeline.source_frame-=1543;}
 d->timeline.moving=moving||a==SCRATCH;d->timeline.rate_ppm=a==SCRATCH?-700000:moving?1000000:0;
 d->timeline.flags=XZ_EXTRA_TIMELINE_ANCHOR|XZ_EXTRA_TIMELINE_RATE;d->timeline.revision++;d->timeline.transport_generation++;
 published_at[side]=0;
}
static const enum act edges[]={PLAY,PAUSE,PLAY,HOT_CUE,PAUSE,HOT_CUE,PLAY,SCRATCH,SCRATCH,PLAY,PAUSE,SCRATCH,PAUSE,CUED,PLAY,CUED};
static void transport_ready(unsigned side){
 begin();native_layout[side]=2;load(side,(int)side+1);act(side,CUED);give(side,cover[side],sizeof cover[side]);
 choose(side,1);ticks(side,SENT);CHECK(has(side,cover[side],sizeof cover[side])&&screen[side].layout==2&&screen[side].deck==side+3);
}
struct sent { unsigned switches,clears,art_packets; };
static struct sent sent(unsigned side){return (struct sent){screen[side].switches,screen[side].clears,screen[side].art_packets};}
static int cover_untouched(unsigned side,struct sent was){
 const struct screen *s=&screen[side];
 return s->deck==side+3&&s->layout==XZ_JD_LAYOUT_ARTWORK&&has(side,cover[side],sizeof cover[side])&&
  s->switches==was.switches&&s->clears==was.clears&&s->art_packets==was.art_packets;
}
static void transport(void){
 for(unsigned side=0;side<2;side++){
  /* reads: which of the frame's three selection reads meet the key; 0 is a press that meets none. */
  for(unsigned reads=0;reads<8;reads++){
   transport_ready(side);struct sent was=sent(side);
   for(unsigned i=0;i<sizeof edges/sizeof *edges;i++){
    act(side,edges[i]);
    for(unsigned n=0;n<40;n++){
     busy_reads=n<3||n==20?reads:0;tick(side);busy_reads=0;   /* the press, then its release */
     CHECK(cover_untouched(side,was));
    }
    CHECK((screen[side].info[2]&0x0f)==(deck[side].playing?0x08:deck[side].elapsed_ms==deck[side].cue_ms?0x0c:0x0a));
   }
  }
  /* A lock held far beyond any key: the selection is unknown and stock's frame may go. The cover is sent again. */
  transport_ready(side);struct sent was=sent(side);
  busy_reads=7;ticks(side,120);CHECK(cover_untouched(side,was));ticks(side,20);busy_reads=0;
  CHECK(screen[side].deck==side+1&&!screen[side].art_done);
  ticks(side,SENT);CHECK(has(side,cover[side],sizeof cover[side])&&screen[side].layout==2&&screen[side].deck==side+3);
  /* The controls went back to the stock deck behind the lock: seen by the first free read. */
  busy_reads=7;choose(side,0);tick(side);CHECK(screen[side].deck==side+3);busy_reads=0;tick(side);CHECK(screen[side].deck==side+1);
  /* A stock deck keeps its own display through the same presses. */
  ticks(side,60);native_layout[side]=1;ticks(side,20);uint8_t *f=objects[side]+0x104,free_frame[XZ_JD_FRAME];memcpy(free_frame,f,sizeof free_frame);
  for(unsigned reads=1;reads<8;reads++){
   busy_reads=reads;tick(side);busy_reads=0;
   for(unsigned i=0;i<144;i++)if(i!=8&&i!=9&&i!=0x4c&&i!=0x4d)CHECK(f[i]==free_frame[i]);
  }
 }
 puts("PASS transport: cued, play, pause, hot cue and scratch keep the cover whichever read a key press meets");
}
static _Atomic int pressing;
static void *keys(void *unused){
 (void)unused;
 while(atomic_load(&pressing)){pthread_mutex_lock(&selector);for(volatile unsigned n=0;n<2000;n++){}pthread_mutex_unlock(&selector);sched_yield();}
 return NULL;
}
static void pressed_keys(void){
 transport_ready(0);struct sent was=sent(0);pthread_t t;unsigned before=atomic_load(&refused);
 atomic_store(&pressing,1);assert(!pthread_create(&t,NULL,keys,NULL));
 /* The clock follows the reads, so a slow host never makes one busy spell outlast the bound. */
 for(unsigned i=0;i<20000||(atomic_load(&refused)==before&&i<2000000);i++){
  if(i%40==0)act(0,edges[i/40%(sizeof edges/sizeof *edges)]);
  if(i%8==7)while(pthread_mutex_lock(&selector)||pthread_mutex_unlock(&selector)){}
  tick(0);CHECK(cover_untouched(0,was));
 }
 atomic_store(&pressing,0);pthread_join(t,NULL);CHECK(atomic_load(&refused)>before);
 puts("PASS key presses on another thread: no frame of the stock deck, cover never sent again");
}
static _Atomic int writing;
static void *writer(void *unused){
 (void)unused;struct xz_jog_art_key k=key_of(0);
 for(unsigned i=0;i<4000;i++){uint32_t n=i%5?1000u+i:0;(void)xz_jog_display_runtime_set_artwork(0,n?&k:NULL,n?cover[i&1]:NULL,n);}
 atomic_store(&writing,0);return NULL;
}
static void contended(void){
 begin();native_layout[0]=2;load(0,1);choose(0,1);ticks(0,20);
 atomic_store(&writing,1);pthread_t t;assert(!pthread_create(&t,NULL,writer,NULL));
 while(atomic_load(&writing))tick(0);
 pthread_join(t,NULL);give(0,cover[1],12000);ticks(0,SENT);CHECK(has(0,cover[1],12000)&&screen[0].layout==2);
 xz_jog_display_runtime_stop();
 puts("PASS contention: covers replaced under a running display, last one complete");
}
int main(void){
 for(unsigned i=0;i<sizeof cover[0];i++){cover[0][i]=(uint8_t)(i*7u+1u);cover[1][i]=(uint8_t)(i*13u+5u);}
 policy();packets();modes();auto_follows_stock();wrong_or_late();switching();transport();pressed_keys();unload_and_reload();contended();
 printf("PASS jog artwork: %u checks; no allocation, free or sleep in the serializer\n",checks);return 0;
}
