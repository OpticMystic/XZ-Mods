/* Renders a USB stick without a rekordbox library in MODERN to PPM files in argv[1]: its SOURCE tile
   while its folders are read and after, a stick whose library could not be read, and BROWSE by folder: the stick's
   root, a folder, a folder being read, a folder without music, TRACK while the stick is still read, SEARCH over file
   names, the list MENU with OPEN IN THE CLASSIC BROWSER, INFO of a file and the LOAD chip. Invented names; host only. */
#include "four_deck_fixtures.h"
#include "shell_browse.h"
#include "shell_source.h"
#include "shell_info.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct fx_track track;
static uint16_t frame[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
static const char *out_dir;

static void save(const char *name) {
 char path[1024];FILE *f;
 snprintf(path,sizeof path,"%s/folders-%s.ppm",out_dir,name);
 f=fopen(path,"wb");if(!f){perror(path);exit(1);}
 fprintf(f,"P6\n%d %d\n255\n",XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT);
 for(size_t i=0;i<sizeof frame/sizeof *frame;i++){
  unsigned p=frame[i];
  unsigned char rgb[3]={(unsigned char)(((p>>11)&31)*255/31),(unsigned char)(((p>>5)&63)*255/63),(unsigned char)((p&31)*255/31)};
  fwrite(rgb,1,3,f);
 }
 fclose(f);
}
static void shot(const struct xz_shell *u, const struct xz_shell_model *m, const char *name) {
 if(!xz_shell_render(u,m,frame,XZ_SHELL_WIDTH)){fprintf(stderr,"render failed: %s\n",name);exit(1);}
 save(name);
}
static struct xz_shell_action out[XZ_SHELL_ACTIONS];
static void key(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_key k) {
 struct xz_shell_event e={XZ_SHELL_KEY,0,0,0,k,-1};xz_shell_input(u,m,&e,out);
}
static void event(struct xz_shell *u, struct xz_shell_model *m, enum xz_shell_event_kind kind, int x, int y, int delta) {
 struct xz_shell_event e={kind,x,y,delta,0,-1};xz_shell_input(u,m,&e,out);
}
static void tap(struct xz_shell *u, struct xz_shell_model *m, struct xz_shell_rect r) {
 event(u,m,XZ_SHELL_TOUCH_DOWN,r.x+r.w/2,r.y+r.h/2,0);event(u,m,XZ_SHELL_TOUCH_UP,r.x+r.w/2,r.y+r.h/2,0);
}

/* The stick: folders, then files by name, as MODERN lists a level (invented names). */
#define ROWS 24
static struct xz_shell_browse_row rows[ROWS];
static int row_count;
static void folder(const char *name, uint32_t id) {
 struct xz_shell_browse_row *r=&rows[row_count++];memset(r,0,sizeof *r);
 r->known=1u<<XZ_SHELL_RF_TITLE;r->kind=XZ_SHELL_ROW_FOLDER;r->id=id;r->title=name;
}
static void file(const char *name, uint32_t id, int deck) {
 struct xz_shell_browse_row *r=&rows[row_count++];memset(r,0,sizeof *r);
 r->known=(1u<<XZ_SHELL_RF_TITLE)|(1u<<XZ_SHELL_RF_ON_DECK)|(1u<<XZ_SHELL_RF_PLAYED);
 r->kind=XZ_SHELL_ROW_TRACK;r->id=0x40000000u+id;r->title=name;r->on_deck=(uint8_t)deck;r->played=id==4;
}
static void level(struct xz_shell_browse_model *b, enum xz_shell_screen s, enum xz_shell_browse_category cat,
                  const char *name, int depth, const char *parent) {
 memset(b,0,sizeof *b);
 b->known=(1u<<XZ_SHELL_BF_COUNT)-1;
 if(!parent)b->known&=~(1u<<XZ_SHELL_BF_PARENT);
 b->known&=~((1u<<XZ_SHELL_BF_EDIT)|(1u<<XZ_SHELL_BF_PLAYLISTS)|(1u<<XZ_SHELL_BF_MY_TAGS)|(1u<<XZ_SHELL_BF_CUES));
 b->screen=s;b->source_name="USB2";b->source_color=0x2fa84f;
 b->category_known=b->category_available=(1u<<XZ_SHELL_CAT_FOLDER)|(1u<<XZ_SHELL_CAT_TRACK);
 b->category=cat;b->level_name=name;b->depth=depth;b->parent_name=parent;b->list_id=(uint32_t)(100+depth);
 b->total=row_count;b->window_start=0;b->window_count=row_count;b->rows=rows;
 b->columns[0]=XZ_SHELL_COL_TITLE;b->column_count=1;b->sort_column=XZ_SHELL_COL_TITLE;
 b->sort_keys=b->column_choices=1u<<XZ_SHELL_COL_TITLE;
 b->by_folder=1;
}
static void sources(struct xz_shell_source_model *sm, int by_folder, int reading, int32_t tracks) {
 memset(sm,0,sizeof *sm);
 struct xz_shell_device *u1=&sm->device[0];
 u1->known=(1u<<XZ_SHELL_DEVICE_FIELD_COUNT)-1;u1->status=XZ_SHELL_DEVICE_READY;u1->name="XZ SET 2026";
 u1->color=0xff8c1a;u1->free_bytes=44345298944ull;u1->total_bytes=63999836160ull;u1->tracks=1284;
 struct xz_shell_device *u2=&sm->device[1];
 u2->known=(1u<<XZ_SHELL_D_STATUS)|(1u<<XZ_SHELL_D_FREE)|(1u<<XZ_SHELL_D_TOTAL)|(1u<<XZ_SHELL_D_TRACKS);
 u2->status=XZ_SHELL_DEVICE_READY;u2->free_bytes=328723456000ull;u2->total_bytes=988049604608ull;u2->tracks=tracks;
 u2->by_folder=by_folder;u2->reading=reading;
 for(int i=2;i<4;i++){sm->device[i].known=1u<<XZ_SHELL_D_STATUS;sm->device[i].status=XZ_SHELL_DEVICE_STOCK;}
 sm->current_known=1;sm->current=XZ_SHELL_SRC_USB2;
}

int main(int argc, char **argv) {
 struct xz_shell u;struct xz_shell_model m;struct xz_shell_source_model sm;struct xz_shell_browse_model b;
 if(argc<2){fputs("usage: preview_folders OUTPUT_DIR\n",stderr);return 2;}
 out_dir=argv[1];
 fx_track_build(&track,7);
 fx_model_full(&m,&track);
 m.capabilities|=XZ_SHELL_CAP_SOURCE|XZ_SHELL_CAP_BROWSE|XZ_SHELL_CAP_SEARCH|XZ_SHELL_CAP_LOAD|XZ_SHELL_CAP_TAG_LIST;
 m.capabilities&=~(uint32_t)(XZ_SHELL_CAP_FILTER|XZ_SHELL_CAP_TAG_EDIT|XZ_SHELL_CAP_PLAYLIST_EDIT|XZ_SHELL_CAP_HISTORY_EDIT);
 m.source=&sm;m.browse=&b;

 /* SOURCE: USB 2 holds a stick without a library; its folders are still being read, then all are. */
 sources(&sm,1,1,1872);
 xz_shell_init(&u);key(&u,&m,XZ_SHELL_KEY_SOURCE_USB2);
 xz_shell_init(&u);key(&u,&m,XZ_SHELL_KEY_SOURCE);
 shot(&u,&m,"01-source-reading");
 sources(&sm,1,0,12078);shot(&u,&m,"02-source-read");
 sources(&sm,2,0,12078);shot(&u,&m,"03-source-library-not-read");

 /* BROWSE by folder: the stick's root. */
 sources(&sm,1,1,1872);
 row_count=0;folder("Music",1);folder("PIONEER REC",2);folder("Sets 2025",3);folder("Tools & Loops",4);
 file("intro edit.mp3",1,0);file("warm-up mix 2024-11.wav",2,0);
 level(&b,XZ_SHELL_BROWSE,XZ_SHELL_CAT_FOLDER,"FOLDER",0,NULL);b.stick_reading=1;
 xz_shell_init(&u);xz_shell_browse_reset();key(&u,&m,XZ_SHELL_KEY_BROWSE);
 shot(&u,&m,"04-browse-root");
 /* A folder two levels down: files by name, one on deck 1, one played. */
 row_count=0;folder("B-sides",11);
 file("Daylight Theory (Extended Mix).mp3",3,1);file("Echoes Point.flac",4,0);file("Firewall State - Edit.aiff",5,0);
 file("Gravity Machine (Club Dub).mp3",6,0);file("Horizon Garden.m4a",7,0);file("Inside Dreams.wav",8,0);
 file("Ritual Rise (feat. Example Vocalist) [Club Remix].mp3",9,0);
 level(&b,XZ_SHELL_BROWSE,XZ_SHELL_CAT_FOLDER,"House",2,"Music");
 event(&u,&m,XZ_SHELL_ENCODER_TURN,0,0,2);
 shot(&u,&m,"05-browse-folder");
 /* Touch a file: the LOAD chip. */
 tap(&u,&m,xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_ROW,3));
 shot(&u,&m,"06-browse-load-chip");
 /* INFO of the highlighted file: its name. */
 static struct xz_shell_info_model info;memset(&info,0,sizeof info);
 tap(&u,&m,xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_INFO,0));
 shot(&u,&m,"07-browse-info");
 tap(&u,&m,xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_INFO,0));
 /* The list MENU: what MODERN does not do on this stick is one push away. */
 u.panel.kind=XZ_SHELL_PANEL_MENU;u.panel.cursor=0;u.panel.scroll=0;
 shot(&u,&m,"08-browse-menu");
 u.panel.kind=XZ_SHELL_PANEL_NONE;
 /* A folder the walk has not read yet, and one without music. */
 row_count=0;level(&b,XZ_SHELL_BROWSE,XZ_SHELL_CAT_FOLDER,"Sets 2025",1,"FOLDER");b.folder_unread=1;b.stick_reading=1;
 xz_shell_init(&u);xz_shell_browse_reset();key(&u,&m,XZ_SHELL_KEY_BROWSE);
 shot(&u,&m,"09-browse-folder-reading");
 b.folder_unread=0;b.stick_reading=0;b.level_name="Artwork";
 shot(&u,&m,"10-browse-folder-no-music");
 /* TRACK while the rest of the stick is still being read; then nothing found yet. */
 row_count=0;
 file("Alone Drive.mp3",21,0);file("Bassline Theory (Original Mix).mp3",22,0);file("Cascade Point.flac",23,0);
 file("Daylight Theory (Extended Mix).mp3",3,1);file("Echoes Point.flac",4,0);
 level(&b,XZ_SHELL_BROWSE,XZ_SHELL_CAT_TRACK,"TRACK",0,NULL);b.stick_reading=1;
 xz_shell_init(&u);xz_shell_browse_reset();key(&u,&m,XZ_SHELL_KEY_BROWSE);
 shot(&u,&m,"11-browse-track-reading");
 row_count=0;level(&b,XZ_SHELL_BROWSE,XZ_SHELL_CAT_TRACK,"TRACK",0,NULL);b.stick_reading=1;
 shot(&u,&m,"12-browse-track-reading-empty");
 /* SEARCH over file names. */
 row_count=0;level(&b,XZ_SHELL_SEARCH,XZ_SHELL_CAT_TRACK,"SEARCH",0,NULL);
 xz_shell_init(&u);xz_shell_browse_reset();key(&u,&m,XZ_SHELL_KEY_SEARCH);
 shot(&u,&m,"13-search-file-names");
 return 0;
}
