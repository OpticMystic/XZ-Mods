/* SPDX-License-Identifier: MIT */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* ram/lowzone.h: nanosleep, MAP_ANONYMOUS (standalone builds with -std=c11) */
#endif
#include "shell_library.h"
#include "xz_cloexec.h"
#include "pdb/pdb.h"
#include "onelib/onelib.h"
#include "ram/lowzone.h"
#include "usb_folders.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct node { uint32_t id, parent, sort, name; int folder; int32_t entries; /* tracks in it, -1 unknown */
              uint32_t plus_first, plus_count; /* Device Library Plus entries after the export's (plus_entries) */
              int plus_only; /* only in Device Library Plus: no export entries */ };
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
 /* Device Library Plus (xz_shlib_merge_plus): rows only in Plus, entries Plus adds to playlists and HISTORY, and the
    MY TAG categories with their names (kept for matching Plus tags by name). */
 uint32_t plus_tracks, *plus_entries, plus_entry_count, plus_entry_cap;
 struct cat { uint32_t id, position, name; } *cats; uint32_t cat_count, cat_cap;
 /* FOLDER: the stick's folders that hold library tracks, built on the first FOLDER list (worker only).
    Folder id = index + 1, 0 = the stick's root; names live in their own buffer (the text pool is read
    by other threads and must not move). track_dir: per track index, its folder id. */
 struct dir { uint32_t parent, name; } *dirs; uint32_t dir_count, dir_cap, *track_dir;
 char *dir_names; size_t dir_names_used, dir_names_cap; int dirs_state; /* 0 not built, 1 built, -1 failed */
 uint32_t *dir_hash, dir_hash_cap; /* folder ids by (parent, name), open addressing; 0 = empty */
 /* A stick without a rekordbox library, listed by folder (xz_shlib_open_folders): its files are the tracks, its folders
    the FOLDER tree above (made from the walk, not from the tracks' paths); dir_unread: per folder id (0 = root), 1 while
    the walk has not read it yet. */
 int by_folder; uint8_t *dir_unread; uint32_t folders_unread;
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
/* A comment: one line (control characters and runs of spaces become one space), cut at a character within
   XZ_SHLIB_COMMENT bytes. Nothing but spaces is no comment. */
static uint32_t comment_add(struct xz_shlib *L, const char *s, size_t n) {
 char out[XZ_SHLIB_COMMENT+1];size_t at=0;
 for(size_t i=0;s&&i<n;){
  unsigned char c=(unsigned char)s[i];
  if(c<=0x20||c==0x7f){if(at&&out[at-1]!=' '&&at<XZ_SHLIB_COMMENT)out[at++]=' ';i++;continue;}
  size_t step=xz_shell_cue_utf8_step((const unsigned char *)s+i,n-i);
  if(!step){i++;continue;}
  if(at+step>XZ_SHLIB_COMMENT)break;
  memcpy(out+at,s+i,step);at+=step;i+=step;
 }
 while(at&&out[at-1]==' ')at--;
 return at?text_add(L,out,at):0;
}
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
 r->date_added=text_of(L,t->date_added);r->analysis_path=text_of(L,t->analysis_path);r->artwork_path=text_of(L,t->artwork_path);r->color=text_of(L,t->color);
 r->comment=comment_add(L,t->comment.data,t->comment.len);
 const char *path=t->file_path.data;size_t n=path?t->file_path.len:0,base=0;
 for(size_t i=0;i<n;i++)if(path[i]=='/')base=i+1;
 r->file_name=text_add(L,path?path+base:NULL,n-base);
 r->file_path=text_add(L,path,n);
 return L->failed;
}
static int add_node(struct xz_shlib *L, struct node **nodes, uint32_t *count, uint32_t *cap, const pdb_playlist *p) {
 if(grow((void **)nodes,cap,*count+1,sizeof **nodes)){L->failed=1;return 1;}
 (*nodes)[(*count)++]=(struct node){p->id,p->parent_id,p->sort_order,text_of(L,p->name),p->is_folder,-1,0,0,0};
 return L->failed;
}
static int on_playlist(void *user, const pdb_playlist *p) { struct xz_shlib *L=user;return add_node(L,&L->playlists,&L->playlist_count,&L->playlist_cap,p); }
static int on_history(void *user, const pdb_playlist *p) { struct xz_shlib *L=user;return add_node(L,&L->history,&L->history_count,&L->history_cap,p); }
/* Each playlist's track count, from one walk of the entry table at open (GitHub #8: ADD TO PLAYLIST's list walked
   the whole table once per playlist, inside the worker: 600 playlists of a 19,500-track export, about half a
   minute on the host under ASan). The order carries the ids it is sorted by: every USB slot's opener comes through here on
   its own thread, so nothing may be shared (a static base had one stick's sort read the other stick's playlists). */
