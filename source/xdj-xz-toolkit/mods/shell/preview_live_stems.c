/* Renders live stems on PLAY (shell.h live_note, live, live_server) in every state, in the default pad row and the
   stem row layouts, to PPM files in argv[1]: LIVE STEMS off; on and searching; connected and idle; a deck waiting
   for the other deck's turn; queued; reading the track; separating with and without progress; arriving; usable at
   the playhead and still filling; complete; the server lost mid-job; refused; an error; both decks in different
   states; no server found. The words come from live_progress.h, as the player prints them. Host only. */
#include "four_deck_fixtures.h"
#include "shell_internal.h"
#include "../live_progress.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct fx_track track;
static uint16_t frame[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
static const char *out_dir;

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

/* A deck's live stems as the runtime fills it from xz_live_stems_note and xz_live_stems_progress. stage 0: no live
   stems on this deck (its track has prepared stems, or nothing was asked): the stem buttons as usual. */
struct live { int stage, turn, moving, fill, whole, eta, all_in; };
static void deck_live(struct xz_shell_deck *d, struct live l) {
 d->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_LIVE_NOTE);
 d->live=(struct xz_shell_live){(uint8_t)l.stage,(uint8_t)l.moving,(uint16_t)l.fill,(uint16_t)l.whole,l.eta?l.eta:-1,0,0};
 d->live_note[0]=0;d->live_note_level=0;
 const char *full,*brief;
 int level=xz_live_stage_words((unsigned)l.stage,(unsigned)l.turn,(unsigned)l.all_in,&full,&brief);
 if(level){
  char words[48];snprintf(words,sizeof words,full,(unsigned)l.turn);
  snprintf(d->live_note,sizeof d->live_note,"LIVE STEMS \xc2\xb7 %s",words);
  d->live_note_level=level;
 }
 /* Stem buttons: the deck plays stems (prepared, or live and usable), or a deck waiting for live stems, whose
    buttons the shell holds back until usable. A deck with nothing live keeps its stems, as the fixture has. */
}

static void model(struct xz_shell_model *m, enum xz_shell_stem_layout layout, int server) {
 fx_model_full(m,&track);
 m->stems_known=1;m->stems_on=1;
 m->stem_layout_known=1;m->stem_layout=layout;
 m->live_server=server;
 m->capabilities|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN|XZ_SHELL_CAP_STEM_BYPASS;
 for(int d=0;d<2;d++){
  m->deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_BYPASS);
  for(int i=0;i<3;i++)m->deck[d].stem_gain[i]=XZ_SHELL_STEM_GAIN_MAX;
  m->deck[d].stem_muted=0;m->deck[d].stem_bypass=0;
 }
 m->clock_ms=700; /* the moving bar's piece a little way along */
}

struct scene { const char *name; int server; struct live deck[2]; int no_stems[2]; };
enum { NONE=XZ_LIVE_STAGE_NONE };
static const struct scene scenes[]={
 {"01-off",0,{{0},{0}},{0,1}},
 {"02-searching",1,{{0},{0}},{0,1}},
 {"03-connected-idle",2,{{0},{0}},{0,1}},
 {"04-wait-turn",2,{{XZ_LIVE_STAGE_SEPARATING,0,0,420,0,35,0},{XZ_LIVE_STAGE_WAIT_TURN,1,0,0,0,0,0}},{0,0}},
 {"05-queued",2,{{XZ_LIVE_STAGE_QUEUED,0,0,0,0,0,0},{0}},{0,1}},
 {"06-reading",2,{{XZ_LIVE_STAGE_STARTING,0,1,0,0,0,0},{0}},{0,1}},
 {"07-separating-progress",2,{{XZ_LIVE_STAGE_SEPARATING,0,0,420,0,40,0},{0}},{0,1}},
 {"08-separating-no-progress",2,{{XZ_LIVE_STAGE_READING,0,1,0,0,0,0},{0}},{0,1}},
 {"09-arriving",2,{{XZ_LIVE_STAGE_ARRIVING,0,0,610,0,15,0},{0}},{0,1}},
 {"10-usable-filling",2,{{XZ_LIVE_STAGE_USABLE,0,0,1000,380,0,0},{0}},{0,1}},
 {"11-complete",2,{{XZ_LIVE_STAGE_COMPLETE,0,0,1000,1000,0,0},{0}},{0,1}},
 {"12-server-lost",3,{{XZ_LIVE_STAGE_LOST,0,0,300,0,0,0},{0}},{0,1}},
 {"13-refused",2,{{XZ_LIVE_STAGE_REFUSED,0,0,0,0,0,0},{0}},{0,1}},
 {"14-error",2,{{XZ_LIVE_STAGE_ERROR,0,0,0,0,0,0},{0}},{0,1}},
 {"15-both-decks",2,{{XZ_LIVE_STAGE_USABLE,0,0,1000,650,0,0},{XZ_LIVE_STAGE_READING,0,1,0,0,0,0}},{0,0}},
 {"16-no-server",1,{{XZ_LIVE_STAGE_NO_SERVER,0,0,0,0,0,0},{0}},{0,1}},
 {"17-all-in-paused",2,{{XZ_LIVE_STAGE_ARRIVING,0,0,950,0,0,1},{0}},{0,1}},
 {"18-not-answering-idle",4,{{0},{0}},{0,1}},
 {"19-not-answering-asked",4,{{XZ_LIVE_STAGE_NOT_ANSWERING,0,0,0,0,0,0},{0}},{0,1}},
};

