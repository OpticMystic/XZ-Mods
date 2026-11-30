#ifdef NDEBUG
#error Shell acceptance requires active assertions
#endif
/* Live stems behind the playhead (shell.h live.behind, 2026-11-28): the stem buttons keep their place and touch,
   drawn as not acting (no bright stem colour, no level fill), in full rows, half rows and the pad row; the other
   deck is untouched; behind clears back to the normal buttons. */
#include "fixtures.h"
#include "shell_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct fx_track track;
static uint16_t pixels[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
static struct xz_shell_action out[XZ_SHELL_ACTIONS];

static size_t send(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_event_kind kind, int x, int y) {
 struct xz_shell_event e={kind,x,y,0,0,-1};
 memset(out,0,sizeof out);
 return xz_shell_input(u,m,&e,out);
}
static void render(const struct xz_shell *u, const struct xz_shell_model *m) { assert(xz_shell_render(u,m,pixels,XZ_SHELL_WIDTH)); }
static uint16_t rgb565(uint32_t c) { return (uint16_t)(((c>>8)&0xf800)|((c>>5)&0x7e0)|((c>>3)&31)); }
static int count(struct xz_shell_rect r, uint32_t c) {
 int n=0;
 for(int y=r.y;y<r.y+r.h;y++)for(int x=r.x;x<r.x+r.w;x++)n+=pixels[y*XZ_SHELL_WIDTH+x]==rgb565(c);
 return n;
}
static void model(struct xz_shell_model *m, enum xz_shell_stem_layout layout) {
 fx_model_full(m,&track);
 m->capabilities|=XZ_SHELL_CAP_STEM_MUTE|XZ_SHELL_CAP_STEM_GAIN;
 m->stems_known=1;m->stems_on=1;
 m->stem_layout_known=1;m->stem_layout=layout;
 for(int d=0;d<2;d++){
  m->deck[d].known|=XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE)|XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN)|XZ_SHELL_KNOWN(XZ_SHELL_F_LIVE_NOTE);
  m->deck[d].stem_muted=0;m->deck[d].stem_gain[0]=m->deck[d].stem_gain[1]=m->deck[d].stem_gain[2]=100;
  m->deck[d].live_note[0]=0;m->deck[d].live_note_level=0; /* usable: no words, the stem buttons show */
  m->deck[d].live=(struct xz_shell_live){8,0,1000,400,-1,0,0};
 }
}

int main(void) {
 fx_track_build(&track,7);
 static const enum xz_shell_stem_layout layouts[]={XZ_SHELL_STEMS_BELOW_FULL,XZ_SHELL_STEMS_BELOW_HALF,XZ_SHELL_STEMS_PADS};
 for(unsigned i=0;i<sizeof layouts/sizeof layouts[0];i++){
  struct xz_shell u;xz_shell_init(&u);
  struct xz_shell_model m;model(&m,layouts[i]);
  uint32_t drums=sh_stem_bright(&m,0);
  struct xz_shell_rect b0=xz_shell_stem_button(NULL,&m,0,0),b1=xz_shell_stem_button(NULL,&m,1,0);
  assert(b0.h==44&&b1.h==44);
  render(&u,&m);
  int lit0=count(b0,drums),lit1=count(b1,drums);
  assert(lit0>0&&lit1>0);
  /* Deck 1 behind, held for deck 2: the same buttons, none of the stem's bright colour left on deck 1. */
  m.deck[0].live.behind=1;m.deck[0].live.turn=2;
  struct xz_shell_rect again=xz_shell_stem_button(NULL,&m,0,0);
  assert(again.x==b0.x&&again.y==b0.y&&again.w==b0.w&&again.h==b0.h);
  render(&u,&m);
  assert(count(b0,drums)==0&&count(b1,drums)==lit1);
  /* Still pressable: a mute set now waits for the store (the engine applies it). */
  int cx=b0.x+(b0.w>60?40:b0.w/2),cy=b0.y+b0.h/2;
  /* (pad-row buttons act on touch, row buttons on release) */
  size_t acted=send(&u,&m,XZ_SHELL_TOUCH_DOWN,cx,cy);
  if(!acted)acted=send(&u,&m,XZ_SHELL_TOUCH_UP,cx,cy);
  assert(acted==1&&out[0].kind==XZ_SHELL_ACT_STEM_MUTE&&out[0].deck==0&&out[0].id==0&&out[0].value==1);
  /* Building (no other deck first), then covered again: back to the normal look. */
  m.deck[0].live.turn=0;
  render(&u,&m);
  assert(count(b0,drums)==0);
  m.deck[0].live.behind=0;
  render(&u,&m);
  assert(count(b0,drums)==lit0);
 }
 puts("PASS live stems behind: buttons stay and stay pressable, drawn as not acting, other deck untouched");
 return 0;
}
