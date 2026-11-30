/* SPDX-License-Identifier: MIT */
#define xz_settings_find_usb fixture_find_usb
#define xz_settings_mount_id fixture_mount_id
#define main existing_profile_controls_test
#include "../ui/test_runtime_controls.c"
#undef main
#undef xz_settings_find_usb
#undef xz_settings_mount_id
#include <unistd.h>
void xz_layered_wave_configure(int mode,const uint32_t rgb[3]){(void)mode;(void)rgb;}
int xz_read_memory(uint32_t address,void *out,size_t n){(void)address;(void)out;(void)n;return -1;}
static void profile_pause(long nanos) { struct timespec pause={0,nanos};nanosleep(&pause,NULL); }
static pthread_mutex_t fixture_mutex=PTHREAD_MUTEX_INITIALIZER;
static char fixture_usb[2][1024];
int fixture_find_usb(unsigned slot,char out[1024]) {
    pthread_mutex_lock(&fixture_mutex);
    snprintf(out,1024,"%s",fixture_usb[slot]);
    pthread_mutex_unlock(&fixture_mutex); return out[0]?0:1;
}
unsigned long fixture_mount_id(const char *root){(void)root;return 0;}
static void wait_profile(const char *root,int theme,int format) {
    for(int i=0;i<300;i++) {
        pthread_mutex_lock(&ui_mutex);
        int ok=!strcmp(settings_profile.root,root)&&model.theme==theme&&model.key_format==format;
        pthread_mutex_unlock(&ui_mutex); if(ok)return; profile_pause(10000000);
    }
    assert(!"profile worker failed to apply selected user");
}
static void wait_saved(const char *root,int theme) {
    for(int i=0;i<300;i++) {
        struct xz_settings s;
        if(!xz_settings_load(root,&s)&&s.theme==theme)return; profile_pause(10000000);
    }
    assert(!"profile worker failed to save selected user");
}
static void wait_status(const char *expected) {
    for(int i=0;i<300;i++) {
        pthread_mutex_lock(&ui_mutex);
        int ok=model.settings_status&&!strcmp(model.settings_status,expected);
        pthread_mutex_unlock(&ui_mutex); if(ok)return; profile_pause(10000000);
    }
    fprintf(stderr,"expected status %s, got %s\n",expected,model.settings_status?model.settings_status:"(null)");
    assert(!"profile worker did not report the expected status");
}
static void wait_internal(int theme,int format) {
    for(int i=0;i<300;i++) {
        struct xz_settings s;
        if(xz_settings_internal_load(&s,NULL)==XZ_INTERNAL_SETTINGS_OK&&s.theme==theme&&s.key_format==format)return;
        profile_pause(10000000);
    }
    assert(!"the XZ did not remember the applied settings");
}
static void wait_internal_layout(int theme,int layout){
 for(int attempt=0;attempt<300;attempt++){
  struct xz_settings s;if(xz_settings_internal_load(&s,NULL)==XZ_INTERNAL_SETTINGS_OK&&s.theme==theme&&s.stems_overlay==layout)return;
  profile_pause(10000000);
 }
 assert(!"durable layout edit was not persisted");
}
static void clean_internal(const char *root) {
    char path[1100];
    static const char *names[]={"preferences.0","preferences.1","preferences.lock"};
    for(unsigned i=0;i<3;i++){snprintf(path,sizeof(path),"%s/VJ.Tools/%s",root,names[i]);unlink(path);}
    snprintf(path,sizeof(path),"%s/VJ.Tools",root);rmdir(path);rmdir(root);
}
static void clean(const char *root) {
    char path[1100];snprintf(path,sizeof(path),"%s/VJ.Tools/XZ-Mods.cfg",root);unlink(path);
    snprintf(path,sizeof(path),"%s/VJ.Tools",root);rmdir(path);rmdir(root);
}
static size_t profile_bytes(const char *root,char out[2048]){
 char path[1100];snprintf(path,sizeof(path),"%s/VJ.Tools/XZ-Mods.cfg",root);FILE *f=fopen(path,"rb");assert(f);
 size_t n=fread(out,1,2048,f);assert(!ferror(f)&&n<2048);fclose(f);return n;
}

