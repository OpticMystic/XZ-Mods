/* SPDX-License-Identifier: MIT */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* ram/lowzone.h: nanosleep, MAP_ANONYMOUS (standalone builds with -std=c11) */
#endif
#include "shell_library.h"
#include "xz_cloexec.h"
#include "pdb/pdb.h"
#include "ram/lowzone.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct node { uint32_t id, parent, sort, name; int folder; int32_t entries; /* tracks in it, -1 unknown */ };
struct xz_shlib {
 FILE *file; uint64_t size; unsigned char *image; size_t image_bytes;
 /* After open: page 0 and the playlist/history entry pages, all a list build still reads (held_pages sorted). */
 unsigned char *held; uint32_t *held_pages, held_count, page_size;
 const int *cancel; /* during xz_shlib_open_cancellable only */
 void *arena, *lookup_cache; pdb *db; size_t mark, arena_size, lookup_bytes;
 int arena_short; /* the last list's reader call ran out of arena (PDB_ENOMEM): xz_shlib_build grows it */
 struct xz_shlib_tag *tags; uint32_t tag_count, tag_cap;
 struct link { uint32_t tag, track; } *links; uint32_t link_count, link_cap;
 struct xz_shlib_track *tracks; uint32_t count, cap;
 uint32_t *walk; uint32_t walk_count, walk_cap; /* track ids in the export's order (SEARCH lists in that order) */
 pdb_index_entry *index; /* one list build's index, freed when the build ends (worker only) */
 uint32_t *title_order; /* track indexes in TRACK order (pdb_build_index's), made on the first list that needs it */
 char *text; size_t text_used, text_cap;
 struct node *playlists, *history; uint32_t playlist_count, playlist_cap, history_count, history_cap;
 int failed;
 /* FOLDER: the stick's folders that hold library tracks, built on the first FOLDER list (worker only).
    Folder id = index + 1, 0 = the stick's root; names live in their own buffer (the text pool is read
    by other threads and must not move). track_dir: per track index, its folder id. */
 struct dir { uint32_t parent, name; } *dirs; uint32_t dir_count, dir_cap, *track_dir;
 char *dir_names; size_t dir_names_used, dir_names_cap; int dirs_state; /* 0 not built, 1 built, -1 failed */
 uint32_t *dir_hash, dir_hash_cap; /* folder ids by (parent, name), open addressing; 0 = empty */
};

static int read_file(void *user, uint64_t offset, void *bytes, size_t length) {
 struct xz_shlib *L=user;
 if(L->cancel&&__atomic_load_n(L->cancel,__ATOMIC_ACQUIRE))return -1;
 if(offset>L->size||length>L->size-offset)return -1;
 if(L->image){memcpy(bytes,L->image+(size_t)offset,length);return 0;}
 if(L->held){
  uint64_t page=offset/L->page_size;
  if(!length||(offset+length-1)/L->page_size!=page)return -1;
  uint32_t lo=0,hi=L->held_count;
  while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(L->held_pages[mid]<page)lo=mid+1;else hi=mid;}
  if(lo>=L->held_count||L->held_pages[lo]!=page)return -1;
  memcpy(bytes,L->held+(size_t)lo*L->page_size+(size_t)(offset%L->page_size),length);return 0;
 }
 FILE *f=L->file;
 if(!f)return -1;
 if(offset>(uint64_t)LONG_MAX||fseek(f,(long)offset,SEEK_SET))return -1;
 return fread(bytes,1,length,f)==length?0:-1;
}
static int grow(void **p, uint32_t *cap, uint32_t need, size_t size) {
 if(need<=*cap)return 0;
 uint32_t next=*cap?*cap:64;
 while(next<need){if(next>UINT32_MAX/2)return -1;next*=2;}
 void *q=realloc(*p,(size_t)next*size);if(!q)return -1;
 *p=q;*cap=next;return 0;
}
/* Text pool: offset 0 is the empty string, stored by the first call (xz_shlib_open's text_add(L,"",0)).
   It used to return 0 without storing it, so the first track's title landed at offset 0 and every track
   without an artist, album or genre showed that title (GitHub #8). */
static uint32_t text_add(struct xz_shlib *L, const char *s, size_t n) {
 if(!n&&L->text_used)return 0;
 if(L->text_used+n+1>L->text_cap){
  size_t next=L->text_cap?L->text_cap:65536;
  while(next<L->text_used+n+1){if(next>(size_t)UINT32_MAX/2){L->failed=1;return 0;}next*=2;}
  char *q=realloc(L->text,next);if(!q){L->failed=1;return 0;}
  L->text=q;L->text_cap=next;
 }
 uint32_t at=(uint32_t)L->text_used;
 if(n)memcpy(L->text+at,s,n);
 L->text[at+n]=0;L->text_used+=n+1;
 return at;
}
static uint32_t text_of(struct xz_shlib *L, pdb_text t) { return text_add(L,t.data,t.data?t.len:0); }
static int on_track(void *user, const pdb_track *t) {
 struct xz_shlib *L=user;
 if(grow((void **)&L->tracks,&L->cap,L->count+1,sizeof *L->tracks)||
    grow((void **)&L->walk,&L->walk_cap,L->walk_count+1,sizeof *L->walk)){L->failed=1;return 1;}
 L->walk[L->walk_count++]=t->id;
 struct xz_shlib_track *r=&L->tracks[L->count++];
 memset(r,0,sizeof *r);
 r->id=t->id;r->artist_id=t->artist_id;r->album_id=t->album_id;r->genre_id=t->genre_id;r->key_id=t->key_id;
 r->bpm_x100=t->bpm_x100;r->duration_ms=(uint32_t)t->duration_seconds*1000u;r->bitrate=t->bitrate;
 r->rating=t->rating>5?5:t->rating;r->color_id=t->color_id<=8?t->color_id:0;
 r->autoload_hot_cues=t->autoload_hot_cues.len==2&&(t->autoload_hot_cues.data[0]|32)=='o'&&(t->autoload_hot_cues.data[1]|32)=='n';
 r->title=text_of(L,t->title);r->artist=text_of(L,t->artist);r->album=text_of(L,t->album);
 r->genre=text_of(L,t->genre);r->label=text_of(L,t->label);r->key=text_of(L,t->key);
 r->date_added=text_of(L,t->date_added);r->analysis_path=text_of(L,t->analysis_path);r->color=text_of(L,t->color);
 const char *path=t->file_path.data;size_t n=path?t->file_path.len:0,base=0;
 for(size_t i=0;i<n;i++)if(path[i]=='/')base=i+1;
 r->file_name=text_add(L,path?path+base:NULL,n-base);
 r->file_path=text_add(L,path,n);
 return L->failed;
}
static int add_node(struct xz_shlib *L, struct node **nodes, uint32_t *count, uint32_t *cap, const pdb_playlist *p) {
 if(grow((void **)nodes,cap,*count+1,sizeof **nodes)){L->failed=1;return 1;}
 (*nodes)[(*count)++]=(struct node){p->id,p->parent_id,p->sort_order,text_of(L,p->name),p->is_folder,-1};
 return L->failed;
}
static int on_playlist(void *user, const pdb_playlist *p) { struct xz_shlib *L=user;return add_node(L,&L->playlists,&L->playlist_count,&L->playlist_cap,p); }
static int on_history(void *user, const pdb_playlist *p) { struct xz_shlib *L=user;return add_node(L,&L->history,&L->history_count,&L->history_cap,p); }
/* Each playlist's track count, from one walk of the entry table at open (GitHub #8: ADD TO PLAYLIST's list walked
   the whole table once per playlist, inside the worker: 600 playlists of a 19,500-track export, about half a
   minute on the host under ASan). by_node_id orders indexes into L->playlists by id. */