struct node_at { uint32_t id, index; };
static int by_node_id(const void *a, const void *b) {
 const struct node_at *x=a,*y=b;
 return x->id<y->id?-1:x->id>y->id?1:x->index<y->index?-1:x->index>y->index;
}
struct counting { struct xz_shlib *L; const struct node_at *order; };
static int count_entry(void *user, uint32_t playlist, uint32_t track) {
 (void)track;struct counting *c=user;struct xz_shlib *L=c->L;
 uint32_t lo=0,hi=L->playlist_count;
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(c->order[mid].id<playlist)lo=mid+1;else hi=mid;}
 if(lo<L->playlist_count&&c->order[lo].id==playlist)L->playlists[c->order[lo].index].entries++;
 return 0;
}
static void count_entries(struct xz_shlib *L) {
 if(!L->playlist_count)return;
 struct node_at *order=malloc((size_t)L->playlist_count*sizeof *order);
 if(!order)return;
 for(uint32_t i=0;i<L->playlist_count;i++){order[i]=(struct node_at){L->playlists[i].id,i};L->playlists[i].entries=0;}
 qsort(order,L->playlist_count,sizeof *order,by_node_id);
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
 if(!L->db||L->arena_size>=XZ_SHLIB_ARENA_MAX)return -1;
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
  g->cats[g->cat_count++]=(struct xz_shlib_tag){t->id,0,t->position,0,text_of(L,t->name),0};return L->failed;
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
  for(uint32_t c=0;c<g.cat_count;c++){
   if(grow((void **)&L->cats,&L->cat_cap,L->cat_count+1,sizeof *L->cats))break;
   L->cats[L->cat_count++]=(struct cat){g.cats[c].id,g.cats[c].category_position,g.cats[c].name};
  }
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
 free(L->dirs);free(L->dir_hash);free(L->track_dir);free(L->dir_names);free(L->tags);free(L->links);free(L->walk);free(L->index);free(L->title_order);
 free(L->plus_entries);free(L->cats);free(L->dir_unread);free(L);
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
uint32_t xz_shlib_categories_of(const struct xz_shlib *L) {
 return L&&L->by_folder?(1u<<XZ_SHELL_CAT_FOLDER)|(1u<<XZ_SHELL_CAT_TRACK):xz_shlib_categories();
}
int xz_shlib_by_folder(const struct xz_shlib *L) { return L?L->by_folder:0; }
uint32_t xz_shlib_folders_unread(const struct xz_shlib *L) { return L?L->folders_unread:0; }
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
static _Thread_local pdb_category index_category; /* qsort has no context argument; per-thread for concurrent callers */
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
static _Thread_local const struct xz_shlib *dir_library;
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
 /* A stick listed by folder: a folder the walk has not read yet lists nothing yet (the runtime asks for it). */
 if(L->by_folder&&L->dir_unread&&L->dir_unread[parent]){l->folder_unread=1;l->folder_id=parent;return 0;}
 if(L->by_folder)l->folder_id=parent;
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
static _Thread_local const struct node *sort_nodes_base;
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
  if(!open->plus_only){
   const pdb_entry *entries;size_t n;
   if(!L->db||!reader_ok(L,pdb_playlist_entries(L->db,open->id,history,&entries,&n)))return -1;
   for(size_t i=0;i<n;i++)if(row_add(l,cap,XZ_SHELL_ROW_TRACK,entries[i].track_id,NULL,0))return -1;
  }
  for(uint32_t i=0;i<open->plus_count;i++)if(row_add(l,cap,XZ_SHELL_ROW_TRACK,L->plus_entries[open->plus_first+i],NULL,0))return -1;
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

/* Sorting a track list by a column. qsort has no context argument; per-thread so concurrent list builds cannot race. */
static _Thread_local const struct xz_shlib *sort_library;
static _Thread_local const struct xz_shlib_track *const *sort_tracks; /* per list row, found once before the sort */
static _Thread_local int sort_column, sort_descending;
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
 case XZ_SHELL_COL_COMMENT:c=fold_compare(xz_shlib_text(sort_library,x->comment),xz_shlib_text(sort_library,y->comment));break;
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
 if(f->rating_min&&(f->rating_exact?t->rating!=f->rating_min:t->rating<f->rating_min))return 0;
 if(f->my_tag_count>0){
  int hits=0,n=f->my_tag_count>XZ_SHLIB_FILTER_TAGS?XZ_SHLIB_FILTER_TAGS:f->my_tag_count;
  for(int i=0;i<n;i++)hits+=xz_shlib_track_has_tag(L,id,f->my_tags[i]);
  if(f->my_tags_any?!hits:hits<n)return 0;
 }
 if(f->colors&&(!t->color_id||t->color_id>32||!((f->colors>>(t->color_id-1u))&1u)))return 0;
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
 if(L->db)pdb_reset(L->db,L->mark);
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
 if(L->db)pdb_reset(L->db,L->mark);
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
  XZ_SHELL_COL_KEY,XZ_SHELL_COL_RATING,XZ_SHELL_COL_COLOR,XZ_SHELL_COL_TIME,XZ_SHELL_COL_ALBUM,XZ_SHELL_COL_GENRE,XZ_SHELL_COL_DATE_ADDED,XZ_SHELL_COL_COMMENT};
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
 const struct node *node=find_node(L->playlists,L->playlist_count,id);
 const pdb_entry *entries=NULL;size_t n=0;
 int rc=0;
 if(!node||!node->plus_only){
  if(!L->db)return -1;
  pdb_reset(L->db,L->mark);
  rc=pdb_playlist_entries(L->db,id,0,&entries,&n)!=PDB_OK?-1:0;
 }
 uint32_t extra=node?node->plus_count:0;
 if(!rc&&n+extra){
  if(!(*tracks=malloc((n+extra)*sizeof **tracks)))rc=-1;
  else{
   for(size_t i=0;i<n;i++)(*tracks)[i]=entries[i].track_id;
   for(uint32_t i=0;i<extra;i++)(*tracks)[n+i]=L->plus_entries[node->plus_first+i];
   *count=(uint32_t)(n+extra);
  }
 }
 if(L->db)pdb_reset(L->db,L->mark);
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
int xz_shlib_playlist_refs_most(const struct xz_shlib *L, const struct xz_shpl_set *edits) {
 uint64_t n=(uint64_t)(L?L->playlist_count:0)+(edits?edits->n:0);
 return n>INT32_MAX/256?INT32_MAX/256:(int)n; /* a block of these always fits a 32-bit size */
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
  if(L->by_folder){
   /* A file: its name, and where it is loaded; nothing a library would carry. */
   r->known=RF(TITLE);
   if(on_deck&&(on_deck_known&3u)==3u){
    for(int d=0;d<2;d++)if(on_deck[d]&&on_deck[d]==t->id)r->on_deck|=(uint8_t)(1u<<d);
    r->known|=RF(ON_DECK);
   }
   continue;
  }
  r->known=RF(TITLE)|RF(ARTIST)|RF(RATING)|RF(COLOR);
  r->rating=t->rating;r->color=xz_shlib_color_rgb(t->color_id);
  if(t->key){r->key=xz_shlib_text(L,t->key);r->known|=RF(KEY);}
  if(t->bpm_x100&&t->bpm_x100<=INT32_MAX){r->bpm_x100=(int32_t)t->bpm_x100;r->known|=RF(BPM);}
  if(t->duration_ms){r->duration_ms=(int32_t)t->duration_ms;r->known|=RF(DURATION);}
  r->album=xz_shlib_text(L,t->album);r->genre=xz_shlib_text(L,t->genre);r->known|=RF(ALBUM)|RF(GENRE);
  if(t->comment){r->comment=xz_shlib_text(L,t->comment);r->known|=RF(COMMENT);}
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
 if(L->by_folder){
  /* A file on a stick without a library: its name and where it is, nothing a library would carry. */
  o->known=IF(TRACK_ID)|IF(TITLE)|IF(SOURCE)|IF(FILE_NAME);o->source=source;
  o->title=xz_shlib_text(L,t->title);o->file_name=xz_shlib_text(L,t->file_name);
  return 1;
 }
 o->title=xz_shlib_text(L,t->title);o->artist=xz_shlib_text(L,t->artist);o->album=xz_shlib_text(L,t->album);
 o->genre=xz_shlib_text(L,t->genre);o->label=xz_shlib_text(L,t->label);
 o->rating=t->rating;o->color=(enum xz_shell_color_tag)t->color_id;o->source=source;
 if(t->key){o->key=xz_shlib_text(L,t->key);o->known|=IF(KEY);}
 if(t->bpm_x100&&t->bpm_x100<=INT32_MAX){o->bpm_x100=(int32_t)t->bpm_x100;o->known|=IF(BPM);o->links|=IF(BPM);}
 if(t->duration_ms){o->duration_ms=(int32_t)t->duration_ms;o->known|=IF(DURATION);}
 if(t->bitrate&&t->bitrate<=INT32_MAX){o->bitrate_kbps=(int32_t)t->bitrate;o->known|=IF(BITRATE);}
 if(t->date_added){o->date_added=xz_shlib_text(L,t->date_added);o->known|=IF(DATE_ADDED);}
 if(t->file_name){o->file_name=xz_shlib_text(L,t->file_name);o->known|=IF(FILE_NAME);}
 if(t->comment){o->comment=xz_shlib_text(L,t->comment);o->known|=IF(COMMENT);}
 /* Catalog ids for the information jump; 0 means the track has none. */
 if(t->artist_id&&t->artist_id<=INT32_MAX){o->artist_id=(int32_t)t->artist_id;o->links|=IF(ARTIST);}
 if(t->album_id&&t->album_id<=INT32_MAX){o->album_id=(int32_t)t->album_id;o->links|=IF(ALBUM);}
 if(t->genre_id&&t->genre_id<=INT32_MAX){o->genre_id=(int32_t)t->genre_id;o->links|=IF(GENRE);}
 if(t->key_id&&t->key_id<=INT32_MAX){o->key_id=(int32_t)t->key_id;o->links|=IF(KEY);}
 return 1;
}

