/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
#include "shell_analysis.h"
#include "ui/layered_wave.h"
#include "audio/overcue.h"
#pragma weak xz_oc_wave_folder
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#define JSMN_PARENT_LINKS
#define JSMN_STATIC
#include "audio/vendor/jsmn/jsmn.h"

#define ANALYSIS_CAP (8u*1024u*1024u)
#define PATH_CAP 1024
struct entry { uint64_t hash; char folder[48]; }; /* "P016/0001A2B3" below PIONEER/USBANLZ */
struct xz_shana { char root[PATH_CAP]; struct entry *e; uint32_t n, cap; };

static int analysis_file(char *out,size_t cap,const char *dir,const char *ext){
 const char *base=strrchr(dir,'/');base=base?base+1:dir;
 int named=strlen(base)==8&&!strncmp(base,"ANLZ",4);
 for(int i=4;named&&i<8;i++)named=base[i]>='0'&&base[i]<='9';
 return snprintf(out,cap,"%s%s.%s",dir,named?"":"/ANLZ0000",ext)>=(int)cap?-1:0;
}
static int head_path(const char *dir, char *track, size_t cap) {
 /* Every analysis file starts with the same PPTH; DAT is the smallest. */
 char path[PATH_CAP];FILE *f=NULL;
 static const char *const ext[2]={"DAT","EXT"};
 for(int i=0;i<2&&!f;i++){
  if(analysis_file(path,sizeof path,dir,ext[i]))return -1;
  f=fopen(path,"rb");
 }
 if(!f)return -1;
 uint8_t head[4096];size_t n=fread(head,1,sizeof head,f);fclose(f);
 return xz_anlz_track_path(head,n,track,cap);
}
static int add(struct xz_shana *a, uint64_t hash, const char *group, const char *name) {
 if(a->n==a->cap){
  uint32_t next=a->cap?a->cap*2:512;struct entry *grown=realloc(a->e,(size_t)next*sizeof *grown);
  if(!grown)return -1;a->e=grown;a->cap=next;
 }
 struct entry *e=&a->e[a->n];
 if(snprintf(e->folder,sizeof e->folder,"%s/%s",group,name)>=(int)sizeof e->folder)return 0; /* not a rekordbox name */
 e->hash=hash;a->n++;return 0;
}
int xz_shana_build(const char *root, struct xz_shana **out, uint32_t *files) {
 *out=NULL;if(files)*files=0;
 struct xz_shana *a=calloc(1,sizeof *a);
 if(!a||snprintf(a->root,sizeof a->root,"%s",root)>=(int)sizeof a->root){free(a);return -1;}
 char base[PATH_CAP],group[PATH_CAP],dir[PATH_CAP],track[PATH_CAP];
 if(snprintf(base,sizeof base,"%s/PIONEER/USBANLZ",root)<(int)sizeof base){
  DIR *top=opendir(base);
  for(struct dirent *g;top&&(g=readdir(top));){
   if(g->d_name[0]=='.'||snprintf(group,sizeof group,"%s/%s",base,g->d_name)>=(int)sizeof group)continue;
   DIR *mid=opendir(group);if(!mid)continue;
   for(struct dirent *t;(t=readdir(mid));){
    if(t->d_name[0]=='.'||snprintf(dir,sizeof dir,"%s/%s",group,t->d_name)>=(int)sizeof dir)continue;
    if(files)(*files)++;
    if(!head_path(dir,track,sizeof track)&&add(a,xz_layered_path_hash(track),g->d_name,t->d_name)){closedir(mid);closedir(top);xz_shana_free(a);return -1;}
   }
   closedir(mid);
  }
  if(top)closedir(top);
 }
 *out=a;return 0;
}
/* A database analysis path ("/PIONEER/USBANLZ/P016/0001A2B3/ANLZ0000.DAT") as group "P016" and folder
   "0001A2B3/ANLZ0000". 0, or -1 when it is not a path rekordbox writes. */
