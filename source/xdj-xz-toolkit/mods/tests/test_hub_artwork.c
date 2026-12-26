/* SPDX-License-Identifier: MIT */
/* Album covers with several sticks on a USB hub: the real shell_runtime.c, artwork worker and libraries over the folder
   tree of test_hub_runtime.c. Every stick names its files alike (00000.jpg...) and numbers its tracks alike, as
   rekordbox does, and has pictures of one colour. Checked: browse rows, the INFO of decks 1/2, the headers of decks 3/4
   and their jog displays show the picture of the track's own stick, from every slot, after a stick swap, an eject and a
   hand-over; rows on screen survive scrolling under a busy cache.
   argv[1]: an empty folder with a short path; argv[2]: an export.pdb of 48 tracks with artwork. */
#define main hub_runtime_main
#include "test_hub_runtime.c"
#undef main
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#include "../vendor/stb/stb_image_write.h"

/* ---- the artwork cache, busy when the test says so ---- */
enum xz_shart_status worker_shart_query(struct xz_shart *ctx,int slot,uint64_t generation,uint32_t track_id,const char *usb_root,
 const char *artwork_rel,int kind,uint16_t *out,size_t cap,uint32_t *io_rev,int *out_side);
static int cache_busy;
enum xz_shart_status xz_shart_query(struct xz_shart *ctx,int slot,uint64_t generation,uint32_t track_id,const char *usb_root,
 const char *artwork_rel,int kind,uint16_t *out,size_t cap,uint32_t *io_rev,int *out_side){
 return cache_busy?XZ_SHART_BUSY:worker_shart_query(ctx,slot,generation,track_id,usb_root,artwork_rel,kind,out,cap,io_rev,out_side);
}
/* ---- decks 3 and 4, and their jog displays ---- */
static struct xz_extra_decks players;
int xz_extra_decks_snapshot(struct xz_extra_decks *out){*out=players;return 1;}
int xz_extra_decks_snapshot_held(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){(void)hold;*out=players;return 1;}
void xz_extra_decks_release_analysis(struct xz_extra_decks *out,struct xz_extra_analysis_hold *hold){(void)out;(void)hold;}
uint32_t xz_extra_decks_epoch(void){return 0;}
static struct { pthread_mutex_t lock; struct xz_jog_art_key key; uint32_t bytes; int sets; } jog[2]={{.lock=PTHREAD_MUTEX_INITIALIZER},{.lock=PTHREAD_MUTEX_INITIALIZER}};
int xz_jog_display_runtime_set_artwork(int deck,const struct xz_jog_art_key *key,const uint8_t *jpeg,uint32_t bytes){
 pthread_mutex_lock(&jog[deck].lock);
 jog[deck].bytes=bytes;if(bytes){assert(jpeg);jog[deck].key=*key;jog[deck].sets++;}
 pthread_mutex_unlock(&jog[deck].lock);return 0;
}
static uint32_t jog_bytes(int d){pthread_mutex_lock(&jog[d].lock);uint32_t n=jog[d].bytes;pthread_mutex_unlock(&jog[d].lock);return n;}
static int jog_sets(int d){pthread_mutex_lock(&jog[d].lock);int n=jog[d].sets;pthread_mutex_unlock(&jog[d].lock);return n;}
static uint32_t content=1;
static void deck_loads(int d,int slot,uint32_t id){
 players.deck[d]=(struct xz_extra_deck){.loaded=1,.source=slot+1,.track_id=id,.jog_content_epoch=++content};
 players.deck[d].timeline.media_generation=xz_extra_source_generation(slot+1);
}

/* ---- pictures: stick (port, i) has the colour of the bits of port * 4 + i + 1 ---- */
enum { TRACKS=48 };
static int color_of(int port,int i){return port*4+i+1;}
static uint32_t jog_size[8];
static void pictures_of(int port,int i,int color){
 char dir[400],path[500];unsigned char px[144*144*3];
 for(int n=0;n<144*144*3;n++)px[n]=color>>(n%3)&1?250:0;
 snprintf(dir,sizeof dir,"%s/PIONEER/Artwork",root_of(port,i));dir_at(dir);
 for(int n=0;n<TRACKS;n++){
  snprintf(path,sizeof path,"%s/%05d.jpg",dir,n);assert(stbi_write_jpg(path,16,16,3,px,90));
  int side=32+16*color;snprintf(path,sizeof path,"%s/%05d_m.jpg",dir,n);assert(stbi_write_jpg(path,side,side,3,px,90));
 }
 struct stat st;assert(!stat(path,&st));jog_size[color]=(uint32_t)st.st_size;
}
static int color_in(const uint16_t *px,int side){
 uint16_t p=px[side*side/2+side/2];int r=p>>11,g=p>>6&31,b=p&31;
 assert((r<6||r>24)&&(g<6||g>24)&&(b<6||b>24));return (r>24)|(g>24)<<1|(b>24)<<2;
}
#define WAIT(what) do{int w_=0;while(!(what)){usleep(1000);w_++;assert(w_<5000&&#what);}}while(0)
static void settle(void){usleep(300000);} /* longer than the artwork worker's own wait */

