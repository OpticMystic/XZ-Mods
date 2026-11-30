/* SPDX-License-Identifier: MIT */
/* GitHub #8: MODERN builds its lists from the track table it read at open. Every list must hold the rows, in the
   order, that the reader's own pdb_build_index and pdb_search give on the same export (the way the lists were
   built before). Usage: test-library-parity EXPORT */
#define _GNU_SOURCE
#include "../shell_library.h"
#include "../pdb/pdb.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NDEBUG
#error list parity requires assertions
#endif

static unsigned char *bytes;static size_t size;
static int read_memory(void *user, uint64_t offset, void *out, size_t length) {
 (void)user;if(offset>size||length>size-offset)return -1;memcpy(out,bytes+offset,length);return 0;
}
static struct xz_shlib_list *build(struct xz_shlib *L, enum xz_shell_screen screen, enum xz_shell_browse_category c, int depth, uint32_t group, const char *query) {
 struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=screen;r.category=c;r.depth=depth;r.path[0]=group;
 if(query)snprintf(r.query,sizeof r.query,"%s",query);
 struct xz_shlib_list *l=NULL;assert(!xz_shlib_build(L,&r,&l)&&l);return l;
}
int main(int argc, char **argv) {
 assert(argc==2);
 FILE *f=fopen(argv[1],"rb");assert(f);fseek(f,0,SEEK_END);size=(size_t)ftell(f);fseek(f,0,SEEK_SET);
 bytes=malloc(size);assert(bytes&&fread(bytes,1,size,f)==size);fclose(f);
 size_t arena_size=(size_t)64u<<20;void *arena=malloc(arena_size),*cache=malloc((size_t)8u<<20);
 pdb *d;assert(arena&&cache&&pdb_open(&d,read_memory,NULL,size,arena,arena_size)==PDB_OK);
 assert(pdb_set_lookup_cache(d,cache,(size_t)8u<<20)==PDB_OK);
 struct xz_shlib *L=NULL;assert(!xz_shlib_open(argv[1],(size_t)3u<<20,&L)&&L);
 static const struct { enum xz_shell_browse_category c; pdb_category p; const char *name; } cats[]={
  {XZ_SHELL_CAT_TRACK,PDB_TRACK,"TRACK"},{XZ_SHELL_CAT_ARTIST,PDB_ARTIST,"ARTIST"},{XZ_SHELL_CAT_ALBUM,PDB_ALBUM,"ALBUM"},
  {XZ_SHELL_CAT_GENRE,PDB_GENRE,"GENRE"},{XZ_SHELL_CAT_KEY,PDB_KEY,"KEY"},{XZ_SHELL_CAT_BPM,PDB_BPM,"BPM"},
  {XZ_SHELL_CAT_RATING,PDB_RATING,"RATING"},{XZ_SHELL_CAT_COLOR,PDB_COLOR,"COLOR"}};
 size_t mark=pdb_mark(d),checked=0;
 for(size_t k=0;k<sizeof cats/sizeof *cats;k++){
  pdb_reset(d,mark);pdb_index index;assert(pdb_build_index(d,cats[k].p,&index)==PDB_OK);
  struct xz_shlib_list *l=build(L,XZ_SHELL_BROWSE,cats[k].c,0,0,NULL);
  if(cats[k].c==XZ_SHELL_CAT_TRACK){
   assert((size_t)l->total==index.count);
   for(size_t i=0;i<index.count;i++)assert(l->kind[i]==XZ_SHELL_ROW_TRACK&&l->id[i]==index.entries[i].track_id);
   checked+=index.count;
  }else{
   /* The top level: one folder per group, in index order; then three groups' tracks. */
   size_t g=0;uint32_t groups[3]={0};size_t picked=0;
   for(size_t i=0;i<index.count;i++){
    if(i&&index.entries[i].group_id==index.entries[i-1].group_id)continue;
    assert(g<(size_t)l->total&&l->kind[g]==XZ_SHELL_ROW_FOLDER&&l->id[g]==index.entries[i].group_id);
    if(picked<3&&(g==0||g%7==3))groups[picked++]=index.entries[i].group_id;
    g++;
   }
   assert(g==(size_t)l->total);checked+=g;
   for(size_t p=0;p<picked;p++){
    struct xz_shlib_list *t=build(L,XZ_SHELL_BROWSE,cats[k].c,1,groups[p],NULL);size_t n=0;
    for(size_t i=0;i<index.count;i++)if(index.entries[i].group_id==groups[p]){assert(n<(size_t)t->total&&t->id[n]==index.entries[i].track_id);n++;}
    assert(n==(size_t)t->total);checked+=n;xz_shlib_list_free(t);
   }
  }
  printf("PASS %s: %d rows equal to pdb_build_index\n",cats[k].name,l->total);
  xz_shlib_list_free(l);
 }
 static const char *const queries[]={"night","Track 0","e","zzz-none","ARTIST","Été"};
 for(size_t q=0;q<sizeof queries/sizeof *queries;q++){
  pdb_reset(d,mark);const uint32_t *ids;size_t count;
  assert(pdb_search(d,(pdb_text){queries[q],strlen(queries[q])},&ids,&count)==PDB_OK);
  struct xz_shlib_list *l=build(L,XZ_SHELL_SEARCH,XZ_SHELL_CAT_TRACK,0,0,queries[q]);
  assert((size_t)l->total==count);
  for(size_t i=0;i<count;i++)assert(l->id[i]==ids[i]);
  checked+=count;xz_shlib_list_free(l);
 }
 printf("PASS SEARCH: %zu queries equal to pdb_search\n",sizeof queries/sizeof *queries);
 printf("RESULT list parity on %u tracks, %zu rows compared\n",xz_shlib_track_count(L),checked);
 xz_shlib_free(L);free(arena);free(cache);free(bytes);
 return 0;
}
