/* SPDX-License-Identifier: MIT */
/* Several sticks on one USB hub in the runtime (shell_runtime.c): the real drive table over a folder tree, a fixture for
   what stock says of itself, and the real hand-over rule (usb_stock.c). Checked: stock's stick is the one stock says, not
   the first one mounted; decks 1/2 load from it only and stock receives nothing for a refused track; a pulled stick is
   reported alone; one mount notice, after stock let go, hands the port to a sibling, none without one; USB STOP hands
   nothing over; EJECT never takes stock's stick; a deck playing on from RAM keeps its own stick's library.
   argv[1]: an empty folder with a short path; argv[2]: an export.pdb. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error requires assertions
#endif
#include "../shell_media.h"
#include "../shell_library.h"
#include "../plus_rows.h"
#include "../usb_stock.h"
#include <assert.h>
#include <sys/time.h>
static struct xz_shmedia_paths tree; static char hub_params[256];
#undef XZ_SHMEDIA_HUB_PARAMS_SYSTEM
#define XZ_SHMEDIA_HUB_PARAMS_SYSTEM hub_params
#define xz_shmedia_system tree
static uint32_t clock_ms=100000;
static int fixture_time(struct timeval *t,void *unused){(void)unused;t->tv_sec=clock_ms/1000;t->tv_usec=(clock_ms%1000)*1000;return 0;}
#define gettimeofday fixture_time
#include "../shell_runtime.c"
#undef gettimeofday
#undef xz_shmedia_system
void xz_log(const char *message){(void)message;}
/* What stock's load record says of the two decks; nothing else of the player is there. */
static struct { uint32_t state,id; uint8_t kind; } record[2];
int xz_read_memory(uint32_t at,void *out,size_t n){
 for(int d=0;d<2;d++)if(at==TOTAL_WK+0x1610u+(uint32_t)d*0x60u&&n==16){
  unsigned char r[16]={0};memcpy(r,&record[d].state,4);r[9]=record[d].kind;memcpy(r+12,&record[d].id,4);memcpy(out,r,16);return 0;
 }
 return -1;
}
void xz_extra_order_release(struct xz_extra_order *order){(void)order;}
void xz_extra_order_retain(struct xz_extra_order *order){(void)order;}
int xz_native_four_mixer_order(void){return 0;}
unsigned xz_native_browse_mode(void){return 0;}
int xz_extra_deck_input(const struct xz_extra_deck_event *event){(void)event;return 0;}
int xz_extra_order_matches(const struct xz_extra_order *order,int source,uint64_t generation,uint32_t row,uint32_t id){(void)order;(void)source;(void)generation;(void)row;(void)id;return 0;}
struct xz_extra_order *xz_extra_order_create(int source,uint64_t generation,const uint32_t *ids,const uint8_t *kinds,uint32_t count,uint8_t kind){(void)source;(void)generation;(void)ids;(void)kinds;(void)count;(void)kind;return NULL;}
void xz_native_skin_request_repaint(void){}
static int rows_put,rows_cleared;
int xz_plus_seam_ready(void){return 1;}
int xz_plus_row_build(struct xz_plus_row *row,const struct xz_plus_source *s){memset(row,0,sizeof *row);row->slot=s->slot;return 0;}
int xz_plus_rows_put(const struct xz_plus_row *row,const uint32_t *keep,int kept){(void)row;(void)keep;(void)kept;rows_put++;return 0;}
void xz_plus_rows_clear_slot(int slot){assert(slot==0||slot==1);rows_cleared++;}

/* ---- stock ---- */
static struct xz_usb_stock_port stock[2]; static int stock_reads;
int xz_usb_stock_port(xz_usb_stock_read read,void *ctx,int port,struct xz_usb_stock_port *out){ /* instead of usb_stock.c's */
 (void)ctx;assert(read&&(port==0||port==1));stock_reads++;*out=stock[port];return out->known;
}
/* ---- the release module ---- */
static struct { char mount[256]; int slot,from_stock; } gone[8]; static int gones;
void xz_usb_release_stick_gone(int slot,const char *mount,int from_stock){assert(gones<8);gone[gones].slot=slot;gone[gones].from_stock=from_stock;snprintf(gone[gones++].mount,256,"%s",mount);}
static char noticed[8][256]; static int notices;
int xz_usb_release_mount_notice(int slot,const char *mount){assert(slot==1&&notices<8);snprintf(noticed[notices++],256,"%s",mount);return 0;}
static char hidden[256]; /* a mount being stopped, pulled or ejected */
int xz_usb_release_hidden(const char *point,unsigned long id,unsigned long long dev){(void)id;(void)dev;return hidden[0]&&!strcmp(hidden,point);}
static int mounted_now(const char *point);
int xz_usb_release_mounted(const char *point){return mounted_now(point)&&strcmp(hidden,point);}
static char ejected[256]; static int eject_answer;
int xz_usb_release_eject(const char *mount){snprintf(ejected,sizeof ejected,"%s",mount);return eject_answer;}