static int database_folder(const char *path, char group[16], char folder[40]) {
 const char prefix[]="/PIONEER/USBANLZ/";
 if(!path||strncmp(path,prefix,sizeof prefix-1))return -1;
 const char *g=path+sizeof prefix-1,*slash=strchr(g,'/');
 if(!slash||slash==g||(size_t)(slash-g)>=16)return -1;
 const char *name=slash+1,*end=strchr(name,'/');
 if(!end||end==name||(size_t)(end-name)>=24||strlen(end)!=13||strncmp(end,"/ANLZ",5)||strcmp(end+9,".DAT"))return -1;
 for(int k=5;k<9;k++)if(end[k]<'0'||end[k]>'9')return -1;
 for(const char *s=g;s<end;s++)if(*s!='/'&&!((*s>='A'&&*s<='Z')||(*s>='a'&&*s<='z')||(*s>='0'&&*s<='9')))return -1;
 memcpy(group,g,(size_t)(slash-g));group[slash-g]=0;
 size_t folder_len=(size_t)(end-name)+9;memcpy(folder,name,folder_len);folder[folder_len]=0;
 return 0;
}
int xz_shana_build_paths(const char *root,const struct xz_shana_path *paths,size_t count,struct xz_shana **out) {
 if(!root||!out||(count&&!paths))return -1;
 *out=NULL;struct xz_shana *a=calloc(1,sizeof *a);
 if(!a||snprintf(a->root,sizeof a->root,"%s",root)>=(int)sizeof a->root){free(a);return -1;}
 for(size_t i=0;i<count;i++){
  const char *track=paths[i].track;char group[16],folder[40];
  if(!track||!track[0]||database_folder(paths[i].analysis_file,group,folder))continue;
  if(add(a,xz_layered_path_hash(track),group,folder)){xz_shana_free(a);return -1;}
 }
 *out=a;return 0;
}
int xz_shana_locate(const char *root, const struct xz_shana_path *row, char *dir, size_t cap) {
 char group[16],folder[40],found[PATH_CAP];
 if(!root||!row||!row->track||!row->track[0]||!dir||database_folder(row->analysis_file,group,folder))return -1;
 if(snprintf(dir,cap,"%s/PIONEER/USBANLZ/%s/%s",root,group,folder)>=(int)cap)return -1;
 return !head_path(dir,found,sizeof found)&&!strcasecmp(found,row->track)?0:-1;
}
void xz_shana_free(struct xz_shana *a) { if(a){free(a->e);free(a);} }
const char *xz_shana_root(const struct xz_shana *a) { return a?a->root:""; }
uint32_t xz_shana_count(const struct xz_shana *a) { return a?a->n:0; }
int xz_shana_find(const struct xz_shana *a, const char *track, char *dir, size_t cap) {
 if(!a||!track||!dir)return -1;
 uint64_t hash=xz_layered_path_hash(track);char found[PATH_CAP];
 for(uint32_t i=0;i<a->n;i++){
  if(a->e[i].hash!=hash)continue;
  if(snprintf(dir,cap,"%s/PIONEER/USBANLZ/%s",a->root,a->e[i].folder)>=(int)cap)return -1;
  if(!head_path(dir,found,sizeof found)&&!strcasecmp(found,track))return 0;
 }
 return -1;
}
int xz_shana_three_band(const char *dir, struct xz_wave_load *out) {
 memset(out,0,sizeof *out);
 char path[PATH_CAP];
 if(analysis_file(path,sizeof path,dir,"2EX"))return -1;
 FILE *f=fopen(path,"rb");if(!f)return -1;
 uint8_t *file=NULL;size_t n=0;
 /* One read of the whole file: the size is known up front. */
 if(!fseek(f,0,SEEK_END)){
  long size=ftell(f);
  if(size>0&&(unsigned long)size<=ANALYSIS_CAP&&!fseek(f,0,SEEK_SET)&&(file=malloc((size_t)size))){
   n=fread(file,1,(size_t)size,f);
   if(n!=(size_t)size){free(file);file=NULL;}
  }
 }
 fclose(f);
 if(!file)return -1;
 size_t at;uint32_t count;
 if(xz_anlz_section(file,n,"PWV7",3,&at,&count)||!(out->bands=malloc((size_t)count*3))){free(file);return -1;}
 memcpy(out->bands,file+at,(size_t)count*3);free(file);
 xz_wave_decode_bands(out->bands,count);
 out->count=count;out->kind=XZ_LAYERED_THREE_BAND;
 out->normalization=xz_wave_normalization(out->bands,count,out->kind);
 return 0;
}
int xz_shana_split(const char *source, char *root, size_t cap, const char **track) {
 const char *rel=source?strstr(source,"/Contents/"):NULL;
 if(!rel||(size_t)(rel-source)>=cap)return -1;
 memcpy(root,source,(size_t)(rel-source));root[rel-source]=0;*track=rel;return 0;
}

/* ---- signature ---- */
static uint64_t mix(uint64_t h, uint64_t v) { h^=v+0x9e3779b97f4a7c15ull+(h<<6)+(h>>2);return h; }
uint64_t xz_shana_signature(const char *root) {
 char base[PATH_CAP];struct stat st;uint64_t h=xz_wave_analysis_signature(root);int any=h!=0;
 static const char *const catalog[2]={"CDJMODS","XZ_STEMS"};
 for(int i=0;i<2;i++)if(snprintf(base,sizeof base,"%s/%s/index.json",root,catalog[i])<(int)sizeof base&&!stat(base,&st)){
  any=1;h=mix(h,(uint64_t)st.st_mtime);h=mix(h,(uint64_t)st.st_size);
 }
 return any?(h?h:1):0;
}

