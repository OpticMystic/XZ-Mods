/* SPDX-License-Identifier: MIT */
/* GitHub #8: time MODERN's real library open (xz_shlib_open, the runtime's 3 MiB arena) and every list a
   browser user can ask for (each BROWSE category, the TRACK list in every sort column, an artist's tracks,
   FOLDER, SEARCH) on one export; print the reader's name-cache misses and the bytes the open holds.
   Built against any shell_library.c (-DLIBRARY_C="path"), so the same program measures before and after.
   Usage: bench-library-open EXPORT [repeat]   (no writes; reads only EXPORT) */
#define _GNU_SOURCE
#ifndef LIBRARY_C
#define LIBRARY_C "../shell_library.c"
#endif
#include LIBRARY_C
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __linux__
#include <sched.h>
#include <unistd.h>
#endif

static double now_ms(void) { struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e3+t.tv_nsec/1e6; }
static size_t cache_bytes(const struct xz_shlib *L) {
#ifdef XZ_SHLIB_LOOKUP_SIZED
 return L->lookup_cache?L->lookup_bytes:0;
#else
 return L->lookup_cache?256u*1024u:0;
#endif
}
static int max_lists,lists_done;
static int build(struct xz_shlib *L, const char *what, struct xz_shlib_request *r, double *total) {
 if(lists_done++>=max_lists)return 0;
 struct xz_shlib_list *l=NULL;double t=now_ms();
 int rc=xz_shlib_build(L,r,&l);double took=now_ms()-t;*total+=took;
 pdb_stats s=pdb_get_stats(L->db);
 /* The rows, their kind and the level/folder names, hashed: two builds of the reader list the same rows in the
    same order when the hashes agree. */
 uint32_t h=2166136261u;
 #define MIX(v) do{uint32_t v_=(uint32_t)(v);for(int b_=0;b_<4;b_++){h^=(v_>>(8*b_))&255u;h*=16777619u;}}while(0)
 for(int32_t i=0;l&&i<l->total;i++){
  MIX(l->kind[i]);MIX(l->id[i]);
  if(l->kind[i]==XZ_SHELL_ROW_FOLDER)for(const char *c=l->names+l->name[i];*c;c++)MIX((unsigned char)*c);
 }
 if(l)for(const char *c=l->names+l->level_name;*c;c++)MIX((unsigned char)*c);
 #undef MIX
 printf("list %-18s %s rows=%-6d %8.1f ms arena=%zu KiB misses=%llu hash=%08x\n",what,rc?"FAIL":"ok  ",l?l->total:0,took,
        L->arena_size>>10,(unsigned long long)s.cache_misses,h);
 xz_shlib_list_free(l);
 return rc;
}
int main(int argc, char **argv) {
 if(argc<2){fprintf(stderr,"usage: %s EXPORT [repeat]\n",argv[0]);return 2;}
 setvbuf(stdout,NULL,_IOLBF,0);
#ifdef __linux__
 /* BENCH_WORKER=1: the shell worker's placement (xz_thread.c: cores 0 and 2, normal priority). */
 if(getenv("BENCH_ALARM"))alarm((unsigned)atoi(getenv("BENCH_ALARM"))); /* never left running on the unit */
 if(getenv("BENCH_WORKER")){cpu_set_t c;CPU_ZERO(&c);CPU_SET(0,&c);CPU_SET(2,&c);
  printf("worker placement: cores 0+2 %s\n",sched_setaffinity(0,sizeof c,&c)?"FAILED":"ok");}
#endif
 int repeat=argc>2?atoi(argv[2]):1,failed=0;
 max_lists=argc>3?atoi(argv[3]):1000; /* the old reader takes as long per list as per open: stop after a few */
 for(int pass=0;pass<repeat;pass++){
  struct xz_shlib *L=NULL;double t=now_ms();
  if(xz_shlib_open(argv[1],(size_t)(argc>4?atoi(argv[4]):3)<<20,&L)||!L){printf("open FAIL after %.1f ms\n",now_ms()-t);return 1;}
  double open_ms=now_ms()-t;
  pdb_stats s=pdb_get_stats(L->db);
  size_t tracks=(size_t)L->cap*sizeof *L->tracks,nodes=(size_t)(L->playlist_cap+L->history_cap)*sizeof(struct node);
  size_t image=L->image?(size_t)L->size:0,walk=0,peak_image=image,cache_peak=cache_bytes(L);
#ifdef XZ_SHLIB_HELD_PAGES
  image+=(size_t)L->held_count*L->page_size;walk=(size_t)L->walk_cap*4u;
  if(L->held)peak_image=(size_t)L->size;
  cache_peak=L->lookup_bytes;
#endif
  size_t held=image+L->arena_size+cache_bytes(L)+L->text_cap+tracks+nodes+walk;
  printf("open %u tracks %.1f ms misses=%llu hits=%llu corrupt_pages=%llu image=%zu arena=%zu cache=%zu text=%zu rows=%zu nodes=%zu walk=%zu held=%zu peak_image=%zu cache_peak=%zu\n",
         xz_shlib_track_count(L),open_ms,(unsigned long long)s.cache_misses,(unsigned long long)s.cache_hits,
         (unsigned long long)s.corrupt_pages,image,L->arena_size,cache_bytes(L),L->text_cap,tracks,nodes,walk,held,peak_image,cache_peak);
  double lists=0;
  static const struct { enum xz_shell_browse_category c; const char *name; } cats[]={
   {XZ_SHELL_CAT_TRACK,"TRACK"},{XZ_SHELL_CAT_ARTIST,"ARTIST"},{XZ_SHELL_CAT_ALBUM,"ALBUM"},{XZ_SHELL_CAT_GENRE,"GENRE"},
   {XZ_SHELL_CAT_KEY,"KEY"},{XZ_SHELL_CAT_BPM,"BPM"},{XZ_SHELL_CAT_RATING,"RATING"},{XZ_SHELL_CAT_COLOR,"COLOR"},
   {XZ_SHELL_CAT_FOLDER,"FOLDER"},{XZ_SHELL_CAT_PLAYLIST,"PLAYLIST"},{XZ_SHELL_CAT_HISTORY,"HISTORY"}};
  for(size_t i=0;i<sizeof cats/sizeof *cats;i++){
   struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=cats[i].c;
   failed+=build(L,cats[i].name,&r,&lists)!=0;
  }
  /* A playlist's and a history session's tracks (read from the export's entry pages). */
  for(uint32_t i=0;i<L->playlist_count;i++)if(!L->playlists[i].folder){
   struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=XZ_SHELL_CAT_PLAYLIST;r.depth=1;r.path[0]=L->playlists[i].id;
   failed+=build(L,"PLAYLIST>tracks",&r,&lists)!=0;break;
  }
  if(L->history_count){
   struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=XZ_SHELL_CAT_HISTORY;r.depth=1;r.path[0]=L->history[L->history_count-1].id;
   failed+=build(L,"HISTORY>tracks",&r,&lists)!=0;
  }
  /* An artist's tracks (the group of the first track that has one). */
  for(uint32_t i=0;i<L->count;i++)if(L->tracks[i].artist_id){
   struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=XZ_SHELL_CAT_ARTIST;r.depth=1;r.path[0]=L->tracks[i].artist_id;
   failed+=build(L,"ARTIST>tracks",&r,&lists)!=0;break;
  }
  static const struct { enum xz_shell_browse_column c; const char *name; } cols[]={
   {XZ_SHELL_COL_ARTIST,"TRACK by ARTIST"},{XZ_SHELL_COL_BPM,"TRACK by BPM"},{XZ_SHELL_COL_KEY,"TRACK by KEY"},
   {XZ_SHELL_COL_RATING,"TRACK by RATING"},{XZ_SHELL_COL_COLOR,"TRACK by COLOR"},{XZ_SHELL_COL_TIME,"TRACK by TIME"},
   {XZ_SHELL_COL_ALBUM,"TRACK by ALBUM"},{XZ_SHELL_COL_GENRE,"TRACK by GENRE"},{XZ_SHELL_COL_DATE_ADDED,"TRACK by DATE"},
   {XZ_SHELL_COL_NUMBER,"TRACK desc"}};
  for(size_t i=0;i<sizeof cols/sizeof *cols;i++){
   struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=XZ_SHELL_CAT_TRACK;
   r.sort_set=1;r.sort_column=cols[i].c;r.sort_descending=cols[i].c==XZ_SHELL_COL_NUMBER;
   failed+=build(L,cols[i].name,&r,&lists)!=0;
  }
  {struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_SEARCH;r.category=XZ_SHELL_CAT_TRACK;
   snprintf(r.query,sizeof r.query,"night");failed+=build(L,"SEARCH night",&r,&lists)!=0;}
  /* Defect 4: a track without an artist must read empty. */
  uint32_t blank=0,blank_wrong=0;
  for(uint32_t i=0;i<L->count;i++)if(!L->tracks[i].artist_id){blank++;if(*xz_shlib_text(L,L->tracks[i].artist))blank_wrong++;}
  printf("no-artist tracks %u, showing a name %u\n",blank,blank_wrong);
  printf("TOTAL open %.1f ms + lists %.1f ms = %.1f ms; arena after %zu KiB\n",open_ms,lists,open_ms+lists,L->arena_size>>10);
  xz_shlib_free(L);
 }
 printf("RESULT %d failed lists\n",failed);
 return failed?1:0;
}
