/* SPDX-License-Identifier: MIT
 * Which cover the shell asks for: jog_art_tick and jog_art_ready of the real shell_runtime.c, with the library, the
 * artwork worker, the player and the jog display played by this file. Also UTILITY JOG DISPLAY MODE's way out. */
#ifdef NDEBUG
#error Jog artwork request tests require assertions
#endif
#include "../shell_runtime.c"
#include <assert.h>

void xz_log(const char *message) { (void)message; }
static struct xz_extra_decks extras;
static int snapshot_result=1;
int xz_extra_decks_snapshot(struct xz_extra_decks *out) { *out=extras;return snapshot_result; }
uint32_t xz_extra_decks_epoch(void) { return 0; }
int xz_extra_deck_input(const struct xz_extra_deck_event *event) { (void)event;return 0; }
int xz_read_memory(uint32_t address,void *out,size_t size) { (void)address;(void)out;(void)size;return -1; }
int xz_shell_model_quantize_grid(xz_shell_read_fn read,unsigned *denominator) { (void)read;(void)denominator;return 0; }
static struct xz_shlib_track track={.artwork_path=5};
const struct xz_shlib_track *xz_shlib_track(const struct xz_shlib *lib,uint32_t id) { assert(lib);return id==404?NULL:&track; }
const char *xz_shlib_text(const struct xz_shlib *lib,uint32_t at) { assert(lib&&at==5);return "/PIONEER/Artwork/00001/a5.jpg"; }
static struct { unsigned n; int lane,slot,answer; uint64_t cookie[2]; char root[64],rel[64]; } asked;
int xz_shart_file(struct xz_shart *ctx,int lane,int slot,const char *root,const char *rel,const uint64_t cookie[2]) {
 assert(ctx);asked.n++;asked.lane=lane;asked.slot=slot;asked.cookie[0]=cookie[0];asked.cookie[1]=cookie[1];
 snprintf(asked.root,sizeof asked.root,"%s",root);snprintf(asked.rel,sizeof asked.rel,"%s",rel);return asked.answer;
}
static struct { unsigned sets,clears; struct xz_jog_art_key key; uint32_t bytes; } shown[2];
int xz_jog_display_runtime_set_artwork(int deck,const struct xz_jog_art_key *key,const uint8_t *jpeg,uint32_t bytes) {
 if(!bytes){shown[deck].clears++;shown[deck].bytes=0;return 0;}
 assert(jpeg);shown[deck].sets++;shown[deck].key=*key;shown[deck].bytes=bytes;return 0;
}
static int mode=-9;
void xz_jog_display_runtime_set_mode(int setting) { mode=setting; }