/* ---- sticks: /media/usb1/sdX1 with the same small library on each ---- */
static char base[128]; static const char *pdb;
static int in[2][8]; static unsigned long mount_id[2][8]; static unsigned long next_id=40;
static void dir_at(const char *path){char p[512];snprintf(p,sizeof p,"%s",path);for(char *s=p+1;*s;s++)if(*s=='/'){*s=0;mkdir(p,0755);*s='/';}mkdir(p,0755);}
static void text_at(const char *path,const char *text){FILE *f=fopen(path,"w");assert(f);fputs(text,f);assert(!fclose(f));}
static const char *root_of(int port,int i){static char r[4][256];static int n;char *o=r[n++&3];snprintf(o,256,"%s/media/usb%d/sd%c1",base,port+1,'a'+i+4*port);return o;}
static void mounts_write(void){
 char p[256];snprintf(p,sizeof p,"%s/mountinfo",base);FILE *f=fopen(p,"w");assert(f);fputs("15 1 0:13 / / rw - ubifs ubi0:rootfs rw\n",f);
 for(unsigned long id=0;id<=next_id;id++)for(int port=0;port<2;port++)for(int i=0;i<4;i++)if(in[port][i]&&mount_id[port][i]==id)
  fprintf(f,"%lu 15 8:%d / %s rw,relatime - vfat /dev/sd%c1 rw\n",id,1+i,root_of(port,i),'a'+i+4*port);
 assert(!fclose(f));
}
static void plug(int port,int i){in[port][i]=1;mount_id[port][i]=++next_id;mounts_write();}
static void pull(int port,int i){in[port][i]=0;mounts_write();}
static int mounted_now(const char *point){for(int port=0;port<2;port++)for(int i=0;i<4;i++)if(in[port][i]&&!strcmp(point,root_of(port,i)))return 1;return 0;}
static void sticks_make(void){
 char p[512],q[512];static char data[4u<<20];FILE *f=fopen(pdb,"rb");assert(f);size_t n=fread(data,1,sizeof data,f);assert(n&&n<sizeof data);fclose(f);
 for(int port=0;port<2;port++)for(int i=0;i<4;i++){
  snprintf(p,sizeof p,"%s/PIONEER/rekordbox",root_of(port,i));dir_at(p);
  snprintf(q,sizeof q,"%s/export.pdb",p);f=fopen(q,"wb");assert(f&&fwrite(data,1,n,f)==n);fclose(f);
  snprintf(p,sizeof p,"%s/block/sd%c/sd%c1",base,'a'+i+4*port,'a'+i+4*port);dir_at(p);
 }
}
static void param(const char *name,const char *value){char p[512];snprintf(p,sizeof p,"%s/%s",hub_params,name);text_at(p,value);}
static void hubs(int usb1,int usb2){param("shared_hub_devnum",usb1?"7\n":"0\n");param("music_hub_devnum",usb2?"9\n":"0\n");}

/* ---- stock's list rule: the first library listed is taken when none is ---- */
static void stock_list(int port,int i){snprintf(stock[port].list[stock[port].listed].path,XZ_USB_STOCK_PATH,"%s",root_of(port,i));stock[port].list[stock[port].listed++].library=1;}
static void stock_take(int port,const char *path){snprintf(stock[port].selected,XZ_USB_STOCK_PATH,"%s",path);stock[port].idle=!path[0];}
static void stock_drop(int port,const char *path){int k=0;for(int i=0;i<stock[port].listed;i++)if(strcmp(stock[port].list[i].path,path))stock[port].list[k++]=stock[port].list[i];stock[port].listed=k;}
static void look(void){clock_ms+=1000;scan_usb();stock_look();}
static void press_load(int deck,uint32_t id){struct xz_shell_action a={XZ_SHELL_ACT_LOAD,deck,0,(int32_t)id};execute_locked(&a,1,now_ms());}
static const char *said(void){notice_pending=0;return notice_text;}
static void deck_holds(int d,uint8_t kind,uint32_t id){record[d].state=1;record[d].kind=kind;record[d].id=id;struct loaded l=read_loaded(d);native_sync_observe_locked(d,&l);loaded[d]=l;}