/* ---- Device Library Plus (exportLibrary.db beside export.pdb, read by mods/onelib) ----
   One row per file: a track both libraries list keeps its export.pdb row whole (decks 1/2 load it through stock by
   that id); a track only in Plus becomes row XZ_SHLIB_PLUS_BASE + content id. The same file = the same path below the
   stick root with '\' read as '/', repeated '/' collapsed and ASCII letters folded (FAT/exFAT names ignore case).
   Plus-only rows join the export's ARTIST/ALBUM/GENRE/KEY group of the same name; playlists, folders and HISTORY
   sessions match by name level by level; MY TAG by category name and tag name. See libplus REPORT section 2. */
struct ptrack { uint32_t cid, artist, album, genre, label, key, color, image, bpm, length, bitrate, rating, autoload, size, type;
                uint32_t title, path, date, anlz, file, comment; uint32_t row; /* the merged row id */ };
struct pname { uint32_t id, name; };
struct pnode { uint32_t id, parent, seq, name; uint8_t folder; uint32_t first, count; uint32_t row; };
struct pent { uint32_t node, seq, content; };
struct ptag { uint32_t id, seq, name, attribute, parent; uint32_t row; };
struct plink { uint32_t tag, content; };
enum { PN_ARTIST, PN_ALBUM, PN_GENRE, PN_LABEL, PN_KEY, PN_COLOR, PN_IMAGE, PN_COUNT };
struct xz_shlib_plus {
 char *text; size_t used, cap; int failed, has_image, has_comment;
 struct ptrack *t; uint32_t tn, tcap;
 struct pname *names[PN_COUNT]; uint32_t nn[PN_COUNT], ncap[PN_COUNT];
 struct pnode *nodes[2]; uint32_t nodes_n[2], nodes_cap[2]; /* 0 playlists, 1 history */
 struct pent *ents[2]; uint32_t ents_n[2], ents_cap[2];
 struct ptag *tags; uint32_t tag_n, tag_cap;
 struct plink *links; uint32_t link_n, link_cap;
};
static uint32_t ptext(struct xz_shlib_plus *P, const struct xz_onelib_value *v) {
 size_t n=v->type==XZ_OL_TEXT?v->n:0;
 if(!n)return 0;
 if(P->used+n+1>P->cap){
  size_t next=P->cap?P->cap:65536;
  while(next<P->used+n+1){if(next>(size_t)UINT32_MAX/2){P->failed=1;return 0;}next*=2;}
  char *q=realloc(P->text,next);if(!q){P->failed=1;return 0;}
  P->text=q;P->cap=next;
 }
 uint32_t at=(uint32_t)P->used;
 memcpy(P->text+at,v->s,n);P->text[at+n]=0;P->used+=n+1;
 return at;
}
static uint32_t text_copy(struct xz_shlib *L, const char *s) { return text_add(L,s,strlen(s)); }
static const char *ptext_at(const struct xz_shlib_plus *P, uint32_t at) { return P->text&&at<P->used?P->text+at:""; }
static uint32_t pint(const struct xz_onelib_value *v) {
 if(v->type==XZ_OL_INT)return v->i>0&&v->i<=(int64_t)UINT32_MAX?(uint32_t)v->i:0;
 if(v->type==XZ_OL_REAL)return v->r>0&&v->r<4294967295.0?(uint32_t)v->r:0;
 return 0;
}
static int on_pcontent(void *user, int64_t rowid, const struct xz_onelib_value *v) {
 struct xz_shlib_plus *P=user;
 if(rowid<=0||rowid>=(int64_t)XZ_SHLIB_PLUS_BASE)return 0; /* no row id for it: left out */
 if(grow((void **)&P->t,&P->tcap,P->tn+1,sizeof *P->t))return XZ_OL_NOMEM;
 struct ptrack *t=&P->t[P->tn++];memset(t,0,sizeof *t);
 t->cid=(uint32_t)rowid;t->title=ptext(P,&v[1]);t->artist=pint(&v[2]);t->album=pint(&v[3]);t->genre=pint(&v[4]);
 t->label=pint(&v[5]);t->key=pint(&v[6]);t->color=pint(&v[7]);t->rating=pint(&v[8]);t->bpm=pint(&v[9]);
 t->length=pint(&v[10]);t->bitrate=pint(&v[11]);t->date=ptext(P,&v[12]);t->path=ptext(P,&v[13]);
 t->file=ptext(P,&v[14]);t->anlz=ptext(P,&v[15]);t->autoload=pint(&v[16])?1u:0u;
 t->size=pint(&v[17]);t->type=pint(&v[18]);
 if(P->has_comment)t->comment=ptext(P,&v[19]);
 if(P->has_image)t->image=pint(&v[20]);
 return P->failed?XZ_OL_NOMEM:0;
}
struct pname_scan { struct xz_shlib_plus *P; int kind; };
static int on_pname(void *user, int64_t rowid, const struct xz_onelib_value *v) {
 struct pname_scan *s=user;struct xz_shlib_plus *P=s->P;int k=s->kind;
 if(rowid<=0||rowid>(int64_t)UINT32_MAX)return 0;
 if(grow((void **)&P->names[k],&P->ncap[k],P->nn[k]+1,sizeof **P->names))return XZ_OL_NOMEM;
 P->names[k][P->nn[k]++]=(struct pname){(uint32_t)rowid,ptext(P,&v[1])};
 return P->failed?XZ_OL_NOMEM:0;
}
struct pnode_scan { struct xz_shlib_plus *P; int which; };
static int on_pnode(void *user, int64_t rowid, const struct xz_onelib_value *v) {
 struct pnode_scan *s=user;struct xz_shlib_plus *P=s->P;int w=s->which;
 if(rowid<=0||rowid>=(int64_t)XZ_SHLIB_PLUS_BASE)return 0;
 if(grow((void **)&P->nodes[w],&P->nodes_cap[w],P->nodes_n[w]+1,sizeof **P->nodes))return XZ_OL_NOMEM;
 P->nodes[w][P->nodes_n[w]++]=(struct pnode){(uint32_t)rowid,pint(&v[4]),pint(&v[1]),ptext(P,&v[2]),(uint8_t)(pint(&v[3])==1),0,0,0};
 return P->failed?XZ_OL_NOMEM:0;
}
static int on_pentry(void *user, int64_t rowid, const struct xz_onelib_value *v) {
 (void)rowid;struct pnode_scan *s=user;struct xz_shlib_plus *P=s->P;int w=s->which;
 if(grow((void **)&P->ents[w],&P->ents_cap[w],P->ents_n[w]+1,sizeof **P->ents))return XZ_OL_NOMEM;
 P->ents[w][P->ents_n[w]++]=(struct pent){pint(&v[0]),pint(&v[2]),pint(&v[1])};
 return 0;
}
static int on_ptag(void *user, int64_t rowid, const struct xz_onelib_value *v) {
 struct xz_shlib_plus *P=user;
 if(rowid<=0||rowid>=(int64_t)XZ_SHLIB_PLUS_BASE)return 0;
 if(grow((void **)&P->tags,&P->tag_cap,P->tag_n+1,sizeof *P->tags))return XZ_OL_NOMEM;
 P->tags[P->tag_n++]=(struct ptag){(uint32_t)rowid,pint(&v[1]),ptext(P,&v[2]),pint(&v[3]),pint(&v[4]),0};
 return P->failed?XZ_OL_NOMEM:0;
}
static int on_plink(void *user, int64_t rowid, const struct xz_onelib_value *v) {
 (void)rowid;struct xz_shlib_plus *P=user;
 if(grow((void **)&P->links,&P->link_cap,P->link_n+1,sizeof *P->links))return XZ_OL_NOMEM;
 P->links[P->link_n++]=(struct plink){pint(&v[0]),pint(&v[1])};
 return 0;
}
static int by_pname(const void *a, const void *b) { uint32_t x=((const struct pname *)a)->id,y=((const struct pname *)b)->id;return x<y?-1:x>y; }
static int by_pent(const void *a, const void *b) {
 const struct pent *x=a,*y=b;
 if(x->node!=y->node)return x->node<y->node?-1:1;
 if(x->seq!=y->seq)return x->seq<y->seq?-1:1;
 return x->content<y->content?-1:x->content>y->content;
}
static const struct pname *pname_find(const struct xz_shlib_plus *P, int k, uint32_t id) {
 uint32_t lo=0,hi=P->nn[k];
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(P->names[k][mid].id<id)lo=mid+1;else hi=mid;}
 return lo<P->nn[k]&&P->names[k][lo].id==id?&P->names[k][lo]:NULL;
}
static const struct ptrack *ptrack_find(const struct xz_shlib_plus *P, uint32_t cid) {
 uint32_t lo=0,hi=P->tn;
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(P->t[mid].cid<cid)lo=mid+1;else hi=mid;}
 return lo<P->tn&&P->t[lo].cid==cid?&P->t[lo]:NULL;
}
void xz_shlib_plus_free(struct xz_shlib_plus *P) {
 if(!P)return;
 free(P->text);free(P->t);for(int k=0;k<PN_COUNT;k++)free(P->names[k]);
 for(int w=0;w<2;w++){free(P->nodes[w]);free(P->ents[w]);}
 free(P->tags);free(P->links);free(P);
}
uint32_t xz_shlib_plus_tracks(const struct xz_shlib_plus *P) { return P?P->tn:0; }
int xz_shlib_plus_read(const char *path, const int *cancel, struct xz_shlib_plus **out, struct xz_shlib_plus_info *info) {
 if(info)memset(info,0,sizeof *info);
 if(!out)return XZ_OL_DAMAGED;
 *out=NULL;
 struct xz_onelib *db=NULL;
 int rc=xz_onelib_open(path,cancel,&db);
 struct xz_shlib_plus *P=rc?NULL:calloc(1,sizeof *P);
 if(!rc&&!P)rc=XZ_OL_NOMEM;
 if(!rc){
  P->used=1;P->cap=65536;P->text=malloc(P->cap); /* offset 0 = "" */
  if(!P->text)rc=XZ_OL_NOMEM;else P->text[0]=0;
 }
 if(!rc){
  P->has_image=xz_onelib_has_column(db,"content","image_id");P->has_comment=xz_onelib_has_column(db,"content","djComment");
  static const char *const content[]={"content_id","title","artist_id_artist","album_id","genre_id","label_id","key_id",
   "color_id","rating","bpmx100","length","bitrate","dateAdded","path","fileName","analysisDataFilePath","isHotCueAutoLoadOn",
   "fileSize","fileType","djComment","image_id"};
  rc=xz_onelib_scan(db,"content",content,P->has_image?21:20,on_pcontent,P); /* a missing column reads NULL */
 }
 static const char *const name_tables[PN_COUNT][2]={{"artist","artist_id"},{"album","album_id"},{"genre","genre_id"},
  {"label","label_id"},{"key","key_id"},{"color","color_id"},{"image","image_id"}};
 for(int k=0;!rc&&k<PN_COUNT;k++){
  if(k==PN_IMAGE&&!xz_onelib_has_column(db,"image","path"))continue;
  const char *cols[2]={name_tables[k][1],k==PN_IMAGE?"path":"name"};struct pname_scan s={P,k};
  rc=xz_onelib_scan(db,name_tables[k][0],cols,2,on_pname,&s);
  if(rc==XZ_OL_NO_TABLE)rc=0;
 }
 static const char *const node_tables[2][2]={{"playlist","playlist_content"},{"history","history_content"}};
 for(int w=0;!rc&&w<2;w++){
  const char *cols[5]={w?"history_id":"playlist_id","sequenceNo","name","attribute",w?"history_id_parent":"playlist_id_parent"};
  struct pnode_scan s={P,w};
  rc=xz_onelib_scan(db,node_tables[w][0],cols,5,on_pnode,&s);
  if(rc==XZ_OL_NO_TABLE)rc=0;
  const char *ecols[3]={cols[0],"content_id","sequenceNo"};
  if(!rc&&(rc=xz_onelib_scan(db,node_tables[w][1],ecols,3,on_pentry,&s))==XZ_OL_NO_TABLE)rc=0;
 }
 if(!rc){
  const char *cols[5]={"myTag_id","sequenceNo","name","attribute","myTag_id_parent"};
  if((rc=xz_onelib_scan(db,"myTag",cols,5,on_ptag,P))==XZ_OL_NO_TABLE)rc=0;
  const char *lcols[2]={"myTag_id","content_id"};
  if(!rc&&(rc=xz_onelib_scan(db,"myTag_content",lcols,2,on_plink,P))==XZ_OL_NO_TABLE)rc=0;
 }
 if(info&&db){
  const struct xz_onelib_stats *st=xz_onelib_stats(db);
  info->kdf_ms=st->kdf_ms;info->key_cached=st->key_cached;info->pages_read=st->pages_read;
 }
 xz_onelib_close(db);
 if(!rc){
  for(int k=0;k<PN_COUNT;k++)if(P->nn[k])qsort(P->names[k],P->nn[k],sizeof **P->names,by_pname);
  for(int w=0;w<2;w++){
   if(P->ents_n[w])qsort(P->ents[w],P->ents_n[w],sizeof **P->ents,by_pent);
   /* each node's entries: a run of the sorted array */
   for(uint32_t i=0;i<P->nodes_n[w];i++){
    struct pnode *n=&P->nodes[w][i];uint32_t lo=0,hi=P->ents_n[w];
    while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(P->ents[w][mid].node<n->id)lo=mid+1;else hi=mid;}
    n->first=lo;while(lo<P->ents_n[w]&&P->ents[w][lo].node==n->id)lo++;
    n->count=lo-n->first;
   }
  }
 }
 if(info){info->code=rc;info->tracks=P&&!rc?P->tn:0;info->playlists=P&&!rc?P->nodes_n[0]:0;}
 if(rc){xz_shlib_plus_free(P);return rc;}
 *out=P;return 0;
}