static const struct node *count_nodes;
static int by_node_id(const void *a, const void *b) {
 uint32_t x=count_nodes[*(const uint32_t *)a].id,y=count_nodes[*(const uint32_t *)b].id;
 return x<y?-1:x>y;
}
struct counting { struct xz_shlib *L; const uint32_t *order; };
static int count_entry(void *user, uint32_t playlist, uint32_t track) {
 (void)track;struct counting *c=user;struct xz_shlib *L=c->L;
 uint32_t lo=0,hi=L->playlist_count;
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(L->playlists[c->order[mid]].id<playlist)lo=mid+1;else hi=mid;}
 if(lo<L->playlist_count&&L->playlists[c->order[lo]].id==playlist)L->playlists[c->order[lo]].entries++;
 return 0;
}
static void count_entries(struct xz_shlib *L) {
 if(!L->playlist_count)return;
 uint32_t *order=malloc((size_t)L->playlist_count*sizeof *order);
 if(!order)return;
 for(uint32_t i=0;i<L->playlist_count;i++){order[i]=i;L->playlists[i].entries=0;}
 count_nodes=L->playlists;qsort(order,L->playlist_count,sizeof *order,by_node_id);
 struct counting c={L,order};
 if(pdb_each_entry(L->db,0,count_entry,&c)!=PDB_OK)for(uint32_t i=0;i<L->playlist_count;i++)L->playlists[i].entries=-1;
 free(order);
}
/* A list's reader call; notes when its result did not fit the arena. */
static int reader_ok(struct xz_shlib *L, int rc) { if(rc==PDB_ENOMEM)L->arena_short=1;return rc==PDB_OK; }
/* A large library's index needs more arena than the size it was opened with (one entry per track: about 70
   bytes a track on the player, so 3 MiB ends near 40,000 tracks): a new reader on twice the arena, up to
   XZ_SHLIB_ARENA_MAX. The reader holds nothing a list keeps, so it is replaced whole. Worker only. */
#define XZ_SHLIB_ARENA_MAX ((size_t)48u<<20)
/* The name lookup cache's bound: 8 MiB = 349,525 names, past any export a player can browse. */
#define XZ_SHLIB_LOOKUP_MAX ((size_t)8u<<20)
#define XZ_SHLIB_LOOKUP_SIZED 1
static int grow_reader(struct xz_shlib *L) {
 if(L->arena_size>=XZ_SHLIB_ARENA_MAX)return -1;
 size_t next=L->arena_size*2>XZ_SHLIB_ARENA_MAX?XZ_SHLIB_ARENA_MAX:L->arena_size*2;
 void *arena=malloc(next);pdb *db=NULL;
 if(!arena||pdb_open(&db,read_file,L,L->size,arena,next)!=PDB_OK){free(arena);return -1;}
 if(L->lookup_cache&&pdb_set_lookup_cache(db,L->lookup_cache,L->lookup_bytes)!=PDB_OK){free(L->lookup_cache);L->lookup_cache=NULL;}
 free(L->arena);L->arena=arena;L->db=db;L->arena_size=next;L->mark=pdb_mark(db);
 return 0;
}
static int by_id(const void *a, const void *b) {
 uint32_t x=((const struct xz_shlib_track *)a)->id,y=((const struct xz_shlib_track *)b)->id;
 return x<y?-1:x>y;
}
/* ---- MY TAG (exportExt.pdb) ---- */
struct ext_file { const unsigned char *bytes; size_t size; };
static int read_ext(void *user, uint64_t offset, void *bytes, size_t length) {
 const struct ext_file *e=user;
 if(offset>e->size||length>e->size-offset)return -1;
 memcpy(bytes,e->bytes+(size_t)offset,length);return 0;
}
struct tag_load { struct xz_shlib *L; struct xz_shlib_tag *cats; uint32_t cat_count, cat_cap; int failed; };
static int on_tag(void *user, const pdb_tag *t) {
 struct tag_load *g=user;struct xz_shlib *L=g->L;
 if(t->is_category){
  if(grow((void **)&g->cats,&g->cat_cap,g->cat_count+1,sizeof *g->cats)){g->failed=1;return 1;}
  g->cats[g->cat_count++]=(struct xz_shlib_tag){t->id,0,t->position,0,0,0};return 0;
 }
 if(!t->id)return 0;
 if(grow((void **)&L->tags,&L->tag_cap,L->tag_count+1,sizeof *L->tags)){g->failed=1;return 1;}
 L->tags[L->tag_count++]=(struct xz_shlib_tag){t->id,t->category,UINT32_MAX,t->position,text_of(L,t->name),0};
 return L->failed;
}
static int on_tag_track(void *user, const pdb_tag_track *l) {
 struct tag_load *g=user;struct xz_shlib *L=g->L;
 if(!xz_shlib_track(L,l->track_id))return 0; /* only tracks of this export */
 if(grow((void **)&L->links,&L->link_cap,L->link_count+1,sizeof *L->links)){g->failed=1;return 1;}
 L->links[L->link_count++]=(struct link){l->tag_id,l->track_id};
 return 0;
}
static int by_link(const void *a, const void *b) {
 const struct link *x=a,*y=b;
 return x->tag<y->tag?-1:x->tag>y->tag?1:x->track<y->track?-1:x->track>y->track;
}
static int by_place(const void *a, const void *b) {
 const struct xz_shlib_tag *x=a,*y=b;
 if(x->category_position!=y->category_position)return x->category_position<y->category_position?-1:1;
 if(x->position!=y->position)return x->position<y->position?-1:1;
 return x->id<y->id?-1:x->id>y->id;
}
/* The export's sibling exportExt.pdb, read whole (it is small: a tag row each and 16 bytes a link). */
static void load_tags(struct xz_shlib *L, const char *export_path) {
 char ext[1100];const char *slash=strrchr(export_path,'/');
 size_t dir=slash?(size_t)(slash-export_path)+1:0;
 if(dir+sizeof "exportExt.pdb">sizeof ext)return;
 memcpy(ext,export_path,dir);memcpy(ext+dir,"exportExt.pdb",sizeof "exportExt.pdb");
 FILE *f=fopen(ext,XZ_FOPEN_READ_CLOEXEC);if(!f)return;
 long size=-1;if(!fseek(f,0,SEEK_END))size=ftell(f);
 unsigned char *bytes=size>0&&size<=16*1024*1024?malloc((size_t)size):NULL;
 int ok=bytes&&!fseek(f,0,SEEK_SET)&&fread(bytes,1,(size_t)size,f)==(size_t)size;
 fclose(f);
 enum { EXT_ARENA=256u*1024u };
 void *arena=ok?malloc(EXT_ARENA):NULL;pdb *db=NULL;
 struct ext_file file={bytes,(size_t)(size>0?size:0)};
 struct tag_load g={L,NULL,0,0,0};
 if(arena&&pdb_open_ext(&db,read_ext,&file,file.size,arena,EXT_ARENA)==PDB_OK&&
    pdb_each_tag(db,on_tag,&g)==PDB_OK&&!g.failed&&pdb_each_tag_track(db,on_tag_track,&g)==PDB_OK&&!g.failed){
  for(uint32_t i=0;i<L->tag_count;i++)for(uint32_t c=0;c<g.cat_count;c++)
   if(g.cats[c].id==L->tags[i].category){L->tags[i].category_position=g.cats[c].category_position;break;}
  if(L->link_count)qsort(L->links,L->link_count,sizeof *L->links,by_link);
  for(uint32_t i=0;i<L->tag_count;i++){
   uint32_t lo=0,hi=L->link_count,id=L->tags[i].id;
   while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(L->links[mid].tag<id)lo=mid+1;else hi=mid;}
   uint32_t n=0;while(lo+n<L->link_count&&L->links[lo+n].tag==id)n++;
   L->tags[i].tracks=n;
  }
  if(L->tag_count)qsort(L->tags,L->tag_count,sizeof *L->tags,by_place);
 }else{L->tag_count=0;L->link_count=0;}
 free(g.cats);free(arena);free(bytes);
}
uint32_t xz_shlib_tag_count(const struct xz_shlib *L) { return L?L->tag_count:0; }
const struct xz_shlib_tag *xz_shlib_tag_at(const struct xz_shlib *L, uint32_t i) { return L&&i<L->tag_count?&L->tags[i]:NULL; }
int xz_shlib_track_has_tag(const struct xz_shlib *L, uint32_t track_id, uint32_t tag_id) {
 if(!L)return 0;
 uint32_t lo=0,hi=L->link_count;struct link want={tag_id,track_id};
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;int c=by_link(&L->links[mid],&want);if(!c)return 1;if(c<0)lo=mid+1;else hi=mid;}
 return 0;
}
/* The whole export is read once at open (GitHub #8): a large library's export passes 16 MiB (40,000 tracks: about
   23 MiB), and parsing it through the stick's file reread a name page for most joins. Bounded; a larger export
   keeps the file-backed reader. The image is placed in the low zone (ram/lowzone.h: the player's own mapping
   region is the one that runs out) and given back in pieces once the open is done. */