static uint32_t clock_ms=1000;
static void tick(void) { clock_ms+=250;history_tick(clock_ms); }
static void stick(int slot,uint32_t generation) {
 usb[slot].lib=generation?(struct xz_shlib *)&usb[slot]:NULL;usb[slot].generation=generation;media_published[slot]=generation;
 snprintf(usb[slot].root,sizeof usb[slot].root,generation?"/media/usb%d":"",slot);
}
static void deck(int d,int source,uint32_t id,uint32_t content) {
 extras.deck[d]=(struct xz_extra_deck){.loaded=1,.source=source,.track_id=id,.jog_content_epoch=content};
 extras.deck[d].timeline.media_generation=media_published[source-1];
}
int main(void) {
 art_ctx=(struct xz_shart *)&track;extras.route_up=1;
 stick(0,7);stick(1,9);
 tick();assert(!asked.n);                                                        /* nothing loaded, nothing asked */
 deck(0,1,41,2);deck(1,2,42,3);tick();
 assert(asked.n==2&&asked.lane==1&&asked.slot==1&&asked.cookie[0]==(2ull<<32|3u)&&asked.cookie[1]==9);
 assert(!strcmp(asked.root,"/media/usb1")&&!strcmp(asked.rel,"/PIONEER/Artwork/00001/a5.jpg"));
 for(int i=0;i<10;i++)tick();
 assert(asked.n==2);                                                             /* once per load */
 /* The worker answers with the load's identity. */
 static const uint8_t jpeg[9]={1};jog_art_ready(NULL,1,asked.cookie,jpeg,sizeof jpeg);
 assert(shown[1].sets==1&&shown[1].bytes==9&&shown[1].key.content==3&&shown[1].key.source==2&&shown[1].key.media_generation==9);
 jog_art_ready(NULL,1,asked.cookie,NULL,0);assert(!shown[1].bytes);              /* no usable file */
 /* A new load clears the old picture first; a busy worker or shell is asked again. */
 unsigned clears=shown[0].clears;deck(0,2,43,4);asked.answer=-2;tick();tick();
 assert(asked.n==4&&shown[0].clears>clears);asked.answer=0;
 pthread_mutex_lock(&mutex);tick();pthread_mutex_unlock(&mutex);assert(asked.n==4);
 tick();assert(asked.n==5&&asked.slot==1&&asked.lane==0);tick();assert(asked.n==5);
 /* A track without a cover, or not in the library, is not asked for again and again. */
 track.artwork_path=0;deck(0,1,44,5);tick();tick();track.artwork_path=5;deck(0,1,404,6);tick();tick();assert(asked.n==5);
 /* The export is still loading: wait for it. A stick that is not the deck's own is never read. */
 stick(0,0);media_published[0]=7;deck(0,1,45,7);tick();assert(asked.n==5);stick(0,7);tick();assert(asked.n==6);
 deck(0,1,46,8);usb[0].generation=8;tick();assert(asked.n==6);usb[0].generation=7;tick();assert(asked.n==7);
 /* The worker let go of the slot's files while the request waited: ask again, keep what is shown. */
 clears=shown[0].clears;__atomic_add_fetch(&jog_art_purge[0],1,__ATOMIC_RELEASE);tick();tick();
 assert(asked.n==8&&shown[0].clears==clears);
 /* One failed snapshot is not an unload; a second of them is. */
 snapshot_result=0;tick();tick();assert(shown[0].clears==clears);tick();tick();assert(shown[0].clears>clears);
 snapshot_result=1;tick();assert(asked.n==10);                                   /* both decks, once the player is back */
 /* USB STOP, and unload. */
 clears=shown[0].clears;media_published[0]=0;tick();assert(shown[0].clears>clears&&asked.n==10);media_published[0]=7;tick();assert(asked.n==11);
 clears=shown[1].clears;extras.deck[1].loaded=0;tick();assert(shown[1].clears>clears&&asked.n==11);

 /* A newer library of the same stick (Device Library Plus is read after the export) names the cover, or the track itself,
    that the first one lacked: asked once more. One that names nothing new, or replaces one that did, asks for nothing. */
 track.artwork_path=0;deck(0,1,47,9);tick();tick();assert(asked.n==11);
 __atomic_add_fetch(&jog_art_library[0],1,__ATOMIC_RELEASE);tick();tick();assert(asked.n==11);
 track.artwork_path=5;tick();assert(asked.n==11);
 __atomic_add_fetch(&jog_art_library[0],1,__ATOMIC_RELEASE);tick();tick();assert(asked.n==12&&asked.cookie[0]==(1ull<<32|9u));
 __atomic_add_fetch(&jog_art_library[0],1,__ATOMIC_RELEASE);tick();tick();assert(asked.n==12);
 /* Every drive slot of two hubs. */
 for(int slot=2;slot<XZ_SHMEDIA_SLOTS;slot++){
  stick(slot,20u+(uint32_t)slot);deck(1,slot+1,48,10u+(uint32_t)slot);tick();
  assert(asked.n==11u+(unsigned)slot&&asked.slot==slot&&asked.lane==1&&asked.cookie[1]==20u+(uint32_t)slot&&asked.cookie[0]>>32==(uint64_t)slot+1);
 }

 /* UTILITY: the getter's value reaches the jog display; unread or odd values stay unknown. */
 int at=xz_shut_find(xz_shut_defs,XZ_SHUT_DEFS,XZ_SHELL_ITEM_RT_JOG_DISPLAY_MODE);
 assert(at>=0&&!strcmp(xz_shut_defs[at].key,"JogDisplayMode")&&xz_shut_defs[at].count==4);
 native_quantize_refresh(1);assert(mode==-1);
 util.known[at]=1;for(int v=-1;v<=4;v++){util.raw[at]=v;fill_settings();native_quantize_refresh(1);assert(mode==(v>=0&&v<=3?v:-1));}
 puts("PASS jog artwork requests: once per load, right stick, retries, unload, USB STOP, UTILITY mode");
 return 0;
}
