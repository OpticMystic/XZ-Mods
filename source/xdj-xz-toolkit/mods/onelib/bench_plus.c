/* SPDX-License-Identifier: MIT */
/* Device Library Plus on the XZ's CPU: what MODERN's opener does for one stick, step by step, timed. Reads only.
     bench-plus ROOT [lists]     ROOT holds PIONEER/rekordbox/export.pdb and/or exportLibrary.db (+ -wal)
   Prints: the export's open as r175 does it (the runtime's 1 MiB arena), the key derivation, the Plus read with a
   fresh key and again with the key cached, the check (Plus tracks the export lacks), the merged library's build (the
   export opened again + the merge) or the Plus-only open, the heap after each step, the process's peak memory, and
   with "lists" a few lists on the result. Cores 0 and 2, normal priority, as the opener threads. */
#define _GNU_SOURCE
#include "../shell_library.h"
#include "onelib.h"
#include <malloc.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static double now_ms(void) { struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e3+t.tv_nsec/1e6; }
static long heap_kib(void) { struct mallinfo m=mallinfo();return (long)((unsigned)m.uordblks+(unsigned)m.hblkhd)/1024; }
static long status_kib(const char *key) {
 FILE *f=fopen("/proc/self/status","r");char line[256];long v=-1;size_t n=strlen(key);
 while(f&&fgets(line,sizeof line,f))if(!strncmp(line,key,n)){v=atol(line+n);break;}
 if(f)fclose(f);return v;
}
static void lists(struct xz_shlib *L, const char *label) {
 static const struct { enum xz_shell_browse_category c; const char *name; } cats[]={{XZ_SHELL_CAT_TRACK,"TRACK"},
  {XZ_SHELL_CAT_ARTIST,"ARTIST"},{XZ_SHELL_CAT_GENRE,"GENRE"},{XZ_SHELL_CAT_PLAYLIST,"PLAYLIST"},{XZ_SHELL_CAT_FOLDER,"FOLDER"}};
 for(size_t k=0;k<sizeof cats/sizeof *cats;k++){
  struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=cats[k].c;
  struct xz_shlib_list *l=NULL;double t=now_ms();int rc=xz_shlib_build(L,&r,&l);
  printf("list %s %-8s rows=%-6d %7.1f ms%s\n",label,cats[k].name,l?(int)l->total:0,now_ms()-t,rc?" FAIL":"");
  xz_shlib_list_free(l);
 }
 struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_SEARCH;r.category=XZ_SHELL_CAT_TRACK;snprintf(r.query,sizeof r.query,"Night");
 struct xz_shlib_list *l=NULL;double t=now_ms();xz_shlib_build(L,&r,&l);
 printf("list %s SEARCH   rows=%-6d %7.1f ms\n",label,l?(int)l->total:0,now_ms()-t);xz_shlib_list_free(l);
}
int main(int argc, char **argv) {
 if(argc<2){fprintf(stderr,"usage: bench-plus ROOT [lists]\n");return 2;}
 int want_lists=argc>2&&!strcmp(argv[2],"lists");
 if(argc>2&&!strcmp(argv[2],"ids")){
  /* Row ids only (no titles): two export rows and two rows only in Plus, of the merged library, for unit tests. */
  char pdb[1200],plus[1200];snprintf(pdb,sizeof pdb,"%s/PIONEER/rekordbox/export.pdb",argv[1]);snprintf(plus,sizeof plus,"%s/PIONEER/rekordbox/exportLibrary.db",argv[1]);
  struct xz_shlib *L=NULL;struct xz_shlib_plus *P=NULL;
  if(xz_shlib_open(pdb,(size_t)1u<<20,&L)||xz_shlib_plus_read(plus,NULL,&P,NULL)||xz_shlib_merge_plus(L,P))return 1;
  /* "ids [N]": N export rows and N Plus-only rows (default 2), each Plus row with its file extension; then the Plus-only
     rows counted by extension. Extensions only: never a title or a name. */
  int want=argc>3?atoi(argv[3]):2,e=0,q=0;
  static const char *exts[]={"mp3","m4a","aac","mp4","wav","flac","aif","aiff","alac","ogg","other"};enum{NEXT=11};
  unsigned by_ext[NEXT]={0};
  for(uint32_t i=0;i<xz_shlib_track_count(L);i++){
   const struct xz_shlib_track *t=xz_shlib_track_at(L,i);
   const char *path=xz_shlib_text(L,t->file_path),*dot=strrchr(path,'.');char ext[8]="other";
   if(dot&&strlen(dot+1)<sizeof ext){snprintf(ext,sizeof ext,"%s",dot+1);for(char *c=ext;*c;c++)if(*c>='A'&&*c<='Z')*c=(char)(*c+32);}
   int k=NEXT-1;for(int j=0;j<NEXT-1;j++)if(!strcmp(ext,exts[j]))k=j;
   if(t->id<XZ_SHLIB_PLUS_BASE&&e<want&&t->duration_ms>60000){printf("export_id %u ext %s\n",t->id,exts[k]);e++;}
   if(t->id>=XZ_SHLIB_PLUS_BASE){
    by_ext[k]++;
    if(t->duration_ms>60000&&(q<want||(by_ext[k]<=2&&q<want+12))){
     printf("plus_id %u ext %s analysis %d ms %u\n",t->id,exts[k],xz_shlib_text(L,t->analysis_path)[0]!=0,t->duration_ms);q++;
    }
   }
  }
  for(int j=0;j<NEXT;j++)if(by_ext[j])printf("plus_ext %s %u\n",exts[j],by_ext[j]);
  /* "ids N ROW": also ROW's analysis file (the stick's USBANLZ folder names only: hashes, no titles). */
  for(int k=4;k<argc;k++){const struct xz_shlib_track *t=xz_shlib_track(L,(uint32_t)strtoul(argv[k],NULL,10));
   printf("anlz %s %s\n",argv[k],t?xz_shlib_text(L,t->analysis_path):"-");
   /* the file's MP4 sample entry (mp4a = AAC, alac = Apple Lossless) and its size: codec words only, never the name */
   if(t){char p[2400];snprintf(p,sizeof p,"%s%s",argv[1],xz_shlib_text(L,t->file_path));FILE *f=fopen(p,"rb");
    const char *codec="-";long size=-1;
    if(f){static unsigned char b[4u<<20];size_t n=fread(b,1,sizeof b,f);fseek(f,0,SEEK_END);size=ftell(f);fclose(f);
     for(size_t i=0;i+4<=n;i++){if(!memcmp(b+i,"alac",4)){codec="alac";break;}if(!memcmp(b+i,"mp4a",4)){codec="mp4a";break;}}}
    printf("file %s codec %s size %ld path_chars %zu\n",argv[k],codec,size,strlen(xz_shlib_text(L,t->file_path)));}}
  printf("tracks %u plus_rows %u\n",xz_shlib_track_count(L),xz_shlib_plus_count(L));
  return 0;
 }
 cpu_set_t cores;CPU_ZERO(&cores);CPU_SET(0,&cores);CPU_SET(2,&cores);sched_setaffinity(0,sizeof cores,&cores);
 char pdb[1200],plus[1200];struct stat st;
 snprintf(pdb,sizeof pdb,"%s/PIONEER/rekordbox/export.pdb",argv[1]);snprintf(plus,sizeof plus,"%s/PIONEER/rekordbox/exportLibrary.db",argv[1]);
 int have_pdb=!stat(pdb,&st),have_plus=!stat(plus,&st);
 long h0=heap_kib();
 if(!have_pdb){
  struct xz_shlib *L=NULL;struct xz_shlib_plus_info info;double t=now_ms();
  int rc=xz_shlib_open_plus(plus,NULL,&L,&info);
  printf("plus_only_open rc=%d %.1f ms kdf=%u ms tracks=%u pages_read=%u heap=%ld KiB\n",rc,now_ms()-t,info.kdf_ms,xz_shlib_track_count(L),info.pages_read,heap_kib()-h0);
  if(want_lists&&L)lists(L,"plus");
  xz_shlib_free(L);
  printf("peak VmHWM=%ld KiB\n",status_kib("VmHWM:"));
  return rc?1:0;
 }
 double t=now_ms();struct xz_shlib *A=NULL;
 int rc=xz_shlib_open(pdb,(size_t)1u<<20,&A);
 double open_ms=now_ms()-t;long hA=heap_kib()-h0;
 printf("export_open rc=%d %.1f ms tracks=%u heap=%ld KiB\n",rc,open_ms,xz_shlib_track_count(A),hA);
 if(rc)return 1;
 if(want_lists)lists(A,"export");
 if(!have_plus){printf("no Device Library Plus\npeak VmHWM=%ld KiB\n",status_kib("VmHWM:"));xz_shlib_free(A);return 0;}
 t=now_ms();uint64_t *hashes=NULL;uint32_t n=0;uint64_t digest=xz_shlib_path_digest(A);xz_shlib_path_hashes(A,&hashes,&n);
 printf("hashes %.1f ms (%u files, %zu KiB)\n",now_ms()-t,n,(size_t)n*8/1024);
 for(int pass=0;pass<2;pass++){
  struct xz_shlib_plus *P=NULL;struct xz_shlib_plus_info info;long hb=heap_kib();t=now_ms();
  rc=xz_shlib_plus_read(plus,NULL,&P,&info);double read_ms=now_ms()-t;
  printf("plus_read%s rc=%d %.1f ms kdf=%u ms (cached %d) tracks=%u playlists=%u pages_read=%u heap=%ld KiB\n",pass?"_again":"",rc,read_ms,
         info.kdf_ms,info.key_cached,info.tracks,info.playlists,info.pages_read,heap_kib()-hb);
  if(rc){xz_shlib_free(A);free(hashes);return 1;}
  t=now_ms();uint32_t missing=xz_shlib_plus_missing_hashes(P,hashes,n);
  printf("check %.1f ms missing=%u\n",now_ms()-t,missing);
  if(pass==1&&missing){
   long hm=heap_kib();t=now_ms();struct xz_shlib *M=NULL;
   rc=xz_shlib_open(pdb,(size_t)1u<<20,&M);double reopen=now_ms()-t;
   long hr=heap_kib()-hm;
   int same=M&&xz_shlib_path_digest(M)==digest;t=now_ms();
   int mrc=M&&same?xz_shlib_merge_plus(M,P):-1;double merge=now_ms()-t;
   printf("merged rc=%d reopen %.1f ms merge %.1f ms tracks=%u plus_rows=%u export_library_heap=%ld KiB merged_library_heap=%ld KiB\n",rc||mrc,reopen,merge,
          xz_shlib_track_count(M),xz_shlib_plus_count(M),hr,heap_kib()-hm);
   if(want_lists&&M&&!mrc)lists(M,"merged");
   /* the stick plugged again: the export's open + the merge of the kept Plus tracks */
   xz_shlib_free(M);M=NULL;t=now_ms();
   rc=xz_shlib_open(pdb,(size_t)1u<<20,&M);double o2=now_ms()-t;t=now_ms();mrc=M?xz_shlib_merge_plus(M,P):-1;
   printf("replug open %.1f ms + merge from kept %.1f ms\n",o2,now_ms()-t);
   xz_shlib_free(M);
  }
  xz_shlib_plus_free(P);
 }
 free(hashes);xz_shlib_free(A);
 printf("peak VmHWM=%ld KiB\n",status_kib("VmHWM:"));
 return 0;
}
