/* Portable acceptance for the production settings parser and jump handler. */
#include "settings.h"
#include "ui/stem_pads.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
 struct xz_settings old,loaded,current;char text[1024];unsigned present;
 xz_settings_default(&old);old.jump.enabled=0;
 old.jump.shift_page=old.ram_debug=old.metrics_enabled=old.shift_pages=old.shift_keysync=0;
 assert(xz_settings_format(&old,text,sizeof(text))>0);
 assert(strstr(text,"shift_pages=0\n")&&strstr(text,"shift_keysync=0\n"));
 assert(strstr(text,"jump_shift_page=0\n")&&strstr(text,"ram_debug=0\n")&&strstr(text,"metrics_enabled=0\n"));
 assert(!xz_settings_parse_present(text,&loaded,&present)&&present==64); /* every field of the current record (64 with readouts_opt_in) */
 assert(loaded.shift_pages&&loaded.shift_keysync&&loaded.jump.shift_page&&!loaded.ram_debug&&!loaded.metrics_enabled&&!loaded.jump.enabled);
 current=old;assert(!xz_settings_overlay(&current,&old,43));
 assert(current.shift_pages&&current.shift_keysync&&current.jump.shift_page&&!current.ram_debug&&!current.metrics_enabled&&!current.jump.enabled);
 /* Partial older records cannot disable retired additive features through overlay, while opt-in readout flags preserve values. */
 for(unsigned n=0;n<=43;n++){
  current=old;assert(!xz_settings_overlay(&current,&old,n));
  assert(current.shift_pages&&current.shift_keysync&&current.jump.shift_page&&!current.ram_debug&&!current.metrics_enabled);
 }
 old.ram_debug=old.metrics_enabled=1;assert(xz_settings_format(&old,text,sizeof(text))>0&&!xz_settings_parse(text,&loaded)&&loaded.ram_debug&&loaded.metrics_enabled);
 /* Legacy 0.7.x 63-field record (no readouts_opt_in) carrying forced 1/1 resets both to 0. */
 { char legacy63[1024];strcpy(legacy63,text);char *mark=strstr(legacy63,"readouts_opt_in=");assert(mark);*mark=0;
   assert(!xz_settings_parse_present(legacy63,&loaded,&present)&&present==63&&!loaded.ram_debug&&!loaded.metrics_enabled);
   /* Single-flag 0.8.0 63-field records are preserved. */
   char *m=strstr(legacy63,"metrics_enabled=1\n");assert(m);m[16]='0';
   assert(!xz_settings_parse_present(legacy63,&loaded,&present)&&present==63&&loaded.ram_debug==1&&loaded.metrics_enabled==0);
   m[16]='1';char *r=strstr(legacy63,"ram_debug=1\n");assert(r);r[10]='0';
   assert(!xz_settings_parse_present(legacy63,&loaded,&present)&&present==63&&loaded.ram_debug==0&&loaded.metrics_enabled==1);
   /* Raw overlay with present==63 and both flags 1 resets both; present==64 with readouts_opt_in=1 preserves both. */
   struct xz_settings raw=old;raw.ram_debug=1;raw.metrics_enabled=1;raw.readouts_opt_in=0;
   xz_settings_default(&current);assert(!xz_settings_overlay(&current,&raw,63)&&!current.ram_debug&&!current.metrics_enabled);
   raw.readouts_opt_in=1;xz_settings_default(&current);assert(!xz_settings_overlay(&current,&raw,64)&&current.ram_debug==1&&current.metrics_enabled==1); }
 /* Every shifted mode-button action ignores the retired Off flag. Runtime
    reserves mode 3 for page 2; direct handler coverage retains its mapping. */
 for(int deck=0;deck<2;deck++)for(int mode=0;mode<4;mode++){
  struct xz_stem_pads pads={0};int toggle=-1;
  struct xz_cue_event e={.deck=deck,.pad=-1,.mode_button=mode,.shift=1};
  assert(xz_stem_control_event(&pads,&e,1,0,0,&toggle));
  assert(toggle==(mode<3?2-mode:XZ_STEM_PAD_BYPASS));
  e.operation=2;e.shift=0;assert(xz_stem_control_event(&pads,&e,0,0,0,&toggle));
 }
 for(int deck=0;deck<2;deck++){
  struct xz_jump_state state={0};int beats=0;
  struct xz_cue_event e={.deck=deck,.pad=-1,.pad_page=3,.mode_button=3,.shift=1};
  assert(!xz_jump_event(&state,&old.jump,&e,&beats)&&state.page[deck]==1);
  e.operation=2;assert(!xz_jump_event(&state,&old.jump,&e,&beats));
  e=(struct xz_cue_event){.deck=deck,.pad=7,.pad_page=3,.mode_button=-1};
  assert(xz_jump_event(&state,&old.jump,&e,&beats)&&beats==128);
  e.operation=2;assert(xz_jump_event(&state,&old.jump,&e,&beats));
  e=(struct xz_cue_event){.deck=deck,.pad=-1,.pad_page=3,.mode_button=3};
  assert(!xz_jump_event(&state,&old.jump,&e,&beats)&&state.page[deck]==0);
  e=(struct xz_cue_event){.deck=deck,.pad=0,.pad_page=3,.mode_button=-1};
  assert(!xz_jump_event(&state,&old.jump,&e,&beats)&&!beats);
 }
 puts("PASS retired Off values migrate, partial overlays normalize, page 2 works with both old switches Off, page 1 remains stock");
}