/* The key of a path: '\' as '/', repeated '/' collapsed, a leading '/', ASCII folded. Returns its length (bounded). */
static size_t path_key(const char *s, char *out, size_t cap) {
 size_t n=0;
 if(cap<2)return 0;
 out[n++]='/';
 for(;*s&&n+1<cap;s++){
  char c=*s=='\\'?'/':*s;
  if(c>='A'&&c<='Z')c=(char)(c+32);
  if(c=='/'&&out[n-1]=='/')continue;
  out[n++]=c;
 }
 out[n]=0;return n;
}
static uint64_t hash64(const char *s, size_t n) {
 uint64_t h=1469598103934665603ull;
 for(size_t i=0;i<n;i++){h^=(unsigned char)s[i];h*=1099511628211ull;}
 return h?h:1;
}
/* Open addressing over track indexes, by the hash of the path key. */
struct path_table { uint64_t *hash; uint32_t *index; uint32_t cap; };
static int path_table_make(const struct xz_shlib *L, struct path_table *T) {
 memset(T,0,sizeof *T);
 uint32_t cap=1024;while(cap<L->count*2u+2u)cap*=2;
 T->hash=calloc(cap,sizeof *T->hash);T->index=calloc(cap,sizeof *T->index);T->cap=cap;
 if(!T->hash||!T->index)return -1;
 char key[1100];
 for(uint32_t i=0;i<L->count;i++){
  size_t n=path_key(xz_shlib_text(L,L->tracks[i].file_path),key,sizeof key);
  uint64_t h=hash64(key,n);uint32_t at=(uint32_t)h&(cap-1);
  while(T->hash[at])at=(at+1)&(cap-1);
  T->hash[at]=h;T->index[at]=i;
 }
 return 0;
}
static void path_table_free(struct path_table *T) { free(T->hash);free(T->index); }
/* The library's track index for the path of key k (n bytes), or UINT32_MAX. */
static uint32_t path_find_at(const struct xz_shlib *L, const struct path_table *T, const char *k, size_t n) {
 uint64_t h=hash64(k,n);char other[1100];
 for(uint32_t at=(uint32_t)h&(T->cap-1);T->hash[at];at=(at+1)&(T->cap-1)){
  if(T->hash[at]!=h)continue;
  const struct xz_shlib_track *t=&L->tracks[T->index[at]];
  size_t m=path_key(xz_shlib_text(L,t->file_path),other,sizeof other);
  if(m==n&&!memcmp(other,k,n))return T->index[at];
 }
 return UINT32_MAX;
}
static const struct xz_shlib_track *path_find(const struct xz_shlib *L, const struct path_table *T, const char *k, size_t n) {
 uint32_t idx=path_find_at(L,T,k,n);
 return idx==UINT32_MAX?NULL:&L->tracks[idx];
}
uint64_t xz_shlib_path_digest(const struct xz_shlib *L) {
 uint64_t sum=0,mix=0,own=0;char key[1100];
 for(uint32_t i=0;L&&i<L->count;i++){
  if(L->tracks[i].id>=XZ_SHLIB_PLUS_BASE)continue;
  size_t n=path_key(xz_shlib_text(L,L->tracks[i].file_path),key,sizeof key);
  uint64_t h=hash64(key,n);sum+=h;mix^=h*0x9e3779b97f4a7c15ull;own++;
 }
 return sum^(mix<<1)^own;
}
static int by_u64(const void *a, const void *b) { uint64_t x=*(const uint64_t *)a,y=*(const uint64_t *)b;return x<y?-1:x>y; }
int xz_shlib_path_hashes(const struct xz_shlib *L, uint64_t **out, uint32_t *count) {
 *out=NULL;*count=0;
 if(!L)return -1;
 uint64_t *h=malloc((size_t)(L->count?L->count:1)*sizeof *h);
 if(!h)return -1;
 uint32_t n=0;char key[1100];
 for(uint32_t i=0;i<L->count;i++){
  if(L->tracks[i].id>=XZ_SHLIB_PLUS_BASE)continue;
  size_t k=path_key(xz_shlib_text(L,L->tracks[i].file_path),key,sizeof key);
  h[n++]=hash64(key,k);
 }
 if(n)qsort(h,n,sizeof *h,by_u64);
 *out=h;*count=n;return 0;
}
uint32_t xz_shlib_plus_missing_hashes(const struct xz_shlib_plus *P, const uint64_t *hashes, uint32_t count) {
 uint32_t missing=0;char key[1100];
 for(uint32_t i=0;P&&i<P->tn;i++){
  if(!*ptext_at(P,P->t[i].path))continue; /* no file: never a row */
  size_t n=path_key(ptext_at(P,P->t[i].path),key,sizeof key);
  uint64_t h=hash64(key,n);
  if(!count||!bsearch(&h,hashes,count,sizeof *hashes,by_u64))missing++;
 }
 return missing;
}
uint32_t xz_shlib_plus_missing(const struct xz_shlib *L, const struct xz_shlib_plus *P) {
 if(!P)return 0;
 struct path_table T;uint32_t missing=0;char key[1100];
 if(!L||!L->count)return P->tn;
 if(path_table_make(L,&T)){path_table_free(&T);return P->tn;}
 for(uint32_t i=0;i<P->tn;i++){
  if(!*ptext_at(P,P->t[i].path))continue;
  size_t n=path_key(ptext_at(P,P->t[i].path),key,sizeof key);
  if(!path_find(L,&T,key,n))missing++;
 }
 path_table_free(&T);
 return missing;
}