/* ---- stems ---- */
/* OverCue Desktop 2.2.40+ grows index.json past the 4 MiB older firmware read; match overcue_file.c. */
#define INDEX_CAP (16u*1024u*1024u)
struct stem_entry { uint64_t hash; char bundle[17]; char raw; }; /* raw: a four-stem set (audio/RAW4.md) */
struct xz_shana_stems { char root[PATH_CAP]; struct stem_entry *e; uint32_t n, cap; };
static uint8_t *read_all(const char *path, size_t cap, size_t *size) {
 FILE *f=fopen(path,"rb");if(!f)return NULL;
 uint8_t *data=NULL;long n=-1;
 if(!fseek(f,0,SEEK_END))n=ftell(f);
 if(n>0&&(unsigned long)n<=cap&&!fseek(f,0,SEEK_SET)&&(data=malloc((size_t)n+1))){
  if(fread(data,1,(size_t)n,f)!=(size_t)n){free(data);data=NULL;}else{data[n]=0;*size=(size_t)n;}
 }
 fclose(f);return data;
}
static int token_is(const char *text, const jsmntok_t *t, const char *s) {
 size_t n=strlen(s);return t->type==JSMN_STRING&&(size_t)(t->end-t->start)==n&&!memcmp(text+t->start,s,n);
}
static int skip_token(const jsmntok_t *t, int i, int count) { int end=t[i].end;while(++i<count&&t[i].start<end){}return i; }
static size_t utf8(char *out, size_t at, size_t cap, uint32_t c) {
 if(c<0x80){if(at+1>=cap)return 0;out[at++]=(char)c;}
 else if(c<0x800){if(at+2>=cap)return 0;out[at++]=(char)(0xc0|c>>6);out[at++]=(char)(0x80|(c&63));}
 else if(c<0x10000){if(at+3>=cap)return 0;out[at++]=(char)(0xe0|c>>12);out[at++]=(char)(0x80|((c>>6)&63));out[at++]=(char)(0x80|(c&63));}
 else{if(at+4>=cap)return 0;out[at++]=(char)(0xf0|c>>18);out[at++]=(char)(0x80|((c>>12)&63));out[at++]=(char)(0x80|((c>>6)&63));out[at++]=(char)(0x80|(c&63));}
 return at;
}
static int hex4(const char *p, uint32_t *v) {
 *v=0;
 for(int i=0;i<4;i++){
  char c=p[i];*v<<=4;
  if(c>='0'&&c<='9')*v|=(uint32_t)(c-'0');else if(c>='a'&&c<='f')*v|=(uint32_t)(c-'a'+10);
  else if(c>='A'&&c<='F')*v|=(uint32_t)(c-'A'+10);else return -1;
 }
 return 0;
}
/* A JSON string token as UTF-8, escapes decoded. */
static int json_string(const char *text, const jsmntok_t *t, char *out, size_t cap) {
 if(t->type!=JSMN_STRING||!cap)return -1;
 size_t at=0;const char backslash=92;
 for(int p=t->start;p<t->end;){
  char c=text[p++];uint32_t cp=(unsigned char)c;
  if(c==backslash){
   if(p>=t->end)return -1;
   char e=text[p++];
   switch(e){
   case '"':cp='"';break;case '/':cp='/';break;case 'b':cp=8;break;case 'f':cp=12;break;
   case 'n':cp=10;break;case 'r':cp=13;break;case 't':cp=9;break;
   case 'u':
    if(p+4>t->end||hex4(text+p,&cp))return -1;
    p+=4;
    if(cp>=0xd800&&cp<0xdc00){
     uint32_t lo;
     if(p+6>t->end||text[p]!=backslash||text[p+1]!='u'||hex4(text+p+2,&lo)||lo<0xdc00||lo>0xdfff)return -1;
     p+=6;cp=0x10000+((cp-0xd800)<<10)+(lo-0xdc00);
    }
    break;
   default:
    if(e!=backslash)return -1;
    cp=(uint32_t)backslash;break;
   }
   if(!(at=utf8(out,at,cap,cp)))return -1;
  }else{if(at+1>=cap)return -1;out[at++]=c;}
 }
 out[at]=0;return 0;
}
static int stems_add(struct xz_shana_stems *s, uint64_t hash, const char *bundle, int raw) {
 if(s->n==s->cap){
  uint32_t next=s->cap?s->cap*2:256;struct stem_entry *grown=realloc(s->e,(size_t)next*sizeof *grown);
  if(!grown)return -1;
  s->e=grown;s->cap=next;
 }
 s->e[s->n].hash=hash;memcpy(s->e[s->n].bundle,bundle,17);s->e[s->n].raw=(char)raw;s->n++;return 0;
}
static int stem_order(const void *left, const void *right) {
 const struct stem_entry *a=left,*b=right;
 /* A track's four-stem set before its OverCue set: the player takes that one (audio/overcue_file.c). */
 return a->hash<b->hash?-1:a->hash>b->hash?1:b->raw-a->raw;
}
static void stems_finish(struct xz_shana_stems *s) {
 if(s->n<2)return;
 qsort(s->e,s->n,sizeof *s->e,stem_order);
 uint32_t written=1;
 for(uint32_t i=1;i<s->n;i++){
  struct stem_entry *last=&s->e[written-1];
  if(last->hash==s->e[i].hash){
   if(last->raw==s->e[i].raw&&strcmp(last->bundle,s->e[i].bundle))last->bundle[0]=0;
  }else s->e[written++]=s->e[i];
 }
 s->n=written;
}
/* Adds one catalog's tracks; one that is missing or broken adds none. raw: XZ_STEMS/index.json, the same layout. */
static void stems_catalog(struct xz_shana_stems *s, int raw) {
 const uint32_t before=s->n;
 char path[PATH_CAP];size_t n=0;
 uint8_t *text=snprintf(path,sizeof path,"%s/%s/index.json",s->root,raw?"XZ_STEMS":"CDJMODS")<(int)sizeof path?read_all(path,INDEX_CAP,&n):NULL;
 if(!text)return;
 jsmn_parser parser;jsmn_init(&parser);
 const char *c=(const char *)text;
 /* Count first, so the token array is exactly as large as the index needs. */
 int count=jsmn_parse(&parser,c,n,NULL,0);
 jsmntok_t *t=count>0?malloc((size_t)count*sizeof *t):NULL;
 if(t){jsmn_init(&parser);if(jsmn_parse(&parser,c,n,t,(unsigned)count)!=count){free(t);t=NULL;}}
 int ok=t&&t[0].type==JSMN_OBJECT,schema=0;
 /* {"schema": "overcue-index/1", "tracks": {key: {"file_path": ..., "bundle": ...}}, "tracks_onelibrary": {...}} */
 for(int i=1;ok&&i<count&&t[i].start<t[0].end;){
  int v=i+1;if(v>=count)break;
  if(token_is(c,&t[i],"schema")&&token_is(c,&t[v],raw?"xz-raw4-index/1":"overcue-index/1"))schema=1;
  if((token_is(c,&t[i],"tracks")||token_is(c,&t[i],"tracks_onelibrary"))&&t[v].type==JSMN_OBJECT){
   for(int k=v+1;k<count&&t[k].start<t[v].end;){
    int entry=k+1;if(entry>=count)break;
    if(t[entry].type==JSMN_OBJECT){
     char track[PATH_CAP]="",bundle[32]="";
     for(int f=entry+1;f<count&&t[f].start<t[entry].end;){
      int fv=f+1;if(fv>=count)break;
      if(token_is(c,&t[f],"file_path")&&json_string(c,&t[fv],track,sizeof track))track[0]=0;
      if(token_is(c,&t[f],"bundle")&&json_string(c,&t[fv],bundle,sizeof bundle))bundle[0]=0;
      f=skip_token(t,fv,count);
     }
     int hex=strlen(bundle)==16;
     for(int b=0;hex&&b<16;b++)hex=(bundle[b]>='0'&&bundle[b]<='9')||(bundle[b]>='a'&&bundle[b]<='f');
     if(track[0]&&hex&&stems_add(s,xz_layered_path_hash(track),bundle,raw)){ok=0;break;}
    }
    k=skip_token(t,entry,count);
   }
  }
  i=skip_token(t,v,count);
 }
 free(t);free(text);
 if(!ok||!schema)s->n=before;
}
int xz_shana_stems_build(const char *root, struct xz_shana_stems **out) {
 *out=NULL;
 struct xz_shana_stems *s=calloc(1,sizeof *s);
 if(!s||snprintf(s->root,sizeof s->root,"%s",root)>=(int)sizeof s->root){free(s);return -1;}
 stems_catalog(s,0);stems_catalog(s,1);
 stems_finish(s);
 *out=s;return 0;
}
void xz_shana_stems_free(struct xz_shana_stems *s) { if(s){free(s->e);free(s);} }
uint32_t xz_shana_stems_count(const struct xz_shana_stems *s) { return s?s->n:0; }
int xz_shana_stems_find(const struct xz_shana_stems *s, const char *track, char *folder, size_t cap) {
 if(!s||!track)return -1;
 uint64_t hash=xz_layered_path_hash(track);
 uint32_t first=0,last=s->n;
 while(first<last){
  uint32_t middle=first+(last-first)/2;
  if(s->e[middle].hash<hash)first=middle+1;
  else last=middle;
 }
 if(first==s->n||s->e[first].hash!=hash||!s->e[first].bundle[0])return -1;
 return snprintf(folder,cap,"%s/%s/%s",s->root,s->e[first].raw?"XZ_STEMS":"CDJMODS/stems",s->e[first].bundle)<(int)cap?0:-1;
}
static uint32_t be32(const uint8_t *b) { return (uint32_t)b[0]<<24|(uint32_t)b[1]<<16|(uint32_t)b[2]<<8|b[3]; }
/* One 3-byte-entry section (PWV7, PWV6): walk the section headers with seeks and read just that payload. */
static uint8_t *read_section(const char *path, const char tag[4], uint32_t limit, uint32_t *count) {
 FILE *f=fopen(path,"rb");if(!f)return NULL;
 uint8_t head[24],*out=NULL;
 if(fread(head,1,12,f)!=12||memcmp(head,"PMAI",4)){fclose(f);return NULL;}
 uint32_t at=be32(head+4),length=be32(head+8);
 while(at>=12&&at+12<=length){
  if(fseek(f,(long)at,SEEK_SET)||fread(head,1,12,f)!=12)break;
  uint32_t h=be32(head+4),total=be32(head+8);
  if(h<12||total<h||total>length-at)break;
  if(!memcmp(head,tag,4)){
   if(h<20||fread(head+12,1,8,f)!=8||be32(head+12)!=3)break;
   uint32_t c=be32(head+16);
   if(!c||c>limit||(uint64_t)c*3>total-h||fseek(f,(long)(at+h),SEEK_SET))break;
   out=malloc((size_t)c*3);
   if(out&&fread(out,1,(size_t)c*3,f)!=(size_t)c*3){free(out);out=NULL;}
   if(out)*count=c;
   break;
  }
  at+=total;
 }
 fclose(f);return out;
}
static uint8_t *read_pwv7(const char *path, uint32_t *count) { return read_section(path,"PWV7",1000000u,count); }
int xz_shana_preview(const char *dir, uint8_t **bands, uint32_t *count) {
 char path[PATH_CAP];*bands=NULL;*count=0;
 if(analysis_file(path,sizeof path,dir,"2EX"))return -1;
 if(!(*bands=read_section(path,"PWV6",65536u,count)))return -1;
 xz_wave_decode_bands(*bands,*count);return 0;
}
/* ---- phrases (PSSI) ----
   Layout after Deep Symmetry's analysis (https://djl-analysis.deepsymmetry.org, "Song Structure Tag"; the phrase
   entries were first described by Michael Ganss), checked against 5,112 tags of a rekordbox library and two exported
   ones. Big-endian. Tag: 0x0c entry size (24), 0x10 entry count, 0x12 mood, 0x1a end beat, entries from the header
   length (32). Entry: 0x02 beat, 0x04 kind, flags k1 0x07, k2 0x09, k3 0x13. rekordbox 6 and newer mask an exported
   tag from byte 0x12 on: XOR with these 19 bytes repeated, the entry count added to each. */