#define XZ_SHLIB_IMAGE_MAX ((size_t)64u<<20)
#define XZ_SHLIB_HELD_PAGES 1
static void image_free(struct xz_shlib *L) {
 if(!L->image)return;
#if defined(__arm__)&&defined(__linux__)
 xz_lowzone_release(L->image,L->image_bytes);
#else
 free(L->image);
#endif
 L->image=NULL;L->image_bytes=0;
}
static int image_read(struct xz_shlib *L, size_t size) {
#if defined(__arm__)&&defined(__linux__)
 L->image=xz_lowzone_alloc(size);
#else
 L->image=malloc(size);
#endif
 if(!L->image)return 0; /* the file-backed reader instead */
 L->image_bytes=size;
 if(fseek(L->file,0,SEEK_SET))return -1;
 for(size_t at=0;at<size;){
  size_t n=size-at<((size_t)1u<<20)?size-at:((size_t)1u<<20);
  if((L->cancel&&__atomic_load_n(L->cancel,__ATOMIC_ACQUIRE))||fread(L->image+at,1,n,L->file)!=n)return -1;
  at+=n;
 }
 return 0;
}
/* After open only the playlist and history entries (and page 0's table directory, for a reader on a larger arena)
   are read again: keep those pages, give the whole image back. 19,500 tracks: 11 MiB -> about 0.5 MiB. */
static void keep_entry_pages(struct xz_shlib *L) {
 if(!L->image)return;
 uint32_t ps=pdb_page_size(L->db);size_t n8=0,n12=0;
 if(!ps||pdb_table_pages(L->db,8,NULL,0,&n8)||pdb_table_pages(L->db,12,NULL,0,&n12))return;
 size_t n=1+n8+n12;
 uint32_t *pages=malloc(n*sizeof *pages);
 if(!pages)return;
 pages[0]=0;size_t got8=0,got12=0;
 if(pdb_table_pages(L->db,8,pages+1,n8,&got8)||pdb_table_pages(L->db,12,pages+1+n8,n12,&got12)||got8!=n8||got12!=n12){free(pages);return;}
 /* Sorted and unique, for read_file's search. */
 for(size_t i=1;i<n;i++){uint32_t v=pages[i];size_t j=i;while(j&&pages[j-1]>v){pages[j]=pages[j-1];j--;}pages[j]=v;}
 size_t u=0;for(size_t i=0;i<n;i++)if(!u||pages[u-1]!=pages[i])pages[u++]=pages[i];
 unsigned char *held=malloc(u*ps);
 if(!held){free(pages);return;}
 for(size_t i=0;i<u;i++)memcpy(held+i*ps,L->image+(size_t)pages[i]*ps,ps);
 L->held=held;L->held_pages=pages;L->held_count=(uint32_t)u;L->page_size=ps;
 image_free(L);
}
int xz_shlib_open(const char *path, size_t arena_size, struct xz_shlib **out) {
 return xz_shlib_open_cancellable(path,arena_size,NULL,out);
}
int xz_shlib_open_cancellable(const char *path, size_t arena_size, const int *cancel, struct xz_shlib **out) {
 if(!out)return -1;
 *out=NULL;
 struct xz_shlib *L=calloc(1,sizeof *L);
 if(!L)return -1;
 L->cancel=cancel;
 L->file=fopen(path,XZ_FOPEN_READ_CLOEXEC); /* no helper the player starts inherits the stick */
 long size=-1;
 if(L->file&&!fseek(L->file,0,SEEK_END))size=ftell(L->file);
 L->size=size>0?(uint64_t)size:0;
 if(size>0&&(uint64_t)size<=XZ_SHLIB_IMAGE_MAX&&image_read(L,(size_t)size)){xz_shlib_free(L);return -1;}
 /* read_file serves a held image from memory: the stick's file is not kept open (USB STOP must unmount it). */
 if(L->image){fclose(L->file);L->file=NULL;}
 L->arena=malloc(arena_size);
 if(size<=0||!L->arena||text_add(L,"",0)!=0||
    pdb_open(&L->db,read_file,L,(uint64_t)size,L->arena,arena_size)!=PDB_OK){xz_shlib_free(L);return -1;}
 L->size=(uint64_t)size;L->arena_size=arena_size;
 /* Metadata joins otherwise rescan name tables for each track and list build. The cache holds every name
    the export has (GitHub #8: a fixed 256 KiB held 6,144, and a 19,500-track export has about 20,000, so
    each name past those walked its whole table again: minutes on the player). Sized from the name tables'
    page headers, bounded by XZ_SHLIB_LOOKUP_MAX; an export past that keeps the bound. */
 size_t names=0;
 L->lookup_bytes=pdb_name_rows(L->db,&names)==PDB_OK?pdb_lookup_cache_bytes(names,XZ_SHLIB_LOOKUP_MAX):0;
 if(!L->lookup_bytes)L->lookup_bytes=XZ_SHLIB_LOOKUP_MAX;
 L->lookup_cache=malloc(L->lookup_bytes);
 if(L->lookup_cache&&pdb_set_lookup_cache(L->db,L->lookup_cache,L->lookup_bytes)!=PDB_OK){free(L->lookup_cache);L->lookup_cache=NULL;}
 /* Missing playlist or history tables are empty lists, not failures. */
 int rc=pdb_each_track(L->db,on_track,L);
 if(rc==PDB_OK)rc=pdb_each_playlist(L->db,on_playlist,L);
 if(rc==PDB_OK)rc=pdb_each_history(L->db,on_history,L);
 if(rc!=PDB_OK||L->failed){xz_shlib_free(L);return -1;}
 count_entries(L);
 if(L->count)qsort(L->tracks,L->count,sizeof *L->tracks,by_id);
 load_tags(L,path);
 /* A reader that failed on a cancelled read skipped pages: never hand out such a library. */
 if(cancel&&__atomic_load_n(cancel,__ATOMIC_ACQUIRE)){xz_shlib_free(L);return -1;}
 L->cancel=NULL;
 /* Lists come from the track table: no name is looked up after open. Give back what only the open needed, and
    the unused tails of the tables (nothing has seen them yet, so they may still move). */
 if(L->lookup_cache&&pdb_set_lookup_cache(L->db,NULL,0)==PDB_OK){free(L->lookup_cache);L->lookup_cache=NULL;}
 keep_entry_pages(L);
 if(L->text_cap>L->text_used){char *q=realloc(L->text,L->text_used);if(q){L->text=q;L->text_cap=L->text_used;}}
 if(L->cap>L->count&&L->count){void *q=realloc(L->tracks,(size_t)L->count*sizeof *L->tracks);if(q){L->tracks=q;L->cap=L->count;}}
 if(L->walk_cap>L->walk_count&&L->walk_count){void *q=realloc(L->walk,(size_t)L->walk_count*sizeof *L->walk);if(q){L->walk=q;L->walk_cap=L->walk_count;}}
 L->mark=pdb_mark(L->db);
 *out=L;return 0;
}
void xz_shlib_free(struct xz_shlib *L) {
 if(!L)return;
 if(L->file)fclose(L->file);
 image_free(L);free(L->held);free(L->held_pages);free(L->lookup_cache);free(L->arena);free(L->tracks);free(L->text);free(L->playlists);free(L->history);
 free(L->dirs);free(L->dir_hash);free(L->track_dir);free(L->dir_names);free(L->tags);free(L->links);free(L->walk);free(L->index);free(L->title_order);free(L);
}
uint32_t xz_shlib_track_count(const struct xz_shlib *L) { return L?L->count:0; }
const struct xz_shlib_track *xz_shlib_track(const struct xz_shlib *L, uint32_t id) {
 if(!L)return NULL;
 uint32_t lo=0,hi=L->count;
 while(lo<hi){
  uint32_t mid=lo+(hi-lo)/2;
  if(L->tracks[mid].id==id)return &L->tracks[mid];
  if(L->tracks[mid].id<id)lo=mid+1;else hi=mid;
 }
 return NULL;
}
const struct xz_shlib_track *xz_shlib_track_at(const struct xz_shlib *L,uint32_t index){return L&&index<L->count?&L->tracks[index]:NULL;}
const char *xz_shlib_text(const struct xz_shlib *L, uint32_t offset) { return L&&offset<L->text_used?L->text+offset:""; }