/* Names to the export's group ids (ARTIST, ALBUM, GENRE, KEY): the first track's id for each name. */
struct name_table { uint64_t *hash; uint32_t *id; uint32_t *name; uint32_t cap, n; };
static int name_put(struct name_table *T, const struct xz_shlib *L, uint32_t name, uint32_t id);
static int name_room(struct name_table *T, const struct xz_shlib *L) {
 if((T->n+1)*2<=T->cap)return 0;
 uint32_t cap=T->cap?T->cap*2:1024;
 struct name_table N={calloc(cap,sizeof *N.hash),calloc(cap,sizeof *N.id),calloc(cap,sizeof *N.name),cap,0};
 if(!N.hash||!N.id||!N.name){free(N.hash);free(N.id);free(N.name);return -1;}
 for(uint32_t i=0;i<T->cap;i++)if(T->hash[i])name_put(&N,L,T->name[i],T->id[i]);
 free(T->hash);free(T->id);free(T->name);*T=N;return 0;
}
static uint32_t name_get(const struct name_table *T, const struct xz_shlib *L, const char *s) {
 if(!T->cap||!*s)return 0;
 size_t n=strlen(s);uint64_t h=hash64(s,n);
 for(uint32_t at=(uint32_t)h&(T->cap-1);T->hash[at];at=(at+1)&(T->cap-1))
  if(T->hash[at]==h&&!strcmp(xz_shlib_text(L,T->name[at]),s))return T->id[at];
 return 0;
}
static int name_put(struct name_table *T, const struct xz_shlib *L, uint32_t name, uint32_t id) {
 const char *s=xz_shlib_text(L,name);
 if(!*s||!id||name_get(T,L,s))return 0;
 if(name_room(T,L))return -1;
 uint64_t h=hash64(s,strlen(s));uint32_t at=(uint32_t)h&(T->cap-1);
 while(T->hash[at])at=(at+1)&(T->cap-1);
 T->hash[at]=h;T->id[at]=id;T->name[at]=name;T->n++;return 0;
}
static void name_free(struct name_table *T) { free(T->hash);free(T->id);free(T->name); }

