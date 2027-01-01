/* SPDX-License-Identifier: MIT */
/* Host test for the shell's per-USB analysis index (shell_analysis.c) on a generated USBANLZ tree. */
#ifdef NDEBUG
#error Shell analysis acceptance requires active assertions
#endif
#include "shell_analysis.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p,0755)
#endif
/* The stems loader in layered_wave_source.c needs the OverCue bundle lookup; this test never asks it. */
struct xz_oc_open_options;
int xz_oc_bundle_with(const char *source,char *folder,size_t capacity, const struct xz_oc_open_options *options) { (void)options;(void)source;(void)folder;(void)capacity;return -1;}

static size_t be(uint8_t *o,uint32_t v){o[0]=(uint8_t)(v>>24);o[1]=(uint8_t)(v>>16);o[2]=(uint8_t)(v>>8);o[3]=(uint8_t)v;return 4;}
static void put(const char *path,const uint8_t *data,size_t n){FILE *f=fopen(path,"wb");assert(f);assert(fwrite(data,1,n,f)==n);fclose(f);}
static size_t dat(uint8_t *o,const char *track){
 size_t len=(strlen(track)+1)*2,total=16+len,n=0;
 memcpy(o,"PMAI",4);be(o+4,28);be(o+8,(uint32_t)(28+total));memset(o+12,0,16);n=28;
 memcpy(o+n,"PPTH",4);be(o+n+4,16);be(o+n+8,(uint32_t)total);be(o+n+12,(uint32_t)len);n+=16;
 for(size_t i=0;i<=strlen(track);i++){o[n++]=0;o[n++]=(uint8_t)track[i];}
 return n;
}
static size_t two_ex(uint8_t *o,const char *track,const uint8_t *bands,uint32_t count){
 size_t n=dat(o,track);
 memcpy(o+n,"PWV7",4);be(o+n+4,24);be(o+n+8,24+count*3);be(o+n+12,3);be(o+n+16,count);be(o+n+20,0);n+=24;
 memcpy(o+n,bands,count*3);n+=count*3;
 be(o+8,(uint32_t)n);return n;
}
static void track(const char *root,const char *group,const char *name,const char *path,uint8_t level,int with_ex){
 char dir[512],file[600];uint8_t buffer[4096],bands[300];
 snprintf(dir,sizeof dir,"%s/PIONEER/USBANLZ/%s",root,group);make_dir(dir);
 snprintf(dir,sizeof dir,"%s/PIONEER/USBANLZ/%s/%s",root,group,name);make_dir(dir);
 snprintf(file,sizeof file,"%s/ANLZ0000.DAT",dir);put(file,buffer,dat(buffer,path));
 for(int i=0;i<300;i++)bands[i]=(uint8_t)(level+i%3);
 if(with_ex){snprintf(file,sizeof file,"%s/ANLZ0000.2EX",dir);put(file,buffer,two_ex(buffer,path,bands,100));}
}
/* A stem waveform file: a decoy section before PWV7, as the real files carry several. */
static void stem_file(const char *path, uint8_t level, uint32_t count){
 static uint8_t o[65536];size_t n=28;memcpy(o,"PMAI",4);be(o+4,28);memset(o+12,0,16);
 memcpy(o+n,"PWV5",4);be(o+n+4,24);be(o+n+8,24+40);be(o+n+12,2);be(o+n+16,20);be(o+n+20,0);n+=24;memset(o+n,0x77,40);n+=40;
 memcpy(o+n,"PWV7",4);be(o+n+4,24);be(o+n+8,24+count*3);be(o+n+12,3);be(o+n+16,count);be(o+n+20,0);n+=24;
 for(uint32_t i=0;i<count*3;i++)o[n++]=(uint8_t)(level+i%3);
 be(o+8,(uint32_t)n);put(path,o,n);
}
/* A DAT with PPTH, a hot cue list (type 1) and a memory list (type 0): a loop, a cue, a hot-cue-numbered
   entry that must be skipped, all out of time order. */
static size_t pcpt(uint8_t *o,uint32_t hot,uint8_t type,uint32_t ms,uint32_t end){
 memset(o,0,56);memcpy(o,"PCPT",4);be(o+4,28);be(o+8,56);be(o+12,hot);be(o+16,1);o[28]=type;be(o+32,ms);be(o+36,end);return 56;
}
static void cue_dat(const char *path,const char *track){
 static uint8_t o[4096];size_t n=dat(o,track);
 size_t list=n;memcpy(o+n,"PCOB",4);be(o+n+4,24);be(o+n+12,1);memset(o+n+16,0,8);n+=24;
 n+=pcpt(o+n,1,1,700,0xffffffffu);be(o+list+8,(uint32_t)(n-list));
 list=n;memcpy(o+n,"PCOB",4);be(o+n+4,24);be(o+n+12,0);memset(o+n+16,0,8);n+=24;
 n+=pcpt(o+n,0,2,9000,13000);n+=pcpt(o+n,0,1,2500,0xffffffffu);n+=pcpt(o+n,3,1,100,0xffffffffu);
 be(o+list+8,(uint32_t)(n-list));
 be(o+8,(uint32_t)n);put(path,o,n);
}
/* An EXT with the extended memory list: a commented cue with trailing RGB, a cue with Rekordbox
   byte 0x1c color_id, a loop without a comment, a hot cue. */