#define PSSI_HEAD 32u
#define PSSI_ENTRY 24u
#define PSSI_MASKED_FROM 18u
#define PSSI_MAX (PSSI_HEAD+65535u*PSSI_ENTRY)
struct pssi { const uint8_t *tag; uint32_t count; int masked; };
static uint32_t pssi_u8(const struct pssi *p, size_t at) {
 static const uint8_t mask[19]={0xcb,0xe1,0xee,0xfa,0xe5,0xee,0xad,0xee,0xe9,0xd2,0xe9,0xeb,0xe1,0xe9,0xf3,0xe8,0xe9,0xf4,0xe1};
 uint32_t v=p->tag[at];
 return p->masked?(v^(mask[(at-PSSI_MASKED_FROM)%sizeof mask]+p->count))&255u:v;
}
static uint32_t pssi_u16(const struct pssi *p, size_t at) { return pssi_u8(p,at)<<8|pssi_u8(p,at+1); }
static enum xz_phrase_kind phrase_kind(uint32_t mood, uint32_t kind, int k1, int k2, int k3) {
 static const uint8_t low[11]={XZ_PHRASE_UNKNOWN,XZ_PHRASE_LOW_INTRO,XZ_PHRASE_LOW_VERSE_1,XZ_PHRASE_LOW_VERSE_1,XZ_PHRASE_LOW_VERSE_1,
  XZ_PHRASE_LOW_VERSE_2,XZ_PHRASE_LOW_VERSE_2,XZ_PHRASE_LOW_VERSE_2,XZ_PHRASE_LOW_BRIDGE,XZ_PHRASE_LOW_CHORUS,XZ_PHRASE_LOW_OUTRO};
 static const uint8_t mid[11]={XZ_PHRASE_UNKNOWN,XZ_PHRASE_MID_INTRO,XZ_PHRASE_MID_VERSE_1,XZ_PHRASE_MID_VERSE_2,XZ_PHRASE_MID_VERSE_3,
  XZ_PHRASE_MID_VERSE_4,XZ_PHRASE_MID_VERSE_5,XZ_PHRASE_MID_VERSE_6,XZ_PHRASE_MID_BRIDGE,XZ_PHRASE_MID_CHORUS,XZ_PHRASE_MID_OUTRO};
 if(mood!=1)return kind<sizeof low?(enum xz_phrase_kind)(mood==2?mid:low)[kind]:XZ_PHRASE_UNKNOWN;
 switch(kind){
 case 1:return k1==1?XZ_PHRASE_HIGH_INTRO_1:XZ_PHRASE_HIGH_INTRO_2;
 case 2:return k2?XZ_PHRASE_HIGH_UP_3:k3?XZ_PHRASE_HIGH_UP_2:XZ_PHRASE_HIGH_UP_1;
 case 3:return XZ_PHRASE_HIGH_DOWN;
 case 5:return k1==1?XZ_PHRASE_HIGH_CHORUS_1:XZ_PHRASE_HIGH_CHORUS_2;
 case 6:return k1==1?XZ_PHRASE_HIGH_OUTRO_1:XZ_PHRASE_HIGH_OUTRO_2;
 default:return XZ_PHRASE_UNKNOWN;
 }
}
/* tag: the whole section, n bytes from its four letters. */
static int phrases_of(const uint8_t *tag, size_t n, struct xz_phrase *out, uint32_t cap) {
 if(n<PSSI_HEAD)return 0;
 uint32_t head=be32(tag+4),total=be32(tag+8),size=be32(tag+12);
 struct pssi p={tag,(uint32_t)tag[16]<<8|tag[17],0};
 if(head<PSSI_HEAD||total<head||total>n||size<PSSI_ENTRY||!p.count||(uint64_t)size*p.count>total-head)return 0;
 /* A plain tag has mood 1..3 here. A masked one never reads 1..3: its high byte is 0 for 53 entries (modulo 256)
    only, and then its low byte is 20, 21 or 23. */
 uint32_t mood=pssi_u16(&p,18);
 if(mood<1||mood>3){p.masked=1;mood=pssi_u16(&p,18);}
 if(mood<1||mood>3)return 0;
 uint32_t found=0,end=pssi_u16(&p,26);
 for(uint32_t i=0;i<p.count;i++){
  size_t e=head+(size_t)i*size;uint32_t beat=pssi_u16(&p,e+2);
  if(!beat||(found&&beat<out[found-1].beat))continue;
  if(found&&beat==out[found-1].beat)found--; /* two on one beat: the first has no length (seen in a real tag) */
  if(found)out[found-1].end=(uint16_t)beat;
  if(found==cap)return (int)found;
  out[found++]=(struct xz_phrase){(uint16_t)beat,(uint16_t)beat,
   (uint8_t)phrase_kind(mood,pssi_u16(&p,e+4),(int)pssi_u8(&p,e+7),(int)pssi_u8(&p,e+9),(int)pssi_u8(&p,e+19))};
 }
 if(found&&end>out[found-1].beat)out[found-1].end=(uint16_t)end;
 else if(found)found--; /* no end after its start */
 return (int)found;
}
int xz_shana_phrases_buf(const uint8_t *f, size_t n, struct xz_phrase *out, uint32_t cap) {
 if(!f||!out||!cap||n<12||memcmp(f,"PMAI",4))return 0;
 uint32_t at=be32(f+4),length=be32(f+8);if(length>n)length=(uint32_t)n;
 while(at>=12&&(uint64_t)at+12<=length){
  uint32_t head=be32(f+at+4),total=be32(f+at+8);
  if(head<12||total<head||total>length-at)break;
  if(!memcmp(f+at,"PSSI",4))return phrases_of(f+at,total,out,cap);
  at+=total;
 }
 return 0;
}
int xz_shana_phrases(const char *dir, struct xz_phrase *out, uint32_t cap) {
 char path[PATH_CAP];uint8_t head[12];int found=0;
 if(!dir||!out||!cap||analysis_file(path,sizeof path,dir,"EXT"))return 0;
 FILE *f=fopen(path,"rb");if(!f)return 0;
 if(fread(head,1,sizeof head,f)==sizeof head&&!memcmp(head,"PMAI",4)){
  uint32_t at=be32(head+4),length=be32(head+8);
  while(at>=12&&length<=INT32_MAX&&(uint64_t)at+12<=length){ /* any length: only the tag is read (a set past five hours has an EXT over 8 MB) */
   if(fseek(f,(long)at,SEEK_SET)||fread(head,1,sizeof head,f)!=sizeof head)break;
   uint32_t h=be32(head+4),total=be32(head+8);
   if(h<12||total<h||total>length-at)break;
   if(!memcmp(head,"PSSI",4)){
    uint8_t *tag=total>=PSSI_HEAD&&total<=PSSI_MAX?malloc(total):NULL;
    if(tag){
     memcpy(tag,head,sizeof head);
     if(fread(tag+sizeof head,1,total-sizeof head,f)==total-sizeof head)found=phrases_of(tag,total,out,cap);
     free(tag);
    }
    break;
   }
   at+=total;
  }
 }
 fclose(f);return found;
}
/* gettimeofday: timespec_get and clock_gettime are newer than the deck's GLIBC_2.4 ceiling. */
static uint32_t since_ms(struct timeval a) {
 struct timeval b;gettimeofday(&b,NULL);
 return (uint32_t)((b.tv_sec-a.tv_sec)*1000+(b.tv_usec-a.tv_usec)/1000);
}
int xz_shana_stems_load(const char *folder, struct xz_wave_load *out, uint32_t read_ms[3]) {
 memset(out,0,sizeof *out);
 static const char *const names[3]={"drums","harmonics","vocal"}; /* the stem runtime's and the pads' order */
 uint8_t *parts[3]={0};uint32_t counts[3]={0},count=0;char path[PATH_CAP];int rc=-1;
 for(int s=0;s<3;s++){
  struct timeval t;gettimeofday(&t,NULL);
  if(snprintf(path,sizeof path,"%s/stems-%s-waveform.2EX",folder,names[s])>=(int)sizeof path)goto done;
  uint8_t *bands=read_pwv7(path,&counts[s]);
  if(read_ms)read_ms[s]=since_ms(t);
  if(!bands)goto done;
  /* One amplitude per stem: its three bands at equal weight. */
  if(!(parts[s]=malloc(counts[s]))){free(bands);goto done;}
  for(uint32_t i=0;i<counts[s];i++){unsigned e=bands[i*3]+bands[i*3+1]+bands[i*3+2];parts[s][i]=(uint8_t)(e>255?255:e);}
  free(bands);
  if(counts[s]>count)count=counts[s];
 }
 if(!(out->bands=calloc(count,3)))goto done;
 for(int s=0;s<3;s++)for(uint32_t i=0;i<counts[s];i++)out->bands[i*3+(uint32_t)s]=parts[s][i];
 out->count=count;out->kind=XZ_LAYERED_STEMS;
 out->normalization=xz_wave_normalization(out->bands,count,out->kind);rc=0;
done:
 for(int s=0;s<3;s++)free(parts[s]);
 if(rc)xz_wave_load_free(out);
 return rc;
}