/* A Plus node (playlist, folder or HISTORY session) to the library's node: same name under the same (mapped) parent,
   else a new node. Parents first; depth bounded against a loop in the file. */
static uint32_t map_node(struct xz_shlib *L, const struct xz_shlib_plus *P, struct pnode *pn, int w, int depth) {
 if(pn->row)return pn->row;
 if(depth>16){pn->row=UINT32_MAX;return UINT32_MAX;}
 uint32_t parent=0;
 if(pn->parent&&!w){
  struct pnode *pp=NULL;
  for(uint32_t i=0;i<P->nodes_n[w];i++)if(P->nodes[w][i].id==pn->parent){pp=&P->nodes[w][i];break;}
  parent=pp&&pp->folder?map_node(L,P,pp,w,depth+1):0;
  if(parent==UINT32_MAX){pn->row=UINT32_MAX;return UINT32_MAX;}
 }
 struct node **nodes=w?&L->history:&L->playlists;uint32_t *count=w?&L->history_count:&L->playlist_count,*cap=w?&L->history_cap:&L->playlist_cap;
 const char *name=ptext_at(P,pn->name);
 for(uint32_t i=0;i<*count;i++){
  const struct node *n=&(*nodes)[i];
  if((w||n->parent==parent)&&!!n->folder==!!pn->folder&&!strcmp(xz_shlib_text(L,n->name),name)){pn->row=n->id;return n->id;}
 }
 if(grow((void **)nodes,cap,*count+1,sizeof **nodes)){L->failed=1;pn->row=UINT32_MAX;return UINT32_MAX;}
 uint32_t id=XZ_SHLIB_PLUS_BASE+pn->id;
 struct node made={0};made.id=id;made.parent=w?0:parent;made.sort=XZ_SHLIB_PLUS_BASE+pn->seq;
 made.name=text_add(L,name,strlen(name));made.folder=pn->folder;made.entries=0;made.plus_only=1;
 (*nodes)[(*count)++]=made;
 pn->row=id;return id;
}
static struct node *node_by_id(struct node *n, uint32_t count, uint32_t id) {
 for(uint32_t i=0;i<count;i++)if(n[i].id==id)return &n[i];
 return NULL;
}
static int plus_entry_add(struct xz_shlib *L, uint32_t id) {
 if(grow((void **)&L->plus_entries,&L->plus_entry_cap,L->plus_entry_count+1,sizeof *L->plus_entries))return -1;
 L->plus_entries[L->plus_entry_count++]=id;return 0;
}
/* Every export entry of the playlists (or HISTORY) as (node, track), sorted: one walk of the entry table for the
   "not already in it" rule (a walk per playlist made the merge quadratic: 9 s at 19,500 tracks on x86). */
