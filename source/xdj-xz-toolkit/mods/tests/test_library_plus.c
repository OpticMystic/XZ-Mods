/* SPDX-License-Identifier: MIT */
/* Device Library Plus in MODERN's library: a stick root in, the merged lists out as text for verify_library_plus.py
   (which checks them against the generator's own tracks). Usage: test-library-plus ROOT [--same-check]
   Lines: "COUNT n plus m", "TRACK id|title|path", "ARTIST name|tracks", "PL depth|kind|name|track titles...",
   "HIST name|titles...", "TAG category|name|tracks", "SEARCH query|n", "INFO id|...", "MISSING n". */
#define _GNU_SOURCE
#include "../shell_library.h"
#include "../onelib/onelib.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef NDEBUG
#error requires assertions
#endif

static struct xz_shlib_list *build(struct xz_shlib *L, enum xz_shell_screen screen, enum xz_shell_browse_category c, int depth,
                                   const uint32_t *path, const char *query) {
 struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=screen;r.category=c;r.depth=depth;
 for(int i=0;i<depth;i++)r.path[i]=path[i];
 if(query)snprintf(r.query,sizeof r.query,"%s",query);
 struct xz_shlib_list *l=NULL;assert(!xz_shlib_build(L,&r,&l)&&l);return l;
}
static const char *title(const struct xz_shlib *L, uint32_t id) { const struct xz_shlib_track *t=xz_shlib_track(L,id);assert(t);return xz_shlib_text(L,t->title); }
static void tree(struct xz_shlib *L, int history, uint32_t *path, int depth) {
 struct xz_shlib_list *l=build(L,XZ_SHELL_BROWSE,history?XZ_SHELL_CAT_HISTORY:XZ_SHELL_CAT_PLAYLIST,depth,path,NULL);
 for(int32_t i=0;i<l->total;i++){
  if(l->kind[i]!=XZ_SHELL_ROW_FOLDER)continue;
  uint32_t id=l->id[i];int folder=history?0:xz_shlib_playlist_is_folder(L,id);
  printf("%s %d|%s|%s",history?"HIST":"PL",depth,folder==1?"folder":"list",l->names+l->name[i]);
  if(folder!=1){
   path[depth]=id;
   struct xz_shlib_list *t=build(L,XZ_SHELL_BROWSE,history?XZ_SHELL_CAT_HISTORY:XZ_SHELL_CAT_PLAYLIST,depth+1,path,NULL);
   for(int32_t k=0;k<t->total;k++)printf("|%s",title(L,t->id[k]));
   if(!history){
    uint32_t *ids,n;assert(!xz_shlib_playlist_tracks(L,id,&ids,&n));
    assert(n==(uint32_t)t->total);for(uint32_t k=0;k<n;k++)assert(ids[k]==t->id[k]);free(ids);
   }
   xz_shlib_list_free(t);
  }
  printf("\n");
  if(folder==1&&depth+1<XZ_SHLIB_PATH_DEPTH){path[depth]=id;tree(L,history,path,depth+1);}
 }
 xz_shlib_list_free(l);
}
int main(int argc, char **argv) {
 assert(argc>=2);
 char pdb[1200],plus[1200];struct stat st;
 snprintf(pdb,sizeof pdb,"%s/PIONEER/rekordbox/export.pdb",argv[1]);
 snprintf(plus,sizeof plus,"%s/PIONEER/rekordbox/exportLibrary.db",argv[1]);
 struct xz_shlib *L=NULL;struct xz_shlib_plus_info info;
 int have_pdb=!stat(pdb,&st),have_plus=!stat(plus,&st);
 if(have_pdb){
  assert(!xz_shlib_open(pdb,(size_t)3u<<20,&L)&&L);
  uint64_t digest=xz_shlib_path_digest(L);
  if(have_plus){
   struct xz_shlib_plus *P=NULL;
   int rc=xz_shlib_plus_read(plus,NULL,&P,&info);
   printf("PLUSREAD %d %s tracks=%u\n",rc,xz_onelib_error_text(rc),info.tracks);
   if(!rc){
    uint32_t missing=xz_shlib_plus_missing(L,P);
    printf("MISSING %u\n",missing);
    if(missing||argc<3||strcmp(argv[2],"--same-check"))assert(!xz_shlib_merge_plus(L,P));
    xz_shlib_plus_free(P);
   }
  }
  /* the merge never changes the export's own rows */
  assert(xz_shlib_path_digest(L)==digest);
 }else{
  assert(have_plus);
  assert(!xz_shlib_open_plus(plus,NULL,&L,&info)&&L);
 }
 uint32_t n=xz_shlib_track_count(L);
 printf("COUNT %u plus %u\n",n,xz_shlib_plus_count(L));
 for(uint32_t i=0;i<n;i++){
  const struct xz_shlib_track *t=xz_shlib_track_at(L,i);
  if(i)assert(xz_shlib_track_at(L,i-1)->id<t->id);
  assert(xz_shlib_is_plus_id(t->id)==(t->id>=XZ_SHLIB_PLUS_BASE));
  printf("TRACK %u|%s|%s|%s|%s|%u|%u|%u|%s|%s\n",t->id,xz_shlib_text(L,t->title),xz_shlib_text(L,t->file_path),xz_shlib_text(L,t->artist),
   xz_shlib_text(L,t->key),t->bpm_x100,t->rating,t->color_id,xz_shlib_text(L,t->date_added),xz_shlib_text(L,t->comment));
  struct xz_shell_info_track info_row;assert(xz_shlib_info(L,t->id,XZ_SHELL_SRC_USB1,&info_row)==1&&info_row.track_id==(int32_t)t->id);
 }
 /* TRACK: each row once */
 struct xz_shlib_list *l=build(L,XZ_SHELL_BROWSE,XZ_SHELL_CAT_TRACK,0,NULL,NULL);
 assert((uint32_t)l->total==n);
 printf("TRACKLIST");for(int32_t i=0;i<l->total;i++)printf("|%s",title(L,l->id[i]));printf("\n");
 xz_shlib_list_free(l);
 static const struct { enum xz_shell_browse_category c; const char *name; } cats[]={{XZ_SHELL_CAT_ARTIST,"ARTIST"},
  {XZ_SHELL_CAT_ALBUM,"ALBUM"},{XZ_SHELL_CAT_GENRE,"GENRE"},{XZ_SHELL_CAT_KEY,"KEY"},{XZ_SHELL_CAT_COLOR,"COLOR"},{XZ_SHELL_CAT_RATING,"RATING"}};
 for(size_t k=0;k<sizeof cats/sizeof *cats;k++){
  l=build(L,XZ_SHELL_BROWSE,cats[k].c,0,NULL,NULL);uint32_t sum=0;
  for(int32_t i=0;i<l->total;i++){
   uint32_t g=l->id[i];struct xz_shlib_list *t=build(L,XZ_SHELL_BROWSE,cats[k].c,1,&g,NULL);
   printf("%s %s|%d\n",cats[k].name,l->names+l->name[i],(int)t->total);sum+=(uint32_t)t->total;xz_shlib_list_free(t);
  }
  assert(sum==n);
  xz_shlib_list_free(l);
 }
 uint32_t path[XZ_SHLIB_PATH_DEPTH]={0};
 tree(L,0,path,0);tree(L,1,path,0);
 for(uint32_t i=0;i<xz_shlib_tag_count(L);i++){
  const struct xz_shlib_tag *g=xz_shlib_tag_at(L,i);
  printf("TAG %u|%s|%u\n",g->category,xz_shlib_text(L,g->name),g->tracks);
 }
 /* the track filter over MY TAG: every tag's tracks found by keep() */
 for(uint32_t i=0;i<xz_shlib_tag_count(L);i++){
  struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=XZ_SHELL_CAT_TRACK;
  r.filter.on=1;r.filter.my_tag_count=1;r.filter.my_tags[0]=xz_shlib_tag_at(L,i)->id;
  struct xz_shlib_list *f=NULL;assert(!xz_shlib_build(L,&r,&f)&&f);
  assert((uint32_t)f->total==xz_shlib_tag_at(L,i)->tracks);xz_shlib_list_free(f);
 }
 static const char *const queries[]={"Track","00011","Night","zzzz"};
 for(size_t q=0;q<4;q++){l=build(L,XZ_SHELL_SEARCH,XZ_SHELL_CAT_TRACK,0,NULL,queries[q]);printf("SEARCH %s|%d\n",queries[q],(int)l->total);xz_shlib_list_free(l);}
 l=build(L,XZ_SHELL_BROWSE,XZ_SHELL_CAT_FOLDER,0,NULL,NULL);printf("FOLDER %d\n",(int)l->total);xz_shlib_list_free(l);
 xz_shlib_free(L);
 return 0;
}
