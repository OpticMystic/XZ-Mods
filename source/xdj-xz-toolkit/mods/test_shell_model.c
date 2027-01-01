/* SPDX-License-Identifier: MIT */
#include "shell_model.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NDEBUG
#error Shell model acceptance requires active assertions
#endif
/* Parent adds these declarations to shell_model.h during integration. */
void xz_shell_model_set_input(struct xz_shell_model_storage *,int,const struct xz_shell_deck *,unsigned);
void xz_shell_model_diagnostics(const struct xz_shell_model_storage *,uint32_t out[4]);
int xz_shell_model_hot_cue_out(const struct xz_shell_model_storage *,int,int,int32_t *);
#define K(f) XZ_SHELL_KNOWN(XZ_SHELL_F_##f)
#define S(f) (1u<<XZ_SHELL_SET_##f)
enum { FRAME_SIZE=0x26c, SCROLL_MAX=32768, OVERVIEW_MAX=1024, GRID_MAX=XZ_SHELL_GRID_CAP };
struct region {uint32_t address;size_t size;unsigned char data[8192];};
static struct region image[64];static unsigned regions;
static int bump_elapsed; /* each title-record read advances deck 1's elapsed, as playback does */
static uint32_t torn_address,fail_address;static unsigned torn_reads,read_calls,guard_reads[4];
static const uint32_t guard_address[4]={0x249820,0x2508dc,0xd9310,0x18ca44};
static const unsigned char guard_bytes[4][16]={
 {0x0c,0x30,0x90,0xe5,0x00,0x00,0x53,0xe3,0x03,0x00,0xa0,0x01,0x1e,0xff,0x2f,0x01},
 {0x08,0x31,0x9f,0xe5,0x01,0x00,0x51,0xe3,0xf0,0x05,0x2d,0xe9,0x41,0x12,0xa0,0x13},
 {0x4c,0x3d,0x0d,0xe3,0x24,0x32,0x40,0xe3,0x89,0x2f,0xa0,0xe3,0x92,0x30,0x20,0xe0},
 {0x7c,0x3f,0x0f,0xe3,0xea,0x33,0x40,0xe3,0x00,0x00,0x93,0xe5,0x1e,0xff,0x2f,0xe1}};