/* ---- lists ---- */
static const char *const category_names[XZ_SHELL_CAT_COUNT]={
 "ARTIST","ALBUM","TRACK","KEY","BPM","GENRE","RATING","COLOR","PLAYLIST","FOLDER","HISTORY","MATCHING"
};
uint32_t xz_shlib_categories(void) {
 return (1u<<XZ_SHELL_CAT_COUNT)-1u;
}
static uint32_t name_add(struct xz_shlib_list *l, const char *s, size_t n) {
 if(l->names_used+n+1>l->names_cap){
  size_t next=l->names_cap?l->names_cap:4096;
  while(next<l->names_used+n+1)next*=2;
  char *q=realloc(l->names,next);if(!q)return UINT32_MAX;
  l->names=q;l->names_cap=next;
 }
 uint32_t at=(uint32_t)l->names_used;
 if(n)memcpy(l->names+at,s,n);
 l->names[at+n]=0;l->names_used+=n+1;
 return at;
}
static int row_add(struct xz_shlib_list *l, uint32_t *cap, enum xz_shell_browse_row_kind kind, uint32_t id, const char *name, size_t n) {
 if((uint32_t)l->total>=*cap){
  uint32_t next=*cap?*cap*2:256;
  uint8_t *k=realloc(l->kind,next);if(!k)return -1;l->kind=k;
  uint32_t *i=realloc(l->id,(size_t)next*4);if(!i)return -1;l->id=i;
  uint32_t *m=realloc(l->name,(size_t)next*4);if(!m)return -1;l->name=m;
  *cap=next;
 }
 uint32_t at=0;
 if(kind==XZ_SHELL_ROW_FOLDER&&(at=name_add(l,name,n))==UINT32_MAX)return -1;
 l->kind[l->total]=(uint8_t)kind;l->id[l->total]=id;l->name[l->total]=at;l->total++;
 return 0;
}
static uint32_t list_id(const struct xz_shlib_request *r) {
 uint32_t h=2166136261u;
 uint32_t parts[3+XZ_SHLIB_PATH_DEPTH]={(uint32_t)r->screen,(uint32_t)r->category,(uint32_t)r->depth};
 for(int i=0;i<r->depth&&i<XZ_SHLIB_PATH_DEPTH;i++)parts[3+i]=r->path[i];
 for(int i=0;i<3+r->depth&&i<3+XZ_SHLIB_PATH_DEPTH;i++)for(int b=0;b<4;b++){h^=(parts[i]>>(8*b))&255u;h*=16777619u;}
 return h?h:1u;
}
static const struct node *find_node(const struct node *n, uint32_t count, uint32_t id) {
 for(uint32_t i=0;i<count;i++)if(n[i].id==id)return &n[i];
 return NULL;
}
/* The group's own name, or a label for numeric and empty groups formatted into buf. */
static pdb_text group_name(char *buf, size_t size, enum xz_shell_browse_category c, uint32_t group, pdb_text name) {
 if(name.data&&name.len)return name;
 if(c==XZ_SHELL_CAT_BPM)snprintf(buf,size,"%u.%02u",group/100u,group%100u);
 else if(c==XZ_SHELL_CAT_RATING){size_t n=group>5?5:group;memset(buf,'*',n);buf[n]=0;if(!n)snprintf(buf,size,"NO RATING");}
 else snprintf(buf,size,c==XZ_SHELL_CAT_COLOR?"NO COLOR":"(UNKNOWN)");
 return (pdb_text){buf,strlen(buf)};
}
/* A category's index from the track table read at open, in pdb_build_index's order (GitHub #8: building it from
   the export walked every track page twice and joined seven names per track for each list, seconds a list on
   the player with a large library). The names are the open's own copies; an id the export lacks reads empty,
   as the reader's lookup gives it. Freed by xz_shlib_build when the list is done. */
static pdb_category index_category; /* qsort has no context argument; builds run on one thread */
static int by_index(const void *a, const void *b) { return pdb_index_compare(a,b,index_category); }
static int memory_index(struct xz_shlib *L, pdb_category c, pdb_index *out) {
 *out=(pdb_index){NULL,0};
 free(L->index);L->index=NULL;
 if(!L->count)return 0;
 pdb_index_entry *e=malloc((size_t)L->count*sizeof *e);
 if(!e)return -1;
 /* TRACK order serves TRACK, FOLDER, MATCHING and every column sort's start: sorted once, then kept. */
 int titled=c==PDB_TRACK&&L->title_order;
 for(uint32_t k=0;k<L->count;k++){
  uint32_t i=titled?L->title_order[k]:k;
  const struct xz_shlib_track *t=&L->tracks[i];uint32_t name=0,group=0;
  switch(c){
  case PDB_ARTIST:name=t->artist;group=t->artist_id;break;
  case PDB_ALBUM:name=t->album;group=t->album_id;break;
  case PDB_TRACK:name=t->title;group=t->id;break;
  case PDB_GENRE:name=t->genre;group=t->genre_id;break;
  case PDB_KEY:name=t->key;group=t->key_id;break;
  case PDB_BPM:group=t->bpm_x100;break;
  case PDB_RATING:group=t->rating;break;
  case PDB_COLOR:name=t->color;group=t->color_id;break;
  }
  const char *n=xz_shlib_text(L,name),*title=xz_shlib_text(L,t->title);
  e[k]=(pdb_index_entry){i,group,{n,strlen(n)},{title,strlen(title)}};
 }
 /* qsort (glibc: a merge sort) makes about half the comparisons of the reader's heapsort. While sorting, an
    entry holds its row index in place of the track id: rows are in track id order, so the comparison's last
    key orders them exactly as the ids would. */
 if(!titled){index_category=c;qsort(e,L->count,sizeof *e,by_index);}
 if(c==PDB_TRACK&&!L->title_order&&(L->title_order=malloc((size_t)L->count*sizeof *L->title_order)))
  for(uint32_t k=0;k<L->count;k++)L->title_order[k]=e[k].track_id;
 for(uint32_t k=0;k<L->count;k++)e[k].track_id=L->tracks[e[k].track_id].id;
 L->index=e;*out=(pdb_index){e,L->count};
 return 0;
}
static int build_index(struct xz_shlib *L, const struct xz_shlib_request *r, struct xz_shlib_list *l, uint32_t *cap) {
 static const pdb_category map[XZ_SHELL_CAT_COUNT]={
  [XZ_SHELL_CAT_ARTIST]=PDB_ARTIST,[XZ_SHELL_CAT_ALBUM]=PDB_ALBUM,[XZ_SHELL_CAT_TRACK]=PDB_TRACK,[XZ_SHELL_CAT_KEY]=PDB_KEY,
  [XZ_SHELL_CAT_BPM]=PDB_BPM,[XZ_SHELL_CAT_GENRE]=PDB_GENRE,[XZ_SHELL_CAT_RATING]=PDB_RATING,[XZ_SHELL_CAT_COLOR]=PDB_COLOR};
 pdb_index index;
 if(memory_index(L,map[r->category],&index))return -1;
 char buf[32];pdb_text name;
 if(r->category==XZ_SHELL_CAT_TRACK){
  if(r->depth)return -1;
  for(size_t i=0;i<index.count;i++)if(row_add(l,cap,XZ_SHELL_ROW_TRACK,index.entries[i].track_id,NULL,0))return -1;
  return 0;
 }
 if(r->depth==0){
  l->folders=1;
  for(size_t i=0;i<index.count;i++){
   const pdb_index_entry *e=&index.entries[i];
   if(i&&e->group_id==index.entries[i-1].group_id)continue;
   name=group_name(buf,sizeof buf,r->category,e->group_id,e->name);
   if(row_add(l,cap,XZ_SHELL_ROW_FOLDER,e->group_id,name.data,name.len))return -1;
  }
  return 0;
 }
 if(r->depth!=1)return -1;
 int found=0;
 for(size_t i=0;i<index.count;i++){
  const pdb_index_entry *e=&index.entries[i];
  if(e->group_id!=r->path[0])continue;
  if(!found){
   found=1;name=group_name(buf,sizeof buf,r->category,e->group_id,e->name);
   if((l->level_name=name_add(l,name.data,name.len))==UINT32_MAX)return -1;
  }
  if(row_add(l,cap,XZ_SHELL_ROW_TRACK,e->track_id,NULL,0))return -1;
 }
 if(!found&&(l->level_name=name_add(l,"",0))==UINT32_MAX)return -1;
 return 0;
}
/* ---- FOLDER ---- */
static uint32_t dir_name_add(struct xz_shlib *L, const char *s, size_t n) {
 if(L->dir_names_used+n+1>L->dir_names_cap){
  size_t next=L->dir_names_cap?L->dir_names_cap:4096;
  while(next<L->dir_names_used+n+1){if(next>(size_t)UINT32_MAX/2)return UINT32_MAX;next*=2;}
  char *q=realloc(L->dir_names,next);if(!q)return UINT32_MAX;
  L->dir_names=q;L->dir_names_cap=next;
 }
 uint32_t at=(uint32_t)L->dir_names_used;memcpy(L->dir_names+at,s,n);L->dir_names[at+n]=0;L->dir_names_used+=n+1;
 return at;
}
static const char *dir_name(const struct xz_shlib *L, uint32_t id) {
 return id&&id<=L->dir_count?L->dir_names+L->dirs[id-1].name:"";
}
static uint32_t dir_hash_of(uint32_t parent, const char *s, size_t n) {
 uint32_t h=(2166136261u^parent)*16777619u;
 for(size_t i=0;i<n;i++){h^=(unsigned char)s[i];h*=16777619u;}
 return h;
}
/* Room for one more folder at half load, rehashing every folder when the table doubles. */
static int dir_hash_room(struct xz_shlib *L) {
 if((L->dir_count+1u)*2u<=L->dir_hash_cap)return 0;
 uint32_t cap=L->dir_hash_cap?L->dir_hash_cap*2u:1024u;
 if(cap<=L->dir_hash_cap)return -1;
 uint32_t *table=calloc(cap,sizeof *table);
 if(!table)return -1;
 for(uint32_t id=1;id<=L->dir_count;id++){
  const char *name=L->dir_names+L->dirs[id-1].name;
  uint32_t at=dir_hash_of(L->dirs[id-1].parent,name,strlen(name))&(cap-1u);
  while(table[at])at=(at+1u)&(cap-1u);
  table[at]=id;
 }
 free(L->dir_hash);L->dir_hash=table;L->dir_hash_cap=cap;
 return 0;
}
/* The child folder of parent called s[0..n), made when missing. 0 on failure (0 is never a child). A large
   library has thousands of folders (/Contents/<artist>/<album>): the linear search this replaced made the
   first FOLDER list quadratic (19,500 tracks: 0.7 s, 40,000: 4.2 s on x86, ten times that on the player). */