/* Authoritative selection shared with the audio loader, including malformed/missing stem files.
 * The presence map above remains cheap catalog metadata; it must not decide which waveform plays. */
int xz_shana_stems_source(const char *source,struct xz_wave_load *out,uint32_t read_ms[3],int (*cancelled)(void *),void *context){
 if(!xz_oc_wave_folder)return -2; /* a host fixture without the audio resolver */
 memset(out,0,sizeof *out);char folder[4096];
 /* This worker also draws the decks: it never reads a whole track from the stick for its hash. */
 const struct xz_oc_open_options options={cancelled,context,1,1};
 int stems=xz_oc_wave_folder(source,0,folder,&options);
 if(!stems)return -1;
 if(!xz_shana_stems_load(folder,out,read_ms))return 0;
 return xz_oc_wave_folder(source,stems,folder,&options)&&!xz_shana_stems_load(folder,out,read_ms)?0:-1;
}

/* ---- memory cues ---- */
/* UTF-16BE (bytes) to UTF-8, NUL or the end ending it; malformed pairs end it too. */
static void utf16be(const uint8_t *p, uint32_t bytes, char *out, size_t cap) {
 if(!out||!cap)return;
 size_t at=0;
 for(uint32_t i=0;p&&i<=bytes&&bytes-i>=2;i+=2){
  uint32_t c=(uint32_t)p[i]<<8|p[i+1];
  if(!c)break;
  if(i==0&&c==0xfeff)continue;
  if(c>=0xd800&&c<=0xdbff){
   if(bytes-i<4)break;
   uint32_t lo=(uint32_t)p[i+2]<<8|p[i+3];if(lo<0xdc00||lo>0xdfff)break;
   c=0x10000+((c-0xd800)<<10)+(lo-0xdc00);i+=2;
  }else if(c>=0xdc00&&c<=0xdfff)break;
  char b[4];size_t n=0;
  if(c<0x80)b[n++]=(char)c;
  else if(c<0x800){b[n++]=(char)(0xc0|(c>>6));b[n++]=(char)(0x80|(c&63));}
  else if(c<0x10000){b[n++]=(char)(0xe0|(c>>12));b[n++]=(char)(0x80|((c>>6)&63));b[n++]=(char)(0x80|(c&63));}
  else{b[n++]=(char)(0xf0|(c>>18));b[n++]=(char)(0x80|((c>>12)&63));b[n++]=(char)(0x80|((c>>6)&63));b[n++]=(char)(0x80|(c&63));}
  if(at+n+1>cap)break;
  memcpy(out+at,b,n);at+=n;
 }
 out[at]=0;
}
/* Rekordbox / XDJ-XZ 8-colour memory cue palette for PCP2 byte 0x1c (color_id 1..8):
   1 Pink, 2 Red, 3 Orange, 4 Yellow, 5 Green, 6 Aqua, 7 Blue, 8 Purple; 0 = uncoloured. */