struct pair { uint32_t node, track; };
struct pairs { struct pair *p; uint32_t n, cap; int failed; };
static int on_pair(void *user, uint32_t node, uint32_t track) {
 struct pairs *s=user;
 if(grow((void **)&s->p,&s->cap,s->n+1,sizeof *s->p)){s->failed=1;return 1;}
 s->p[s->n++]=(struct pair){node,track};return 0;
}
static int by_pair(const void *a, const void *b) {
 const struct pair *x=a,*y=b;
 if(x->node!=y->node)return x->node<y->node?-1:1;
 return x->track<y->track?-1:x->track>y->track;
}
static int export_pairs(struct xz_shlib *L, int history, struct pairs *out) {
 memset(out,0,sizeof *out);
 if(!L->db)return 0;
 pdb_reset(L->db,L->mark);
 int rc=pdb_each_entry(L->db,history,on_pair,out);
 pdb_reset(L->db,L->mark);
 if(rc!=PDB_OK||out->failed){free(out->p);memset(out,0,sizeof *out);return -1;}
 if(out->n)qsort(out->p,out->n,sizeof *out->p,by_pair);
 return 0;
}
static int pairs_have(const struct pairs *s, uint32_t node, uint32_t track) {
 struct pair want={node,track};
 return s->n&&bsearch(&want,s->p,s->n,sizeof *s->p,by_pair)!=NULL;
}
static int merge_nodes(struct xz_shlib *L, struct xz_shlib_plus *P, int w) {
 struct pairs have;
 if(export_pairs(L,w,&have))return -1;
 for(uint32_t i=0;i<P->nodes_n[w];i++)P->nodes[w][i].row=0;
 for(uint32_t i=0;i<P->nodes_n[w];i++)if(map_node(L,P,&P->nodes[w][i],w,0)==UINT32_MAX&&L->failed){free(have.p);return -1;}
 for(uint32_t i=0;i<P->nodes_n[w];i++){
  struct pnode *pn=&P->nodes[w][i];
  if(pn->row==UINT32_MAX||(pn->folder&&!w)||!pn->count)continue;
  struct node *n=node_by_id(w?L->history:L->playlists,w?L->history_count:L->playlist_count,pn->row);
  if(!n||n->plus_count)continue; /* a second Plus node of the same name adds nothing more */
  n->plus_first=L->plus_entry_count;
  for(uint32_t k=0;k<pn->count;k++){
   const struct ptrack *t=ptrack_find(P,P->ents[w][pn->first+k].content);
   if(!t||!t->row)continue;
   if(!n->plus_only&&pairs_have(&have,n->id,t->row))continue;
   if(plus_entry_add(L,t->row)){free(have.p);return -1;}
  }
  n->plus_count=L->plus_entry_count-n->plus_first;
  if(n->plus_only)n->entries=(int32_t)n->plus_count;else if(n->entries>=0)n->entries+=(int32_t)n->plus_count;
 }
 free(have.p);
 return 0;
}
static int merge_tags(struct xz_shlib *L, struct xz_shlib_plus *P) {
 /* categories (attribute 1, parent 0) by name, then tags by (category, name) */
 uint32_t added_cats=0;
 for(int pass=0;pass<2;pass++)for(uint32_t i=0;i<P->tag_n;i++){
  struct ptag *pt=&P->tags[i];
  int category=pt->attribute==1;
  if(pass!=!category)continue;
  const char *name=ptext_at(P,pt->name);
  if(category){
   pt->row=0;
   for(uint32_t c=0;c<L->cat_count;c++)if(!strcmp(xz_shlib_text(L,L->cats[c].name),name)){pt->row=L->cats[c].id;break;}
   if(!pt->row){
    if(grow((void **)&L->cats,&L->cat_cap,L->cat_count+1,sizeof *L->cats))return -1;
    L->cats[L->cat_count++]=(struct cat){XZ_SHLIB_PLUS_BASE+pt->id,1000u+pt->seq+added_cats++,text_add(L,name,strlen(name))};
    pt->row=XZ_SHLIB_PLUS_BASE+pt->id;
   }
   continue;
  }
  uint32_t cat=0,position=UINT32_MAX;
  for(uint32_t k=0;k<P->tag_n;k++)if(P->tags[k].id==pt->parent&&P->tags[k].attribute==1){cat=P->tags[k].row;break;}
  for(uint32_t c=0;c<L->cat_count;c++)if(L->cats[c].id==cat){position=L->cats[c].position;break;}
  pt->row=0;
  for(uint32_t k=0;k<L->tag_count;k++)
   if(L->tags[k].category==cat&&!strcmp(xz_shlib_text(L,L->tags[k].name),name)){pt->row=L->tags[k].id;break;}
  if(!pt->row&&cat){
   if(grow((void **)&L->tags,&L->tag_cap,L->tag_count+1,sizeof *L->tags))return -1;
   L->tags[L->tag_count++]=(struct xz_shlib_tag){XZ_SHLIB_PLUS_BASE+pt->id,cat,position,pt->seq,text_add(L,name,strlen(name)),0};
   pt->row=XZ_SHLIB_PLUS_BASE+pt->id;
  }
 }
 /* links of Plus-only rows (an export row keeps the export's tags) */
 for(uint32_t i=0;i<P->link_n;i++){
  const struct ptrack *t=ptrack_find(P,P->links[i].content);
  if(!t||t->row<XZ_SHLIB_PLUS_BASE)continue;
  uint32_t tag=0;
  for(uint32_t k=0;k<P->tag_n;k++)if(P->tags[k].id==P->links[i].tag&&P->tags[k].attribute!=1){tag=P->tags[k].row;break;}
  if(!tag)continue;
  if(grow((void **)&L->links,&L->link_cap,L->link_count+1,sizeof *L->links))return -1;
  L->links[L->link_count++]=(struct link){tag,t->row};
 }
 if(L->link_count)qsort(L->links,L->link_count,sizeof *L->links,by_link);
 uint32_t u=0;
 for(uint32_t i=0;i<L->link_count;i++)if(!u||by_link(&L->links[u-1],&L->links[i]))L->links[u++]=L->links[i];
 L->link_count=u;
 for(uint32_t i=0;i<L->tag_count;i++){
  uint32_t lo=0,hi=L->link_count,id=L->tags[i].id;
  while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(L->links[mid].tag<id)lo=mid+1;else hi=mid;}
  uint32_t n=0;while(lo+n<L->link_count&&L->links[lo+n].tag==id)n++;
  L->tags[i].tracks=n;
 }
 if(L->tag_count)qsort(L->tags,L->tag_count,sizeof *L->tags,by_place);
 return 0;
}
int xz_shlib_merge_plus(struct xz_shlib *L, struct xz_shlib_plus *P) {
 if(!L||!P)return -1;
 struct path_table T;struct name_table names[4];memset(names,0,sizeof names);
 if(path_table_make(L,&T)){path_table_free(&T);return -1;}
 /* the export's group ids by name */
 int rc=0;
 for(uint32_t i=0;!rc&&i<L->count;i++){
  const struct xz_shlib_track *t=&L->tracks[i];
  rc=name_put(&names[0],L,t->artist,t->artist_id)||name_put(&names[1],L,t->album,t->album_id)||
     name_put(&names[2],L,t->genre,t->genre_id)||name_put(&names[3],L,t->key,t->key_id);
 }
 uint32_t had=L->count;char key[1100];
 for(uint32_t i=0;!rc&&i<P->tn;i++){
  struct ptrack *p=&P->t[i];
  const struct pname *nm;
#define PNAME(k,id) ((nm=pname_find(P,(k),(id)))?ptext_at(P,nm->name):"")
  size_t n=path_key(ptext_at(P,p->path),key,sizeof key);
  uint32_t same_idx=path_find_at(L,&T,key,n);
  if(same_idx!=UINT32_MAX){
   struct xz_shlib_track *same=&L->tracks[same_idx];
   if(!same->artwork_path&&p->image){const char *art=PNAME(PN_IMAGE,p->image);if(*art)same->artwork_path=text_copy(L,art);}
   p->row=same->id;continue;
  }
  if(!*ptext_at(P,p->path)){p->row=0;continue;} /* no file: nothing a deck could load */
  if(grow((void **)&L->tracks,&L->cap,L->count+1,sizeof *L->tracks)||
     grow((void **)&L->walk,&L->walk_cap,L->walk_count+1,sizeof *L->walk)){rc=-1;break;}
  struct xz_shlib_track *r=&L->tracks[L->count];memset(r,0,sizeof *r);
  r->id=XZ_SHLIB_PLUS_BASE+p->cid;p->row=r->id;
  const char *s;
  r->title=text_copy(L,ptext_at(P,p->title));
  r->artist=text_copy(L,PNAME(PN_ARTIST,p->artist));
  r->album=text_copy(L,PNAME(PN_ALBUM,p->album));
  r->genre=text_copy(L,PNAME(PN_GENRE,p->genre));
  r->label=text_copy(L,PNAME(PN_LABEL,p->label));
  r->key=text_copy(L,PNAME(PN_KEY,p->key));
  r->color=text_copy(L,PNAME(PN_COLOR,p->color));
  r->artwork_path=text_copy(L,PNAME(PN_IMAGE,p->image));
#undef PNAME
  r->date_added=text_copy(L,ptext_at(P,p->date));
  s=ptext_at(P,p->comment);r->comment=comment_add(L,s,strlen(s));
  r->analysis_path=text_copy(L,ptext_at(P,p->anlz));
  s=ptext_at(P,p->path);{size_t len=strlen(s),base=0;for(size_t k=0;k<len;k++)if(s[k]=='/'||s[k]=='\\')base=k+1;
   r->file_name=text_add(L,s+base,len-base);r->file_path=text_add(L,s,len);}
  /* groups: the export's of the same name, else a Plus group */
  uint32_t g;
  r->artist_id=p->artist?((g=name_get(&names[0],L,xz_shlib_text(L,r->artist)))?g:XZ_SHLIB_PLUS_BASE+p->artist):0;
  r->album_id=p->album?((g=name_get(&names[1],L,xz_shlib_text(L,r->album)))?g:XZ_SHLIB_PLUS_BASE+p->album):0;
  r->genre_id=p->genre?((g=name_get(&names[2],L,xz_shlib_text(L,r->genre)))?g:XZ_SHLIB_PLUS_BASE+p->genre):0;
  r->key_id=p->key?((g=name_get(&names[3],L,xz_shlib_text(L,r->key)))?g:XZ_SHLIB_PLUS_BASE+p->key):0;
  if(r->artist_id>=XZ_SHLIB_PLUS_BASE&&name_put(&names[0],L,r->artist,r->artist_id))rc=-1;
  if(r->album_id>=XZ_SHLIB_PLUS_BASE&&name_put(&names[1],L,r->album,r->album_id))rc=-1;
  if(r->genre_id>=XZ_SHLIB_PLUS_BASE&&name_put(&names[2],L,r->genre,r->genre_id))rc=-1;
  if(r->key_id>=XZ_SHLIB_PLUS_BASE&&name_put(&names[3],L,r->key,r->key_id))rc=-1;
  r->bpm_x100=p->bpm;r->duration_ms=p->length<=4294967u?p->length*1000u:0;r->bitrate=p->bitrate;
  r->rating=(uint8_t)(p->rating>5?5:p->rating);r->color_id=(uint8_t)(p->color<=8?p->color:0);r->autoload_hot_cues=(uint8_t)p->autoload;
  r->file_size=p->size;r->file_type=(uint8_t)(p->type<=255?p->type:0);
  L->walk[L->walk_count++]=r->id;
  L->count++;
  if(L->failed)rc=-1;
 }
 path_table_free(&T);for(int k=0;k<4;k++)name_free(&names[k]);
 L->plus_tracks+=L->count-had;
 if(!rc&&L->count>had)qsort(L->tracks,L->count,sizeof *L->tracks,by_id);
 if(!rc)rc=merge_nodes(L,P,0);
 if(!rc)rc=merge_nodes(L,P,1);
 if(!rc)rc=merge_tags(L,P);
 if(L->failed)rc=-1;
 free(L->title_order);L->title_order=NULL;
 /* Give back the growth slack, as the open does (nothing else has seen this library yet). */
 if(!rc){
  if(L->text_cap>L->text_used){char *q=realloc(L->text,L->text_used);if(q){L->text=q;L->text_cap=L->text_used;}}
  if(L->cap>L->count&&L->count){void *q=realloc(L->tracks,(size_t)L->count*sizeof *L->tracks);if(q){L->tracks=q;L->cap=L->count;}}
  if(L->walk_cap>L->walk_count&&L->walk_count){void *q=realloc(L->walk,(size_t)L->walk_count*sizeof *L->walk);if(q){L->walk=q;L->walk_cap=L->walk_count;}}
  if(L->plus_entry_cap>L->plus_entry_count&&L->plus_entry_count){void *q=realloc(L->plus_entries,(size_t)L->plus_entry_count*sizeof *L->plus_entries);if(q){L->plus_entries=q;L->plus_entry_cap=L->plus_entry_count;}}
 }
 return rc;
}
int xz_shlib_open_plus(const char *path, const int *cancel, struct xz_shlib **out, struct xz_shlib_plus_info *info) {
 if(!out)return -1;
 *out=NULL;
 struct xz_shlib_plus *P=NULL;
 if(xz_shlib_plus_read(path,cancel,&P,info))return -1;
 struct xz_shlib *L=calloc(1,sizeof *L);
 if(!L||text_add(L,"",0)!=0||xz_shlib_merge_plus(L,P)){xz_shlib_plus_free(P);xz_shlib_free(L);return -1;}
 xz_shlib_plus_free(P);
 if(cancel&&__atomic_load_n(cancel,__ATOMIC_ACQUIRE)){xz_shlib_free(L);return -1;}
 *out=L;return 0;
}
uint32_t xz_shlib_plus_count(const struct xz_shlib *L) { return L?L->plus_tracks:0; }