int main(int argc, char **argv) {
 if(argc<2)return 2;
 out_dir=argv[1];
 fx_track_build(&track,7);
 struct xz_shell u;struct xz_shell_model m;
 static const enum xz_shell_stem_layout layouts[]={XZ_SHELL_STEMS_PADS,XZ_SHELL_STEMS_BELOW_HALF,XZ_SHELL_STEMS_BELOW_FULL,XZ_SHELL_STEMS_HIDDEN};
 static const char *const names[]={"pads","row","rowfull","hidden"};
 for(int i=0;i<4;i++)for(size_t s=0;s<sizeof scenes/sizeof *scenes;s++){
  const struct scene *sc=&scenes[s];
  xz_shell_init(&u);model(&m,layouts[i],sc->server);
  for(int d=0;d<2;d++){
   /* Without live stems and without prepared stems the deck shows no buttons (the fixture's deck 2 by default in
      the single-deck scenes, so deck 1's line stands alone). */
   if(sc->no_stems[d]&&!sc->deck[d].stage)m.deck[d].known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_BYPASS));
   if(sc->deck[d].stage)deck_live(&m.deck[d],sc->deck[d]);
  }
  char name[96];snprintf(name,sizeof name,"modern-%s-%s",names[i],sc->name);shot(&u,&m,name);
 }
 /* The four-deck view (the owner's unit shows it, lanes in 3-1-2-4 order): decks 1 and 2 only have live stems;
    a deck on its way gets the half row its buttons will take. */
 for(size_t s=0;s<sizeof scenes/sizeof *scenes;s++){
  const struct scene *sc=&scenes[s];
  xz_shell_init(&u);fx_model_four(&m,&track);fx_extra_decks_no_stems(&m);
  m.stems_known=1;m.stems_on=1;m.stem_layout_known=1;m.stem_layout=XZ_SHELL_STEMS_BELOW_FULL;
  m.live_server=sc->server;m.clock_ms=700;m.wave_order=1;
  m.capabilities|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN|XZ_SHELL_CAP_STEM_BYPASS;
  for(int d=0;d<2;d++){
   struct xz_shell_deck *k=&m.deck[d];
   k->known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN);
   for(int i=0;i<3;i++)k->stem_gain[i]=XZ_SHELL_STEM_GAIN_MAX;
   k->stem_muted=0;
   if(sc->no_stems[d]&&!sc->deck[d].stage)k->known&=~(XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN));
   if(sc->deck[d].stage)deck_live(k,sc->deck[d]);
  }
  char name[96];snprintf(name,sizeof name,"modern-four-%s",sc->name);shot(&u,&m,name);
  /* STEMS hiding the buttons (the owner's four-deck view): a deck on its way keeps its bar's half row. */
  m.four_stems_hidden=1;snprintf(name,sizeof name,"modern-four-hidden-%s",sc->name);shot(&u,&m,name);
 }
 return 0;
}