static unsigned char *map(uint32_t address,size_t size){
 assert(regions<64&&size<=sizeof(image[0].data));struct region *r=image+regions++;
 r->address=address;r->size=size;memset(r->data,0,sizeof(r->data));return r->data;
}
static unsigned char *at(uint32_t address,size_t size){
 for(unsigned i=0;i<regions;i++)if(address>=image[i].address&&(uint64_t)address+size<=(uint64_t)image[i].address+image[i].size)
  return image[i].data+(address-image[i].address);
 return NULL;
}
static void put16(uint32_t address,unsigned value){unsigned char *p=at(address,2);assert(p);p[0]=(unsigned char)value;p[1]=(unsigned char)(value>>8);}
static void put32(uint32_t address,uint32_t value){unsigned char *p=at(address,4);assert(p);for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(value>>(8*i));}
static int read_memory(uintptr_t address,void *out,size_t size){
 ++read_calls;assert(address<=UINT32_MAX);
 for(unsigned i=0;i<4;i++)if(address==guard_address[i])++guard_reads[i];
 if(fail_address&&address<=fail_address&&(uint64_t)address+size>fail_address)return -1;
 unsigned char *p=at((uint32_t)address,size);if(!p)return -1;
 memcpy(out,p,size);
 if(bump_elapsed&&address==0x224dd4c){unsigned char *e=at(0x3000000+0xc,4);e[0]=(unsigned char)(e[0]+7);}
 if(torn_address&&address<=torn_address&&(uint64_t)address+size>torn_address){
  if(torn_reads++&1)((unsigned char *)out)[torn_address-address]^=1;
 }
 return 0;
}
static uint32_t frame(unsigned deck){return 0x3000000+deck*0x1000;}
static uint32_t total(unsigned deck){return 0x2247cac+0x1610+deck*0x60;}
static uint32_t title_record(unsigned deck){return 0x224dd4c+deck*0x224;}
static void set_title(unsigned deck){
 uint32_t base=title_record(deck);memset(at(base,0x224),0,0x224);
 static const uint16_t units[]={'D','J',' ',0xe9,0x4e2d,0xd83d,0xde00};
 put16(base+8,0x5a);put16(base+0x20,sizeof(units)/sizeof(*units));
 for(unsigned i=0;i<sizeof(units)/sizeof(*units);i++)put16(base+0x22+i*2,units[i]);
}
static void fixture(void){
 regions=0;torn_address=fail_address=torn_reads=read_calls=0;memset(guard_reads,0,sizeof(guard_reads));
 for(unsigned i=0;i<4;i++)memcpy(map(guard_address[i],16),guard_bytes[i],16);
 map(0x1c8981c,4);put32(0x1c8981c,0x3100000);
 map(0x3100000,0x3c);put32(0x3100038,0x3101000);map(0x3101000,0x14);
 for(unsigned deck=0;deck<2;deck++){
  uint32_t f=frame(deck),t=total(deck);map(f,FRAME_SIZE);map(t,0x28);map(title_record(deck),0x224);
  put32(0x310100c+deck*4,f);put32(f+4,2);put32(f+8,240000+deck*1000);put32(f+0xc,32000+deck*1000);
  put32(f+0x14,12500+deck*100);put32(f+0x18,12800);put16(f+0x22,(unsigned)-125);
  *at(f+0x20,1)=2;put16(f+0x24,3);put16(f+0x26,2);
  *at(f+0x2d,1)=0xc4;*at(f+0x2e,1)=0x82;*at(f+0x2f,1)=(unsigned char)(deck?8:4);
  put16(f+0x42,1);put32(f+0x44,2200);put32(f+0x48,4400);
  for(unsigned cue=0;cue<8;cue++){
   unsigned off=0x34*cue;put16(f+0x76+off,cue&1);put32(f+0x78+off,100+cue*1000);
   put32(f+0x7c+off,cue&1?500+cue*1000:0);
   *at(f+0xa4+off,1)=(unsigned char)(0x10+cue);*at(f+0xa5+off,1)=0x20;*at(f+0xa6+off,1)=0x30;
  }
  put32(f+0x268,(uint32_t)-16);put32(t,6);put32(t+8,0x10200);put32(t+0xc,1000+deck);
  put32(t+0x10,21+deck);put32(t+0x24,1);set_title(deck);
 }
 map(0x1c8a404,4);put32(0x1c8a404,0x3200000);map(0x3200000,0x170);
 put32(0x3200164,0x3201000);put32(0x320016c,5);map(0x3201000,0x8c*5);
 static const uint32_t ids[5]={0x62,0x10000003,0x10000004,0x63,0x69};
 static const uint32_t values[5]={0x31,0x101,0x101,1,1};
 for(unsigned i=0;i<5;i++){put32(0x3201000+i*0x8c,ids[i]);put32(0x3201088+i*0x8c,values[i]);}
 map(0x3eaff7c,4);put32(0x3eaff7c,0x00120144);
}
struct guarded_storage {unsigned char *allocation;struct xz_shell_model_storage *storage;size_t size;};
static struct guarded_storage allocate(void){
 size_t size=xz_shell_model_storage_size();assert(size>0&&size%4==0);
 unsigned char *p=calloc(1,size+64);assert(p);memset(p,0xa5,32);memset(p+32+size,0x5a,32);
 return (struct guarded_storage){p,(struct xz_shell_model_storage *)(void *)(p+32),size};
}
static void release(struct guarded_storage *s){
 for(unsigned i=0;i<32;i++){assert(s->allocation[i]==0xa5);assert(s->allocation[32+s->size+i]==0x5a);}
 free(s->allocation);
}
static void assert_native(const struct xz_shell_model *m){
 uint64_t expected=K(LOADED)|K(TITLE)|K(TRACK_NO)|K(BPM)|K(TRACK_BPM)|K(TEMPO)|K(MASTER_TEMPO)|K(MASTER)|K(SYNC)|
  K(ELAPSED)|K(TOTAL)|K(TIME_MODE)|K(QUANTIZE)|K(BEAT_JUMP)|K(LOOP)|K(HOT_CUES)|K(CUE_POINT)|K(AUTO_CUE);
 for(unsigned deck=0;deck<2;deck++){
  const struct xz_shell_deck *d=m->deck+deck;assert(d->known==expected);assert(d->loaded==1);
  assert(!strcmp(d->title,"DJ \xc3\xa9\xe4\xb8\xad\xf0\x9f\x98\x80"));assert(d->track_no==(int)(21+deck));
  assert(d->bpm_x100==(int32_t)(12500+deck*100)&&d->track_bpm_x100==12800&&d->tempo_x100==-125);
  assert(d->master_tempo==1&&d->master==(int)!deck&&d->sync==(int)deck);
  assert(d->elapsed_ms==(int32_t)(32000+deck*1000)&&d->total_ms==(int32_t)(240000+deck*1000));
  assert(d->time_mode==XZ_SHELL_TIME_REMAIN&&d->quantize_on==1&&d->quantize_num==1&&d->quantize_den==4);
  assert(d->auto_cue);
  assert(d->beat_jump_num==-16&&d->beat_jump_den==1);
  assert(d->loop.active&&d->loop.beats_num==3&&d->loop.beats_den==2&&d->loop.in_ms==2200&&d->loop.out_ms==4400&&d->cue_ms==2200);
  for(unsigned cue=0;cue<8;cue++){
   assert(d->hot_cue[cue].set&&d->hot_cue[cue].ms==(int32_t)(100+cue*1000));
   assert(d->hot_cue[cue].rgb==((0x10+cue)<<16|0x2030)&&d->hot_cue[cue].is_loop==(int)(cue&1));
  }
  assert(!d->artist&&!d->artwork&&!d->memory_count&&!d->key&&!d->grid);
 }
 assert(m->settings.known==(S(TIME_MODE)|S(AUTO_CUE)));assert(m->settings.time_mode==XZ_SHELL_TIME_REMAIN&&m->settings.auto_cue);
}
static void test_valid_and_input(void){
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
 m.capabilities=XZ_SHELL_CAP_BROWSE;m.link_known=1;m.link_connected=1;
 assert(xz_shell_model_refresh(&m,s.storage,read_memory,123)==3);assert_native(&m);assert(m.clock_ms==123);
 assert(m.capabilities==XZ_SHELL_CAP_BROWSE&&m.link_known&&m.link_connected);
 assert(xz_shell_model_caution(s.storage)==0x144);uint32_t diagnostic[4];xz_shell_model_diagnostics(s.storage,diagnostic);
 for(unsigned i=0;i<4;i++)assert(!diagnostic[i]&&guard_reads[i]==1);
 {int rem[2]={0,0};assert(xz_shell_model_time_modes(read_memory,rem)&&rem[0]==1&&rem[1]==1);
  assert(!xz_shell_model_time_modes(NULL,rem)&&!xz_shell_model_time_modes(read_memory,NULL));}
 for(int deck=0;deck<2;deck++)for(int cue=0;cue<8;cue++){
  int32_t out=-1;assert(xz_shell_model_hot_cue_out(s.storage,deck,cue,&out));assert(out==(cue&1?500+cue*1000:0));
 }
 assert(xz_shell_model_refresh(&m,s.storage,read_memory,124)==0);
 char original[]="9A";char key[]="8A";struct xz_shell_beat grid[2]={{0,1},{500,2}};
 struct xz_shell_deck input={.known=K(LOADED)|K(PLAYING)|K(KEY)|K(KEY_SHIFT)|K(KEY_ORIGINAL)|K(KEY_SYNC)|K(BAR_PHASE)|K(SOURCE)|K(ARTIST),
  .loaded=1,.playing=1,.platter_held=1,.key_original=original,.key_cents=-23,.key_synced=1,.key=key,.key_matches_master=1,.key_shift=-2,.bar_phase=3};
 xz_shell_model_set_input(s.storage,0,&input,2);xz_shell_model_set_input(s.storage,1,&input,3);
 xz_shell_model_set_grid(s.storage,0,grid,2);xz_shell_model_set_grid(s.storage,1,grid,2);
 key[0]='9';original[0]='1';
 assert(!xz_shell_model_refresh(&m,s.storage,read_memory,125));
 for(int deck=0;deck<2;deck++){
  const struct xz_shell_deck *d=m.deck+deck;assert((d->known&input.known)==(input.known&~K(ARTIST)));
  assert(d->loaded&&d->playing&&d->platter_held&&!strcmp(d->key,"8A")&&d->key_matches_master&&d->key_shift==-2);
  assert(!strcmp(d->key_original,"9A")&&d->key_cents==-23&&d->key_synced);
  assert((d->known&K(GRID))&&d->grid==grid&&d->grid_count==2&&d->bar_phase==3);
  assert(d->source==(deck?XZ_SHELL_SRC_USB2:XZ_SHELL_SRC_USB1));
 }
 /* The grid is the caller's and stays until it is replaced, unlike the inputs. */
 assert(!xz_shell_model_refresh(&m,s.storage,read_memory,126));assert(!m.deck[0].platter_held&&!m.deck[1].platter_held);
 assert((m.deck[0].known&K(GRID))&&m.deck[0].grid==grid&&m.deck[1].grid==grid);
 xz_shell_model_set_grid(s.storage,0,NULL,0);xz_shell_model_set_grid(s.storage,1,NULL,0);
 assert(!xz_shell_model_refresh(&m,s.storage,read_memory,126));assert_native(&m);assert(!(m.deck[0].known&(K(KEY_ORIGINAL)|K(KEY_SYNC))));
 input.bar_phase=5;input.key=NULL;
 xz_shell_model_set_input(s.storage,0,&input,99);assert(!xz_shell_model_refresh(&m,s.storage,read_memory,127));
 assert(!(m.deck[0].known&(K(KEY)|K(BAR_PHASE)|K(SOURCE))));
 struct xz_shell_beat *full=calloc(GRID_MAX+1,sizeof(*full));assert(full);
 for(unsigned i=0;i<GRID_MAX+1;i++){full[i].ms=(int32_t)(i*500);full[i].beat_in_bar=(uint8_t)(i%4+1);}
 char long_key[32];memset(long_key,'A',31);long_key[31]=0;
 input.known=K(KEY);input.key=long_key;
 xz_shell_model_set_input(s.storage,0,&input,0);xz_shell_model_set_grid(s.storage,0,full,GRID_MAX);
 xz_shell_model_refresh(&m,s.storage,read_memory,128);
 assert(m.deck[0].grid_count==GRID_MAX&&m.deck[0].grid[GRID_MAX-1].ms==(GRID_MAX-1)*500);
 assert(strlen(m.deck[0].key)==31);
 xz_shell_model_set_grid(s.storage,0,full,GRID_MAX+1);xz_shell_model_refresh(&m,s.storage,read_memory,128);
 assert(!(m.deck[0].known&K(GRID))&&!m.deck[0].grid&&!m.deck[0].grid_count);
 xz_shell_model_set_grid(s.storage,2,full,1);xz_shell_model_set_grid(s.storage,-1,full,1);free(full);
 /* Artist and memory cues come in as inputs too, copied. */
 {char artist[16]="Example";struct xz_shell_deck in2={0};
  in2.known=K(ARTIST)|K(MEMORY_CUES);in2.artist=artist;in2.memory_count=2;
  in2.memory_cue[0]=(struct xz_shell_cue){1,1000,0,0,"Drop"};in2.memory_cue[1]=(struct xz_shell_cue){1,5000,0,1,""};
  xz_shell_model_set_input(s.storage,1,&in2,0);artist[0]='X';
  xz_shell_model_refresh(&m,s.storage,read_memory,129);
  assert((m.deck[1].known&(K(ARTIST)|K(MEMORY_CUES)))==(K(ARTIST)|K(MEMORY_CUES))&&!strcmp(m.deck[1].artist,"Example"));
  assert(m.deck[1].memory_count==2&&!strcmp(m.deck[1].memory_cue[0].comment,"Drop")&&m.deck[1].memory_cue[1].ms==5000&&m.deck[1].memory_cue[1].is_loop&&!m.deck[1].memory_cue[1].comment[0]);
  /* Un-terminated 64-byte comment with partial trailing UTF-8 and stale unused slots are sanitized on set_input. */
  memset(in2.memory_cue[0].comment,'Z',sizeof in2.memory_cue[0].comment-2);
  in2.memory_cue[0].comment[sizeof in2.memory_cue[0].comment-2]=(char)0xe2;
  in2.memory_cue[0].comment[sizeof in2.memory_cue[0].comment-1]=(char)0x80;
  strcpy(in2.memory_cue[1].comment,"Stale");
  in2.memory_count=1;
  xz_shell_model_set_input(s.storage,1,&in2,0);xz_shell_model_refresh(&m,s.storage,read_memory,130);
  assert((m.deck[1].known&K(MEMORY_CUES))&&m.deck[1].memory_count==1&&strlen(m.deck[1].memory_cue[0].comment)==XZ_SHELL_CUE_COMMENT-2);
  assert(!m.deck[1].memory_cue[1].set&&!m.deck[1].memory_cue[1].comment[0]);
  in2.memory_count=99;xz_shell_model_set_input(s.storage,1,&in2,0);xz_shell_model_refresh(&m,s.storage,read_memory,131);
  assert(!(m.deck[1].known&K(MEMORY_CUES)));}
 /* ON AIR comes in as an input (the runtime reads stock's mixer state): on, then off, each known. */
 {struct xz_shell_deck in3={0};in3.known=K(ON_AIR);in3.on_air=1;
  xz_shell_model_set_input(s.storage,0,&in3,0);xz_shell_model_refresh(&m,s.storage,read_memory,131);
  assert((m.deck[0].known&K(ON_AIR))&&m.deck[0].on_air);
  in3.on_air=0;xz_shell_model_set_input(s.storage,0,&in3,0);xz_shell_model_refresh(&m,s.storage,read_memory,132);
  assert((m.deck[0].known&K(ON_AIR))&&!m.deck[0].on_air);}
 xz_shell_model_set_input(s.storage,0,NULL,0);release(&s);
 puts("PASS native fields, every supported known bit, UTF-16, copied/consumed input, source mapping, artist, memory cues");
}
static void test_guards(void){
 for(unsigned family=0;family<4;family++){
  fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
  *at(guard_address[family],1)^=1;xz_shell_model_refresh(&m,s.storage,read_memory,0);
  uint32_t diagnostic[4];xz_shell_model_diagnostics(s.storage,diagnostic);
  for(unsigned i=0;i<4;i++)assert(diagnostic[i]==(i==family)&&guard_reads[i]==1);
  if(family==0){assert(!(m.deck[0].known&(K(TOTAL)|K(ELAPSED)|K(BPM)|K(LOOP)|K(TRACK_NO))));assert(!(m.settings.known&S(AUTO_CUE)));}
  if(family==1){assert(!(m.deck[0].known&(K(QUANTIZE)|K(TIME_MODE))));assert(!(m.settings.known&S(TIME_MODE)));}
  if(family==2)assert(!(m.deck[0].known&(K(TITLE)|K(LOADED))));
  if(family==3)assert(xz_shell_model_caution(s.storage)==UINT32_MAX);
  xz_shell_model_refresh(&m,s.storage,read_memory,1);xz_shell_model_diagnostics(s.storage,diagnostic);assert(diagnostic[family]==2);
  release(&s);
 }
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};fail_address=guard_address[0];
 xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&K(TOTAL)));release(&s);
 puts("PASS each guard mismatch/read failure fails its family closed and counts once per refresh");
}
static void test_torn_and_pointers(void){
 const uint32_t cells[]={0x3000014,0x3000022,0x2247cac+0x161c,0x224dd4c+0x22,0x3201088,0x320016c,0x3100038,0x3eaff7c};
 for(unsigned test=0;test<sizeof(cells)/sizeof(*cells);test++){
  fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};torn_address=cells[test];
  xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(read_calls<250&&torn_reads<=12);
  if(test==0||test==1||test==2||test==6)assert(!(m.deck[0].known&(K(TOTAL)|K(BPM)|K(LOOP)|K(TRACK_NO))));
  if(test==3)assert(!(m.deck[0].known&K(TITLE)));
  if(test==4||test==5)assert(!(m.deck[0].known&(K(TIME_MODE)|K(QUANTIZE))));
  if(test==7)assert(xz_shell_model_caution(s.storage)==UINT32_MAX);
  release(&s);
 }
 const uint32_t bad[]={0,1,0x1000,0x10001,0xfffffff0,0x33330000};
 const uint32_t ptrs[]={0x1c8981c,0x3100038,0x310100c};
 for(unsigned p=0;p<3;p++)for(unsigned v=0;v<sizeof(bad)/sizeof(*bad);v++){
  fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};put32(ptrs[p],bad[v]);
  xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&(K(TOTAL)|K(BPM)|K(LOOP)|K(TRACK_NO))));release(&s);
 }
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};put32(0x320016c,513);
 xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&K(TIME_MODE)));
 put32(0x320016c,5);put32(0x3200164,0xfffffff0);xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&K(QUANTIZE)));
 release(&s);puts("PASS torn frames/title/settings/caution, bounded retries, null/unaligned/overflow/unmapped pointer chains");
}
static void wave(struct xz_shell_model_storage *s){
 struct xz_shell_column cols[2]={{1,2,3},{4,5,6}};xz_shell_model_set_wave(s,0,cols,2,240000,cols,2,240000);
 cols[0].low=99;
}
static void test_identity_and_waves(void){
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};assert(xz_shell_model_refresh(&m,s.storage,read_memory,0)==3);
 wave(s.storage);assert(!xz_shell_model_refresh(&m,s.storage,read_memory,1));
 assert((m.deck[0].known&(K(WAVE)|K(OVERVIEW)))==(K(WAVE)|K(OVERVIEW)));
 assert(m.deck[0].wave.count==2&&m.deck[0].wave.columns[0].low==1&&m.deck[0].wave.span_ms==240000);
 for(unsigned part=0;part<3;part++){
  if(part==0)put16(title_record(0)+0x22,'X');
  if(part==1)put32(frame(0)+8,250000);
  if(part==2)put32(total(0)+0x10,999);
  assert(xz_shell_model_refresh(&m,s.storage,read_memory,part+2)==1);
  assert(!(m.deck[0].known&(K(WAVE)|K(OVERVIEW))));wave(s.storage);
  assert(!xz_shell_model_refresh(&m,s.storage,read_memory,9));assert(m.deck[0].known&K(WAVE));
 }
 /* A torn frame republishes the last complete snapshot (read at 9) for 250 ms, then fails closed. */
 torn_address=frame(0)+0x14;assert(!xz_shell_model_refresh(&m,s.storage,read_memory,10));
 assert((m.deck[0].known&(K(WAVE)|K(LOADED)|K(TITLE)|K(ELAPSED)))==(K(WAVE)|K(LOADED)|K(TITLE)|K(ELAPSED)));
 assert(m.deck[0].elapsed_at_ms==9&&m.deck[0].title&&m.deck[0].title[0]==0x58&&xz_shell_model_holds(s.storage)==1);
 assert(m.deck[1].elapsed_at_ms==10);
 assert(!xz_shell_model_refresh(&m,s.storage,read_memory,9+250));assert(!(m.deck[0].known&(K(WAVE)|K(LOADED))));
 torn_address=0;assert(!xz_shell_model_refresh(&m,s.storage,read_memory,260));assert(m.deck[0].known&K(WAVE));
 /* Playback moves the frame between the two bracket reads: the snapshot stays complete. */
 uint32_t before=(uint32_t)m.deck[0].elapsed_ms;bump_elapsed=1;
 assert(!xz_shell_model_refresh(&m,s.storage,read_memory,261));bump_elapsed=0;
 assert((m.deck[0].known&(K(WAVE)|K(LOADED)|K(TITLE)))==(K(WAVE)|K(LOADED)|K(TITLE))&&m.deck[0].elapsed_ms==(int32_t)before);
 assert(xz_shell_model_holds(s.storage)==1);
 /* Loading suppresses stale title and retained waves; it is not an unload. */
 put32(total(0),7);assert(!xz_shell_model_refresh(&m,s.storage,read_memory,12));assert(!(m.deck[0].known&(K(LOADED)|K(TITLE)|K(WAVE))));
 put32(total(0),6);assert(!xz_shell_model_refresh(&m,s.storage,read_memory,13));assert(m.deck[0].known&K(WAVE));
 put32(total(0)+0xc,0);put32(frame(0)+8,0);put16(title_record(0)+0x20,0);
 assert(xz_shell_model_refresh(&m,s.storage,read_memory,14)==1);assert((m.deck[0].known&K(LOADED))&&!m.deck[0].loaded);
 assert(!(m.deck[0].known&(K(WAVE)|K(OVERVIEW))));
 set_title(0);put32(total(0)+0xc,1000);put32(frame(0)+8,240000);assert(xz_shell_model_refresh(&m,s.storage,read_memory,15)==1);
 size_t count=SCROLL_MAX+19;struct xz_shell_column *many=calloc(count,sizeof(*many));assert(many);many[count-1]=(struct xz_shell_column){255,254,253};
 xz_shell_model_set_wave(s.storage,0,many,count,240000,many,count,240000);free(many);
 assert(!xz_shell_model_refresh(&m,s.storage,read_memory,16));assert(m.deck[0].wave.count==SCROLL_MAX&&m.deck[0].overview.count==OVERVIEW_MAX);
 assert(m.deck[0].wave.columns[SCROLL_MAX-1].low==255&&m.deck[0].overview.columns[OVERVIEW_MAX-1].high==253);
 xz_shell_model_set_wave(s.storage,0,NULL,SIZE_MAX,1,NULL,SIZE_MAX,1);xz_shell_model_refresh(&m,s.storage,read_memory,17);
 assert(!(m.deck[0].known&(K(WAVE)|K(OVERVIEW))));
 struct xz_shell_column tiny={1,2,3};xz_shell_model_set_wave(s.storage,0,&tiny,SIZE_MAX,1,&tiny,SIZE_MAX,1);
 xz_shell_model_set_wave(s.storage,0,&tiny,1000001,1,&tiny,1000001,1);
 xz_shell_model_set_wave(s.storage,-1,&tiny,1,1,&tiny,1,1);xz_shell_model_set_wave(s.storage,2,&tiny,1,1,&tiny,1,1);
 /* The stem layer is stored per deck and cleared with the other waves on a new track. */
 {struct xz_shell_column st[3]={{9,8,7},{6,5,4},{3,2,1}};
  xz_shell_model_set_stems(s.storage,0,st,3,240000);assert(xz_shell_model_has_stems(s.storage,0)&&!xz_shell_model_has_stems(s.storage,1));
  put16(title_record(0)+0x22,'Q');assert(xz_shell_model_refresh(&m,s.storage,read_memory,18)==1);assert(!xz_shell_model_has_stems(s.storage,0));
  xz_shell_model_set_stems(s.storage,0,NULL,0,0);assert(!xz_shell_model_has_stems(s.storage,0));}
 release(&s);puts("PASS title/total/track identity changes, load/unload, wave invalidation, copied/capped whole-span waves, storage guard words");
}
static void test_flag_encodings(void){
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
 for(unsigned index=0;index<4;index++){
  put32(0x3201088,0x33-index);xz_shell_model_refresh(&m,s.storage,read_memory,0);
  assert((m.deck[0].known&K(QUANTIZE))&&m.deck[0].quantize_den==(1<<(int)index));
 }
 *at(frame(0)+0x2f,1)=2;*at(frame(0)+0x2d,1)=0x80;
 xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!m.deck[0].loop.active&&!m.deck[0].master_tempo&&!m.deck[0].master&&!m.deck[0].sync);
 assert(!(m.deck[0].known&K(CUE_POINT)));
 put16(frame(0)+0x22,0x8000);xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(m.deck[0].tempo_x100==-32768);
 /* Tempo range byte: 6, 10, 16, 100 (WIDE) as stock reads it; any other value stays unknown. */
 static const unsigned ranges[6]={6,10,16,100,2,0};
 for(unsigned i=0;i<6;i++){
  *at(frame(0)+0x20,1)=(unsigned char)ranges[i];xz_shell_model_refresh(&m,s.storage,read_memory,0);
  if(i<4)assert((m.deck[0].known&K(TEMPO_RANGE))&&m.deck[0].tempo_range==(int)ranges[i]);
  else assert(!(m.deck[0].known&K(TEMPO_RANGE)));
 }
 put16(frame(0)+0x22,0x7fff);xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(m.deck[0].tempo_x100==32767);
 release(&s);puts("PASS quantize encoding, loop inhibit, cue-exist flag, signed tempo extrema");
}
static void test_hot_cue_sentinels(void){
 for(unsigned deck=0;deck<2;deck++){
  fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
  put16(frame(deck)+0x76,0);put32(frame(deck)+0x78,1200);put32(frame(deck)+0x7c,UINT32_MAX);
  xz_shell_model_refresh(&m,s.storage,read_memory,100);
  assert((m.deck[deck].known&K(HOT_CUES))&&m.deck[deck].hot_cue[0].set&&m.deck[deck].hot_cue[1].set);
  assert(m.deck[deck].hot_cue[0].ms==1200&&!m.deck[deck].hot_cue[0].is_loop);
  int32_t out=0;assert(xz_shell_model_hot_cue_out(s.storage,deck,0,&out)&&out==-1);
  put32(frame(deck)+0x78+0x34*7,UINT32_MAX);put32(frame(deck)+0x7c+0x34*7,UINT32_MAX);
  put32(frame(deck)+0x78+0x34*2,0);put32(frame(deck)+0x7c+0x34*2,UINT32_MAX);
  xz_shell_model_refresh(&m,s.storage,read_memory,200);
  assert((m.deck[deck].known&K(HOT_CUES))&&m.deck[deck].hot_cue[0].set&&!m.deck[deck].hot_cue[7].set);
  assert(m.deck[deck].hot_cue[2].set&&m.deck[deck].hot_cue[2].ms==0);
  assert(m.deck[deck].hot_cue[1].is_loop);
  release(&s);
 }
 puts("PASS absent cue OUT and unused pad retain registered marks, including time-zero cues");
}
static void test_invalid_data(void){
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
 put16(title_record(0)+0x20,257);xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&K(TITLE)));
 put16(title_record(0)+0x20,256);for(unsigned i=0;i<256;i++)put16(title_record(0)+0x22+i*2,0x4e2d);
 xz_shell_model_refresh(&m,s.storage,read_memory,0);assert((m.deck[0].known&K(TITLE))&&strlen(m.deck[0].title)==768);
 put16(title_record(0)+0x22,0xdc00);xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&K(TITLE)));
 set_title(0);put16(title_record(0)+0x20,1);put16(title_record(0)+0x22,0xd800);xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&K(TITLE)));
 set_title(0);put32(frame(0)+8,UINT32_MAX);put32(frame(0)+0x14,UINT32_MAX);put16(frame(0)+0x26,0);put32(frame(0)+0x78,UINT32_MAX-1);
 xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&(K(TOTAL)|K(BPM)|K(LOOP)|K(HOT_CUES))));
 int32_t out=0;assert(!xz_shell_model_hot_cue_out(s.storage,0,0,&out));
 fixture();put32(0x3201088+0x8c*2,0x100);*at(frame(1)+0x2e,1)=0x80;
 {int rem[2]={-1,-1};assert(xz_shell_model_time_modes(read_memory,rem)&&rem[0]==1&&rem[1]==0);
  put32(0x3201088+0x8c*2,0x102);assert(!xz_shell_model_time_modes(read_memory,rem));
  put32(0x3201088+0x8c*2,0x100);}
 xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(m.deck[1].time_mode==XZ_SHELL_TIME_ELAPSED);
 assert(!(m.settings.known&(S(TIME_MODE)|S(AUTO_CUE))));
 assert((m.deck[0].known&K(AUTO_CUE))&&m.deck[0].auto_cue);
 assert((m.deck[1].known&K(AUTO_CUE))&&!m.deck[1].auto_cue);
 put32(total(0)+0x24,0);xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&K(TRACK_NO)));
 put32(0x3201000+0x8c*4,0x62);xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!(m.deck[0].known&K(QUANTIZE)));
 xz_shell_model_refresh(&m,s.storage,NULL,0);assert(!m.deck[0].known&&!m.deck[1].known&&!m.settings.known);
 assert(xz_shell_model_caution(s.storage)==UINT32_MAX);assert(!xz_shell_model_refresh(NULL,s.storage,read_memory,0));
 assert(!xz_shell_model_refresh(&m,NULL,read_memory,0));assert(xz_shell_model_caution(NULL)==UINT32_MAX);
 xz_shell_model_set_input(NULL,0,NULL,0);xz_shell_model_set_wave(NULL,0,NULL,0,0,NULL,0,0);
 release(&s);puts("PASS maximum/malformed UTF-16, invalid numeric cells, settings disagreement/duplicates, unavailable reads");
}
static void test_fx(void){
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
 xz_shell_model_refresh(&m,s.storage,read_memory,0);assert(!m.fx.known&&xz_shell_model_fx_failures(s.storage)==1);
 static const unsigned char entry[16]={0x66,0x1f,0x81,0xe2,0x00,0x30,0xa0,0xe1,0x07,0x00,0x91,0xe8,0x07,0x00,0x83,0xe8};
 static const struct { uint32_t at; unsigned char code[4]; } loads[5]={
  {0xc9044,{0x06,0x00,0xdd,0xe5}},{0xc91e4,{0x07,0x00,0xdd,0xe5}},{0xc915c,{0x0b,0x00,0xdd,0xe5}},
  {0xc91a0,{0xfc,0x00,0xdd,0xe1}},{0xc90cc,{0xbe,0x00,0xdd,0xe1}}};
 memcpy(map(0x25c914,16),entry,16);for(unsigned i=0;i<5;i++)memcpy(map(loads[i].at,4),loads[i].code,4);
 map(0x3100050,4);put32(0x3100050,0x3300000);
 /* The record the parent read live: SPIRAL, off, beat 1, 500 ms, 102.2 BPM. */
 static const unsigned char live[12]={0x00,0x05,0x03,0x00,0x11,0x01,0x00,0x06,0xf4,0x01,0xfe,0x03};
 memcpy(map(0x3300198,12),live,12);
 const uint32_t base=(1u<<XZ_SHELL_FX_F_ON)|(1u<<XZ_SHELL_FX_F_BPM)|(1u<<XZ_SHELL_FX_F_TAP);
 const uint32_t known=base|(1u<<XZ_SHELL_FX_F_NAME)|(1u<<XZ_SHELL_FX_F_BEAT)|(1u<<XZ_SHELL_FX_F_TIME);
 xz_shell_model_refresh(&m,s.storage,read_memory,1);
 assert(m.fx.known==known&&!m.fx.on&&!strcmp(m.fx.name,"SPIRAL")&&m.fx.beat_num==1&&m.fx.beat_den==1&&m.fx.time_ms==500);
 assert(m.fx.bpm_x10==1022&&!m.fx.tap);
 assert(xz_shell_model_fx_failures(s.storage)==1);
 *at(0x3300198+3,1)=0x11;*at(0x3300198+7,1)=5;*at(0x3300198+2,1)=1;xz_shell_model_refresh(&m,s.storage,read_memory,2);
 assert(m.fx.known==known&&m.fx.on&&!strcmp(m.fx.name,"ECHO")&&m.fx.beat_num==3&&m.fx.beat_den==4);
 /* REVERB and PITCH: a dashed beat and the signed +8 parameter in percent, no beat or time. */
 *at(0x3300198+2,1)=4;put16(0x3300198+8,40);xz_shell_model_refresh(&m,s.storage,read_memory,3);
 assert(m.fx.known==(base|(1u<<XZ_SHELL_FX_F_NAME)|(1u<<XZ_SHELL_FX_F_PERCENT))&&!strcmp(m.fx.name,"REVERB")&&m.fx.percent==40);
 *at(0x3300198+2,1)=9;put16(0x3300198+8,0xffe7);xz_shell_model_refresh(&m,s.storage,read_memory,4);
 assert(!strcmp(m.fx.name,"PITCH")&&!(m.fx.known&(1u<<XZ_SHELL_FX_F_TIME))&&(m.fx.known&(1u<<XZ_SHELL_FX_F_PERCENT))&&m.fx.percent==-25);
 put16(0x3300198+8,500);
 *at(0x3300198+2,1)=14;*at(0x3300198+6,1)=1;xz_shell_model_refresh(&m,s.storage,read_memory,5);assert(m.fx.known==base&&m.fx.tap);
 put16(0x3300198+10,0);xz_shell_model_refresh(&m,s.storage,read_memory,5);assert(!(m.fx.known&(1u<<XZ_SHELL_FX_F_BPM)));put16(0x3300198+10,1022);
 *at(0x3300198+2,1)=13;*at(0x3300198+7,1)=13;xz_shell_model_refresh(&m,s.storage,read_memory,6);
 assert(!strcmp(m.fx.name,"HELIX")&&!(m.fx.known&(1u<<XZ_SHELL_FX_F_BEAT))&&(m.fx.known&(1u<<XZ_SHELL_FX_F_TIME)));
 assert(!(m.fx.known&((1u<<XZ_SHELL_FX_F_CHANNEL)|(1u<<XZ_SHELL_FX_F_LEVEL))));
 torn_address=0x3300198+8;xz_shell_model_refresh(&m,s.storage,read_memory,7);assert(!m.fx.known);torn_address=0;
 put32(0x3100050,0x3300001);xz_shell_model_refresh(&m,s.storage,read_memory,8);assert(!m.fx.known);
 release(&s);puts("PASS BEAT FX: live record, names, beat table, REVERB/PITCH blanks, unknown effect, torn record, bad root, cached guard");
}
static void test_slip_vinyl(void){
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
 xz_shell_model_refresh(&m,s.storage,read_memory,1);assert(!(m.deck[0].known&(K(SLIP)|K(VINYL)|K(SLIP_POSITION))));
 static const struct { uint32_t at; unsigned char code[16]; } loads[4]={
  {0x2498d4,{0x3c,0x00,0xd3,0xe5,0x50,0x01,0xe0,0xe7,0x1e,0xff,0x2f,0xe1,0x3c,0x00,0xd0,0xe5}},
  {0x249920,{0x3c,0x00,0xd3,0xe5,0xd0,0x01,0xe0,0xe7,0x1e,0xff,0x2f,0xe1,0x3c,0x00,0xd0,0xe5}},
  {0x2499a0,{0x00,0x00,0x51,0xe3,0x58,0x02,0x93,0x05,0x1e,0xff,0x2f,0x01,0x01,0x00,0x51,0xe3}},
  {0x249e60,{0x2d,0x00,0xd3,0xe5,0x01,0x00,0x00,0xe2,0x1e,0xff,0x2f,0xe1,0x2d,0x00,0xd0,0xe5}}};
 for(unsigned i=0;i<4;i++)memcpy(map(loads[i].at,16),loads[i].code,16);
 /* Fixture: +0x2d = 0xc4 (VINYL bit clear). Deck 1: SLIP on and slipping, ghost at 12.5 s; deck 2: VINYL on. */
 *at(frame(0)+0x3c,1)=0x0c;put32(frame(0)+0x258,12500);*at(frame(1)+0x2d,1)=0xc5;put32(frame(1)+0x258,9000);
 xz_shell_model_refresh(&m,s.storage,read_memory,40);
 assert((m.deck[0].known&(K(SLIP)|K(VINYL)|K(SLIP_POSITION)))==(K(SLIP)|K(VINYL)|K(SLIP_POSITION)));
 assert(m.deck[0].slip&&!m.deck[0].vinyl&&m.deck[0].slip_ms==12500&&m.deck[0].slip_at_ms==40);
 assert(!m.deck[1].slip&&m.deck[1].vinyl&&!(m.deck[1].known&K(SLIP_POSITION)));
 /* SLIP on but not slipping: no ghost. */
 *at(frame(0)+0x3c,1)=0x04;xz_shell_model_refresh(&m,s.storage,read_memory,41);
 assert(m.deck[0].slip&&!(m.deck[0].known&K(SLIP_POSITION)));
 release(&s);puts("PASS SLIP and VINYL: guarded getter bytes, slip on, slipping ghost position, vinyl mode");
}
/* DIRECTION REV, the pad mode and the hot cue names of decks 1 and 2. */
static uint32_t innards(unsigned deck){return 0x3500000+deck*0x1000;}
static void test_reverse_pads_names(void){
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
 xz_shell_model_refresh(&m,s.storage,read_memory,1);assert(!(m.deck[0].known&(K(REVERSE)|K(PAD_MODE))));
 static const unsigned char rev[16]={0x2d,0x00,0xd3,0xe5,0xd0,0x00,0xe0,0xe7,0x1e,0xff,0x2f,0xe1,0x2d,0x00,0xd0,0xe5};
 memcpy(map(0x249ab8,16),rev,16);
 *at(frame(1)+0x2d,1)=0xc6; /* the fixture's 0xc4 with bit 1 */
 xz_shell_model_refresh(&m,s.storage,read_memory,2);
 assert((m.deck[0].known&K(REVERSE))&&!m.deck[0].reverse&&(m.deck[1].known&K(REVERSE))&&m.deck[1].reverse);
 assert(!(m.deck[0].known&K(PAD_MODE)));
 static const struct { uint32_t at; unsigned char code[16]; } stores[4]={
  {0x28ca98,{0x80,0x30,0x90,0xe5,0x00,0x00,0x53,0xe3,0x01,0x00,0x00,0x1a,0x03,0x00,0xa0,0xe1}},
  {0x28cb14,{0x02,0x30,0xa0,0xe3,0x80,0x30,0x80,0xe5,0x30,0x30,0x9f,0xe5,0x26,0x10,0xd0,0xe5}},
  {0x28cb8c,{0x03,0x30,0xa0,0xe3,0x80,0x30,0x80,0xe5,0x30,0x30,0x9f,0xe5,0x26,0x10,0xd0,0xe5}},
  {0x28cc04,{0x04,0x30,0xa0,0xe3,0x80,0x30,0x80,0xe5,0x30,0x30,0x9f,0xe5,0x26,0x10,0xd0,0xe5}}};
 for(unsigned i=0;i<4;i++)memcpy(map(stores[i].at,16),stores[i].code,16);
 map(0x1c8a308,4);put32(0x1c8a308,0x3400000);map(0x3400000,0x4c);put32(0x3400040,0x3401000);put32(0x3400048,2);map(0x3401000,8);
 for(unsigned d=0;d<2;d++){
  uint32_t player=0x3402000+d*0x1000;put32(0x3401000+d*4,player);map(player,0x13c);put32(player+0x138,innards(d));
  map(innards(d),0x84);*at(innards(d)+0x26,1)=(unsigned char)(d+1);
 }
 static const int want[5]={XZ_SHELL_PAD_HOT_CUE,XZ_SHELL_PAD_CALL,XZ_SHELL_PAD_BEAT_LOOP,XZ_SHELL_PAD_SLIP_LOOP,XZ_SHELL_PAD_BEAT_JUMP};
 for(uint32_t mode=0;mode<5;mode++){
  put32(innards(0)+0x80,mode);put32(innards(1)+0x80,4-mode);xz_shell_model_refresh(&m,s.storage,read_memory,3+mode);
  assert((m.deck[0].known&K(PAD_MODE))&&m.deck[0].pad_mode==want[mode]&&m.deck[1].pad_mode==want[4-mode]);
 }
 /* A mode stock does not have, another deck's object, a bad pointer: not read, and the rest of the deck still is. */
 put32(innards(0)+0x80,5);xz_shell_model_refresh(&m,s.storage,read_memory,9);assert(!(m.deck[0].known&K(PAD_MODE))&&(m.deck[1].known&K(PAD_MODE))&&(m.deck[0].known&K(BPM)));
 put32(innards(0)+0x80,2);*at(innards(0)+0x26,1)=2;xz_shell_model_refresh(&m,s.storage,read_memory,10);assert(!(m.deck[0].known&K(PAD_MODE)));*at(innards(0)+0x26,1)=1;
 put32(0x3402138,3);xz_shell_model_refresh(&m,s.storage,read_memory,11);assert(!(m.deck[0].known&K(PAD_MODE)));put32(0x3402138,innards(0));
 put32(0x3400048,1);xz_shell_model_refresh(&m,s.storage,read_memory,12);assert(!(m.deck[0].known&K(PAD_MODE)));put32(0x3400048,2);
 xz_shell_model_refresh(&m,s.storage,read_memory,13);assert(m.deck[0].pad_mode==XZ_SHELL_PAD_BEAT_LOOP&&(m.deck[0].known&K(PAD_MODE)));
 /* Names: on the cue they were given to, gone when the pad holds another cue, and never carried to the next track. */
 struct xz_shell_hot_name names[XZ_SHELL_HOT_CUES]={{100,"INTRO"},{1100,"VOCAL IN"},{99999,"ELSEWHERE"}};
 xz_shell_model_set_hot_names(s.storage,0,names);xz_shell_model_set_hot_names(NULL,0,names);xz_shell_model_set_hot_names(s.storage,2,names);
 xz_shell_model_refresh(&m,s.storage,read_memory,14);
 assert(!strcmp(m.deck[0].hot_cue[0].comment,"INTRO")&&!strcmp(m.deck[0].hot_cue[1].comment,"VOCAL IN")&&!m.deck[0].hot_cue[2].comment[0]&&!m.deck[1].hot_cue[0].comment[0]);
 put32(frame(0)+0x78+0x34,1500);xz_shell_model_refresh(&m,s.storage,read_memory,15);assert(!m.deck[0].hot_cue[1].comment[0]&&m.deck[0].hot_cue[1].ms==1500);
 put32(total(0)+0x10,77);assert(xz_shell_model_refresh(&m,s.storage,read_memory,16)==1&&!m.deck[0].hot_cue[0].comment[0]);
 xz_shell_model_refresh(&m,s.storage,read_memory,17);assert(!m.deck[0].hot_cue[0].comment[0]);
 xz_shell_model_set_hot_names(s.storage,0,names);xz_shell_model_refresh(&m,s.storage,read_memory,18);assert(!strcmp(m.deck[0].hot_cue[0].comment,"INTRO"));
 xz_shell_model_set_hot_names(s.storage,0,NULL);xz_shell_model_refresh(&m,s.storage,read_memory,19);assert(!m.deck[0].hot_cue[0].comment[0]);
 release(&s);puts("PASS REV, pad mode and hot cue names: guarded reads, every mode, wrong object, names by place and track");
}
/* LOOP IN / OUT ADJUST: the stock getters' bytes guard +0x2e bits 3/4 and the adjust time at +0x10. */
static void map_loop_edit_guards(void){
 static const struct { uint32_t at; unsigned char code[16]; } loads[3]={
  {0x249b04,{0x2e,0x00,0xd3,0xe5,0xd0,0x01,0xe0,0xe7,0x1e,0xff,0x2f,0xe1,0x2e,0x00,0xd0,0xe5}},
  {0x249b50,{0x2e,0x00,0xd3,0xe5,0x50,0x02,0xe0,0xe7,0x1e,0xff,0x2f,0xe1,0x2e,0x00,0xd0,0xe5}},
  {0x249a60,{0x00,0x00,0x51,0xe3,0x10,0x00,0x93,0x05,0x1e,0xff,0x2f,0x01,0x01,0x00,0x51,0xe3}}};
 for(unsigned i=0;i<3;i++)memcpy(map(loads[i].at,16),loads[i].code,16);
}
static void test_loop_edit(void){
 /* Fixture loop: 2200..4400 ms on both decks, active. */
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
 *at(frame(0)+0x2e,1)|=0x10;put32(frame(0)+0x10,3100);
 xz_shell_model_refresh(&m,s.storage,read_memory,1);
 assert(!(m.deck[0].known&K(LOOP_EDIT))&&m.deck[0].loop.out_ms==4400); /* no guard bytes: nothing */
 release(&s);
 fixture();map_loop_edit_guards();s=allocate();
 /* OUT ADJUST on deck 1: the OUT edge follows the adjust time at once. */
 *at(frame(0)+0x2e,1)|=0x10;put32(frame(0)+0x10,3100);
 xz_shell_model_refresh(&m,s.storage,read_memory,2);
 assert((m.deck[0].known&K(LOOP_EDIT))&&m.deck[0].loop_edit.endpoint==1&&m.deck[0].loop_edit.ms==3100);
 assert(m.deck[0].loop.active&&m.deck[0].loop.in_ms==2200&&m.deck[0].loop.out_ms==3100);
 assert(!(m.deck[1].known&K(LOOP_EDIT))&&m.deck[1].loop.out_ms==4400);
 /* The jog keeps moving it: each refresh follows. */
 put32(frame(0)+0x10,2207);xz_shell_model_refresh(&m,s.storage,read_memory,3);
 assert(m.deck[0].loop_edit.ms==2207&&m.deck[0].loop.out_ms==2207);
 /* IN ADJUST on deck 2. */
 *at(frame(0)+0x2e,1)&=(unsigned char)~0x18;*at(frame(1)+0x2e,1)|=0x08;put32(frame(1)+0x10,2000);
 xz_shell_model_refresh(&m,s.storage,read_memory,4);
 assert(!(m.deck[0].known&K(LOOP_EDIT))&&m.deck[0].loop.out_ms==4400);
 assert((m.deck[1].known&K(LOOP_EDIT))&&m.deck[1].loop_edit.endpoint==0&&m.deck[1].loop_edit.ms==2000&&m.deck[1].loop.in_ms==2000);
 /* An IN at or past OUT never inverts the loop. */
 put32(frame(1)+0x10,4400);xz_shell_model_refresh(&m,s.storage,read_memory,5);
 assert(m.deck[1].loop_edit.ms==4400&&m.deck[1].loop.in_ms==2200&&m.deck[1].loop.out_ms==4400);
 /* Both bits, or a time past the int range: nothing. */
 *at(frame(1)+0x2e,1)|=0x18;xz_shell_model_refresh(&m,s.storage,read_memory,6);assert(!(m.deck[1].known&K(LOOP_EDIT)));
 *at(frame(1)+0x2e,1)&=(unsigned char)~0x10;put32(frame(1)+0x10,0x80000000u);
 xz_shell_model_refresh(&m,s.storage,read_memory,7);assert(!(m.deck[1].known&K(LOOP_EDIT)));
 release(&s);
 /* A different firmware (one guard byte off): nothing, with the adjust bit set. */
 fixture();map_loop_edit_guards();at(0x249b50,16)[5]^=1;s=allocate();
 *at(frame(0)+0x2e,1)|=0x10;put32(frame(0)+0x10,3100);
 xz_shell_model_refresh(&m,s.storage,read_memory,8);
 assert(!(m.deck[0].known&K(LOOP_EDIT))&&m.deck[0].loop.out_ms==4400);
 release(&s);puts("PASS LOOP IN / OUT ADJUST: guarded getter bytes, edge follows the adjust time, one edge at a time, firmware mismatch fails closed");
}
static void test_settings_bulk(void){
 fixture();struct guarded_storage s=allocate();struct xz_shell_model m={0};
 map(0x3204000,0x8c*40);put32(0x3200164,0x3204000);put32(0x320016c,40);
 for(unsigned i=0;i<40;i++)put32(0x3204000+i*0x8c,0x7000+i);
 put32(0x3204000+30*0x8c,0x10000003);put32(0x3204000+30*0x8c+0x88,0x100);
 put32(0x3204000+31*0x8c,0x10000004);put32(0x3204000+31*0x8c+0x88,0x100);
 put32(0x3204000+35*0x8c,0x62);put32(0x3204000+35*0x8c+0x88,0x30);
 xz_shell_model_refresh(&m,s.storage,read_memory,0);read_calls=0;xz_shell_model_refresh(&m,s.storage,read_memory,1);
 assert((m.deck[0].known&(K(TIME_MODE)|K(QUANTIZE)))==(K(TIME_MODE)|K(QUANTIZE))&&m.deck[0].time_mode==XZ_SHELL_TIME_ELAPSED&&m.deck[0].quantize_den==8);
 assert(m.settings.known&S(TIME_MODE));
 fprintf(stderr,"  reads per refresh with 40 settings: %u\n",read_calls);assert(read_calls<90);
 torn_address=0x3204000+35*0x8c+0x88;xz_shell_model_refresh(&m,s.storage,read_memory,2);assert(!(m.deck[0].known&(K(TIME_MODE)|K(QUANTIZE))));
 release(&s);puts("PASS settings list read in bulk across chunk boundaries, torn chunk fails closed");
}
/* DECK 3 / 4 SYNC reads the native master's playing BPM without a model. */
static void test_master_bpm(void){
    fixture();
    assert(xz_shell_model_master_bpm(read_memory)==12500);
    *at(frame(0)+0x2f,1)=0;*at(frame(1)+0x2f,1)=4;
    assert(xz_shell_model_master_bpm(read_memory)==12600);
    *at(frame(1)+0x2f,1)=8;
    assert(xz_shell_model_master_bpm(read_memory)==0);
    fixture();
    put32(frame(0)+0x14,0x80000000u);assert(xz_shell_model_master_bpm(read_memory)==0);
    fixture();
    at(guard_address[0],16)[3]^=1;assert(xz_shell_model_master_bpm(read_memory)==0);
    fixture();
    torn_address=frame(0)+0x14;{int32_t v=xz_shell_model_master_bpm(read_memory);assert(v==0||v==12500);}
    fixture();
    fail_address=frame(0)+0x14;*at(frame(1)+0x2f,1)=4;assert(xz_shell_model_master_bpm(read_memory)==12600);
    assert(xz_shell_model_master_bpm(NULL)==0);
    puts("PASS master BPM for DECK 3 / 4 SYNC: master deck, none, implausible, guard, torn and failed reads");
}
static void test_native_negative_time(void){
 struct xz_shell_model m;fixture();struct guarded_storage s=allocate();
 xz_shell_model_refresh(&m,s.storage,read_memory,100);
 const int32_t times[]={-1,-100,-16000,-96000,0,100};
 for(unsigned i=0;i<sizeof times/sizeof *times;i++){
  put32(frame(0)+0xc,(uint32_t)times[i]);
  assert(!xz_shell_model_refresh(&m,s.storage,read_memory,101+i));
  assert((m.deck[0].known&K(ELAPSED))&&m.deck[0].elapsed_ms==times[i]);
  assert((m.deck[0].known&K(LOADED))&&m.deck[0].loaded);
 }
 release(&s);puts("PASS signed native pre-start time preserves loaded identity");
}
int main(void){
 test_native_negative_time();test_valid_and_input();test_guards();test_torn_and_pointers();test_identity_and_waves();test_flag_encodings();test_hot_cue_sentinels();test_invalid_data();
 test_fx();test_slip_vinyl();test_reverse_pads_names();test_loop_edit();test_settings_bulk();test_master_bpm();
 puts("shell_model: all host acceptance tests passed; no hardware/device/network access");return 0;
}