static uint32_t memory_color_rgb(uint8_t color_id) {
 static const uint32_t rgb[9]={0,0xff3c78,0xe62828,0xff8c1a,0xffdc28,0x28e028,0x20c8ff,0x2050ff,0x9b3cff};
 return color_id<9?rgb[color_id]:0;
}
static void sort_shana_cues(struct xz_shana_cue *out, int count) {
 for(int i=1;i<count;i++){struct xz_shana_cue c=out[i];int j=i-1;while(j>=0&&out[j].ms>c.ms){out[j+1]=out[j];j--;}out[j+1]=c;}
}
int xz_shana_cue_list_ext_buf(const uint8_t *f, size_t n, struct xz_shana_cue *out, int cap) {
 if(!f||!out||cap<=0)return -1;
 int count=-1;
 if(n>=12&&!memcmp(f,"PMAI",4)){
  size_t max_n=n>UINT32_MAX?UINT32_MAX:n;
  uint32_t at=be32(f+4),length=be32(f+8);if(length>max_n)length=(uint32_t)max_n;
  while(at>=12&&(uint64_t)at+12<=length){
   uint32_t head=be32(f+at+4),total=be32(f+at+8);
   if(head<12||total<head||total>length-at)break;
   if(!memcmp(f+at,"PCO2",4)&&head>=20&&be32(f+at+12)==0){
    if(count<0)count=0;
    for(uint32_t e=at+head;(uint64_t)e+40<=(uint64_t)at+total;){
     uint32_t eh=be32(f+e+4),et=be32(f+e+8);
     if(memcmp(f+e,"PCP2",4)||eh<16||et<eh||et<40||et>at+total-e)break;
     uint32_t hot=be32(f+e+12),ms=be32(f+e+20),end=be32(f+e+24);uint8_t type=f[e+16];
     uint32_t clen=et>=44?be32(f+e+40):0;
     if(!hot&&(type==1||type==2)&&ms<=INT32_MAX&&count<cap){
      struct xz_shana_cue *c=&out[count];memset(c,0,sizeof *c);
      c->loop=type==2&&end!=0xffffffffu&&end>ms&&end<=INT32_MAX;c->ms=(int32_t)ms;c->end_ms=c->loop?(int32_t)end:(int32_t)ms;
      if(et>=44&&clen&&clen<=et-44)utf16be(f+e+44,clen,c->comment,sizeof c->comment);
      if(et>=44&&clen<=et-44&&(uint64_t)44+clen+4<=et){const uint8_t *k=f+e+44+clen;if(k[0])c->rgb=(uint32_t)k[1]<<16|(uint32_t)k[2]<<8|k[3];}
      if(!c->rgb)c->rgb=memory_color_rgb(f[e+28]);
      count++;
     }
     e+=et;
    }
   }
   at+=total;
  }
 }
 if(count>1)sort_shana_cues(out,count);
 return count;
}
int xz_shana_cue_list_dat_buf(const uint8_t *f, size_t n, struct xz_shana_cue *out, int cap) {
 if(!f||!out||cap<=0)return -1;
 int count=-1;
 if(n>=12&&!memcmp(f,"PMAI",4)){
  size_t max_n=n>UINT32_MAX?UINT32_MAX:n;
  uint32_t at=be32(f+4),length=be32(f+8);if(length>max_n)length=(uint32_t)max_n;
  while(at>=12&&(uint64_t)at+12<=length){
   uint32_t head=be32(f+at+4),total=be32(f+at+8);
   if(head<12||total<head||total>length-at)break;
   if(!memcmp(f+at,"PCOB",4)&&head>=24&&be32(f+at+12)==0){
    if(count<0)count=0;
    for(uint32_t e=at+head;(uint64_t)e+40<=(uint64_t)at+total;){
     uint32_t eh=be32(f+e+4),et=be32(f+e+8);
     if(memcmp(f+e,"PCPT",4)||eh<28||et<eh||et>at+total-e||et<40)break;
     uint32_t hot=be32(f+e+12),ms=be32(f+e+32),end=be32(f+e+36);uint8_t type=f[e+28];
     if(!hot&&(type==1||type==2)&&ms<=INT32_MAX&&count<cap){
      struct xz_shana_cue *c=&out[count];memset(c,0,sizeof *c);
      c->loop=type==2&&end!=0xffffffffu&&end>ms&&end<=INT32_MAX;c->ms=(int32_t)ms;c->end_ms=c->loop?(int32_t)end:(int32_t)ms;
      count++;
     }
     e+=et;
    }
   }
   at+=total;
  }
 }
 if(count>1)sort_shana_cues(out,count);
 return count;
}
int xz_shana_active_loop_buf(const uint8_t *f, size_t n, struct xz_shana_cue *out) {
 int found=0;
 if(!f||!out)return 0;
 if(n>=12&&!memcmp(f,"PMAI",4)){
  size_t max_n=n>UINT32_MAX?UINT32_MAX:n;
  uint32_t length=be32(f+8);if(length>max_n)length=(uint32_t)max_n;
  for(uint32_t at=be32(f+4);at>=12&&(uint64_t)at+12<=length&&!found;){
   uint32_t head=be32(f+at+4),total=be32(f+at+8);
   if(head<12||total<head||total>length-at)break;
   if(!memcmp(f+at,"PCOB",4)&&head>=24&&!be32(f+at+12)){
    for(uint32_t e=at+head;(uint64_t)e+40<=(uint64_t)at+total;){
     uint32_t eh=be32(f+e+4),et=be32(f+e+8);
     if(memcmp(f+e,"PCPT",4)||eh<28||et<eh||et<40||et>at+total-e)break;
     uint32_t ms=be32(f+e+32),end=be32(f+e+36);
     /* Public crate-digger ANLZ schema: PCPT status 4 denotes an active loop. */
     if(!be32(f+e+12)&&be32(f+e+16)==4&&f[e+28]==2&&ms<end&&end<=INT32_MAX){
      memset(out,0,sizeof *out);out->ms=(int32_t)ms;out->end_ms=(int32_t)end;out->loop=1;found=1;break;
     }
     e+=et;
    }
   }
   at+=total;
  }
 }
 return found;
}
int xz_shana_memory_cues_buf(const uint8_t *f, size_t n, struct xz_shell_cue out[XZ_SHELL_MEMORY_CUES]) {
 if(!f||!out)return -1;
 int count=-1;
 if(n>=12&&!memcmp(f,"PMAI",4)){
  size_t max_n=n>UINT32_MAX?UINT32_MAX:n;
  uint32_t at=be32(f+4),length=be32(f+8);if(length>max_n)length=(uint32_t)max_n;
  while(at>=12&&(uint64_t)at+12<=length){
   uint32_t head=be32(f+at+4),total=be32(f+at+8);
   if(head<12||total<head||total>length-at)break;
   if(!memcmp(f+at,"PCOB",4)&&head>=24&&be32(f+at+12)==0){
    if(count<0)count=0;
    for(uint32_t e=at+head;(uint64_t)e+40<=(uint64_t)at+total;){
     uint32_t eh=be32(f+e+4),et=be32(f+e+8);
     if(memcmp(f+e,"PCPT",4)||eh<28||et<eh||et>at+total-e||et<40)break;
     uint32_t hot=be32(f+e+12),ms=be32(f+e+32),end=be32(f+e+36);uint8_t type=f[e+28];
     if(!hot&&(type==1||type==2)&&ms<=INT32_MAX&&count<XZ_SHELL_MEMORY_CUES){
      out[count]=(struct xz_shell_cue){.set=1,.ms=(int32_t)ms,.rgb=0,.is_loop=type==2&&end!=0xffffffffu&&end>ms};
      count++;
     }
     e+=et;
    }
   }
   at+=total;
  }
 }
 /* Sorted by time: the stock list order and what the lane expects. */
 for(int i=1;i<count;i++){struct xz_shell_cue c=out[i];int j=i-1;while(j>=0&&out[j].ms>c.ms){out[j+1]=out[j];j--;}out[j+1]=c;}
 return count;
}
static int cue_list_ext(const char *dir, struct xz_shana_cue *out, int cap) {
 char path[PATH_CAP];size_t n=0;
 if(analysis_file(path,sizeof path,dir,"EXT"))return -1;
 uint8_t *f=read_all(path,ANALYSIS_CAP,&n);
 if(!f)return -1;
 int count=xz_shana_cue_list_ext_buf(f,n,out,cap);
 free(f);
 return count;
}
int xz_shana_active_loop(const char *dir,struct xz_shana_cue *out){
 char path[PATH_CAP];size_t n=0;
 if(!dir||!out||analysis_file(path,sizeof path,dir,"DAT"))return 0;
 uint8_t *f=read_all(path,ANALYSIS_CAP,&n);if(!f)return 0;
 int found=xz_shana_active_loop_buf(f,n,out);
 free(f);return found;
}
int xz_shana_cue_list(const char *dir, struct xz_shana_cue *out, int cap) {
 if(cap<0||(cap>0&&!out))return -1;
 int count=cue_list_ext(dir,out,cap);
 if(count<0){
  /* The DAT's memory list: times and loop ends, no comments or colours. */
  char path[PATH_CAP];size_t n=0;
  if(analysis_file(path,sizeof path,dir,"DAT"))return -1;
  uint8_t *f=read_all(path,ANALYSIS_CAP,&n);
  if(!f)return -1;
  count=xz_shana_cue_list_dat_buf(f,n,out,cap);
  free(f);
 }
 return count;
}
uint64_t xz_shana_cue_signature(const char *dir) {
 static const char *const ext[2]={"DAT","EXT"};uint64_t h=0;int any=0;
 for(int i=0;i<2;i++){
  char path[PATH_CAP];struct stat st;
  if(analysis_file(path,sizeof path,dir,ext[i])||stat(path,&st)){h=mix(h,(uint64_t)i+1);continue;}
  any=1;h=mix(h,(uint64_t)st.st_ino);h=mix(h,(uint64_t)st.st_size);
  h=mix(h,(uint64_t)st.st_mtime);h=mix(h,(uint64_t)st.st_ctime);
#ifdef __linux__ /* the player; the Windows host build has whole seconds only */
  h=mix(h,(uint64_t)st.st_mtim.tv_nsec);h=mix(h,(uint64_t)st.st_ctim.tv_nsec);
#endif
 }
 return any?(h?h:1):0;
}
int xz_shana_memory_cues(const char *dir, struct xz_shell_cue out[XZ_SHELL_MEMORY_CUES]) {
 if(!out)return -1;
 struct xz_shana_cue list[XZ_SHELL_MEMORY_CUES];
 int count=xz_shana_cue_list(dir,list,XZ_SHELL_MEMORY_CUES);
 if(count<0)return -1;
 for(int i=0;i<count;i++){
  memset(&out[i],0,sizeof out[i]);
  out[i].set=1;out[i].ms=list[i].ms;out[i].rgb=list[i].rgb;out[i].is_loop=list[i].loop;
  xz_shell_cue_copy_comment(out[i].comment,sizeof out[i].comment,list[i].comment);
 }
 return count;
}
/* ---- hot cue names ---- */
/* One PCO2 section of n bytes from its four letters. Returns the names it gave, -1 when it is not the hot cue list. The
   first entry of a pad counts, as the pads' own loader has it (anlz_extra.c). */