static void appearance_preferences_runtime(void){
 struct xz_ui_action edits[]={
  {.kind=XZ_UI_BAND_COLOR,.index=0,.value=2}, {.kind=XZ_UI_BAND_COLOR,.index=1,.value=6},
  {.kind=XZ_UI_BAND_COLOR,.index=2,.value=5},
  {.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_SET_WAVE_COLOR,.value=1},
  {.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_SET_WAVE_POSITION,.value=1},
  {.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_ITEM_KEY_DISPLAY,.value=2},
  {.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_ITEM_WAVE_ZOOM,.value=6},
  {.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_ITEM_USB_COLORS,.value=2},
  {.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_ITEM_MODE_LAMPS,.value=1},
  {.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_ITEM_QUANTIZE_LAMP,.value=1},
  {.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_ITEM_BYPASS_BUTTON,.value=1},
  {.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_ITEM_WAVE_TITLES,.value=1},
  {.kind=XZ_UI_SHELL_BROWSE_COLUMNS,.value=2047}};
 int before=model.theme;pthread_mutex_lock(&ui_mutex);apply(NULL,edits,sizeof edits/sizeof *edits);
 struct xz_settings saved=settings_snapshot();struct xz_shell_runtime_frame_input input;shell_frame_input_locked(&input);
 assert(input.look_known&&input.band_colors[0]==2&&input.band_colors[1]==6&&input.band_colors[2]==5);
 assert(input.modern_wave_color==1&&input.wave_position==1&&input.key_display==2&&input.wave_zoom==6&&input.usb_colors==2&&input.hidden_parts==15&&input.modern_browse_columns==2047);
 pthread_mutex_unlock(&ui_mutex);wait_internal(before,saved.key_format);
 /* Wait for these fields, rather than accepting an older save with the same theme. */
 int done=0;for(int i=0;i<300;i++){
  struct xz_settings got;if(!xz_settings_load(settings_usb,&got)&&got.hidden_parts==15&&got.band_colors[2]==5&&got.modern_browse_columns==2047){done=1;break;}profile_pause(10000000);
 }assert(done);
 pthread_mutex_lock(&ui_mutex);settings_readonly=1;
 struct xz_ui_action reset={.kind=XZ_UI_BAND_COLORS_RESET};apply(NULL,&reset,1);
 struct xz_ui_action show={.kind=XZ_UI_SHELL_DISPLAY,.index=XZ_SHELL_ITEM_BYPASS_BUTTON,.value=0};apply(NULL,&show,1);
 assert(!settings_pending&&!model.band_colors[0]&&!model.band_colors[1]&&!model.band_colors[2]&&modern_display.hidden_parts==11);
 struct xz_settings got;assert(!xz_settings_load(settings_usb,&got)&&got.hidden_parts==15&&got.band_colors[2]==5);
 profile_apply_locked(&got,"test-restart");assert(!memcmp(model.band_colors,saved.band_colors,sizeof saved.band_colors)&&modern_display.hidden_parts==15);
 settings_readonly=0;pthread_mutex_unlock(&ui_mutex);
 puts("PASS band/display action plumbing, frame publication, USB worker save, reboot restore, bit preservation and read-only live edits");
}

/* LIVE STEMS on by default (owner, 2026-11-28), through the real UI runtime: the boot default, records with no key, 0
   and 1 come up on, 2 comes up off; the MODS toggle writes 2 for off and 1 for on, and each written record restores
   the same state. Read-only, so nothing is queued to disk. */