static size_t pcp2_id(uint8_t *o,uint32_t hot,uint8_t type,uint32_t ms,uint32_t end,uint8_t color_id,const char *comment,uint32_t rgb){
 size_t clen=comment?(strlen(comment)+1)*2:0,len=44+clen+4;memset(o,0,len);
 memcpy(o,"PCP2",4);be(o+4,16);be(o+8,(uint32_t)len);be(o+12,hot);o[16]=type;be(o+20,ms);be(o+24,end);o[28]=color_id;be(o+40,(uint32_t)clen);
 for(size_t i=0;comment&&i<=strlen(comment);i++){o[44+2*i]=0;o[45+2*i]=(uint8_t)comment[i];}
 uint8_t *k=o+44+clen;k[0]=rgb?1:0;k[1]=(uint8_t)(rgb>>16);k[2]=(uint8_t)(rgb>>8);k[3]=(uint8_t)rgb;
 return len;
}
static size_t pcp2(uint8_t *o,uint32_t hot,uint8_t type,uint32_t ms,uint32_t end,const char *comment,uint32_t rgb){
 return pcp2_id(o,hot,type,ms,end,0,comment,rgb);
}
static void cue_ext(const char *path){
 static uint8_t o[4096];size_t n=28;memcpy(o,"PMAI",4);be(o+4,28);memset(o+12,0,16);
 size_t list=n;memcpy(o+n,"PCO2",4);be(o+n+4,20);be(o+n+12,0);memset(o+n+16,0,4);n+=20;
 n+=pcp2(o+n,0,2,9000,13000,NULL,0);n+=pcp2(o+n,0,1,2500,0xffffffffu,"Drop 1",0x10a0ff);n+=pcp2(o+n,2,1,100,0xffffffffu,"hot",0);
 be(o+list+8,(uint32_t)(n-list));be(o+8,(uint32_t)n);put(path,o,n);
}
static void text_file(const char *path, const char *text){put(path,(const uint8_t *)text,strlen(text));}
static void stems_fixture(void){
 const char *root="shell-analysis-fixture";char p[512];
 snprintf(p,sizeof p,"%s/CDJMODS",root);make_dir(p);snprintf(p,sizeof p,"%s/CDJMODS/stems",root);make_dir(p);
 snprintf(p,sizeof p,"%s/CDJMODS/stems/0123456789abcdef",root);make_dir(p);
 static const char *const names[3]={"drums","harmonics","vocal"};
 for(int s=0;s<3;s++){snprintf(p,sizeof p,"%s/CDJMODS/stems/0123456789abcdef/stems-%s-waveform.2EX",root,names[s]);stem_file(p,(uint8_t)(10*(s+1)),50);}
 /* "/Contents/Été.mp3" written with a \u escape, a duplicate that agrees, and a contradictory duplicate. */
 char json[1024];const char bs=92;
 snprintf(json,sizeof json,"{\"schema\":\"overcue-index/1\",\"tracks\":{"
  "\"a\":{\"file_path\":\"/Contents/%cu00c9t%cu00e9.mp3\",\"bundle\":\"0123456789abcdef\",\"frames\":1},"
  "\"b\":{\"file_path\":\"/Contents/One.mp3\",\"bundle\":\"0123456789abcdef\"},"
  "\"c\":{\"file_path\":\"/Contents/Two.flac\",\"bundle\":\"0123456789abcdef\"}},"
  "\"tracks_onelibrary\":{\"d\":{\"file_path\":\"/Contents/One.mp3\",\"bundle\":\"0123456789abcdef\"},"
  "\"e\":{\"file_path\":\"/Contents/Two.flac\",\"bundle\":\"fedcba9876543210\"}}}",bs,bs);
 snprintf(p,sizeof p,"%s/CDJMODS/index.json",root);text_file(p,json);
}
int main(void){
 const char *root="shell-analysis-fixture";
 char p[256];make_dir(root);snprintf(p,sizeof p,"%s/PIONEER",root);make_dir(p);snprintf(p,sizeof p,"%s/PIONEER/USBANLZ",root);make_dir(p);
 track(root,"P001","0000AAAA","/Contents/One.mp3",10,1);
 track(root,"P001","0000BBBB","/Contents/Two.flac",20,1);
 track(root,"P07F","0001CCCC","/Contents/Folder/Three.wav",30,1);
 track(root,"P07F","0001DDDD","/Contents/No Wave.mp3",40,0);
 struct xz_shana *a=NULL;uint32_t files=0;
 assert(!xz_shana_build(root,&a,&files)&&a&&files==4&&xz_shana_count(a)==4&&!strcmp(xz_shana_root(a),root));
 char dir[1024];struct xz_wave_load w;
 static const struct { const char *track, *folder; uint8_t level; } cases[3]={
  {"/Contents/One.mp3","P001/0000AAAA",10},{"/Contents/Two.flac","P001/0000BBBB",20},{"/Contents/Folder/Three.wav","P07F/0001CCCC",30}};
 for(int i=0;i<3;i++){
  assert(!xz_shana_find(a,cases[i].track,dir,sizeof dir)&&strstr(dir,cases[i].folder));
  assert(!xz_shana_three_band(dir,&w)&&w.count==100&&w.bands[0]==cases[i].level&&w.bands[1]==cases[i].level+1&&w.bands[299]==cases[i].level+2);
  xz_wave_load_free(&w);
 }
 /* Unknown tracks and missing waves fail. */
 assert(xz_shana_find(a,"/Contents/Missing.mp3",dir,sizeof dir));
 assert(!xz_shana_find(a,"/Contents/No Wave.mp3",dir,sizeof dir)&&xz_shana_three_band(dir,&w));
 /* The deck reader's absolute path splits into the root this index is keyed by. */
 const char *rel;char split_root[256];
 assert(!xz_shana_split("/media/usb2/sda2/Contents/Folder/Three.wav",split_root,sizeof split_root,&rel)&&
        !strcmp(split_root,"/media/usb2/sda2")&&!strcmp(rel,"/Contents/Folder/Three.wav"));
 assert(xz_shana_split("/media/usb2/sda2/Music/x.mp3",split_root,sizeof split_root,&rel));
 xz_shana_free(a);
 /* Catalog construction opens no directory or analysis file, even on a missing root. */
 const struct xz_shana_path declared[]={
  {"/Contents/One.mp3","/PIONEER/USBANLZ/P001/0000AAAA/ANLZ0000.DAT"},
  {"/Contents/Wrong.mp3","/PIONEER/USBANLZ/P001/0000AAAA/ANLZ0000.DAT"},
  {"/Contents/Escape.mp3","/PIONEER/USBANLZ/../outside/ANLZ0000.DAT"},
  {"/Contents/Escape2.mp3","/PIONEER/USBANLZ/P001/../../ANLZ0000.DAT"},
  {"/Contents/Empty.mp3",""}};
 assert(!xz_shana_build_paths("not-mounted",declared,5,&a)&&xz_shana_count(a)==2);xz_shana_free(a);
 assert(!xz_shana_build_paths(root,declared,5,&a)&&xz_shana_count(a)==2);
 assert(!xz_shana_find(a,"/Contents/One.mp3",dir,sizeof dir));
 assert(xz_shana_find(a,"/Contents/Wrong.mp3",dir,sizeof dir)); /* PPTH identity still required */
 assert(xz_shana_find(a,"/Contents/Escape.mp3",dir,sizeof dir));xz_shana_free(a);
 /* Stems: one parse of the stick's stem index, then only the PWV7 sections of the three files. */
 stems_fixture();
 struct xz_shana_stems *st=NULL;
 assert(!xz_shana_stems_build(root,&st)&&st&&xz_shana_stems_count(st)==3);
 assert(!xz_shana_stems_find(st,"/Contents/\xc3\x89t\xc3\xa9.mp3",dir,sizeof dir)&&strstr(dir,"CDJMODS/stems/0123456789abcdef"));
 assert(!xz_shana_stems_find(st,"/Contents/One.mp3",dir,sizeof dir));        /* agreeing duplicate */
 assert(xz_shana_stems_find(st,"/Contents/Two.flac",dir,sizeof dir));        /* contradictory duplicate: refused */
 assert(xz_shana_stems_find(st,"/Contents/Folder/Three.wav",dir,sizeof dir)); /* not in the index */
 uint32_t split[3];
 assert(!xz_shana_stems_find(st,"/Contents/One.mp3",dir,sizeof dir)&&!xz_shana_stems_load(dir,&w,split));
 /* drums 10+11+12, harmonics 20+21+22, vocal 30+31+32 per column, in that order. */
 assert(w.count==50&&w.bands[0]==33&&w.bands[1]==63&&w.bands[2]==93);
 xz_wave_load_free(&w);xz_shana_stems_free(st);
 /* An index past the 4 MiB older OverCue firmware read (Desktop 2.2.40+) still maps its tracks. */
 {
  char ip[512];snprintf(ip,sizeof ip,"%s/CDJMODS/index.json",root);
  size_t pad=5u*1024u*1024u,cap=pad+512;char *big=malloc(cap);assert(big);
  int head=snprintf(big,cap,"{\"schema\":\"overcue-index/1\",\"updated\":\"");
  memset(big+head,'x',pad);
  snprintf(big+head+pad,cap-head-pad,"\",\"tracks\":{\"1\":{\"file_path\":\"/Contents/One.mp3\",\"bundle\":\"0123456789abcdef\"}}}");
  text_file(ip,big);free(big);
  assert(!xz_shana_stems_build(root,&st)&&st&&xz_shana_stems_count(st)==1);
  assert(!xz_shana_stems_find(st,"/Contents/One.mp3",dir,sizeof dir)&&strstr(dir,"CDJMODS/stems/0123456789abcdef"));
  xz_shana_stems_free(st);stems_fixture();
 }
 /* No stem index: an empty map. A malformed one: empty too. */
 assert(!xz_shana_stems_build("shell-analysis-fixture/none",&st)&&st&&!xz_shana_stems_count(st));xz_shana_stems_free(st);
 /* The signature changes when analysis is added, not when nothing changed. */
 uint64_t sig=xz_shana_signature(root);assert(sig&&sig==xz_shana_signature(root));
 track(root,"P0A0","0002EEEE","/Contents/New.mp3",50,1);
 assert(xz_shana_signature(root)!=sig&&!xz_shana_signature("shell-analysis-fixture/none"));
 puts("PASS stems map: escaped paths, duplicates, missing tracks, PWV7-only reads; analysis signature");
 {
  /* Row preview: PWV6 read past a PWV7 section; a 2EX without PWV6 has none. */
  char pv_dir[512],pv_file[600];snprintf(pv_dir,sizeof pv_dir,"%s/PIONEER/USBANLZ/P07F/0001CCCC",root);
  snprintf(pv_file,sizeof pv_file,"%s/ANLZ0000.2EX",pv_dir);
  static uint8_t o[8192];size_t n=dat(o,"/Contents/Folder/Three.wav");
  memcpy(o+n,"PWV7",4);be(o+n+4,24);be(o+n+8,24+30);be(o+n+12,3);be(o+n+16,10);be(o+n+20,0);n+=24;memset(o+n,0x11,30);n+=30;
  memcpy(o+n,"PWV6",4);be(o+n+4,20);be(o+n+8,20+1200*3);be(o+n+12,3);be(o+n+16,1200);n+=20;
  for(int i=0;i<1200*3;i++)o[n++]=(uint8_t)(i%3==0?i/3%200:i%3==1?7:9);
  be(o+8,(uint32_t)n);put(pv_file,o,n);
  uint8_t *bands=NULL;uint32_t count=0;
  assert(!xz_shana_preview(pv_dir,&bands,&count)&&bands&&count==1200&&bands[0]==0&&bands[1]==7&&bands[2]==9&&bands[3*199]==199);
  free(bands);
  snprintf(pv_dir,sizeof pv_dir,"%s/PIONEER/USBANLZ/P001/0000AAAA",root);
  assert(xz_shana_preview(pv_dir,&bands,&count)&&!bands&&!count);
  assert(xz_shana_preview("shell-analysis-fixture/none",&bands,&count));
  puts("PASS row preview: PWV6 behind other sections, missing section, missing file");
 }
 {
  char cue_dir[512],cue_file[600];snprintf(cue_dir,sizeof cue_dir,"%s/PIONEER/USBANLZ/P001/0000AAAA",root);
  snprintf(cue_file,sizeof cue_file,"%s/ANLZ0000.DAT",cue_dir);cue_dat(cue_file,"/Contents/One.mp3");
  struct xz_shell_cue cues[XZ_SHELL_MEMORY_CUES];
  int n=xz_shana_memory_cues(cue_dir,cues);
  assert(n==2&&cues[0].set&&cues[0].ms==2500&&!cues[0].is_loop&&cues[1].ms==9000&&cues[1].is_loop);
  /* A DAT with no cue list at all stays unknown (rekordbox writes the lists even when empty). */
  snprintf(cue_dir,sizeof cue_dir,"%s/PIONEER/USBANLZ/P001/0000BBBB",root);
  assert(xz_shana_memory_cues(cue_dir,cues)==-1);
  assert(xz_shana_memory_cues("shell-analysis-fixture/none",cues)==-1);
  puts("PASS memory cues: PCOB memory list only, loops, hot cue entries skipped, time order");
  {
   /* A memory point stored, then one deleted, while the track is loaded: stock rewrites the DAT (and EXT). The
      signature changes each time and the list read again follows; an unchanged file keeps its signature. */
   snprintf(cue_dir,sizeof cue_dir,"%s/PIONEER/USBANLZ/P001/0000AAAA",root);
   uint64_t before=xz_shana_cue_signature(cue_dir);assert(before&&before==xz_shana_cue_signature(cue_dir));
   static uint8_t o[4096];size_t m=dat(o,"/Contents/One.mp3"),list=m;
   memcpy(o+m,"PCOB",4);be(o+m+4,24);be(o+m+12,0);memset(o+m+16,0,8);m+=24;
   m+=pcpt(o+m,0,2,9000,13000);m+=pcpt(o+m,0,1,2500,0xffffffffu);m+=pcpt(o+m,0,1,30000,0xffffffffu);
   be(o+list+8,(uint32_t)(m-list));be(o+8,(uint32_t)m);put(cue_file,o,m);
   uint64_t stored=xz_shana_cue_signature(cue_dir);assert(stored&&stored!=before);
   assert(xz_shana_memory_cues(cue_dir,cues)==3&&cues[2].ms==30000);
   m=dat(o,"/Contents/One.mp3");list=m;
   memcpy(o+m,"PCOB",4);be(o+m+4,24);be(o+m+12,0);memset(o+m+16,0,8);m+=24;m+=pcpt(o+m,0,1,30000,0xffffffffu);
   be(o+list+8,(uint32_t)(m-list));be(o+8,(uint32_t)m);put(cue_file,o,m);
   assert(xz_shana_cue_signature(cue_dir)!=stored&&xz_shana_memory_cues(cue_dir,cues)==1&&cues[0].ms==30000);
   assert(!xz_shana_cue_signature("shell-analysis-fixture/none"));
   cue_dat(cue_file,"/Contents/One.mp3"); /* back to the fixture the later checks expect */
   puts("PASS memory cue signature: a stored and a deleted point change it, the list read again follows");
  }
  /* CUE/LOOP LIST: from the DAT without comments, then from the EXT with comment and colour. */
  struct xz_shana_cue list[8];
  snprintf(cue_dir,sizeof cue_dir,"%s/PIONEER/USBANLZ/P001/0000AAAA",root);
  n=xz_shana_cue_list(cue_dir,list,8);
  assert(n==2&&!list[0].loop&&list[0].ms==2500&&!list[0].comment[0]&&list[1].loop&&list[1].ms==9000&&list[1].end_ms==13000);
  snprintf(cue_file,sizeof cue_file,"%s/ANLZ0000.EXT",cue_dir);cue_ext(cue_file);
  n=xz_shana_cue_list(cue_dir,list,8);
  assert(n==2&&list[0].ms==2500&&!strcmp(list[0].comment,"Drop 1")&&list[0].rgb==0x10a0ff&&list[1].loop&&list[1].end_ms==13000&&!list[1].comment[0]);
  assert(xz_shana_cue_list(cue_dir,list,1)==1);
  assert(xz_shana_cue_list("shell-analysis-fixture/none",list,8)==-1);
  {
   /* Hot cue names from the same file: the loader reads the cue lists alone and gives what the buffer parser gives. */
   struct xz_shell_hot_name names[XZ_SHELL_HOT_CUES],same[XZ_SHELL_HOT_CUES];
   static uint8_t o[8192];size_t m=28;memcpy(o,"PMAI",4);be(o+4,28);memset(o+12,0,16);
   memcpy(o+m,"PWV5",4);be(o+m+4,24);be(o+m+8,24+400);memset(o+m+12,0x5a,412);m+=424; /* a section to step over */
   for(int type=0;type<2;type++){
    size_t l=m;memcpy(o+m,"PCO2",4);be(o+m+4,20);be(o+m+12,(uint32_t)type);memset(o+m+16,0,4);m+=20;
    if(!type)m+=pcp2_id(o+m,0,1,2500,0xffffffffu,0,"Memory",0);
    else for(uint32_t h=1;h<=8;h++){char t[16];snprintf(t,sizeof t,"CUE %u",(unsigned)h);m+=pcp2_id(o+m,h,h==4?2:1,h*1000u,h==4?6000u:0xffffffffu,0,h==7?NULL:t,0x203040);}
    be(o+l+8,(uint32_t)(m-l));
   }
   be(o+8,(uint32_t)m);
   char names_file[640];snprintf(names_file,sizeof names_file,"%s/ANLZ0000.EXT",cue_dir);put(names_file,o,m);
   assert(xz_shana_hot_names(cue_dir,names)==7&&xz_shana_hot_names_buf(o,m,same)==7&&!memcmp(names,same,sizeof names));
   for(int h=0;h<8;h++){char t[16];snprintf(t,sizeof t,"CUE %d",h+1);assert(names[h].ms==(h+1)*1000&&!strcmp(names[h].text,h==6?"":t));}
   for(size_t cut=0;cut<m;cut+=13){put(names_file,o,cut);assert(xz_shana_hot_names(cue_dir,names)<=7);}
   remove(names_file);assert(xz_shana_hot_names(cue_dir,names)==-1&&!names[0].text[0]);
   assert(xz_shana_hot_names(NULL,names)==-1&&xz_shana_hot_names(cue_dir,NULL)==-1);
   cue_ext(names_file); /* as the checks below expect it */
   puts("PASS hot cue names: by pad from the EXT's hot cue list, memory names left out, cut and missing files");
  }
  /* xz_shana_memory_cues reads EXT PCO2 colours and comments first (including byte 0x1c color_id 1..8). */
  n=xz_shana_memory_cues(cue_dir,cues);
  assert(n==2&&cues[0].ms==2500&&cues[0].rgb==0x10a0ff&&!cues[0].is_loop&&!strcmp(cues[0].comment,"Drop 1")&&cues[1].ms==9000&&cues[1].rgb==0&&cues[1].is_loop&&!cues[1].comment[0]);
  {
   static const uint32_t palette[9]={0,0xff3c78,0xe62828,0xff8c1a,0xffdc28,0x28e028,0x20c8ff,0x2050ff,0x9b3cff};
   static uint8_t o[4096];size_t m=28;memcpy(o,"PMAI",4);be(o+4,28);memset(o+12,0,16);
   size_t l=m;memcpy(o+m,"PCO2",4);be(o+m+4,20);be(o+m+12,0);memset(o+m+16,0,4);m+=20;
   /* All 8 Rekordbox memory cue color_ids (1..8), uncoloured (0), out-of-range (9), plus minimal 40-byte entry. */
   for(uint8_t cid=0;cid<=9;cid++)m+=pcp2_id(o+m,0,1,(uint32_t)(cid+1)*1000u,0xffffffffu,cid,cid==1?"Buildup":NULL,0);
   /* Minimal 40-byte PCP2 entry without comment/trailing RGB, carrying color_id 6 (Aqua). */
   memset(o+m,0,40);memcpy(o+m,"PCP2",4);be(o+m+4,16);be(o+m+8,40);be(o+m+12,0);o[m+16]=1;be(o+m+20,11000);be(o+m+24,0xffffffffu);o[m+28]=6;m+=40;
   /* Long comment (>64 bytes) to verify bounded NUL-terminated truncation with zero overflow. */
   m+=pcp2_id(o+m,0,1,12000,0xffffffffu,8,"Very long memory cue comment describing the big second drop transition cleanly",0);
   be(o+l+8,(uint32_t)(m-l));be(o+8,(uint32_t)m);put(cue_file,o,m);
   n=xz_shana_memory_cues(cue_dir,cues);
   assert(n==12);
   for(int i=0;i<=8;i++)assert(cues[i].ms==(i+1)*1000&&cues[i].rgb==palette[i]);
   assert(!cues[0].comment[0]&&!strcmp(cues[1].comment,"Buildup")&&!cues[2].comment[0]);
   assert(cues[9].ms==10000&&cues[9].rgb==0&&!cues[9].comment[0]);
   assert(cues[10].ms==11000&&cues[10].rgb==palette[6]&&!cues[10].comment[0]);
   assert(cues[11].ms==12000&&cues[11].rgb==palette[8]&&strlen(cues[11].comment)==XZ_SHELL_CUE_COMMENT-1&&!strncmp(cues[11].comment,"Very long memory cue comment",28));
   /* Safe bounded UTF-8 truncation: never splits a multi-byte sequence, handles NULL/empty/invalid trailing bytes. */
   {
    char buf[10];
    xz_shell_cue_copy_comment(buf,sizeof buf,"Drop");assert(!strcmp(buf,"Drop"));
    xz_shell_cue_copy_comment(buf,sizeof buf,NULL);assert(!buf[0]);
    /* "12345678" (8 bytes) + "\xc3\xa9" (2 bytes): 10 bytes + NUL > 10, so must stop at 8 without splitting UTF-8. */
    xz_shell_cue_copy_comment(buf,sizeof buf,"12345678\xc3\xa9");assert(!strcmp(buf,"12345678"));
    /* "1234567" (7 bytes) + "\xc3\xa9" (2 bytes) + NUL == 10: fits cleanly. */
    xz_shell_cue_copy_comment(buf,sizeof buf,"1234567\xc3\xa9");assert(!strcmp(buf,"1234567\xc3\xa9"));
    /* 4-byte UTF-8 U+1F3B5 ("\xf0\x9f\x8e\xb5"): fits at offset 5 (5+4+1==10), rejected at offset 6 without splitting. */
    xz_shell_cue_copy_comment(buf,sizeof buf,"12345\xf0\x9f\x8e\xb5");assert(!strcmp(buf,"12345\xf0\x9f\x8e\xb5"));
    xz_shell_cue_copy_comment(buf,sizeof buf,"123456\xf0\x9f\x8e\xb5");assert(!strcmp(buf,"123456"));
    /* Invalid UTF-8 lead, RFC 3629 overlongs, UTF-16 surrogates, and > U+10FFFF stop cleanly at the valid prefix. */
    xz_shell_cue_copy_comment(buf,sizeof buf,"Ok\xff" "bad");assert(!strcmp(buf,"Ok"));
    xz_shell_cue_copy_comment(buf,sizeof buf,"A\xc0\xaf" "B");assert(!strcmp(buf,"A"));
    xz_shell_cue_copy_comment(buf,sizeof buf,"B\xe0\x80\xaf" "C");assert(!strcmp(buf,"B"));
    xz_shell_cue_copy_comment(buf,sizeof buf,"C\xed\xa0\x80" "D");assert(!strcmp(buf,"C"));
    xz_shell_cue_copy_comment(buf,sizeof buf,"D\xf0\x80\x80\x80" "E");assert(!strcmp(buf,"D"));
    xz_shell_cue_copy_comment(buf,sizeof buf,"E\xf4\x90\x80\x80" "F");assert(!strcmp(buf,"E"));
    /* Heap-exact un-terminated src ending with partial 4-byte UTF-8 lead bytes (ASan boundary proof) + in-place copy. */
    char *raw_heap=malloc(XZ_SHELL_CUE_COMMENT);assert(raw_heap);
    memset(raw_heap,'A',XZ_SHELL_CUE_COMMENT-2);
    raw_heap[XZ_SHELL_CUE_COMMENT-2]=(char)0xf0;
    raw_heap[XZ_SHELL_CUE_COMMENT-1]=(char)0x90;
    char dst64[XZ_SHELL_CUE_COMMENT];
    xz_shell_cue_copy_comment(dst64,sizeof dst64,raw_heap);
    assert(strlen(dst64)==XZ_SHELL_CUE_COMMENT-2&&!dst64[XZ_SHELL_CUE_COMMENT-2]&&!dst64[XZ_SHELL_CUE_COMMENT-1]);
    xz_shell_cue_copy_comment(raw_heap,XZ_SHELL_CUE_COMMENT,raw_heap);
    assert(strlen(raw_heap)==XZ_SHELL_CUE_COMMENT-2&&!raw_heap[XZ_SHELL_CUE_COMMENT-2]&&!raw_heap[XZ_SHELL_CUE_COMMENT-1]);
    free(raw_heap);
    /* Null / negative cap guards. */
    assert(xz_shana_cue_list(cue_dir,NULL,4)==-1&&xz_shana_cue_list(cue_dir,list,-1)==-1&&xz_shana_memory_cues(cue_dir,NULL)==-1);
   }
   /* PCP2 UTF-16BE edge cases: leading U+FEFF BOM stripped, valid surrogate pair decoded, odd clen & lone surrogate stop cleanly. */
   {
    m=28;memcpy(o,"PMAI",4);be(o+4,28);memset(o+12,0,16);
    l=m;memcpy(o+m,"PCO2",4);be(o+m+4,20);be(o+m+12,0);memset(o+m+16,0,4);m+=20;
    /* Entry 1: UTF-16BE BOM (FE FF) + "Vox" + NUL (10 bytes). */
    {uint8_t u16[]={0xfe,0xff,0x00,'V',0x00,'o',0x00,'x',0x00,0x00};
     size_t el=44+sizeof u16+4;memset(o+m,0,el);memcpy(o+m,"PCP2",4);be(o+m+4,16);be(o+m+8,(uint32_t)el);
     o[m+16]=1;be(o+m+20,1500);be(o+m+24,0xffffffffu);o[m+28]=3;be(o+m+40,(uint32_t)sizeof u16);
     memcpy(o+m+44,u16,sizeof u16);m+=el;}
    /* Entry 2: Odd clen (5 bytes: "Hi" + trailing odd byte 0xAA) and Entry 3: "Go" + lone high surrogate D8 00. */
    {uint8_t u16_odd[]={0x00,'H',0x00,'i',0xaa};
     size_t el=44+sizeof u16_odd+4;memset(o+m,0,el);memcpy(o+m,"PCP2",4);be(o+m+4,16);be(o+m+8,(uint32_t)el);
     o[m+16]=1;be(o+m+20,2500);be(o+m+24,0xffffffffu);be(o+m+40,(uint32_t)sizeof u16_odd);
     memcpy(o+m+44,u16_odd,sizeof u16_odd);m+=el;}
    {uint8_t u16_sur[]={0x00,'G',0x00,'o',0xd8,0x00};
     size_t el=44+sizeof u16_sur+4;memset(o+m,0,el);memcpy(o+m,"PCP2",4);be(o+m+4,16);be(o+m+8,(uint32_t)el);
     o[m+16]=1;be(o+m+20,3500);be(o+m+24,0xffffffffu);be(o+m+40,(uint32_t)sizeof u16_sur);
     memcpy(o+m+44,u16_sur,sizeof u16_sur);m+=el;}
    be(o+l+8,(uint32_t)(m-l));be(o+8,(uint32_t)m);put(cue_file,o,m);
    n=xz_shana_memory_cues(cue_dir,cues);
    assert(n==3&&!strcmp(cues[0].comment,"Vox")&&!strcmp(cues[1].comment,"Hi")&&!strcmp(cues[2].comment,"Go"));
   }
   /* Restore EXT with hot-cue-only PCO2 (type 1): memory cues must fall back to DAT PCOB (no colour/comment). */
   m=28;memcpy(o,"PMAI",4);be(o+4,28);memset(o+12,0,16);
   l=m;memcpy(o+m,"PCO2",4);be(o+m+4,20);be(o+m+12,1);memset(o+m+16,0,4);m+=20;
   m+=pcp2(o+m,1,1,700,0xffffffffu,NULL,0x00ff00);
   be(o+l+8,(uint32_t)(m-l));be(o+8,(uint32_t)m);put(cue_file,o,m);
   n=xz_shana_memory_cues(cue_dir,cues);
   assert(n==2&&cues[0].ms==2500&&cues[0].rgb==0&&!cues[0].comment[0]&&cues[1].ms==9000&&cues[1].is_loop&&!cues[1].comment[0]);
  }
  puts("PASS CUE/LOOP LIST & colored memory cues: EXT PCP2 color_id 1..8, comments, UTF-8 truncation, minimal entry, DAT fallback");
 }
 /* A stick without USBANLZ gives an empty index, not an error. */
 assert(!xz_shana_build("shell-analysis-fixture/none",&a,&files)&&a&&!xz_shana_count(a)&&!files);xz_shana_free(a);
 puts("PASS analysis index: one build per USB, PPTH-confirmed lookups, nested folders, misses, missing 2EX, path split");
 /* Timing on this host's disk (not the deck's USB): two 300-track sticks, decks alternating between
    them, ten wave loads. The old loader rebuilds its single-root index on every root change. */
 const char *roots[2]={"shell-analysis-fixture/usb1","shell-analysis-fixture/usb2"};
 for(int r=0;r<2;r++){
  make_dir(roots[r]);snprintf(p,sizeof p,"%s/PIONEER",roots[r]);make_dir(p);snprintf(p,sizeof p,"%s/PIONEER/USBANLZ",roots[r]);make_dir(p);
  for(int i=0;i<300;i++){char g[16],n[16],t[64];snprintf(g,sizeof g,"P%03X",i%40);snprintf(n,sizeof n,"%08X",i);snprintf(t,sizeof t,"/Contents/T%03d.mp3",i);track(roots[r],g,n,t,1,1);}
 }
 struct timespec t0,t1;timespec_get(&t0,TIME_UTC);
 for(int i=0;i<10;i++){
  char source[256];snprintf(source,sizeof source,"%s/Contents/T%03d.mp3",roots[i&1],i*7);
  assert(!xz_wave_load_three_band(source,&w));xz_wave_load_free(&w);
 }
 timespec_get(&t1,TIME_UTC);double old_ms=(t1.tv_sec-t0.tv_sec)*1e3+(t1.tv_nsec-t0.tv_nsec)/1e6;
 struct xz_shana *idx[2];timespec_get(&t0,TIME_UTC);
 for(int r=0;r<2;r++)assert(!xz_shana_build(roots[r],&idx[r],&files)&&xz_shana_count(idx[r])==300);
 timespec_get(&t1,TIME_UTC);double build_ms=(t1.tv_sec-t0.tv_sec)*1e3+(t1.tv_nsec-t0.tv_nsec)/1e6;
 timespec_get(&t0,TIME_UTC);
 for(int i=0;i<10;i++){
  char t[64];snprintf(t,sizeof t,"/Contents/T%03d.mp3",i*7);
  assert(!xz_shana_find(idx[i&1],t,dir,sizeof dir)&&!xz_shana_three_band(dir,&w));xz_wave_load_free(&w);
 }
 timespec_get(&t1,TIME_UTC);double new_ms=(t1.tv_sec-t0.tv_sec)*1e3+(t1.tv_nsec-t0.tv_nsec)/1e6;
 printf("  host timing, 2 x 300 tracks, 10 alternating loads: old loader %.1f ms total (%.1f ms/load); "
        "new: index build %.1f ms once at mount, then %.2f ms/load\n",old_ms,old_ms/10,build_ms,new_ms/10);
 xz_shana_free(idx[0]);xz_shana_free(idx[1]);
 return 0;
}