static uint32_t dir_child(struct xz_shlib *L, uint32_t parent, const char *s, size_t n) {
 if(dir_hash_room(L))return 0;
 uint32_t at=dir_hash_of(parent,s,n)&(L->dir_hash_cap-1u);
 for(uint32_t id;(id=L->dir_hash[at]);at=(at+1u)&(L->dir_hash_cap-1u)){
  const struct dir *d=&L->dirs[id-1];
  if(d->parent==parent&&!strncmp(L->dir_names+d->name,s,n)&&!L->dir_names[d->name+n])return id;
 }
 if(grow((void **)&L->dirs,&L->dir_cap,L->dir_count+1,sizeof *L->dirs))return 0;
 uint32_t name=dir_name_add(L,s,n);
 if(name==UINT32_MAX)return 0;
 L->dirs[L->dir_count]=(struct dir){parent,name};
 L->dir_hash[at]=++L->dir_count;
 return L->dir_count;
}
static int build_dirs(struct xz_shlib *L) {
 if(L->dirs_state)return L->dirs_state>0?0:-1;
 L->dirs_state=-1;
 if(!(L->track_dir=calloc(L->count?L->count:1,sizeof *L->track_dir)))return -1;
 /* Tracks of one folder usually follow each other: reuse the last folder while the prefix matches. */
 const char *last=NULL;size_t last_n=0;uint32_t last_dir=0;
 for(uint32_t i=0;i<L->count;i++){
  const char *p=xz_shlib_text(L,L->tracks[i].file_path);
  const char *slash=strrchr(p,'/');
  size_t n=slash?(size_t)(slash-p):0;
  if(last&&n==last_n&&!strncmp(p,last,n)){L->track_dir[i]=last_dir;continue;}
  uint32_t dir=0;
  for(size_t at=0;at<n;){
   while(at<n&&p[at]=='/')at++;
   size_t end=at;while(end<n&&p[end]!='/')end++;
   if(end>at&&!(dir=dir_child(L,dir,p+at,end-at)))return -1;
   at=end;
  }
  L->track_dir[i]=dir;last=p;last_n=n;last_dir=dir;
 }
 L->dirs_state=1;return 0;
}
static int by_dir_name(const void *a, const void *b);
static const struct xz_shlib *dir_library;
static int build_folder(struct xz_shlib *L, const struct xz_shlib_request *r, struct xz_shlib_list *l, uint32_t *cap) {
 if(build_dirs(L))return -1;
 uint32_t parent=r->depth?r->path[r->depth-1]:0;
 /* Every level of the path is a folder inside the one before it. */
 for(int d=0;d<r->depth;d++)
  if(!r->path[d]||r->path[d]>L->dir_count||L->dirs[r->path[d]-1].parent!=(d?r->path[d-1]:0))return -1;
 if(r->depth){const char *n=dir_name(L,parent);if((l->level_name=name_add(l,n,strlen(n)))==UINT32_MAX)return -1;}
 uint32_t *order=malloc((size_t)(L->dir_count?L->dir_count:1)*4),n=0;
 if(!order)return -1;
 for(uint32_t i=0;i<L->dir_count;i++)if(L->dirs[i].parent==parent)order[n++]=i+1;
 dir_library=L;qsort(order,n,4,by_dir_name);
 for(uint32_t i=0;i<n;i++){const char *s=dir_name(L,order[i]);if(row_add(l,cap,XZ_SHELL_ROW_FOLDER,order[i],s,strlen(s))){free(order);return -1;}}
 free(order);
 if(n)l->folders=1;
 /* The folder's tracks in TRACK order (by title). */
 pdb_index index;
 if(memory_index(L,PDB_TRACK,&index))return -1;
 for(size_t i=0;i<index.count;i++){
  const struct xz_shlib_track *t=xz_shlib_track(L,index.entries[i].track_id);
  if(t&&L->track_dir[t-L->tracks]==parent&&row_add(l,cap,XZ_SHELL_ROW_TRACK,t->id,NULL,0))return -1;
 }
 return 0;
}
/* MATCHING: every track the matching filter keeps (the master deck's BPM range and compatible keys), by title. */
static int keep(const struct xz_shlib *L, uint32_t id, const struct xz_shlib_filter *f);
static int build_matching(struct xz_shlib *L, const struct xz_shlib_request *r, struct xz_shlib_list *l, uint32_t *cap) {
 if(r->depth)return -1;
 if(!r->matching.on)return 0;
 pdb_index index;
 if(memory_index(L,PDB_TRACK,&index))return -1;
 for(size_t i=0;i<index.count;i++)
  if(keep(L,index.entries[i].track_id,&r->matching)&&row_add(l,cap,XZ_SHELL_ROW_TRACK,index.entries[i].track_id,NULL,0))return -1;
 return 0;
}
static const struct node *sort_nodes_base;
static int by_sort(const void *a, const void *b) {
 const struct node *x=&sort_nodes_base[*(const uint32_t *)a],*y=&sort_nodes_base[*(const uint32_t *)b];
 return x->sort<y->sort?-1:x->sort>y->sort?1:x->id<y->id?-1:x->id>y->id;
}
static int build_tree(struct xz_shlib *L, const struct xz_shlib_request *r, struct xz_shlib_list *l, uint32_t *cap, int history) {
 const struct node *nodes=history?L->history:L->playlists;
 uint32_t count=history?L->history_count:L->playlist_count;
 uint32_t parent=r->depth?r->path[r->depth-1]:0;
 const struct node *open=r->depth?find_node(nodes,count,parent):NULL;
 const struct xz_shpl *edited=!history&&r->depth?xz_shpl_find(r->edits,parent):NULL;
 if(edited&&edited->deleted)return -1;
 if(edited&&edited->created){
  /* A playlist made in the shell: its own name and tracks. */
  if((l->level_name=name_add(l,edited->name,strlen(edited->name)))==UINT32_MAX)return -1;
  for(uint32_t i=0;i<edited->count;i++)if(row_add(l,cap,XZ_SHELL_ROW_TRACK,edited->tracks[i],NULL,0))return -1;
  return 0;
 }
 if(r->depth&&!open)return -1;
 if(history&&open&&xz_shpl_list_has(r->edits,XZ_SHPL_HISTORY_DELETED,open->id))return -1;
 if(open){
  const char *n=edited&&edited->renamed?edited->name:xz_shlib_text(L,open->name);
  if((l->level_name=name_add(l,n,strlen(n)))==UINT32_MAX)return -1;
 }
 if(open&&(!open->folder||history)){
  if(edited&&edited->has_tracks){
   for(uint32_t i=0;i<edited->count;i++)if(row_add(l,cap,XZ_SHELL_ROW_TRACK,edited->tracks[i],NULL,0))return -1;
   return 0;
  }
  const pdb_entry *entries;size_t n;
  if(!reader_ok(L,pdb_playlist_entries(L->db,open->id,history,&entries,&n)))return -1;
  for(size_t i=0;i<n;i++)if(row_add(l,cap,XZ_SHELL_ROW_TRACK,entries[i].track_id,NULL,0))return -1;
  return 0;
 }
 /* History playlists are listed flat at the top; the playlist tree by parent. */
 uint32_t *order=malloc((size_t)(count?count:1)*4),n=0;
 if(!order)return -1;
 /* History sessions deleted in the shell (sidecar) are left out. */
 for(uint32_t i=0;i<count;i++)if((history||nodes[i].parent==parent)&&!(history&&xz_shpl_list_has(r->edits,XZ_SHPL_HISTORY_DELETED,nodes[i].id)))order[n++]=i;
 sort_nodes_base=nodes;qsort(order,n,4,by_sort);
 l->folders=1;
 for(uint32_t i=0;i<n;i++){
  const struct xz_shpl *e=history?NULL:xz_shpl_find(r->edits,nodes[order[i]].id);
  if(e&&e->deleted)continue;
  const char *s=e&&e->renamed?e->name:xz_shlib_text(L,nodes[order[i]].name);
  if(row_add(l,cap,XZ_SHELL_ROW_FOLDER,nodes[order[i]].id,s,strlen(s))){free(order);return -1;}
 }
 free(order);
 /* Playlists made in the shell follow the stick's own, in the order they were made. */
 for(uint32_t i=0;!history&&r->edits&&i<r->edits->n;i++){
  const struct xz_shpl *e=&r->edits->p[i];
  if(e->created&&!e->deleted&&e->parent==parent&&row_add(l,cap,XZ_SHELL_ROW_FOLDER,e->id,e->name,strlen(e->name)))return -1;
 }
 return 0;
}