static int live_bit(void){return !!(model.enabled&XZ_UI_LIVE_STEMS);}
static void live_restore(const char *record,unsigned want_present,int want_on){
 struct xz_settings saved,merged=settings_snapshot();unsigned present=0;
 assert(!xz_settings_parse_present(record,&saved,&present)&&present==want_present);
 assert(!xz_settings_overlay(&merged,&saved,present));profile_apply_locked(&merged,"test-live");assert(live_bit()==want_on);
}
static void live_stems_default_runtime(void){
 pthread_mutex_lock(&ui_mutex);settings_readonly=1;
 model.enabled&=~(uint32_t)XZ_UI_LIVE_STEMS;live_stems_default_locked();assert(live_bit());
 struct xz_settings s=settings_snapshot();assert(s.live_stems==XZ_LIVE_STEMS_ON);
 char text[1024],old[1024];assert(xz_settings_format(&s,text,sizeof text)>0);
 /* A 0.6.0 record (no key) at boot: the default stays. */
 snprintf(old,sizeof old,"%s",text);*strstr(old,"live_stems=")=0;
 model.enabled&=~(uint32_t)XZ_UI_LIVE_STEMS;live_stems_default_locked();live_restore(old,62,1);
 for(int value=0;value<=2;value++){
  char *at=strstr(text,"live_stems=");snprintf(at,24,"live_stems=%d\n",value);
  model.enabled|=XZ_UI_LIVE_STEMS;if(value<2)model.enabled&=~(uint32_t)XZ_UI_LIVE_STEMS; /* start from the other state */
  live_restore(text,63,value!=XZ_LIVE_STEMS_OFF);
 }
 /* The MODS toggle: off writes 2, on writes 1; each record restores its state. */
 for(int on=0;on<=1;on++){
  struct xz_ui_action toggle={.kind=XZ_UI_ENABLE,.index=XZ_UI_LIVE_STEMS,.value=on};apply(NULL,&toggle,1);assert(live_bit()==on);
  s=settings_snapshot();assert(s.live_stems==(on?XZ_LIVE_STEMS_ON:XZ_LIVE_STEMS_OFF));
  assert(xz_settings_format(&s,text,sizeof text)>0&&strstr(text,on?"\nlive_stems=1\n":"\nlive_stems=2\n"));
  model.enabled^=XZ_UI_LIVE_STEMS;live_restore(text,63,on);
 }
 settings_readonly=0;pthread_mutex_unlock(&ui_mutex);
 puts("PASS LIVE STEMS default on: boot default on, no key on, 0 on, 1 on, 2 off, MODS toggle writes 2 / 1 and restores");
}