/* ---- A stick without a rekordbox library, by folder (usb_folders.h) ----
   The walk as it stands now, as a library: each music file is a track (id XZ_SHLIB_PLUS_BASE + 1 + its walk index, so
   ids never change as the walk goes on and the database seam gives decks 1/2 its row like a Device Library Plus row),
   titled by its file name; the walk's folders are the FOLDER tree (folder id = the walk's, 0 = the root), a folder the
   walk has not read yet is marked unread. The analysis path is where stock looks for the file's rekordbox analysis
   (xz_usbf_anlz_path), so a file rekordbox analysed brings its waveform, grid and cues by path. */
int xz_shlib_open_folders(const struct xz_usbf *w, int library_unread, struct xz_shlib **out) {
 if(!out)return -1;
 *out=NULL;
 if(!w)return -1;
 struct xz_shlib *L=calloc(1,sizeof *L);
 if(!L||text_add(L,"",0)!=0){xz_shlib_free(L);return -1;}
 L->by_folder=library_unread?2:1;
 uint32_t nf=xz_usbf_file_count(w),nd=xz_usbf_folder_count(w);
 if(nd<1){xz_shlib_free(L);return -1;}
 L->tracks=malloc((size_t)(nf?nf:1)*sizeof *L->tracks);L->cap=nf;
 L->walk=malloc((size_t)(nf?nf:1)*sizeof *L->walk);L->walk_cap=nf;
 L->track_dir=malloc((size_t)(nf?nf:1)*sizeof *L->track_dir);
 L->dir_unread=calloc(nd,1);
 if(!L->tracks||!L->walk||!L->track_dir||!L->dir_unread){xz_shlib_free(L);return -1;}
 char path[2048],anlz[96];
 for(uint32_t j=0;j<nf;j++){
  const struct xz_usbf_file *f=xz_usbf_file(w,j);
  if(!f||xz_usbf_file_path(w,j,path,sizeof path)<0||xz_usbf_anlz_path(path,anlz,sizeof anlz))continue;
  struct xz_shlib_track *r=&L->tracks[L->count];memset(r,0,sizeof *r);
  r->id=XZ_SHLIB_PLUS_BASE+1u+j;
  const char *name=xz_usbf_text(w,f->name);
  r->file_name=r->title=text_add(L,name,strlen(name));
  r->file_path=text_add(L,path,strlen(path));
  r->analysis_path=text_add(L,anlz,strlen(anlz));
  r->file_type=f->type;
  L->track_dir[L->count]=f->folder;
  L->walk[L->walk_count++]=r->id;
  L->count++;
 }
 for(uint32_t i=1;i<nd;i++){
  const struct xz_usbf_folder *f=xz_usbf_folder(w,i);
  const char *name=xz_usbf_text(w,f->name);
  if(grow((void **)&L->dirs,&L->dir_cap,L->dir_count+1,sizeof *L->dirs)){xz_shlib_free(L);return -1;}
  uint32_t at=dir_name_add(L,name,strlen(name));
  if(at==UINT32_MAX){xz_shlib_free(L);return -1;}
  L->dirs[L->dir_count++]=(struct dir){f->parent,at};
 }
 for(uint32_t i=0;i<nd;i++)if(xz_usbf_folder(w,i)->state==XZ_USBF_UNREAD){L->dir_unread[i]=1;L->folders_unread++;}
 L->dirs_state=1;
 if(L->failed){xz_shlib_free(L);return -1;}
 if(L->text_cap>L->text_used){char *q=realloc(L->text,L->text_used);if(q){L->text=q;L->text_cap=L->text_used;}}
 *out=L;return 0;
}