/* ---- what is on the screens ---- */
static void open_list(int slot){
 struct list_slot *ls=&lists[L_BROWSE];browse_source=slot;fill_browse(usb[slot].lib);
 struct xz_shpl_set none;xz_shpl_init(&none);struct xz_shlib_request req=ls->req;req.edits=&none;
 struct xz_shlib_list *result=NULL;assert(!xz_shlib_build(usb[slot].lib,&req,&result)&&result->total==TRACKS);
 retire_list(ls->result);ls->result=result;ls->built=ls->wanted;drain_retired();fill_browse(usb[slot].lib);
 assert(browse.window_count==XZ_SHELL_BROWSE_WINDOW);
}
/* The colour every row shows, 0 when none does, -1 when they differ. */
static int rows_color(void){
 fill_browse(usb[browse_source].lib);int all=-2;
 for(int i=0;i<browse.window_count;i++){
  int c=(rows[i].known>>XZ_SHELL_RF_ARTWORK&1u)&&rows[i].artwork?color_in(rows[i].artwork,rows[i].artwork_side):0;
  all=all==-2||all==c?c:-1;
 }
 return all;
}
static int header_color(int d){ /* DECK 3 or 4 on the play screen */
 extra_refresh_locked(now_ms());const struct xz_shell_deck *k=&model.deck[2+d];
 return (k->known&K(ARTWORK))&&k->artwork?color_in(k->artwork,k->artwork_side):0;
}
static int info_color(int d){ /* DECK 1 or 2 */
 fill_info();const struct xz_shell_info_track *t=&info_model.deck[d];
 return (t->known&XZ_SHELL_KNOWN(XZ_SHELL_I_ARTWORK))&&t->artwork?color_in(t->artwork,t->artwork_side):0;
}
static void tick(void){clock_ms+=250;history_tick(now_ms());}
static void jog_shows(int d,int color){
 WAIT((tick(),jog_bytes(d)==jog_size[color]));
 assert(jog[d].key.content==players.deck[d].jog_content_epoch&&jog[d].key.source==players.deck[d].source&&
  jog[d].key.media_generation==players.deck[d].timeline.media_generation);
}

