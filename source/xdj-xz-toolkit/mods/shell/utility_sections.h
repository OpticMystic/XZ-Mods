/* SPDX-License-Identifier: MIT */
#ifndef XZ_SHELL_UTILITY_SECTIONS_H
#define XZ_SHELL_UTILITY_SECTIONS_H
#include "shell_settings.h"
#include "../ui/ui.h"

/* The same destinations and descriptions appear in the live UTILITY list, the
   interaction tests and the manual. The runtime updates the 4 DECKS indicator. */
enum { FOUR_DECKS_TAB=4 };
static struct xz_shell_mods_tab mod_tabs[7]={
 {"HOME",XZ_SHELL_TAB_PAGE,NULL,NULL,0,XZ_UI_HOME,"What MODS can do, and anything that needs you.",0},
 {"PLAY",XZ_SHELL_TAB_PAGE,NULL,NULL,0,XZ_UI_PLAY,"Beat jump pads, cue tricks, key sync and RAM tracks.",0},
 {"STEMS",XZ_SHELL_TAB_PAGE,NULL,NULL,0,XZ_UI_STEM_SECTION,"Mute vocals, harmonics and drums from the pads or the screen.",0},
 {"SCREEN",XZ_SHELL_TAB_PAGE,NULL,NULL,0,XZ_UI_SCREEN,"Interface, deck view, waveform colours and how keys are written.",0},
 {"4 DECKS",XZ_SHELL_TAB_PAGE,NULL,NULL,0,XZ_UI_FOUR_DECKS,"Play decks 3 and 4 over the loopback cable.",0},
 {"CONNECT",XZ_SHELL_TAB_PAGE,NULL,NULL,0,XZ_UI_CONNECT,"DJ profile, VJ.Tools, network and updates.",0},
 {"EXTRAS",XZ_SHELL_TAB_PAGE,NULL,NULL,0,XZ_UI_EXTRAS,"Games, USB apps, report an issue and about.",0}};
_Static_assert(XZ_UI_SECTIONS==7,"one rail tab per MODS section");
static const struct xz_shell_mods_model mods_model={7,mod_tabs};
#endif
