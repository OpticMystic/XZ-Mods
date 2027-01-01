/* SPDX-License-Identifier: MIT */
/* The phrase bar under PLAY's overviews (shell_phrase.h): a high mood track beside a mid mood one on 2 DECKS, and on
   4 DECKS also a low mood track and one without phrases. The phrases follow the fixture track's own sections
   (fixtures.h fx_section, eight bars each). No device or library data. */
#include "four_deck_fixtures.h"
#include <stdio.h>
#include <stdlib.h>

static const char *out_dir;
static struct fx_track track;
static uint16_t frame[XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT];
static void save(const char *name) {
 char path[512];snprintf(path,sizeof path,"%s/%s.ppm",out_dir,name);
 FILE *f=fopen(path,"wb");if(!f){perror(path);exit(1);}
 fprintf(f,"P6\n%d %d\n255\n",XZ_SHELL_WIDTH,XZ_SHELL_HEIGHT);
 for(size_t i=0;i<XZ_SHELL_WIDTH*XZ_SHELL_HEIGHT;i++){
  uint16_t p=frame[i];int r=p>>11,g=p>>5&63,b=p&31;
  fputc(r<<3|r>>2,f);fputc(g<<2|g>>4,f);fputc(b<<3|b>>2,f);
 }
 fclose(f);
}
static void shot(const struct xz_shell *u, const struct xz_shell_model *m, const char *name) {
 if(!xz_shell_render(u,m,frame,XZ_SHELL_WIDTH)){fprintf(stderr,"render failed: %s\n",name);exit(1);}
 save(name);
}
#define P(section,length,what) {1+(section)*32,1+((section)+(length))*32,XZ_PHRASE_##what}
static const struct xz_phrase high[]={
 P(0,1,HIGH_INTRO_1),P(1,1,HIGH_UP_1),P(2,1,HIGH_CHORUS_1),P(3,1,HIGH_DOWN),P(4,1,HIGH_UP_2),P(5,1,HIGH_CHORUS_1),
 P(6,2,HIGH_DOWN),P(8,1,HIGH_UP_3),P(9,1,HIGH_CHORUS_2),P(10,1,HIGH_DOWN),P(11,1,HIGH_UP_2),P(12,1,HIGH_CHORUS_1),
 P(13,2,HIGH_DOWN),P(15,1,HIGH_UP_1),P(16,1,HIGH_CHORUS_2),P(17,1,HIGH_DOWN),P(18,1,HIGH_UP_2),P(19,1,HIGH_CHORUS_1),
 P(20,3,HIGH_OUTRO_1),P(23,1,HIGH_OUTRO_2)};
static const struct xz_phrase mid[]={
 P(0,2,MID_INTRO),P(2,1,MID_VERSE_1),P(3,1,MID_VERSE_2),P(4,1,MID_BRIDGE),P(5,2,MID_CHORUS),P(7,1,MID_VERSE_3),
 P(8,1,MID_VERSE_4),P(9,2,MID_CHORUS),P(11,1,MID_BRIDGE),P(12,2,MID_CHORUS),P(14,1,MID_VERSE_5),P(15,1,MID_VERSE_6),
 P(16,1,MID_BRIDGE),P(17,3,MID_CHORUS),P(20,4,MID_OUTRO)};
static const struct xz_phrase low[]={
 P(0,2,LOW_INTRO),P(2,3,LOW_VERSE_1),P(5,3,LOW_CHORUS),P(8,3,LOW_VERSE_2),P(11,2,LOW_BRIDGE),P(13,5,LOW_CHORUS),P(18,6,LOW_OUTRO)};
#define SET(deck_,list) ((deck_).phrases=list,(deck_).phrase_count=sizeof list/sizeof *list)

int main(int argc, char **argv) {
 static struct xz_shell u;static struct xz_shell_model m;
 if(argc<2){fputs("usage: preview_phrase OUTPUT_DIR\n",stderr);return 2;}
 out_dir=argv[1];fx_track_build(&track,7);xz_shell_init(&u);
 fx_model_full(&m,&track);SET(m.deck[0],high);SET(m.deck[1],mid);
 shot(&u,&m,"play-phrases");
 fx_model_four(&m,&track);SET(m.deck[0],high);SET(m.deck[1],mid);SET(m.deck[2],low);
 shot(&u,&m,"play-4deck-phrases");
 return 0;
}