int main(int argc,char **argv){
 assert(argc==3&&strlen(argv[1])<40);snprintf(base,sizeof base,"%s",argv[1]);pdb=argv[2];
 static char media[256],block[256],info[256],none[256];
 snprintf(media,sizeof media,"%s/media",base);snprintf(block,sizeof block,"%s/block",base);snprintf(info,sizeof info,"%s/mountinfo",base);snprintf(none,sizeof none,"%s/mounts",base);
 tree=(struct xz_shmedia_paths){info,media,block,none};snprintf(hub_params,sizeof hub_params,"%s/params",base);dir_at(hub_params);text_at(none,"");
 param("apply","Y\n");param("music_hubs","Y\n");param("loopback_port","0\n");param("shared_hub","Y\n");hubs(0,0);
 sticks_make();
 xz_shell_init(&shell);
 load_enabled=1;guards|=1u<<G_LOAD;model.capabilities|=XZ_SHELL_CAP_LOAD;model.deck_count=2;

 /* One stick, no hub: everything as before, and stock's objects are never read. */
 plug(0,0);plug(1,0);look();
 assert(usb[0].lib&&usb[1].lib&&stock_slot[0]==0&&stock_slot[1]==1&&!stock_reads&&!source_model.hub[0].count);
 browse_source=0;press_load(0,101);
 assert(queue.count==1&&queue.c[queue.head].device_kind==2&&queue.c[queue.head].track_id==101&&load_slot(&queue.c[queue.head])==0);
 queue.count=0;assert(!strcmp(slot_browse_name(0),"USB1")&&xz_extra_stock_source(1)==1&&xz_extra_stock_source(2)==2);
 xz_shell_runtime_usb_pulled(1,1);look();assert(!notices&&!handover_due[0]); /* a stick pulled from a bare port: nobody to hand over to */
 puts("PASS one stick a port: unchanged, stock is not read, no notice");

 /* A hub in USB 1 with three sticks; stock works from the second one mounted (its first library notice). */
 hubs(1,0);plug(0,1);plug(0,2);
 stock[0].known=1;stock_list(0,1);stock_list(0,0);stock_list(0,2);stock_take(0,root_of(0,1));
 look();
 assert(usb[0].lib&&usb[2].lib&&usb[3].lib&&usb[1].lib&&stock_slot[0]==2&&stock_slot[1]==1&&stock_reads);
 assert(xz_extra_stock_source(1)==3&&xz_extra_stock_source(2)==2&&stock_port_of(3)==1&&!stock_port_of(1)&&stock_port_of(2)==2);
 fill_source();const struct xz_shell_hub *hub=&source_model.hub[0];
 assert(hub->count==3&&!source_model.hub[1].count&&!hub->drives[0].stock&&hub->drives[1].stock&&!hub->drives[2].stock);
 assert(!strcmp(hub->drives[0].label,"USB 1A")&&!strcmp(hub->drives[1].label,"USB 1B")&&!strcmp(slot_browse_name(3),"USB1C")&&!strcmp(slot_browse_name(1),"USB2"));
 /* Decks 1/2: only from that one. The refused track never reaches stock: no command, no row for its database. */
 for(int slot=0;slot<=3;slot+=3)for(int deck=0;deck<2;deck++){
  browse_source=slot;rows_put=0;press_load(deck,101);
  assert(!queue.count&&!rows_put&&!strcmp(said(),"HUB DRIVE NEEDS DECK 3 OR 4"));
  struct xz_shrt_command c;const char *why;assert(native_load_locked(deck,slot,0x40000001u,now_ms(),&c,&why)<0&&!rows_put&&!strcmp(why,HUB_DECK12_NOTICE));
 }
 browse_source=2;press_load(1,101);
 assert(queue.count==1&&queue.c[queue.head].device_kind==2&&queue.c[queue.head].media_generation==usb[2].generation&&load_slot(&queue.c[queue.head])==2);
 {struct xz_shrt_command stale=queue.c[queue.head];stale.media_generation=usb[0].generation;assert(load_slot(&stale)==0);stale.device_kind=3;assert(load_slot(&stale)<0);}
 queue.count=0;
 /* Stock's choice cannot be read for a moment: what it was stands; never read: no stick of several is taken for it. */
 stock[0].known=0;look();assert(stock_slot[0]==2);
 stock_slot[0]=-1;look();assert(stock_slot[0]==-1&&!xz_extra_stock_source(1));browse_source=2;press_load(0,101);assert(!queue.count&&!strcmp(said(),HUB_DECK12_NOTICE));
 stock[0].known=1;look();assert(stock_slot[0]==2);
 puts("PASS decks 1/2 load from the stick stock selected, not the first one mounted; from the others they are refused and stock gets nothing");

 /* The third stick is pulled: it is reported, alone, and the libraries of the others stay as they are. */
 deck_holds(0,2,102);assert(deck_slot(0,&loaded[0])==2&&deck_library_slot(0,&loaded[0])==2&&xz_extra_native_source(0,1,102)==3);
 /* Regression: forget_root("/media/usb1/sda1") must not drop a prefetched wave on "/media/usb1/sda10/...". */
 snprintf(prefetch[1].path,sizeof prefetch[1].path,"/media/usb1/sda10/PIONEER/USBANLZ/P001/00001234/ANLZ0000.EXT");
 forget_root("/media/usb1/sda1");
 assert(!strcmp(prefetch[1].path,"/media/usb1/sda10/PIONEER/USBANLZ/P001/00001234/ANLZ0000.EXT"));
 forget_root("/media/usb1/sda10");
 assert(!prefetch[1].path[0]);
 /* Regression: Instant Doubles native->extra sync source resolves hub slot 2 (source 3 = USB 1B), not port kind-1 (1). */
 {
  pthread_mutex_lock(&native_sync_mutex);
  native_sync_cache=(struct xz_sync_native_snapshot){.available=1,.native_deck=0,.master_id=0,.source_revision=7};
  int nslot=deck_slot(0,&loaded[0]);
  native_sync_fast.valid=1;native_sync_fast.native_deck=0;native_sync_fast.source=nslot>=0?nslot+1:0;
  native_sync_fast.load=loaded[0];native_sync_fast.source_revision=7;
  native_sync_fast.media_generation=nslot>=0?usb[nslot].generation:0;
  pthread_mutex_unlock(&native_sync_mutex);
  struct xz_sync_native_snapshot snap;struct xz_sync_native_load nload;
  assert(xz_extra_native_sync_source(&snap,&nload)==1&&nload.source==3&&nload.track_id==102&&nload.media_generation==usb[2].generation);
  native_sync_clear();
 }
 struct xz_shlib *first=usb[0].lib,*second=usb[2].lib;uint32_t first_generation=usb[0].generation;
 char left[256];snprintf(left,sizeof left,"%s",root_of(0,2));pull(0,2);stock_drop(0,left);look();
 assert(gones==1&&gone[0].slot==1&&!gone[0].from_stock&&!strcmp(gone[0].mount,left));
 assert(!usb[3].lib&&usb[0].lib==first&&usb[2].lib==second&&usb[0].generation==first_generation&&xz_extra_source_generation(1)==first_generation&&!xz_extra_source_generation(4));
 look();assert(gones==1&&!notices&&stock_slot[0]==2);
 /* One that is only hidden (a stop or an eject is at it) is reported by its own way. */
 snprintf(hidden,sizeof hidden,"%s",root_of(0,0));look();assert(!usb[0].lib&&gones==2); /* the release module looks at the mounts itself */
 hidden[0]=0;look();assert(usb[0].lib);gones=0;
 puts("PASS a stick stock does not work from is pulled: reported alone, its siblings keep their libraries and generations");

 /* EJECT: not stock's stick; another one, once at a time, with the answer on the screen. */
 plug(0,2);stock_list(0,2);look();assert(usb[3].lib);
 eject_locked(2,now_ms());assert(!eject.busy&&!ejected[0]&&!strcmp(said(),"USB 1B PLAYS ON DECKS 1/2: USE USB STOP"));
 eject_locked(1,now_ms());assert(!eject.busy&&!ejected[0]); /* alone on its port: USB STOP */
 eject_locked(4,now_ms());assert(!eject.busy&&!strcmp(said(),"THIS DRIVE IS NOT CONNECTED"));
 eject_locked(-1,now_ms());assert(!eject.busy);
 for(int busy=0;busy<2;busy++){
  eject_answer=busy?-EBUSY:0;
  struct xz_shell_action a={XZ_SHELL_ACT_EJECT,-1,0,4};execute_locked(&a,1,now_ms());assert(eject.busy&&!strcmp(said(),"EJECTING USB 1C: KEEP IT CONNECTED"));
  fill_source();assert(source_model.hub[0].drives[2].ejecting);
  eject_locked(0,now_ms());assert(!strcmp(said(),"WAIT: ANOTHER DRIVE IS BEING EJECTED"));
  for(int i=0;i<2000&&!__atomic_load_n(&eject_result,__ATOMIC_ACQUIRE);i++)usleep(1000);
  eject_done_locked(now_ms());
  assert(!eject.busy&&!strcmp(ejected,root_of(0,2))&&!strcmp(said(),busy?"USB 1C IS IN USE: NOT EJECTED":"USB 1C: SAFE TO REMOVE"));
 }
 stock[0].known=0;stock_slot[0]=-1;ejected[0]=0;eject_locked(3,now_ms());assert(!eject.busy&&!ejected[0]&&!strcmp(said(),"USB 1C: USE USB STOP")); /* stock's stick unknown: it could be this one */
 stock[0].known=1;look();
 puts("PASS EJECT: refused for stock's stick, a lone stick and an unknown choice; one at a time; SAFE TO REMOVE only when it is");

 /* Stock's stick is pulled while its track plays on from RAM. Stock says so itself; once it let go, one notice. */
 snprintf(left,sizeof left,"%s",root_of(0,1));pull(0,1);xz_shell_runtime_usb_pulled(1,1);gones=0;
 look();assert(!gones&&!notices&&handover_due[0]&&!usb[2].lib); /* still selected and unloading */
 stock_drop(0,left);stock_take(0,"");stock[0].idle=0;look();look();assert(!notices&&handover_due[0]&&stock_slot[0]==-1);
 browse_source=0;press_load(0,101);assert(!queue.count&&!strcmp(said(),HUB_DECK12_NOTICE)); /* between two sticks: no deck 1/2 load */
 stock[0].idle=1;look();
 assert(notices==1&&!strcmp(noticed[0],root_of(0,0))&&!handover_due[0]);
 look();look();assert(notices==1); /* whatever stock does with it */
 stock_list(0,0);stock_take(0,root_of(0,0));look();
 assert(stock_slot[0]==0&&xz_extra_stock_source(1)==1&&notices==1);
 press_load(1,101);assert(queue.count==1&&load_slot(&queue.c[queue.head])==0);queue.count=0;
 /* Deck 1 still holds the pulled stick's track: not looked up in the library that took its place, not renamed. */
 struct loaded now=read_loaded(0);native_sync_observe_locked(0,&now);loaded[0]=now;
 assert(deck_slot(0,&now)==2&&deck_library_slot(0,&now)<0&&xz_extra_native_source(0,1,102)==3);
 plug(0,1);look();assert(usb[2].lib&&deck_library_slot(0,&now)<0); /* nor in a stick that took its slot */
 record[0].state=7;now=read_loaded(0);native_sync_observe_locked(0,&now);deck_holds(0,2,102);
 assert(deck_library_slot(0,&loaded[0])==0); /* the same id, loaded again: from stock's stick of now */
 puts("PASS stock's stick is pulled: one mount notice for a sibling, only after stock let go; decks 1/2 follow stock; the RAM track keeps its own stick");

 /* Down to the last one: no sibling, no notice. */
 pull(0,1);pull(0,2);look();notices=0;
 pull(0,0);xz_shell_runtime_usb_pulled(1,1);stock[0].listed=0;stock_take(0,"");look();look();assert(!notices&&!handover_due[0]);
 /* USB STOP: every stick of the port goes, a pull that was waiting for its hand-over included. */
 plug(0,0);plug(0,1);stock_list(0,0);stock_list(0,1);stock_take(0,root_of(0,0));look();
 pull(0,0);xz_shell_runtime_usb_pulled(1,1);stock[0].idle=0;stock_take(0,"");stock[0].idle=0;stock_drop(0,root_of(0,0));look();assert(handover_due[0]&&!notices);
 xz_shell_runtime_usb_pulled(1,0);stock[0].idle=1;look();look();assert(!notices);
 puts("PASS no sibling: no notice; USB STOP: nothing is handed over");

 pthread_mutex_lock(&resolver_lock);for(int s=0;s<XZ_SHMEDIA_SLOTS;s++)own_drop(s);pthread_mutex_unlock(&resolver_lock);
 for(int s=0;s<XZ_SHMEDIA_SLOTS;s++){xz_shlib_free(usb[s].lib);usb[s].lib=NULL;analysis_drop(s);xz_shpl_free(&edits[s]);}
 drain_retired();
 return 0;
}
