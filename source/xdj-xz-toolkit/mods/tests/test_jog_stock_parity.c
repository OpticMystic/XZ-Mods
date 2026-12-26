/* SPDX-License-Identifier: MIT
 * DECK 3 and 4 against stock's own jog packets and lamps: every state of jog_stock_vectors.h (recorded from the stock
 * player by stock_jog_vectors.py) goes through the snapshot and the packet code, and the frames must carry the same
 * bytes a stock deck in that state sends. Build with jog_display.c and jog_display_wave.c. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error Jog parity tests require assertions
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../jog_display_runtime.c"
#include "jog_stock_vectors.h"
uint32_t xz_extra_decks_control_revision(void){return 7;}
uint32_t xz_extra_decks_epoch(void){return 3;}
int xz_hook_arm(uint32_t a,const unsigned char g[8],void *r,void **p){(void)a;(void)g;(void)r;(void)p;return -1;}
#define VECTORS (sizeof stock_jog_vector/sizeof *stock_jog_vector)
static uint8_t storage[XZ_JD_STORAGE_BYTES];
static struct xz_jd state;
static uint8_t native[148],out[148],packet[64];
static uint16_t sequence;
static unsigned checks;
static int needle_on; /* SEARCH scans; the needle is off otherwise */
#define CHECK(x) do { checks++;assert(x); } while(0)

