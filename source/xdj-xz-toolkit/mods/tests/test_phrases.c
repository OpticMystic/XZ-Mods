/* SPDX-License-Identifier: MIT */
/* The rekordbox phrase reader (shell_analysis.c, anlz_extra.c): the export mask, every mood and kind, and tags that are
   cut, oversized or damaged. Each buffer lies at the end of its own heap block, so ASan sees any read past it.
   Arguments: a scratch folder, then any number of ANLZnnnn.EXT files to list (nothing is written there). */
#ifdef NDEBUG
#error Phrase acceptance requires active assertions
#endif
#define _POSIX_C_SOURCE 200809L
#include "../anlz_extra.h"
#include "phrase_fixture.h"
#include <stdio.h>
#include <stdlib.h>

struct xz_oc_open_options;
int xz_oc_bundle_with(const char *s,char *f,size_t n,const struct xz_oc_open_options *o){(void)s;(void)f;(void)n;(void)o;return -1;}

static char folder[512],ext_path[600];
static struct xz_phrase got[XZ_PHRASE_CAP],from_file[XZ_PHRASE_CAP];
static void write_ext(const uint8_t *data, size_t n) {
 FILE *f=fopen(ext_path,"wb");assert(f&&fwrite(data,1,n,f)==n&&!fclose(f));
}
/* Both readers, over exactly n bytes; they must agree. */
static int read_file(const uint8_t *ext, size_t n) {
 uint8_t *tight=malloc(n?n:1);assert(tight);memcpy(tight,ext,n);
 memset(got,0,sizeof got);memset(from_file,0,sizeof from_file);
 int a=xz_shana_phrases_buf(tight,n,got,XZ_PHRASE_CAP);free(tight);
 write_ext(ext,n);int b=xz_shana_phrases(folder,from_file,XZ_PHRASE_CAP);
 if(a!=b||memcmp(got,from_file,sizeof got)){fprintf(stderr,"RED %d phrases from memory, %d from the file\n",a,b);exit(1);}
 struct xz_anlz_extra x;xz_anlz_extra_load(folder,&x);
 assert((int)x.phrase_count==a&&!x.phrases==!a);
 for(int i=0;i<a;i++)assert(x.phrases[i].beat==got[i].beat&&x.phrases[i].end==got[i].end&&x.phrases[i].kind==got[i].kind);
 xz_anlz_extra_free(&x);assert(!x.phrases&&!x.phrase_count);
 return a;
}
static int read_tag(const uint8_t *tag, size_t n) {
 static uint8_t ext[1u<<21];assert(n+68<=sizeof ext);
 return read_file(ext,pf_ext(ext,tag,n));
}
static void expect(const struct xz_phrase *want, int count, const char *what) {
 for(int i=0;i<count;i++)if(got[i].beat!=want[i].beat||got[i].end!=want[i].end||got[i].kind!=want[i].kind){
  fprintf(stderr,"RED %s: phrase %d is %u..%u kind %u, not %u..%u kind %u\n",what,i,got[i].beat,got[i].end,got[i].kind,want[i].beat,want[i].end,want[i].kind);exit(1);
 }
}
static void real_tag(void) {
 assert(read_tag(pf_real,sizeof pf_real)==11);expect(pf_real_phrases,11,"real masked tag");
 uint8_t plain[sizeof pf_real];memcpy(plain,pf_real,sizeof plain);pf_mask(plain,sizeof plain);
 assert(plain[18]==0&&plain[19]==2&&read_tag(plain,sizeof plain)==11);expect(pf_real_phrases,11,"real tag, mask taken off");
 puts("PASS rekordbox's own exported tag reads the same masked and unmasked");
}
static void moods(void) {
 static const struct { uint16_t mood; unsigned count; struct pf_entry e[10]; uint8_t want[10]; } cases[3]={
  {1,10,{{1,1,1,0,0},{9,1,0,0,0},{17,2,0,0,0},{25,2,0,0,1},{33,2,0,1,0},{41,3,0,0,0},{49,5,1,0,0},{57,5,0,0,0},{65,6,1,0,0},{73,6,0,0,0}},
   {XZ_PHRASE_HIGH_INTRO_1,XZ_PHRASE_HIGH_INTRO_2,XZ_PHRASE_HIGH_UP_1,XZ_PHRASE_HIGH_UP_2,XZ_PHRASE_HIGH_UP_3,XZ_PHRASE_HIGH_DOWN,
    XZ_PHRASE_HIGH_CHORUS_1,XZ_PHRASE_HIGH_CHORUS_2,XZ_PHRASE_HIGH_OUTRO_1,XZ_PHRASE_HIGH_OUTRO_2}},
  {2,10,{{1,1,0,0,0},{9,2,0,0,0},{17,3,0,0,0},{25,4,0,0,0},{33,5,0,0,0},{41,6,0,0,0},{49,7,0,0,0},{57,8,0,0,0},{65,9,0,0,0},{73,10,0,0,0}},
   {XZ_PHRASE_MID_INTRO,XZ_PHRASE_MID_VERSE_1,XZ_PHRASE_MID_VERSE_2,XZ_PHRASE_MID_VERSE_3,XZ_PHRASE_MID_VERSE_4,XZ_PHRASE_MID_VERSE_5,
    XZ_PHRASE_MID_VERSE_6,XZ_PHRASE_MID_BRIDGE,XZ_PHRASE_MID_CHORUS,XZ_PHRASE_MID_OUTRO}},
  {3,10,{{1,1,0,0,0},{9,2,0,0,0},{17,3,0,0,0},{25,4,0,0,0},{33,5,0,0,0},{41,6,0,0,0},{49,7,0,0,0},{57,8,0,0,0},{65,9,0,0,0},{73,10,0,0,0}},
   {XZ_PHRASE_LOW_INTRO,XZ_PHRASE_LOW_VERSE_1,XZ_PHRASE_LOW_VERSE_1,XZ_PHRASE_LOW_VERSE_1,XZ_PHRASE_LOW_VERSE_2,XZ_PHRASE_LOW_VERSE_2,
    XZ_PHRASE_LOW_VERSE_2,XZ_PHRASE_LOW_BRIDGE,XZ_PHRASE_LOW_CHORUS,XZ_PHRASE_LOW_OUTRO}}};
 uint8_t tag[2048];
 for(int c=0;c<3;c++)for(int masked=0;masked<2;masked++){
  struct xz_phrase want[10];
  for(unsigned i=0;i<10;i++)want[i]=(struct xz_phrase){(uint16_t)(1+i*8),(uint16_t)(9+i*8),cases[c].want[i]};
  assert(read_tag(tag,pf_tag(tag,cases[c].mood,81,cases[c].e,cases[c].count,masked))==10);
  expect(want,10,c==0?"high":c==1?"mid":"low");
 }
 /* A kind the mood does not have is still a phrase, of unknown kind. */
 static const struct pf_entry odd[2]={{1,4,0,0,0},{9,65535,0,0,0}};
 for(uint16_t mood=1;mood<=3;mood++){
  assert(read_tag(tag,pf_tag(tag,mood,17,odd,2,1))==2&&got[1].kind==XZ_PHRASE_UNKNOWN);
  assert(mood!=1||got[0].kind==XZ_PHRASE_UNKNOWN);
 }
 puts("PASS high, mid and low moods: every kind and variant, masked and unmasked");
}
/* The mask depends on the entry count. With 53 entries (and 309, 565...) a masked mood has a zero high byte. */
static void every_count(void) {
 static struct pf_entry e[1100];static uint8_t tag[32+1100*24];
 for(unsigned i=0;i<1100;i++)e[i]=(struct pf_entry){(uint16_t)(1+i*4),(uint16_t)(1+i%3),1,0,0};
 for(unsigned n=1;n<=600;n++)for(uint16_t mood=1;mood<=3;mood++){
  size_t size=pf_tag(tag,mood,(uint16_t)(1+n*4),e,n,1);memset(got,0,sizeof got);
  static uint8_t ext[68+sizeof tag];size_t total=pf_ext(ext,tag,size);
  int count=xz_shana_phrases_buf(ext,total,got,XZ_PHRASE_CAP);
  if(count!=(int)n){fprintf(stderr,"RED %u masked phrases of mood %u read as %d\n",n,mood,count);exit(1);}
  assert(got[n-1].beat==1+(n-1)*4&&got[n-1].end==1+n*4);
 }
 /* Past the cap the first XZ_PHRASE_CAP stay, the last of them ending where the next one starts. */
 assert(read_tag(tag,pf_tag(tag,2,4401,e,1100,1))==(int)XZ_PHRASE_CAP);
 assert(got[XZ_PHRASE_CAP-1].beat==1+(XZ_PHRASE_CAP-1)*4&&got[XZ_PHRASE_CAP-1].end==1+XZ_PHRASE_CAP*4);
 puts("PASS masked tags of 1 to 600 phrases in every mood, and more than a deck keeps");
}
/* A set past five hours: its waveform tags come first, and the file is larger than ANALYSIS_CAP (shell_analysis.c). */
static void long_set(void) {
 enum { WAVE=9<<20 };
 size_t n=68+WAVE+sizeof pf_real;uint8_t *big=calloc(1,n);assert(big);
 memcpy(big,"PMAI",4);pf_be32(big+4,28);pf_be32(big+8,(uint32_t)n);
 memcpy(big+28,"PWV5",4);pf_be32(big+32,24);pf_be32(big+36,40+WAVE);memcpy(big+68+WAVE,pf_real,sizeof pf_real);
 if(read_file(big,n)!=11){fputs("RED a long set's phrases are not read\n",stderr);exit(1);}
 expect(pf_real_phrases,11,"long set");free(big);
 puts("PASS a long set's EXT of 9 MB");
}
static void damaged(void) {
 static const struct pf_entry e[4]={{1,1,1,0,0},{33,2,0,0,0},{65,5,1,0,0},{97,6,1,0,0}};
 uint8_t tag[512],ext[1024];size_t n=pf_tag(tag,1,129,e,4,0),total;
 assert(read_tag(tag,n)==4&&got[3].end==129);
 /* No PSSI, no file, no header, nothing at all. */
 assert(!read_file(ext,pf_ext(ext,NULL,0)));assert(!read_file(ext,0)&&!read_file((const uint8_t *)"PMAI",4));
 assert(!xz_shana_phrases_buf(NULL,100,got,4)&&!xz_shana_phrases_buf(ext,68,NULL,4)&&!xz_shana_phrases_buf(ext,68,got,0));
 assert(!xz_shana_phrases(NULL,got,4)&&!xz_shana_phrases("no-such-folder",got,4));
 /* Cut at every length, with the lengths in the headers as they were, then made to fit the cut. */
 total=pf_ext(ext,tag,n);
 for(size_t cut=0;cut<total;cut++){
  assert(!read_file(ext,cut));
  uint8_t fit[1024];memcpy(fit,ext,total);if(cut>=12)pf_be32(fit+8,(uint32_t)cut);
  assert(!read_file(fit,cut));
  if(cut>=80){pf_be32(fit+68+8,(uint32_t)(cut-68));assert(!read_file(fit,cut));}
 }
 /* One field wrong at a time. */
 static const struct { int at, size; uint32_t value; } bad[]={
  {4,4,0},{4,4,12},{4,4,31},{4,4,0xffffffffu},{8,4,0},{8,4,31},{8,4,0xffffffffu},{12,4,0},{12,4,23},{12,4,25},{12,4,0x80000018u},{12,4,0xffffffffu},
  {16,2,0},{16,2,5},{16,2,0xffff},{18,2,0},{18,2,4},{18,2,0xffff}};
 for(unsigned i=0;i<sizeof bad/sizeof *bad;i++){
  uint8_t t[512];memcpy(t,tag,n);
  if(bad[i].size==4)pf_be32(t+bad[i].at,bad[i].value);else pf_be16(t+bad[i].at,bad[i].value);
  if(read_tag(t,n)){fprintf(stderr,"RED field 0x%02x = %x accepted\n",(unsigned)bad[i].at,bad[i].value);exit(1);}
 }
 /* A beat that goes back or is 0 drops its phrase; of two on one beat the later one counts, as in a real library. */
 static const struct pf_entry back[6]={{0,1,0,0,0},{5,1,0,0,0},{5,3,0,0,0},{3,2,0,0,0},{40,3,0,0,0},{39,5,0,0,0}};
 assert(read_tag(tag,pf_tag(tag,1,60,back,6,1))==2);
 assert(got[0].beat==5&&got[0].end==40&&got[0].kind==XZ_PHRASE_HIGH_DOWN&&got[1].beat==40&&got[1].end==60);
 /* An end at or before the last start: that phrase has no length. */
 assert(read_tag(tag,pf_tag(tag,1,40,back,5,1))==1&&got[0].end==40);
 /* Any byte changed, plain and masked: never out of bounds, always in order. */
 for(int masked=0;masked<2;masked++){
  n=pf_tag(tag,2,129,e,4,masked);
  for(size_t at=0;at<n;at++)for(int bit=0;bit<8;bit++){
   uint8_t t[512];memcpy(t,tag,n);t[at]^=(uint8_t)(1u<<bit);
   static uint8_t one[1024];size_t size=pf_ext(one,t,n);uint8_t *tight=malloc(size);assert(tight);memcpy(tight,one,size);
   int count=xz_shana_phrases_buf(tight,size,got,XZ_PHRASE_CAP);free(tight);
   assert(count>=0&&count<=4);
   for(int i=0;i<count;i++)assert(got[i].beat&&got[i].end>got[i].beat&&got[i].kind<XZ_PHRASE_KINDS&&(!i||got[i-1].end==got[i].beat));
  }
 }
 puts("PASS missing, cut, oversized and damaged tags: no phrases or ordered ones, nothing read past the file");
}
int main(int argc, char **argv) {
 assert(argc>=2&&snprintf(folder,sizeof folder,"%s",argv[1])<(int)sizeof folder);
 snprintf(ext_path,sizeof ext_path,"%s/ANLZ0000.EXT",folder);
 if(argc>2){
  for(int f=2;f<argc;f++){
   char dir[1024];snprintf(dir,sizeof dir,"%s",argv[f]);char *dot=strrchr(dir,'.');assert(dot);*dot=0; /* ".../ANLZ0001", as a library names it */
   int n=xz_shana_phrases(dir,got,XZ_PHRASE_CAP);printf("%d",n);
   for(int i=0;i<n;i++)printf(" %u-%u:%u",got[i].beat,got[i].end,got[i].kind);
   putchar('\n');
  }
  return 0;
 }
 real_tag();moods();every_count();long_set();damaged();remove(ext_path);return 0;
}