static int hot_names_of(const uint8_t *tag, size_t n, struct xz_shell_hot_name out[XZ_SHELL_HOT_CUES], unsigned *seen) {
 if(n<20||memcmp(tag,"PCO2",4))return -1;
 uint32_t head=be32(tag+4);
 if(head<20||head>n||be32(tag+12)!=1)return -1;
 int named=0;
 for(size_t e=head;n-e>=44;){
  uint32_t eh=be32(tag+e+4),et=be32(tag+e+8);
  if(memcmp(tag+e,"PCP2",4)||eh<16||et<eh||et<44||et>n-e)break;
  uint32_t hot=be32(tag+e+12),ms=be32(tag+e+20),clen=be32(tag+e+40);uint8_t type=tag[e+16];
  if(hot>=1&&hot<=XZ_SHELL_HOT_CUES&&(type==1||type==2)&&ms<=INT32_MAX&&!((*seen>>(hot-1))&1u)){
   struct xz_shell_hot_name *o=&out[hot-1];*seen|=1u<<(hot-1);
   o->ms=(int32_t)ms;
   if(clen&&clen<=et-44)utf16be(tag+e+44,clen,o->text,sizeof o->text);
   named+=o->text[0]!=0;
  }
  e+=et;
 }
 return named;
}
int xz_shana_hot_names_buf(const uint8_t *f, size_t n, struct xz_shell_hot_name out[XZ_SHELL_HOT_CUES]) {
 if(!out)return -1;
 memset(out,0,sizeof *out*XZ_SHELL_HOT_CUES);
 if(!f||n<12||memcmp(f,"PMAI",4))return -1;
 int count=-1;unsigned seen=0;
 uint32_t at=be32(f+4),length=be32(f+8);if(length>n)length=(uint32_t)n;
 while(at>=12&&(uint64_t)at+12<=length){
  uint32_t head=be32(f+at+4),total=be32(f+at+8);
  if(head<12||total<head||total>length-at)break;
  int got=hot_names_of(f+at,total,out,&seen);
  if(got>=0)count=(count<0?0:count)+got;
  at+=total;
 }
 return count;
}
#define HOT_LIST_CAP (1u<<20) /* a cue list is a few KB */
int xz_shana_hot_names(const char *dir, struct xz_shell_hot_name out[XZ_SHELL_HOT_CUES]) {
 if(!out)return -1;
 memset(out,0,sizeof *out*XZ_SHELL_HOT_CUES);
 char path[PATH_CAP];uint8_t head[12];int count=-1;unsigned seen=0;
 if(!dir||analysis_file(path,sizeof path,dir,"EXT"))return -1;
 FILE *f=fopen(path,"rb");if(!f)return -1;
 if(fread(head,1,sizeof head,f)==sizeof head&&!memcmp(head,"PMAI",4)){
  uint32_t at=be32(head+4),length=be32(head+8);
  while(at>=12&&length<=INT32_MAX&&(uint64_t)at+12<=length){
   if(fseek(f,(long)at,SEEK_SET)||fread(head,1,sizeof head,f)!=sizeof head)break;
   uint32_t h=be32(head+4),total=be32(head+8);
   if(h<12||total<h||total>length-at)break;
   if(!memcmp(head,"PCO2",4)&&total<=HOT_LIST_CAP){
    uint8_t *tag=malloc(total);
    if(!tag)break;
    memcpy(tag,head,sizeof head);
    if(fread(tag+sizeof head,1,total-sizeof head,f)==total-sizeof head){
     int got=hot_names_of(tag,total,out,&seen);
     if(got>=0)count=(count<0?0:count)+got;
    }
    free(tag);
   }
   at+=total;
  }
 }
 fclose(f);return count;
}