/* Sorting a track list by a column. qsort has no context argument; builds run on one thread. */
static const struct xz_shlib *sort_library;
static const struct xz_shlib_track *const *sort_tracks; /* per list row, found once before the sort */
static int sort_column, sort_descending;
static int fold_compare(const char *a, const char *b);
static int by_dir_name(const void *a, const void *b) {
 uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;
 int c=fold_compare(dir_name(dir_library,x),dir_name(dir_library,y));
 return c?c:x<y?-1:x>y;
}
static int fold_compare(const char *a, const char *b) {
 for(;;a++,b++){
  int x=(unsigned char)*a,y=(unsigned char)*b;
  if(x>='a'&&x<='z')x-=32;
  if(y>='a'&&y<='z')y-=32;
  if(x!=y||!x)return x-y;
 }
}
static int by_column(const void *a, const void *b) {
 uint32_t i=*(const uint32_t *)a,j=*(const uint32_t *)b;
 const struct xz_shlib_track *x=sort_tracks[i],*y=sort_tracks[j];
 int c=0;
 if(x&&y)switch(sort_column){
 case XZ_SHELL_COL_TITLE:c=fold_compare(xz_shlib_text(sort_library,x->title),xz_shlib_text(sort_library,y->title));break;
 case XZ_SHELL_COL_ARTIST:c=fold_compare(xz_shlib_text(sort_library,x->artist),xz_shlib_text(sort_library,y->artist));break;
 case XZ_SHELL_COL_KEY:c=fold_compare(xz_shlib_text(sort_library,x->key),xz_shlib_text(sort_library,y->key));break;
 case XZ_SHELL_COL_BPM:c=x->bpm_x100<y->bpm_x100?-1:x->bpm_x100>y->bpm_x100;break;
 case XZ_SHELL_COL_RATING:c=x->rating<y->rating?-1:x->rating>y->rating;break;
 case XZ_SHELL_COL_COLOR:c=x->color_id<y->color_id?-1:x->color_id>y->color_id;break;
 case XZ_SHELL_COL_TIME:c=x->duration_ms<y->duration_ms?-1:x->duration_ms>y->duration_ms;break;
 case XZ_SHELL_COL_ALBUM:c=fold_compare(xz_shlib_text(sort_library,x->album),xz_shlib_text(sort_library,y->album));break;
 case XZ_SHELL_COL_GENRE:c=fold_compare(xz_shlib_text(sort_library,x->genre),xz_shlib_text(sort_library,y->genre));break;
 case XZ_SHELL_COL_DATE_ADDED:c=strcmp(xz_shlib_text(sort_library,x->date_added),xz_shlib_text(sort_library,y->date_added));break;
 default:break;
 }
 else c=(x!=NULL)-(y!=NULL);
 if(sort_descending)c=-c;
 return c?c:i<j?-1:i>j; /* list position breaks ties, so the sort is stable */
}
static int sort_rows(const struct xz_shlib *L, struct xz_shlib_list *l, int column, int descending) {
 if(l->total<2||(column==XZ_SHELL_COL_NUMBER&&!descending))return 0;
 uint32_t n=(uint32_t)l->total,*order=malloc((size_t)n*4),*ids=malloc((size_t)n*4);
 const struct xz_shlib_track **tracks=column==XZ_SHELL_COL_NUMBER?NULL:malloc((size_t)n*sizeof *tracks);
 if(!order||!ids||(column!=XZ_SHELL_COL_NUMBER&&!tracks)){free(order);free(ids);free(tracks);return -1;}
 for(uint32_t i=0;i<n;i++)order[i]=i;
 if(column==XZ_SHELL_COL_NUMBER){for(uint32_t i=0;i<n;i++)order[i]=n-1-i;}
 else{
  /* Each row's track found once, not twice per comparison (a 19,500-row sort makes about 280,000). */
  for(uint32_t i=0;i<n;i++)tracks[i]=xz_shlib_track(L,l->id[i]);
  sort_library=L;sort_tracks=tracks;sort_column=column;sort_descending=descending;qsort(order,n,4,by_column);
 }
 for(uint32_t i=0;i<n;i++)ids[i]=l->id[order[i]];
 memcpy(l->id,ids,(size_t)n*4);
 free(order);free(ids);free(tracks);return 0;
}
static char letter_of(const char *s) {
 char c=s&&*s?*s:'#';
 if(c>='a'&&c<='z')c=(char)(c-32);
 return c>='A'&&c<='Z'?c:'#';
}
static void letters(const struct xz_shlib *L, struct xz_shlib_list *l) {
 char last=0;
 for(int32_t i=0;i<l->total&&l->letter_count<27;i++){
  const char *s;
  if(l->kind[i]==XZ_SHELL_ROW_FOLDER)s=l->names+l->name[i];
  else{const struct xz_shlib_track *t=xz_shlib_track(L,l->id[i]);s=t?xz_shlib_text(L,t->title):"";}
  char c=letter_of(s);
  if(c==last)continue;
  /* Only an alphabetical list gets a jump index. */
  if(last&&c<last&&c!='#'){l->letter_count=0;return;}
  last=c;l->letters[l->letter_count++]=(struct xz_shell_browse_letter){c,i};
 }
}
/* Keeps the track rows the filter accepts, in place. */
static int keep(const struct xz_shlib *L, uint32_t id, const struct xz_shlib_filter *f) {
 const struct xz_shlib_track *t=xz_shlib_track(L,id);
 if(!t)return 0;
 if((f->bpm_min_x100||f->bpm_max_x100)&&((int32_t)t->bpm_x100<f->bpm_min_x100||(f->bpm_max_x100&&(int32_t)t->bpm_x100>f->bpm_max_x100)))return 0;
 if(f->rating_min&&t->rating<f->rating_min)return 0;
 if(f->my_tag_count>0){
  int hits=0,n=f->my_tag_count>XZ_SHLIB_FILTER_TAGS?XZ_SHLIB_FILTER_TAGS:f->my_tag_count;
  for(int i=0;i<n;i++)hits+=xz_shlib_track_has_tag(L,id,f->my_tags[i]);
  if(f->my_tags_any?!hits:hits<n)return 0;
 }
 if(f->colors&&(!t->color_id||!((f->colors>>(t->color_id-1u))&1u)))return 0;
 if(f->master_key[0]){
  enum xz_shell_key_match m=xz_shell_key_match(xz_shlib_text(L,t->key),f->master_key);
  if(m!=XZ_SHELL_KEY_MATCH_GREEN&&m!=XZ_SHELL_KEY_MATCH_AMBER)return 0;
 }
 return 1;
}
static void filter_rows(const struct xz_shlib *L, struct xz_shlib_list *l, const struct xz_shlib_filter *f) {
 int32_t n=0;
 for(int32_t i=0;i<l->total;i++)if(l->kind[i]!=XZ_SHELL_ROW_TRACK||keep(L,l->id[i],f)){
  l->kind[n]=l->kind[i];l->id[n]=l->id[i];l->name[n]=l->name[i];n++;
 }
 l->total=n;
}
static int build_once(struct xz_shlib *L, const struct xz_shlib_request *r, struct xz_shlib_list **out);
int xz_shlib_build(struct xz_shlib *L, const struct xz_shlib_request *r, struct xz_shlib_list **out) {
 for(;;){
  if(L)L->arena_short=0;
  int rc=build_once(L,r,out);
  if(L){free(L->index);L->index=NULL;}
  if(!rc||!L||!L->arena_short||grow_reader(L))return rc;
 }
}
size_t xz_shlib_arena_size(const struct xz_shlib *L) { return L?L->arena_size:0; }
static int build_once(struct xz_shlib *L, const struct xz_shlib_request *r, struct xz_shlib_list **out) {
 if(!out)return -1;
 *out=NULL;
 if(!L||!r||r->depth<0||r->depth>XZ_SHLIB_PATH_DEPTH||(unsigned)r->category>=XZ_SHELL_CAT_COUNT)return -1;
 struct xz_shlib_list *l=calloc(1,sizeof *l);
 if(!l)return -1;
 l->screen=r->screen;l->category=r->screen==XZ_SHELL_PLAYLIST?XZ_SHELL_CAT_PLAYLIST:r->category;
 l->depth=r->depth;l->list_id=list_id(r);
 uint32_t cap=0;int rc=-1,ordered=0;
 /* Every build starts from the reader's state right after open. */
 pdb_reset(L->db,L->mark);
 if(r->screen==XZ_SHELL_TAG_LIST){
  /* The TAG LIST: the shell's own list from the sidecar, in its order; tracks the export lacks are left out. */
  l->category=r->category;rc=0;uint32_t n=0;const uint32_t *ids=xz_shpl_list(r->edits,XZ_SHPL_TAG_LIST,&n);
  for(uint32_t i=0;!rc&&i<n;i++)if(xz_shlib_track(L,ids[i]))rc=row_add(l,&cap,XZ_SHELL_ROW_TRACK,ids[i],NULL,0);
  if(!rc&&(l->level_name=name_add(l,"TAG LIST",8))==UINT32_MAX)rc=-1;
  ordered=1;
 }else if(r->screen==XZ_SHELL_SEARCH){
  l->category=r->category;
  /* pdb_search's match and order (the export's), over the track table read at open. */
  pdb_text query={r->query,strlen(r->query)};
  rc=query.len&&!pdb_query_valid(query)?-1:0;
  for(uint32_t i=0;!rc&&query.len&&i<L->walk_count;i++){
   const struct xz_shlib_track *t=xz_shlib_track(L,L->walk[i]);
   if(!t)continue;
   const char *a=xz_shlib_text(L,t->title),*b=xz_shlib_text(L,t->artist),*c=xz_shlib_text(L,t->album);
   if(pdb_track_matches((pdb_text){a,strlen(a)},(pdb_text){b,strlen(b)},(pdb_text){c,strlen(c)},query))
    rc=row_add(l,&cap,XZ_SHELL_ROW_TRACK,L->walk[i],NULL,0);
  }
  if(!rc&&(l->level_name=name_add(l,"SEARCH",6))==UINT32_MAX)rc=-1;
 }else{
  switch(l->category){
  case XZ_SHELL_CAT_PLAYLIST:rc=build_tree(L,r,l,&cap,0);ordered=1;break;
  case XZ_SHELL_CAT_HISTORY:rc=build_tree(L,r,l,&cap,1);ordered=1;break;
  case XZ_SHELL_CAT_FOLDER:rc=build_folder(L,r,l,&cap);break;
  case XZ_SHELL_CAT_MATCHING:rc=build_matching(L,r,l,&cap);break;
  case XZ_SHELL_CAT_COUNT:rc=-1;break;
  default:rc=build_index(L,r,l,&cap);break;
  }
  const char *top=category_names[l->category];
  if(!rc&&!l->depth&&(l->level_name=name_add(l,top,strlen(top)))==UINT32_MAX)rc=-1;
  if(!rc&&l->depth){
   /* The parent is the category at depth 1, else the folder one level up. */
   const char *parent=top;
   const struct node *p=l->depth>1?find_node(l->category==XZ_SHELL_CAT_HISTORY?L->history:L->playlists,
     l->category==XZ_SHELL_CAT_HISTORY?L->history_count:L->playlist_count,r->path[l->depth-2]):NULL;
   if(p)parent=xz_shlib_text(L,p->name);
   if(l->category==XZ_SHELL_CAT_FOLDER&&l->depth>1)parent=dir_name(L,r->path[l->depth-2]);
   if((l->parent_name=name_add(l,parent,strlen(parent)))==UINT32_MAX)rc=-1;
   else l->has_parent=1;
  }
 }
 pdb_reset(L->db,L->mark);
 if(!rc&&!l->folders&&r->filter.on)filter_rows(L,l,&r->filter);
 /* Default order: playlists and history in their own order, everything else by title (or name). */
 l->sort_column=l->folders?XZ_SHELL_COL_TITLE:ordered||r->screen==XZ_SHELL_SEARCH?XZ_SHELL_COL_NUMBER:XZ_SHELL_COL_TITLE;
 l->sort_descending=0;
 if(!rc&&!l->folders&&r->sort_set&&(unsigned)r->sort_column<XZ_SHELL_COL_COUNT&&
    (r->sort_column!=l->sort_column||r->sort_descending)){
  /* The list's own order descending is its positions reversed. */
  rc=sort_rows(L,l,r->sort_column==l->sort_column?XZ_SHELL_COL_NUMBER:r->sort_column,r->sort_descending);
  l->sort_column=r->sort_column;l->sort_descending=r->sort_descending;
 }
 if(!rc&&l->sort_column==XZ_SHELL_COL_TITLE&&!l->sort_descending)letters(L,l);
 if(rc){xz_shlib_list_free(l);return -1;}
 *out=l;return 0;
}
void xz_shlib_list_free(struct xz_shlib_list *l) {
 if(!l)return;
 free(l->kind);free(l->id);free(l->name);free(l->names);free(l);
}
uint32_t xz_shlib_sort_keys(void) {
 uint32_t k=0;
 static const enum xz_shell_browse_column all[]={XZ_SHELL_COL_NUMBER,XZ_SHELL_COL_TITLE,XZ_SHELL_COL_ARTIST,XZ_SHELL_COL_BPM,
  XZ_SHELL_COL_KEY,XZ_SHELL_COL_RATING,XZ_SHELL_COL_COLOR,XZ_SHELL_COL_TIME,XZ_SHELL_COL_ALBUM,XZ_SHELL_COL_GENRE,XZ_SHELL_COL_DATE_ADDED};
 for(size_t i=0;i<sizeof all/sizeof *all;i++)k|=1u<<all[i];
 return k;
}
int xz_shlib_history_ids(const struct xz_shlib *L, uint32_t *out, int cap) {
 int n=0;for(uint32_t i=0;L&&i<L->history_count&&n<cap;i++)out[n++]=L->history[i].id;
 return n;
}
int xz_shlib_playlist_tracks(struct xz_shlib *L, uint32_t id, uint32_t **tracks, uint32_t *count) {
 *tracks=NULL;*count=0;
 if(!L)return -1;
 const pdb_entry *entries;size_t n;
 pdb_reset(L->db,L->mark);
 int rc=pdb_playlist_entries(L->db,id,0,&entries,&n)!=PDB_OK?-1:0;
 if(!rc&&n){
  if(!(*tracks=malloc(n*sizeof **tracks)))rc=-1;
  else{for(size_t i=0;i<n;i++)(*tracks)[i]=entries[i].track_id;*count=(uint32_t)n;}
 }
 pdb_reset(L->db,L->mark);
 return rc;
}
int xz_shlib_playlist_is_folder(const struct xz_shlib *L, uint32_t id) {
 const struct node *n=L&&id?find_node(L->playlists,L->playlist_count,id):NULL;
 return n?!!n->folder:-1;
}
const char *xz_shlib_playlist_name(const struct xz_shlib *L, uint32_t id) {
 const struct node *n=L?find_node(L->playlists,L->playlist_count,id):NULL;
 return n?xz_shlib_text(L,n->name):"";
}
int xz_shlib_playlist_refs(struct xz_shlib *L, const struct xz_shpl_set *edits, struct xz_shlib_playlist_ref *out, int capacity) {
 int n=0;
 for(uint32_t i=0;L&&i<L->playlist_count&&n<capacity;i++){
  const struct node *p=&L->playlists[i];
  if(p->folder)continue;
  const struct xz_shpl *e=xz_shpl_find(edits,p->id);
  if(e&&e->deleted)continue;
  out[n].id=p->id;snprintf(out[n].name,sizeof out[n].name,"%s",e&&e->renamed?e->name:xz_shlib_text(L,p->name));
  if(e&&e->has_tracks)out[n].tracks=(int32_t)e->count;
  else if(p->entries>=0)out[n].tracks=p->entries;
  else{uint32_t *t;uint32_t c;out[n].tracks=xz_shlib_playlist_tracks(L,p->id,&t,&c)?-1:(int32_t)c;free(t);}
  n++;
 }
 for(uint32_t i=0;edits&&i<edits->n&&n<capacity;i++){
  const struct xz_shpl *e=&edits->p[i];
  if(!e->created||e->deleted)continue;
  out[n].id=e->id;snprintf(out[n].name,sizeof out[n].name,"%s",e->name);out[n].tracks=(int32_t)e->count;n++;
 }
 return n;
}
uint32_t xz_shlib_color_rgb(unsigned c) {
 static const uint32_t rgb[9]={0,0xff3c78,0xe62828,0xff8c1a,0xffdc28,0x28e028,0x20c8ff,0x2050ff,0x9b3cff};
 return c<9?rgb[c]:0;
}
#define RF(f) (1u<<XZ_SHELL_RF_##f)
int xz_shlib_window(const struct xz_shlib *L, const struct xz_shlib_list *l, int32_t start, const uint32_t on_deck[2],
                    unsigned on_deck_known, struct xz_shell_browse_row rows[XZ_SHELL_BROWSE_WINDOW]) {
 if(!L||!l||start<0||start>=l->total)return 0;
 int n=0;
 for(int32_t i=start;i<l->total&&n<XZ_SHELL_BROWSE_WINDOW;i++,n++){
  struct xz_shell_browse_row *r=&rows[n];
  memset(r,0,sizeof *r);
  r->kind=(enum xz_shell_browse_row_kind)l->kind[i];r->id=l->id[i];
  if(r->kind==XZ_SHELL_ROW_FOLDER){r->title=l->names+l->name[i];r->known=RF(TITLE);continue;}
  const struct xz_shlib_track *t=xz_shlib_track(L,r->id);
  if(!t)continue;
  r->title=xz_shlib_text(L,t->title);r->artist=xz_shlib_text(L,t->artist);
  r->known=RF(TITLE)|RF(ARTIST)|RF(RATING)|RF(COLOR);
  r->rating=t->rating;r->color=xz_shlib_color_rgb(t->color_id);
  if(t->key){r->key=xz_shlib_text(L,t->key);r->known|=RF(KEY);}
  if(t->bpm_x100&&t->bpm_x100<=INT32_MAX){r->bpm_x100=(int32_t)t->bpm_x100;r->known|=RF(BPM);}
  if(t->duration_ms){r->duration_ms=(int32_t)t->duration_ms;r->known|=RF(DURATION);}
  r->album=xz_shlib_text(L,t->album);r->genre=xz_shlib_text(L,t->genre);r->known|=RF(ALBUM)|RF(GENRE);
  {
   /* The export stores YYYY-MM-DD. */
   const char *d=xz_shlib_text(L,t->date_added);int32_t v=0,digits=0;
   for(;*d&&digits<8;d++)if(*d>='0'&&*d<='9'){v=v*10+(*d-'0');digits++;}
   if(digits==8){r->date_added=v;r->known|=RF(DATE_ADDED);}
  }
  if(on_deck&&(on_deck_known&3u)==3u){
   for(int d=0;d<2;d++)if(on_deck[d]&&on_deck[d]==t->id)r->on_deck|=(uint8_t)(1u<<d);
   r->known|=RF(ON_DECK);
  }
 }
 return n;
}
#define IF(f) XZ_SHELL_KNOWN(XZ_SHELL_I_##f)
int xz_shlib_info(const struct xz_shlib *L, uint32_t id, enum xz_shell_source source, struct xz_shell_info_track *o) {
 const struct xz_shlib_track *t=xz_shlib_track(L,id);
 if(!o)return 0;
 memset(o,0,sizeof *o);
 if(!t||id>INT32_MAX)return 0;
 o->track_id=(int32_t)id;o->known=IF(TRACK_ID)|IF(TITLE)|IF(ARTIST)|IF(ALBUM)|IF(GENRE)|IF(LABEL)|IF(RATING)|IF(COLOR)|IF(SOURCE);
 o->title=xz_shlib_text(L,t->title);o->artist=xz_shlib_text(L,t->artist);o->album=xz_shlib_text(L,t->album);
 o->genre=xz_shlib_text(L,t->genre);o->label=xz_shlib_text(L,t->label);
 o->rating=t->rating;o->color=(enum xz_shell_color_tag)t->color_id;o->source=source;
 if(t->key){o->key=xz_shlib_text(L,t->key);o->known|=IF(KEY);}
 if(t->bpm_x100&&t->bpm_x100<=INT32_MAX){o->bpm_x100=(int32_t)t->bpm_x100;o->known|=IF(BPM);o->links|=IF(BPM);}
 if(t->duration_ms){o->duration_ms=(int32_t)t->duration_ms;o->known|=IF(DURATION);}
 if(t->bitrate&&t->bitrate<=INT32_MAX){o->bitrate_kbps=(int32_t)t->bitrate;o->known|=IF(BITRATE);}
 if(t->date_added){o->date_added=xz_shlib_text(L,t->date_added);o->known|=IF(DATE_ADDED);}
 if(t->file_name){o->file_name=xz_shlib_text(L,t->file_name);o->known|=IF(FILE_NAME);}
 /* Catalog ids for the information jump; 0 means the track has none. */
 if(t->artist_id&&t->artist_id<=INT32_MAX){o->artist_id=(int32_t)t->artist_id;o->links|=IF(ARTIST);}
 if(t->album_id&&t->album_id<=INT32_MAX){o->album_id=(int32_t)t->album_id;o->links|=IF(ALBUM);}
 if(t->genre_id&&t->genre_id<=INT32_MAX){o->genre_id=(int32_t)t->genre_id;o->links|=IF(GENRE);}
 if(t->key_id&&t->key_id<=INT32_MAX){o->key_id=(int32_t)t->key_id;o->links|=IF(KEY);}
 return 1;
}