int main(void){
 char a[]="/dev/shm/xz-runtime-profile-a-XXXXXX",b[]="/dev/shm/xz-runtime-profile-b-XXXXXX",internal[]="/dev/shm/xz-runtime-internal-XXXXXX";
 assert(mkdtemp(a)&&mkdtemp(b)&&mkdtemp(internal));xz_settings_internal_test_root(internal);
 struct xz_settings s;xz_settings_default(&s);s.ui_interface=XZ_INTERFACE_CLASSIC;s.classic_theme=4;s.theme=4;s.key_format=2;s.key_feedback=0;s.stems_overlay=XZ_STEM_LAYOUT_OUTER;s.metrics_enabled=1;
 assert(!xz_settings_save(a,&s));memset(&model,0,sizeof(model));profile_apply_locked(&s,"boot-xz");assert(xz_settings_internal_save(&s)==XZ_INTERNAL_SETTINGS_OK);
 s.ui_interface=XZ_INTERFACE_CLASSIC;s.classic_theme=2;s.theme=2;s.key_format=1;s.key_feedback=1;s.stems_overlay=XZ_STEM_LAYOUT_BELOW;s.metrics_enabled=0;assert(!xz_settings_save(b,&s));
 char original_b[2048],observed_b[2048];size_t original_b_size=profile_bytes(b,original_b);
 snprintf(fixture_usb[0],1024,"%s",a);snprintf(fixture_usb[1],1024,"%s",b);
 memset(&settings_profile,0,sizeof(settings_profile));settings_slot=0;settings_restore_usb_locked(a,1);assert(settings_owner_matches_locked());
 settings_pending=settings_readonly=0;settings_running=started=1;__atomic_store_n(&profile_slot,~0u,__ATOMIC_RELAXED);
 assert(!pthread_create(&settings_thread,NULL,settings_writer,NULL));wait_profile(a,4,2);uint32_t profile_count=settings_profile_applies;
 for(int mode=0;mode<4;mode++){
  pthread_mutex_lock(&ui_mutex);audio_available=mode!=0;fixture_loaded=mode<2?0:1<<(mode-2);pthread_mutex_unlock(&ui_mutex);
  for(int slot=1;slot>=0;slot--){
   xz_ui_runtime_profile_usb((unsigned)slot);wait_profile(slot?b:a,4,2);pthread_mutex_lock(&ui_mutex);
   assert(model.stems_overlay==XZ_STEM_LAYOUT_OUTER&&model.metrics_enabled&&model.key_feedback==0&&settings_profile_applies==profile_count);pthread_mutex_unlock(&ui_mutex);
  }
 }
 /* A browse notification can arrive before the worker updates its binding. */
 pthread_mutex_lock(&ui_mutex);xz_ui_runtime_profile_usb(1);model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=5;model.theme=5;settings_queue();pthread_mutex_unlock(&ui_mutex);
 wait_internal(5,2);wait_profile(b,5,2);assert(!xz_settings_load(a,&s)&&s.theme==4);assert(profile_bytes(b,observed_b)==original_b_size&&!memcmp(original_b,observed_b,original_b_size));
 xz_ui_runtime_profile_usb(0);wait_profile(a,5,2);
 /* A queued edit remains bound to its owner; a later edit on B stays local. */
 pthread_mutex_lock(&ui_mutex);model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=7;model.theme=7;settings_queue();xz_ui_runtime_profile_usb(1);pthread_mutex_unlock(&ui_mutex);
 wait_profile(b,7,2);wait_internal(7,2);wait_saved(a,7);
 assert(!xz_settings_load(a,&s)&&s.theme==7);assert(profile_bytes(b,observed_b)==original_b_size&&!memcmp(original_b,observed_b,original_b_size));
 pthread_mutex_lock(&ui_mutex);model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=8;model.theme=8;settings_queue();pthread_mutex_unlock(&ui_mutex);
 wait_internal(8,2);wait_status("SAVED ON THIS XZ / USB PROFILE KEPT");assert(!xz_settings_load(a,&s)&&s.theme==7);assert(profile_bytes(b,observed_b)==original_b_size&&!memcmp(original_b,observed_b,original_b_size));
 struct xz_usb_profile old;pthread_mutex_lock(&ui_mutex);old=settings_profile;pthread_mutex_unlock(&ui_mutex);
 xz_ui_runtime_profile_usb(0);wait_profile(a,8,2);
 pthread_mutex_lock(&ui_mutex);model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=9;model.theme=9;settings_queue();pthread_mutex_unlock(&ui_mutex);wait_saved(a,9);wait_internal(9,2);wait_status("SAVED TO USB 1");
 pthread_mutex_lock(&ui_mutex);settings_request.profile=old;xz_settings_default(&settings_request.values);settings_request.values.ui_interface=XZ_INTERFACE_CLASSIC;settings_request.values.classic_theme=11;settings_request.values.theme=11;settings_request.revision=0;settings_pending=1;xz_wake_set(&settings_changed);pthread_mutex_unlock(&ui_mutex);
 profile_pause(100000000);assert(!xz_settings_load(a,&s)&&s.theme==9);assert(profile_bytes(b,observed_b)==original_b_size&&!memcmp(original_b,observed_b,original_b_size));wait_internal(9,2);
 /* Browsing a blank stick cannot move an established profile owner. */
 char blank[]="/dev/shm/xz-runtime-profile-blank-XXXXXX";assert(mkdtemp(blank));
 pthread_mutex_lock(&fixture_mutex);snprintf(fixture_usb[1],1024,"%s",blank);pthread_mutex_unlock(&fixture_mutex);
 xz_ui_runtime_profile_usb(1);wait_profile(blank,9,2);
 pthread_mutex_lock(&ui_mutex);model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=10;model.theme=10;settings_queue();pthread_mutex_unlock(&ui_mutex);
 wait_internal(10,2);wait_status("SAVED ON THIS XZ / USB PROFILE KEPT");assert(xz_settings_load(blank,&s)>0);
 xz_ui_runtime_profile_usb(0);wait_profile(a,10,2);
 pthread_mutex_lock(&ui_mutex);assert(settings_owner_matches_locked());model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=9;model.theme=9;settings_queue();pthread_mutex_unlock(&ui_mutex);
 wait_saved(a,9);wait_internal(9,2);wait_status("SAVED TO USB 1");
 pthread_mutex_lock(&fixture_mutex);snprintf(fixture_usb[1],1024,"%s",b);pthread_mutex_unlock(&fixture_mutex);clean(blank);
 /* A session-only app profile cannot discard the preceding durable layout edit. */
 pthread_mutex_lock(&ui_mutex);struct xz_ui_action cycle={.kind=XZ_UI_STEMS_OVERLAY};apply(NULL,&cycle,1);
 struct xz_settings temporary,merged=settings_snapshot();unsigned fields=0;
 const char *session="XZ_MODS_SETTINGS 1\nstems=1\ngate=0\nsmart=0\ntheme=6\nstem_page=0\nshift_pages=0\npad_feedback=1\nshift_keysync=0\n";
 assert(!xz_settings_parse_present(session,&temporary,&fields)&&!xz_settings_overlay(&merged,&temporary,fields));profile_apply_locked(&merged,"app-profile");pthread_mutex_unlock(&ui_mutex);
 wait_internal_layout(9,XZ_STEM_LAYOUT_OUTER_HALF);wait_saved(a,9);
 assert(xz_settings_internal_load(&s,NULL)==XZ_INTERNAL_SETTINGS_OK&&s.stems_overlay==XZ_STEM_LAYOUT_OUTER_HALF&&s.theme==9);
 pthread_mutex_lock(&ui_mutex);assert(model.theme==6&&model.stems_overlay==XZ_STEM_LAYOUT_OUTER_HALF&&!strcmp(model.settings_status,"PROFILE APPLIED / NOT SAVED"));pthread_mutex_unlock(&ui_mutex);
 pthread_mutex_lock(&fixture_mutex);fixture_usb[0][0]=0;pthread_mutex_unlock(&fixture_mutex);xz_wake_set(&settings_changed);
 wait_profile("",6,2);wait_status("USB REMOVED: SETTINGS KEPT");pthread_mutex_lock(&ui_mutex);model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=10;model.theme=10;settings_queue();pthread_mutex_unlock(&ui_mutex);wait_internal(10,2);wait_status("SAVED ON THIS XZ / NO USB");
 clean(a);assert(!mkdir(a,0755));pthread_mutex_lock(&fixture_mutex);snprintf(fixture_usb[0],1024,"%s",a);pthread_mutex_unlock(&fixture_mutex);xz_wake_set(&settings_changed);
 wait_profile(a,10,2);wait_status("USB 1 HAS NO SETTINGS: KEPT CURRENT");pthread_mutex_lock(&ui_mutex);model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=11;model.theme=11;settings_queue();pthread_mutex_unlock(&ui_mutex);wait_saved(a,11);wait_internal(11,2);
 appearance_preferences_runtime();
 char cfg[1100];snprintf(cfg,sizeof(cfg),"%s/VJ.Tools/XZ-Mods.cfg",b);FILE *file=fopen(cfg,"w");assert(file);fputs("XZ_MODS_SETTINGS 1\nstems=7\n",file);fclose(file);
 xz_ui_runtime_profile_usb(1);wait_profile(b,11,2);wait_status("USB 2 SETTINGS INVALID: KEPT CURRENT");pthread_mutex_lock(&ui_mutex);model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=12;model.theme=12;settings_queue();pthread_mutex_unlock(&ui_mutex);wait_internal(12,2);wait_status("SAVED ON THIS XZ / USB PROFILE KEPT");assert(xz_settings_load(b,&s)<0);
 /* An explicit Apply+Save authorizes replacing the selected USB record. */
 const char *explicit_record="XZ_MODS_SETTINGS 1\nstems=1\ngate=0\nsmart=0\ntheme=3\nstem_page=0\nshift_pages=0\npad_feedback=1\nshift_keysync=0\n";
 pthread_mutex_lock(&ui_mutex);model.key_feedback=0;model.wave_mode=2;pthread_mutex_unlock(&ui_mutex);assert(!sdk_apply_profile(NULL,explicit_record,1));wait_saved(b,3);wait_internal(3,2);wait_status("SAVED TO USB 2");
 pthread_mutex_lock(&ui_mutex);assert(model.stems_overlay==XZ_STEM_LAYOUT_OUTER_HALF&&model.metrics_enabled&&model.key_feedback==0&&model.wave_mode==2);settings_readonly=1;model.ui_interface=XZ_INTERFACE_CLASSIC;model.classic_theme=7;model.theme=7;settings_queue();assert(!settings_pending);pthread_mutex_unlock(&ui_mutex);wait_internal(3,2);assert(!xz_settings_load(b,&s)&&s.theme==3);
 pthread_mutex_lock(&ui_mutex);settings_running=0;xz_wake_set(&settings_changed);pthread_mutex_unlock(&ui_mutex);pthread_join(settings_thread,NULL);
 /* Boot explicitly chooses the USB profile; browsing never chooses it. */
 assert(xz_settings_internal_load(&s,NULL)==XZ_INTERNAL_SETTINGS_OK);profile_apply_locked(&s,"boot-xz");settings_slot=0;settings_restore_usb_locked(a,1);
 assert(model.theme==11&&model.stems_overlay==XZ_STEM_LAYOUT_OUTER_HALF&&settings_owner_valid&&!strcmp(model.settings_status,"SETTINGS RESTORED FROM USB"));
 char diagnostics[8192];struct xz_ui_model unchanged=model;size_t size=xz_mods_stem_status_json_v1(diagnostics,sizeof(diagnostics));assert(size&&diagnostics[size]==0);assert(strstr(diagnostics,"\"layout\":4")&&strstr(diagnostics,"\"profile_apply_count\":")&&strstr(diagnostics,"\"alignment_correlation\":"));assert(!memcmp(&unchanged,&model,sizeof(model)));
 assert(strstr(diagnostics,"\"runtime_pid\":")&&strstr(diagnostics,"\"boot_runtime\":")&&strstr(diagnostics,"\"profile_owner_usb\":")&&strstr(diagnostics,"\"profile_owner_matches_target\":true")&&strstr(diagnostics,"\"profile_target_empty\":false"));
 char too_small[16];memset(too_small,0x5a,sizeof(too_small));assert(!xz_mods_stem_status_json_v1(too_small,sizeof(too_small)));for(unsigned i=0;i<sizeof(too_small);i++)assert(too_small[i]==0x5a);
 live_stems_default_runtime();
 clean(a);clean(b);clean_internal(internal);
 puts("PASS applied-profile ownership: browsed USB byte-preserved, own/blank USB saves, durable edit survives source and session-profile changes, stale saves, explicit boot restore, explicit Apply+Save and read-only diagnostics");
}
