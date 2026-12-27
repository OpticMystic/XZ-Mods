/* Renders PLAY's phase meter, hot cue names, deck status chips and looking ahead, and the track comment in BROWSE and
   INFO, to PPM files in argv[1]. Host only; example data. */
#include "four_deck_fixtures.h"
#include "browse_fixtures.h"
#include "shell_info_fixtures.h"
#include "shell_internal.h"
#include <stdio.h>
#include <stdlib.h>

#define K(f) XZ_SHELL_KNOWN(XZ_SHELL_F_##f)
static struct fx_track track;
static struct bx_library lib;
static uint16_t frame[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
static const char *out_dir;
static struct xz_shell_action out[XZ_SHELL_ACTIONS];

static void shot(const struct xz_shell *u, const struct xz_shell_model *m, const char *name) {
 if(!xz_shell_render(u,m,frame,XZ_SHELL_WIDTH)){fprintf(stderr,"render failed: %s\n",name);exit(1);}
 char path[1024];snprintf(path,sizeof path,"%s/%s.ppm",out_dir,name);
 FILE *f=fopen(path,"wb");if(!f){perror(path);exit(1);}
 fprintf(f,"P6\n%d %d\n255\n",XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT);
 for(size_t i=0;i<sizeof frame/sizeof *frame;i++){
  unsigned p=frame[i];
  unsigned char rgb[3]={(unsigned char)(((p>>11)&31)*255/31),(unsigned char)(((p>>5)&63)*255/63),(unsigned char)((p&31)*255/31)};
  fwrite(rgb,1,3,f);
 }
 fclose(f);
}
static void send(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_event_kind k, int x, int y) {
 xz_shell_input(u,m,&(struct xz_shell_event){k,x,y,0,0,-1},out);
}
/* The cue ahead of the playhead and one behind it carry names. */
static void cues(struct xz_shell_deck *d, int32_t behind, int32_t ahead, const char *first, const char *next) {
 memset(d->hot_cue,0,sizeof d->hot_cue);d->known|=K(HOT_CUES);
 d->hot_cue[0]=(struct xz_shell_cue){1,d->elapsed_ms-behind,0x20c8ff,0,""};snprintf(d->hot_cue[0].comment,sizeof d->hot_cue[0].comment,"%s",first);
 d->hot_cue[1]=(struct xz_shell_cue){1,d->elapsed_ms+ahead,0xff50c8,0,""};snprintf(d->hot_cue[1].comment,sizeof d->hot_cue[1].comment,"%s",next);
}
static void quiet(struct xz_shell_deck *d) {
 d->slip=d->reverse=0;d->pad_mode=XZ_SHELL_PAD_HOT_CUE;d->known|=K(SLIP)|K(REVERSE)|K(PAD_MODE);d->known&=~(K(SLIP_POSITION)|K(LOOP));
}

int main(int argc, char **argv) {
 struct xz_shell u;struct xz_shell_model m;struct xz_shell_browse_model b;
 if(argc<2){fputs("usage: preview_deck_extras OUTPUT_DIR\n",stderr);return 2;}
 out_dir=argv[1];(void)bx_folders;(void)fxi_source_full;(void)fxi_info_full;
 fx_track_build(&track,7);bx_build(&lib);

 /* Two decks: deck 2 a little behind the master, in SLIP LOOP with SLIP on. */
 xz_shell_init(&u);fx_model_full(&m,&track);
 quiet(&m.deck[0]);quiet(&m.deck[1]);m.cue_modes_known=1;m.gate_cue=1;
 m.deck[1].elapsed_ms=m.deck[0].elapsed_ms-fx_beat_ms(88)-90;
 cues(&m.deck[0],2600,2500,"VOCAL IN","DROP 1");cues(&m.deck[1],1800,1950,"INTRO","BREAK");
 m.deck[1].slip=1;m.deck[1].pad_mode=XZ_SHELL_PAD_SLIP_LOOP;
 shot(&u,&m,"play-extras");
 m.deck[1].elapsed_ms+=90;m.deck[1].reverse=1;shot(&u,&m,"play-extras-aligned");
 m.deck[1].elapsed_ms-=90;m.deck[1].reverse=0;

 /* Looking ahead on deck 1 while NEEDLE LOCK holds. */
 m.capabilities|=XZ_SHELL_CAP_SEEK;m.settings.needle_lock_known=m.settings.needle_lock=1;
 struct xz_shell_rect ov=xz_shell_play_rect(&m,XZ_SHELL_R_OVERVIEW,0);
 send(&u,&m,XZ_SHELL_TOUCH_DOWN,ov.x+170,ov.y+ov.h/2);shot(&u,&m,"play-look-ahead");
 send(&u,&m,XZ_SHELL_TOUCH_UP,ov.x+170,ov.y+ov.h/2);

 /* Four decks. */
 xz_shell_init(&u);fx_model_four_players(&m,&track);m.cue_modes_known=1;m.gate_cue=m.smart_cue=1;m.capabilities|=XZ_SHELL_CAP_SEEK;
 for(int d=0;d<4;d++)quiet(&m.deck[d]);
 m.deck[2].playing=1;m.deck[2].elapsed_ms=m.deck[0].elapsed_ms-fx_beat_ms(64);m.deck[1].elapsed_ms=m.deck[0].elapsed_ms-fx_beat_ms(87);
 cues(&m.deck[0],2600,2500,"VOCAL IN","DROP 1");cues(&m.deck[1],1800,1950,"INTRO","BREAK");
 cues(&m.deck[2],2900,1500,"PADS","BASS IN");cues(&m.deck[3],2200,2900,"PERC","TOOL 2");
 m.deck[2].slip=1;m.deck[3].reverse=1;m.deck[3].pad_mode=XZ_SHELL_PAD_BEAT_JUMP;
 shot(&u,&m,"play-4deck-extras");
 m.settings.needle_lock_known=m.settings.needle_lock=1;m.deck[2].caps_off=0;
 ov=xz_shell_play_rect(&m,XZ_SHELL_R_OVERVIEW,2);
 send(&u,&m,XZ_SHELL_TOUCH_DOWN,ov.x+110,ov.y+ov.h/2);shot(&u,&m,"play-4deck-look-ahead");

 /* BROWSE: the COMMENT column, and INFO beside the list. */
 static const char *const notes[]={"Peak time. Vocal from bar 33, mixes with Night Drive","Warm up","Energy 7, long outro","","After 2 am, no vocals"};
 static uint16_t art[FXI_ART_SIDE*FXI_ART_SIDE];fxi_artwork(art);
 xz_shell_init(&u);xz_shell_browse_reset();fx_model_full(&m,&track);bx_tracks(&b,&lib,XZ_SHELL_BROWSE);m.browse=&b;m.capabilities|=XZ_SHELL_CAP_BROWSE;
 for(int i=0;i<BX_TRACKS;i++)if(*notes[i%5]){lib.tracks[i].comment=notes[i%5];lib.tracks[i].known|=1u<<XZ_SHELL_RF_COMMENT;}
 static const enum xz_shell_browse_column cols[]={XZ_SHELL_COL_TITLE,XZ_SHELL_COL_BPM,XZ_SHELL_COL_KEY,XZ_SHELL_COL_COMMENT};
 memcpy(b.columns,cols,sizeof cols);b.column_count=4;b.known|=1u<<XZ_SHELL_BF_COLUMNS;
 xz_shell_input(&u,&m,&(struct xz_shell_event){XZ_SHELL_KEY,0,0,0,XZ_SHELL_KEY_BROWSE,-1},out);u.stack[u.depth-1].focus=1;
 shot(&u,&m,"browse-comment-column");
 b.column_count=3;
 for(int i=0;i<BX_TRACKS;i++){lib.tracks[i].artwork=art;lib.tracks[i].artwork_side=FXI_ART_SIDE;lib.tracks[i].known|=1u<<XZ_SHELL_RF_ARTWORK;}
 struct xz_shell_rect info=xz_shell_browse_rect(&u,&m,XZ_SHELL_BR_INFO,0);
 send(&u,&m,XZ_SHELL_TOUCH_DOWN,info.x+info.w/2,info.y+info.h/2);send(&u,&m,XZ_SHELL_TOUCH_UP,info.x+info.w/2,info.y+info.h/2);
 shot(&u,&m,"browse-comment-info");
 return 0;
}