static void seal(uint8_t *f){uint32_t crc=xz_jd_crc(f);memcpy(f+144,&crc,4);}
/* Stock's frame for the deck behind: its own lamps, needle and INFO, all of it wrong for the software deck. */
static void behind(unsigned side,unsigned layout){
 memset(native,0,sizeof native);native[0]=99;native[1]=0x59;native[2]=0x20;native[3]=0x82;native[4]=native[5]=0xff;
 native[7]=(uint8_t)(0x82u|layout<<4);native[0x4e]=0x40;native[0x53]=(uint8_t)(side<<4);
 sequence++;native[8]=(uint8_t)sequence;native[9]=(uint8_t)(sequence>>8);
 uint8_t p[64]={(uint8_t)(side<<4),0x21,0x0f};for(unsigned i=0;i<64;i++)native[12+i]=p[i^3u];
 seal(native);
}
static void begin(unsigned side){
 uint8_t p[64]={(uint8_t)(side<<4),0x21};
 CHECK(xz_jd_init(&state,side,storage,sizeof storage,250)==XZ_JD_OK);xz_jd_native_epoch(&state,1);
 CHECK(xz_jd_capture(&state,p)==XZ_JD_OK);
 for(unsigned i=1;i<6;i++){xz_jd_clear_packet(side,i,p);CHECK(xz_jd_capture(&state,p)==XZ_JD_OK);}
}
static struct xz_jd_snapshot snapshot_of(const struct stock_jog_vector *v,unsigned side,uint64_t now){
 struct xz_jd_snapshot s;struct xz_extra_deck d=v->deck;
 CHECK(xz_jog_display_snapshot_from_deck((int)side-1,&d,now,&s));
 s.master=v->master;s.on_air=v->on_air;s.ring_flash=v->ring_flash;return s; /* sample_snapshot adds these */
}
static unsigned step(unsigned side,const struct xz_jd_snapshot *s,uint64_t now,unsigned layout){
 static struct xz_jd_transaction tx;
 behind(side,layout);
 CHECK(xz_jd_prepare_assets(&state,native,side+2,s,now,NULL,0,NULL,XZ_JD_SETTING_AUTO,&tx)==(s?XZ_JD_OK:XZ_JD_STALE));
 xz_jd_commit(&state,&tx);memcpy(out,tx.frame,148);
 uint32_t crc;memcpy(&crc,out+144,4);CHECK(crc==xz_jd_crc(out));
 for(unsigned i=0;i<64;i++)packet[i]=out[12+(i^3u)];
 CHECK((out[0x53]>>4)==side+2&&(packet[0]>>4)==side&&(out[7]&0xcfu)==0x82u&&(out[7]>>4&3u)==layout);
 CHECK((out[3]&0x80u)&&out[1]==0x59);                               /* not ours */
 if(!needle_on)CHECK(!out[0]&&!(out[3]&2u)&&out[0x5d]==0x7f&&out[0x5e]==0x7f);
 return packet[1];
}
static int family(unsigned command){return command==0x21?0:command==0x2d?1:command==0x30?2:command==0x3f?3:-1;}
static void differ(const char *name,int which,const uint8_t *want){
 static const char *const names[]={"INFO","memory cues","stored hot cues","hot cues"};
 for(unsigned i=0;i<64;i++)if(packet[i]!=want[i])printf("%s, %s: byte 0x%02x is 0x%02x, stock 0x%02x\n",name,names[which],i,packet[i],want[i]);
}
static void every_packet(void){
 for(unsigned side=1;side<=2;side++)for(unsigned n=0;n<VECTORS;n++){
  const struct stock_jog_vector *v=&stock_jog_vector[n];
  begin(side);unsigned seen=0;struct xz_jd_snapshot s=snapshot_of(v,side,1000);
  for(unsigned i=0;i<5;i++)CHECK(family(step(side,&s,1000,n%3))!=0);         /* the clears */
  CHECK(step(side,&s,1000,n%3)==0x21);
  s=snapshot_of(v,side,v->now);
  for(unsigned frame=0;frame<12&&seen!=15;frame++){
   int which=family(step(side,&s,v->now,n%3));CHECK(which>=0);
   uint8_t want[64];memcpy(want,v->packet[which],64);want[0]=(uint8_t)(side<<4);
   if(memcmp(want,packet,64))differ(v->name,which,want);
   CHECK(!memcmp(want,packet,64));seen|=1u<<which;
  }
  CHECK(seen==15); /* INFO and the three kinds of marks, within twelve frames */
 }
 printf("PASS %u stock states on both sides: INFO, memory cues, stored hot cues and hot cues byte for byte\n",(unsigned)VECTORS);
}
static void every_lamp(void){
 for(unsigned side=1;side<=2;side++)for(unsigned n=0;n<VECTORS;n++){
  const struct stock_jog_vector *v=&stock_jog_vector[n];
  begin(side);struct xz_jd_snapshot s=snapshot_of(v,side,STOCK_JOG_LAMP_FIRST);
  for(unsigned i=0;i<8;i++)(void)step(side,&s,STOCK_JOG_LAMP_FIRST,1);
  for(unsigned t=0;t<STOCK_JOG_LAMP_TIMES;t++){
   uint64_t now=STOCK_JOG_LAMP_FIRST+t*STOCK_JOG_LAMP_STEP;
   s=snapshot_of(v,side,now);(void)step(side,&s,now,1);
   unsigned got=(out[4]&7u)<<4|(out[5]&15u);
   if(got!=v->lamp[t])printf("%s at %u ms: lamps 0x%02x, stock 0x%02x\n",v->name,(unsigned)now,got,v->lamp[t]);
   CHECK(got==v->lamp[t]);
   CHECK(out[0x50]==(got>>5&1u)&&out[0x57]==(got>>4&1u));
  }
 }
 /* A lamp that keeps its state keeps its beat, and a new state starts lit. */
 begin(1);struct xz_jd_snapshot s=snapshot_of(&stock_jog_vector[1],1,5000);CHECK(!strcmp(stock_jog_vector[1].name,"paused"));
 for(unsigned i=0;i<8;i++)(void)step(1,&s,5000,1);
 s=snapshot_of(&stock_jog_vector[1],1,5700);(void)step(1,&s,5700,1);CHECK(!(out[5]&1u));
 s=snapshot_of(&stock_jog_vector[0],1,5710);(void)step(1,&s,5710,1);CHECK((out[5]&3u)==3u);
 s=snapshot_of(&stock_jog_vector[1],1,5720);(void)step(1,&s,5720,1);CHECK((out[5]&3u)==3u);
 puts("PASS lamps and ring: PLAY, CUE, LOOP IN, LOOP OUT, JOG RING, VINYL, SLIP every 50 ms of a second, as stock");
}
/* SEARCH: stock's needle, step by step through scans both ways, their start and end and every change of speed. */
static void scan(void){
 for(unsigned side=1;side<=2;side++){
  begin(side);struct xz_jd_snapshot s=snapshot_of(&stock_jog_vector[0],side,5000);s.position_ms=stock_jog_needle[0].position;
  for(unsigned i=0;i<8;i++)(void)step(side,&s,5000,0);
  for(unsigned i=0;i<sizeof stock_jog_needle/sizeof *stock_jog_needle;i++){
   struct xz_extra_deck d=stock_jog_vector[0].deck;d.elapsed_ms=(int32_t)stock_jog_needle[i].position;d.scan_x10=stock_jog_needle[i].scan;
   CHECK(xz_jog_display_snapshot_from_deck((int)side-1,&d,stock_jog_needle[i].now,&s));
   needle_on=1;(void)step(side,&s,stock_jog_needle[i].now,0);needle_on=0;
   unsigned want=stock_jog_needle[i].at,got=out[3]&2u?out[0]:255u;
   if(got!=want||(want==255&&out[0]))printf("scan step %u: needle %u, stock %u\n",i,got,want);
   CHECK(got==want&&(want!=255||!out[0]));
   CHECK(want==255?out[0x5d]==0x7f&&out[0x5e]==0x7f:out[0x5d]<<7|out[0x5e]?(unsigned)(out[0x5d]<<7|out[0x5e])==want:!want);
  }
 }
 puts("PASS scan: the needle turns as stock's while SEARCH is held, at every speed and through changes of speed");
}
static void empty_deck(void){
 begin(1);state.idle=(struct xz_jd_idle){.known=1,.vinyl=1};
 for(unsigned i=0;i<8;i++)(void)step(1,NULL,1000,0);
 CHECK(((out[4]&7u)<<4|(out[5]&15u))==STOCK_JOG_EMPTY_LAMP);CHECK(packet[1]==0x21&&(packet[5]&3u)==1&&!(packet[9]&0x80u));
 state.idle=(struct xz_jd_idle){.known=1,.slip=1,.master_tempo=1};(void)step(1,NULL,1010,0);
 CHECK((out[4]&7u)==5&&(packet[5]&0x0bu)==8&&(packet[4]&4u));
 state.idle=(struct xz_jd_idle){0};(void)step(1,NULL,1020,0);CHECK((out[4]&7u)==1&&!(out[5]&15u)); /* unknown: the ring alone */
 puts("PASS empty deck: VINYL, SLIP and the ring as on a stock deck without a track");
}
/* Every layout and every change of it while the deck plays, with and without a cover: stock's bits on every frame, and
 * nothing the display already holds is sent again. */
