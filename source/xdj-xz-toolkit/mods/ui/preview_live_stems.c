/* Live stems in CLASSIC and on the STEMS page, every state, to PPM files in argv[1]. Host only.
   - classic-rows-<layout>-<state>: the two stem rows as the player draws them over its waveforms (536 wide);
     render_status.py lays them on a captured CLASSIC play screen at their real place (wave_viewport.h);
   - classic-top-<state>: the top band (800 x XZ_TOP_BAR_H) with the STEMS button and its connected dot, on a
     magenta key where the player's own pixels show;
   - stems-page-<theme>-<state>: MODS > STEMS with LIVE STEMS on, the stems server's line beside it.
   The words come from live_progress.h, as the player prints them. */
#include "ui.h"
#include "ui_skin.h"
#include "wave_viewport.h"
#include "top_bar.h"
#include "../live_progress.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t pixels[800*480];
static void save(const char *directory,const char *name,int width,int height){
 char path[1024];snprintf(path,sizeof(path),"%s/%s.ppm",directory,name);
 FILE *file=fopen(path,"wb");if(!file)exit(1);
 fprintf(file,"P6\n%d %d\n255\n",width,height);
 for(int i=0;i<width*height;i++){
  unsigned value=pixels[i];unsigned char rgb[3]={((value>>11)&31)*255/31,((value>>5)&63)*255/63,(value&31)*255/31};
  if(fwrite(rgb,1,3,file)!=3)exit(1);
 }
 if(fclose(file)!=0)exit(1);
}

struct live { int stage, turn, moving, fill, whole, eta, all_in; };
struct scene { const char *name; int server; struct live deck[2]; int prepared[2]; };
static const struct scene scenes[]={
 {"01-off",0,{{0},{0}},{1,0}},
 {"02-searching",1,{{0},{0}},{1,0}},
 {"03-connected-idle",2,{{0},{0}},{1,0}},
 {"04-wait-turn",2,{{XZ_LIVE_STAGE_SEPARATING,0,0,420,0,35,0},{XZ_LIVE_STAGE_WAIT_TURN,1,0,0,0,0,0}},{0,0}},
 {"05-queued",2,{{XZ_LIVE_STAGE_QUEUED,0,0,0,0,0,0},{0}},{0,0}},
 {"06-reading",2,{{XZ_LIVE_STAGE_STARTING,0,1,0,0,0,0},{0}},{0,0}},
 {"07-separating-progress",2,{{XZ_LIVE_STAGE_SEPARATING,0,0,420,0,40,0},{0}},{0,0}},
 {"08-separating-no-progress",2,{{XZ_LIVE_STAGE_READING,0,1,0,0,0,0},{0}},{0,0}},
 {"09-arriving",2,{{XZ_LIVE_STAGE_ARRIVING,0,0,610,0,15,0},{0}},{0,0}},
 {"10-usable-filling",2,{{XZ_LIVE_STAGE_USABLE,0,0,1000,380,0,0},{0}},{1,0}},
 {"11-complete",2,{{XZ_LIVE_STAGE_COMPLETE,0,0,1000,1000,0,0},{0}},{1,0}},
 {"12-server-lost",3,{{XZ_LIVE_STAGE_LOST,0,0,300,0,0,0},{0}},{0,0}},
 {"13-refused",2,{{XZ_LIVE_STAGE_REFUSED,0,0,0,0,0,0},{0}},{0,0}},
 {"14-error",2,{{XZ_LIVE_STAGE_ERROR,0,0,0,0,0,0},{0}},{0,0}},
 {"15-both-decks",2,{{XZ_LIVE_STAGE_USABLE,0,0,1000,650,0,0},{XZ_LIVE_STAGE_READING,0,1,0,0,0,0}},{1,0}},
 {"16-no-server",1,{{XZ_LIVE_STAGE_NO_SERVER,0,0,0,0,0,0},{0}},{0,0}},
 {"17-all-in-paused",2,{{XZ_LIVE_STAGE_ARRIVING,0,0,950,0,0,1},{0}},{0,0}},
 {"18-not-answering-idle",4,{{0},{0}},{1,0}},
 {"19-not-answering-asked",4,{{XZ_LIVE_STAGE_NOT_ANSWERING,0,0,0,0,0,0},{0}},{0,0}},
};

static void deck_setup(struct xz_ui_model *m,int deck,const struct live *l,int prepared){
 struct xz_ui_deck *d=&m->deck[deck];
 d->ready=XZ_UI_GATE|XZ_UI_SMART|XZ_UI_THEME|(prepared?XZ_UI_STEM:0);
 d->usb_reason=prepared?XZ_UI_USB_WHY_NONE:XZ_UI_USB_WHY_NOT_PREPARED;
 d->stem_format=prepared?"OVERCUE 3":NULL;
 d->live=(struct xz_ui_live){(unsigned char)l->stage,(unsigned char)l->moving,(unsigned short)l->fill,(unsigned short)l->whole,l->eta?l->eta:-1};
 d->live_level=0;d->live_brief[0]=0;
 const char *full,*brief;
 int level=xz_live_stage_words((unsigned)l->stage,(unsigned)l->turn,(unsigned)l->all_in,&full,&brief);
 if(level){
  d->live_level=level;
  snprintf(d->live_brief,sizeof d->live_brief,brief,(unsigned)l->turn);
 }
}