int main(int argc,char **argv){
 assert(argc==3&&strlen(argv[1])<40);snprintf(base,sizeof base,"%s",argv[1]);pdb=argv[2];
 static char media[256],block[256],info[256],none[256];
 snprintf(media,sizeof media,"%s/media",base);snprintf(block,sizeof block,"%s/block",base);snprintf(info,sizeof info,"%s/mountinfo",base);snprintf(none,sizeof none,"%s/mounts",base);
 tree=(struct xz_shmedia_paths){info,media,block,none};snprintf(hub_params,sizeof hub_params,"%s/params",base);dir_at(hub_params);text_at(none,"");
 param("apply","Y\n");param("music_hubs","Y\n");param("loopback_port","0\n");param("shared_hub","Y\n");hubs(0,0);
 sticks_make();for(int port=0;port<2;port++)for(int i=0;i<3;i++)pictures_of(port,i,color_of(port,i));
 for(int a=1;a<8;a++)for(int b=1;b<a;b++)assert(!jog_size[a]||jog_size[a]!=jog_size[b]);
 xz_shell_init(&shell);load_enabled=1;guards|=1u<<G_LOAD;model.deck_count=2;players.route_up=1;
 for(int k=0;k<L_COUNT;k++)list_reset(&lists[k],k);
 art_ctx=xz_shart_create(artwork_ready_cb,NULL);assert(art_ctx);xz_shart_on_file(art_ctx,jog_art_ready,NULL);

 /* One stick on each port, no hub. */
 plug(0,0);plug(1,0);look();assert(usb[0].lib&&usb[1].lib);
 open_list(0);WAIT(rows_color()==color_of(0,0));open_list(1);WAIT(rows_color()==color_of(1,0));
 deck_loads(0,0,1);deck_loads(1,1,1);jog_shows(0,color_of(0,0));jog_shows(1,color_of(1,0));
 WAIT(header_color(0)==color_of(0,0)&&header_color(1)==color_of(1,0));
 int sets=jog_sets(0);for(int i=0;i<8;i++)tick();
 settle();assert(jog_sets(0)==sets); /* once a load */
 puts("PASS one stick a port: rows, headers and jog displays");

 /* Scrolling while the artwork worker holds the cache: the rows that stay on screen keep their covers. */
 open_list(0);WAIT(rows_color()==color_of(0,0));
 cache_busy=1;lists[L_BROWSE].window_start=5;fill_browse(usb[0].lib);
 for(int i=0;i<XZ_SHELL_BROWSE_WINDOW;i++){
  int has_it=(rows[i].known>>XZ_SHELL_RF_ARTWORK&1u)!=0;assert(rows[i].id==(uint32_t)i+6u&&has_it==(i<XZ_SHELL_BROWSE_WINDOW-5));
  if(has_it)assert(color_in(rows[i].artwork,rows[i].artwork_side)==color_of(0,0));
 }
 open_list(1);assert(rows_color()==0); /* another stick's rows never borrow them, whatever their ids */
 cache_busy=0;WAIT(rows_color()==color_of(1,0));
 puts("PASS scrolling under a busy cache: no row on screen goes blank, none shows another stick's cover");

 /* Three sticks on USB 1, two on USB 2; stock works from the second and the first. */
 hubs(1,1);plug(0,1);plug(0,2);plug(1,1);
 stock[0].known=1;stock_list(0,0);stock_list(0,1);stock_list(0,2);stock_take(0,root_of(0,1));
 stock[1].known=1;stock_list(1,0);stock_list(1,1);stock_take(1,root_of(1,0));look();
 static const struct { int slot,port,i; } drive[5]={{0,0,0},{2,0,1},{3,0,2},{1,1,0},{6,1,1}};
 for(int k=0;k<5;k++)assert(usb[drive[k].slot].lib);
 for(int k=0;k<5;k++){
  int slot=drive[k].slot,color=color_of(drive[k].port,drive[k].i);
  open_list(slot);WAIT(rows_color()==color);
  deck_loads(k&1,slot,7);jog_shows(k&1,color);WAIT(header_color(k&1)==color);
 }
 puts("PASS hub: every stick's rows, headers and jog covers, selected by stock or not");

 /* DECK 3 plays on from RAM. Its stick is pulled and another one takes the slot, with other tracks of the same ids. */
 deck_loads(0,3,7);jog_shows(0,color_of(0,2));WAIT(header_color(0)==color_of(0,2));
 deck_loads(1,2,7);jog_shows(1,color_of(0,1));
 pull(0,2);stock_drop(0,root_of(0,2));look();assert(!usb[3].lib);
 tick();assert(!jog_bytes(0)&&!header_color(0)&&jog_bytes(1)==jog_size[color_of(0,1)]);
 pictures_of(0,2,7);plug(0,2);look();assert(usb[3].lib);
 for(int i=0;i<20;i++){tick();usleep(10000);assert(!jog_bytes(0)&&!header_color(0));} /* nor the new stick's cover */
 open_list(3);WAIT(rows_color()==7);
 deck_loads(0,3,7);jog_shows(0,7);WAIT(header_color(0)==7);
 puts("PASS swap: the old track shows no cover of the stick that took its slot; the next load shows the new one");

 /* A swap between two looks at the mounts: the same path, a new mount. */
 pull(0,2);pictures_of(0,2,color_of(0,2));plug(0,2);look();
 open_list(3);WAIT(rows_color()==color_of(0,2));assert(!header_color(0));
 deck_loads(0,3,7);jog_shows(0,color_of(0,2));

 /* EJECT hides the mount first: its covers go, the siblings' stay. It was refused: they come back. */
 sets=jog_sets(1);snprintf(hidden,sizeof hidden,"%s",root_of(0,2));look();tick();
 assert(!usb[3].lib&&!jog_bytes(0)&&!header_color(0)&&jog_sets(1)==sets&&jog_bytes(1)==jog_size[color_of(0,1)]);
 WAIT(header_color(1)==color_of(0,1));
 hidden[0]=0;look();assert(usb[3].lib);open_list(3);WAIT(rows_color()==color_of(0,2));
 deck_loads(0,3,9);jog_shows(0,color_of(0,2));WAIT(header_color(0)==color_of(0,2));
 puts("PASS eject: that stick's covers go and its siblings' stay; refused, they are read again");

 /* Hand-over: DECK 1 plays stock's stick from RAM, it is pulled, and stock moves to a sibling. */
 deck_holds(0,2,7);WAIT(info_color(0)==color_of(0,1));
 pull(0,1);xz_shell_runtime_usb_pulled(1,1);stock_drop(0,root_of(0,1));stock_take(0,"");look();
 stock_take(0,root_of(0,0));look();assert(stock_slot[0]==0);
 for(int i=0;i<20;i++){assert(!info_color(0));usleep(5000);} /* not the same track number of the stick stock took */
 record[0].state=7;struct loaded now=read_loaded(0);native_sync_observe_locked(0,&now);deck_holds(0,2,7);
 WAIT(info_color(0)==color_of(0,0));
 open_list(0);WAIT(rows_color()==color_of(0,0));
 puts("PASS hand-over: a track of the pulled stick never takes its successor's cover; the next load does");

 xz_shart_destroy(art_ctx);art_ctx=NULL;
 for(int k=0;k<L_COUNT;k++){retire_list(lists[k].result);lists[k].result=NULL;}
 pthread_mutex_lock(&resolver_lock);for(int s=0;s<XZ_SHMEDIA_SLOTS;s++)own_drop(s);pthread_mutex_unlock(&resolver_lock);
 for(int s=0;s<XZ_SHMEDIA_SLOTS;s++){xz_shlib_free(usb[s].lib);usb[s].lib=NULL;analysis_drop(s);xz_shpl_free(&edits[s]);}
 drain_retired();
 return 0;
}