static void layouts(void){
 static uint8_t jpeg[5000];for(unsigned i=0;i<sizeof jpeg;i++)jpeg[i]=(uint8_t)(i*7u);
 for(unsigned setting=0;setting<4;setting++)for(unsigned keyboard=0;keyboard<2;keyboard++)for(int art=0;art<2;art++){
  unsigned bits=stock_jog_layout[setting][keyboard];
  if(XZ_JD_AUTO_PREFERS_ARTWORK&&!setting)continue;
  CHECK((unsigned)xz_jd_layout_for(bits,(int)setting,art)==bits);
 }
 for(int with=0;with<2;with++){
  static struct xz_jd_transaction tx;
  struct xz_jd_art art={with?XZ_JD_ART_READY:XZ_JD_ART_NONE,with?jpeg:NULL,with?sizeof jpeg:0,1};
  begin(1);unsigned covers=0,clears=0,marks=0;
  for(unsigned frame=0;frame<1200;frame++){
   uint64_t now=1000+2*frame;unsigned layout=frame<400?0:frame/50%3;
   struct xz_jd_snapshot s=snapshot_of(&stock_jog_vector[4],1,now);s.position_ms+=2*frame;
   behind(1,layout);CHECK(xz_jd_prepare_assets(&state,native,3,&s,now,NULL,0,&art,XZ_JD_SETTING_INFO,&tx)==XZ_JD_OK);
   xz_jd_commit(&state,&tx);for(unsigned i=0;i<64;i++)packet[i]=tx.frame[12+(i^3u)];
   CHECK((tx.frame[7]>>4&3u)==layout);
   if(packet[1]==0x33&&(packet[6]||packet[7]||packet[2]!=1))covers++;
   if(frame>=5&&packet[2]==1&&packet[4]==1&&packet[1]!=0x21&&!packet[7]&&!packet[8]&&!packet[9]&&packet[1]!=0x33)clears++;
   if(frame>400&&packet[1]!=0x21)marks++;
  }
  CHECK(covers==(with?xz_jd_art_packets(sizeof jpeg):0));CHECK(!clears&&!marks);
 }
 puts("PASS layouts: stock's bits for AUTO, INFO, SIMPLE and ARTWORK, with and without a cover; a switch sends nothing twice");
}
/* A mark is sent when it changes and not again while the deck plays; INFO keeps its place between them. */
static void cadence(void){
 begin(1);uint64_t now=1000;unsigned marks=0,quiet=0;
 for(unsigned frame=0;frame<600;frame++,now+=2){
  struct xz_jd_snapshot s=snapshot_of(&stock_jog_vector[4],1,now);s.position_ms+=2*frame;
  if(frame>=300)s.marks.hot[5]=(struct xz_jd_mark){4321,XZ_JD_MARK_CUE,0};       /* the DJ sets hot cue F */
  if(frame>=400)memset(&s.marks.hot[5],0,sizeof s.marks.hot[5]);                /* and deletes it */
  unsigned command=step(1,&s,now,0);
  if(command!=0x21){quiet=0;marks+=frame>=5;}else CHECK(frame<8||++quiet);
  if(frame>=5&&command!=0x21)CHECK(frame<12||(frame>=300&&frame<303)||(frame>=400&&frame<403));
  if(packet[1]==0x3f&&frame>=300)CHECK(packet[10+6*5]==(frame<400)&&packet[11+6*5]==(frame<400?21:0));
 }
 CHECK(marks==5);
 /* The display is cleared for another load: the marks go with it and are sent again. */
 unsigned again=0;struct xz_jd_snapshot s=snapshot_of(&stock_jog_vector[4],1,now);s.generation+=1;
 for(unsigned frame=0;frame<20;frame++){unsigned command=step(1,&s,now,0);if(frame>=5&&command!=0x21)again++;}
 CHECK(again==3);
 puts("PASS cadence: three kinds of marks once, a hot cue set or deleted within three frames, INFO in every other frame");
}
static void loop_sizes(void){
 static const struct { double beats; uint8_t size; } sizes[]={{1./64,4},{1./32,5},{1./16,6},{1./8,7},{1./4,8},{1./3,9},{1./2,10},{3./4,11},
  {1,12},{2,13},{4,14},{8,15},{16,16},{32,17},{64,18},{128,19},{256,20},{512,21}};
 for(unsigned i=0;i<sizeof sizes/sizeof *sizes;i++)for(uint32_t bpm=7000;bpm<=18000;bpm+=1111){
  double ms=sizes[i].beats*6000000./bpm;
  if(ms>=60)CHECK(xz_jd_loop_size((uint32_t)(ms+.5),bpm)==sizes[i].size);
 }
 CHECK(xz_jd_loop_size(1406,12800)==1&&xz_jd_loop_size(0,12800)==1&&xz_jd_loop_size(1875,0)==1&&xz_jd_loop_size(UINT32_MAX,65535)==1);
 CHECK(xz_jd_color(0x00ff00)==21&&xz_jd_color(0xff8c00)==36&&xz_jd_color(0x0000ff)==1&&xz_jd_color(0xffffff)==64&&!xz_jd_color(0)&&!xz_jd_color(0x123456));
 puts("PASS loop beats 1/64 to 512 and stock's colour numbers");
}
/* The published deck through the real serializer hook: what comes from outside the deck (ON AIR, JOG RING INDICATOR), and
 * a deck without a track. The frame a LINK display reads (0x50) is the same packet. */