int main(int argc,char **argv){
 if(argc!=2)return 1;
 struct xz_ui ui;struct xz_ui_model model={0};xz_ui_init(&ui);
 model.enabled=XZ_UI_STEM|XZ_UI_LIVE_STEMS;model.server_auto=1;model.pad_feedback=1;
 model.settings_status="SETTINGS SAVED TO USB 1";model.jump=xz_jump_defaults();
 model.clock_ms=700; /* the moving bar's piece a little way along */
 for(int deck=0;deck<4;deck++){
  struct xz_ui_deck *d=&model.deck[deck];
  d->groove_active=d->sample_active=-1;d->sample_volume=1;
  d->levels[0]=d->levels[1]=d->levels[2]=1;
  d->track=deck<2?"Night Drive (Extended Mix)":NULL;d->bpm=deck<2?128:0;
  d->pc_stems.source=XZ_UI_SOURCE_LOCAL;
 }
 model.route.state=XZ_UI_ROUTE_NOT_DETECTED;
 memcpy(model.live_server_ip,(const unsigned char[]){192,168,12,20},4);
 snprintf(model.live_server_name,sizeof model.live_server_name,"XZ Mods Stems");
 static const int layouts[]={XZ_STEM_LAYOUT_BELOW,XZ_STEM_LAYOUT_BELOW_HALF};
 static const char *const layout_names[]={"full","half"};
 char name[96];
 for(size_t s=0;s<sizeof scenes/sizeof *scenes;s++){
  const struct scene *sc=&scenes[s];
  struct xz_ui_model m=model;m.theme=0;m.live_server=sc->server;
  if(!sc->server)m.enabled&=~(uint32_t)XZ_UI_LIVE_STEMS;
  for(int d=0;d<2;d++)deck_setup(&m,d,&sc->deck[d],sc->prepared[d]);
  for(int k=0;k<2;k++){
   struct xz_wave_layout g;if(!xz_wave_layout_get(layouts[k],&g))return 1;
   m.stems_overlay=layouts[k];xz_ui_init(&ui);ui.deck=0;
   int height=(int)g.control_height*2;
   memset(pixels,0,sizeof pixels);
   if(!xz_ui_inline_render(&ui,&m,pixels,536*(size_t)height,536,536,height))return 1;
   snprintf(name,sizeof name,"classic-rows-%s-%s",layout_names[k],sc->name);save(argv[1],name,536,height);
  }
  for(int i=0;i<800*XZ_TOP_BAR_H;i++)pixels[i]=0xf81f; /* key: the player's own pixels */
  m.stems_overlay=XZ_STEM_LAYOUT_BELOW;
  xz_ui_render_native_buttons(pixels,800,0,m.stems_overlay,0,0);
  xz_ui_render_live_dot(pixels,800,0,m.live_server);
  snprintf(name,sizeof name,"classic-top-%s",sc->name);save(argv[1],name,800,XZ_TOP_BAR_H);
 }
 /* MODS > STEMS, CLASSIC look and MODERN look: off, searching, connected, gone. */
 static const struct { const char *name; int server, flags; } pages[]={{"off",0,0},{"searching",1,0},{"connected",2,0},{"gone",3,0},
  {"not-answering",4,0},{"not-answering-several",4,2},{"connected-broadcast",2,1}};
 static const struct { int theme, modern; const char *name; } looks[]={{0,0,"classic"},{XZ_THEME_FLAGSHIP,1,"modern"}};
 for(size_t l=0;l<2;l++)for(size_t p=0;p<sizeof pages/sizeof *pages;p++){
  struct xz_ui_model m=model;m.theme=looks[l].theme;m.live_server=pages[p].server;m.live_server_flags=(unsigned char)pages[p].flags;
  if(looks[l].modern){m.ui_interface=XZ_UI_INTERFACE_MODERN;m.modern_look.known=1;}
  if(!pages[p].server)m.enabled&=~(uint32_t)XZ_UI_LIVE_STEMS;
  xz_ui_init(&ui);ui.page=XZ_UI_STEM_SECTION;
  if(!xz_ui_render(&ui,&m,pixels,800*480,800))return 1;
  snprintf(name,sizeof name,"stems-page-%s-%s",looks[l].name,pages[p].name);save(argv[1],name,800,480);
  if(pages[p].server!=2)continue;
  /* The help line under it, LIVE STEMS in focus. */
  ui.focus_kind=XZ_UI_ENABLE;ui.focus_index=XZ_UI_LIVE_STEMS;ui.focus_deck=-1;
  if(!xz_ui_render(&ui,&m,pixels,800*480,800))return 1;
  snprintf(name,sizeof name,"stems-page-%s-%s-help",looks[l].name,pages[p].name);save(argv[1],name,800,480);
 }
 return 0;
}