static uint64_t sim_now;
static uint64_t sim_clock(void){return sim_now;}
static uint32_t sim_control(void){return 7;}
static void behind_hook(void *self){uint32_t side;memcpy(&side,(uint8_t *)self+0x64,4);behind(side,2);memcpy((uint8_t *)self+0x104,native,148);}
static void hooked(void){
 static uint8_t object[2][0x200];void (*hook)(void *)=NULL;
 static const struct xz_jog_display_test_ops ops={behind_hook,sim_clock,sim_control};
 for(unsigned side=1;side<=2;side++){
  uint8_t *f=object[side-1]+0x104,info_seen[64]={0};uint32_t channel=side;memcpy(object[side-1]+0x64,&channel,4);
  sim_now=1000;xz_jog_display_runtime_test_install(&ops,&hook);hook(object[side-1]);
  struct xz_extra_deck d=stock_jog_vector[0].deck,empty={0};d.elapsed_ms=290000;d.jog_content_epoch=1;empty.vinyl=1;
  unsigned on_air=0,ring=0,frames=0,late=0;
  for(;sim_now<4400;sim_now+=2){
   if(sim_now%50==0)xz_jog_display_runtime_publish_deck((int)side-1,&d,(uint32_t)sim_now);
   if(sim_now<2000&&sim_now%40==0)xz_jog_display_runtime_set_lights((const int[2]){side==1,side==2},1);
   hook(object[side-1]);
   CHECK((f[0x53]>>4)==side+2&&(f[7]>>4&3u)==2u);
   if(f[14]==0x21)for(unsigned i=0;i<64;i++)info_seen[i]=f[12+(i^3u)];
   if(sim_now>=1100&&sim_now<2000){frames++;on_air+=!!(info_seen[3]&2u);ring+=f[4]&1u;CHECK(!memcmp(f+0x54,f+16,60));}
   if(sim_now>4050)late+=!!(info_seen[3]&2u);
  }
  CHECK(on_air>frames/3&&on_air<frames*2/3&&ring>frames/3&&ring<frames*2/3&&!late); /* flashing; off when nobody reports it */
  xz_jog_display_runtime_set_lights(NULL,0);
  xz_jog_display_runtime_publish_deck((int)side-1,&empty,(uint32_t)sim_now);
  for(unsigned i=0;i<12;i++)hook(object[side-1]);
  CHECK(((f[4]&7u)<<4|(f[5]&15u))==STOCK_JOG_EMPTY_LAMP&&(f[0x53]>>4)==side+2&&(f[7]>>4&3u)==2u);
 }
 puts("PASS hook: ON AIR and the ring indicator arrive and expire, an empty deck keeps VINYL, the layout is always stock's");
}
int main(void){
 setvbuf(stdout,NULL,_IOLBF,0);
 every_packet();every_lamp();scan();empty_deck();layouts();cadence();loop_sizes();hooked();
 printf("PASS jog stock parity: %u checks\n",checks);return 0;
}
