/* SPDX-License-Identifier: MIT */
/* A USB stick without a rekordbox library in MODERN, through the real folder walk (usb_folders.c), the
   runtime's scanner and library openers (shell_runtime.c) and the library (shell_library.c); only the mounts are
   fixtures, and folder reads can be slowed down to the cost the XZ measured (a cold FUSE exFAT folder: 20-100 ms).
   argv[1]: an empty folder on a native file system; the sticks are made there. Checks: READY as soon as the root is
   read, FOLDER and TRACK only, stock's folder rules (hidden names, the root's PIONEER folder, music types, 8 levels,
   10,000 per folder), a folder the shown list waits for is read before the rest, a newer library keeps the shown list
   and queued loads, the whole stick reaches TRACK and SEARCH, decks 1/2 get the file's row (and refuse what stock cannot
   take, with words), decks 3/4 resolve the file and its analysis by stock's own path hash, a library MODERN cannot read
   is listed by folder and says so, and a stick pulled half way through the walk stops it with nothing left over. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error requires assertions
#endif
#include "../shell_media.h"
#include "../shell_library.h"
#include "../plus_rows.h"
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

/* The walk, with folder reads that can be made slow (a cold stick) and counted. */
static int slow_ms, opened_folders;
static DIR *fixture_opendir(const char *path) {
 __atomic_add_fetch(&opened_folders,1,__ATOMIC_SEQ_CST);
 int ms=__atomic_load_n(&slow_ms,__ATOMIC_ACQUIRE);
 if(ms)usleep((useconds_t)ms*1000u);
 return opendir(path);
}
#define opendir fixture_opendir
#include "../usb_folders.c"
#undef opendir

static struct xz_shmedia mounted[2];
static pthread_mutex_t mount_lock=PTHREAD_MUTEX_INITIALIZER;
static uint32_t clock_ms=1000;
static int real_clock; /* the worker thread section runs on the real clock */
static int fixture_time(struct timeval *t,void *unused) {
 if(__atomic_load_n(&real_clock,__ATOMIC_ACQUIRE))return gettimeofday(t,unused);
 uint32_t clock_now=__atomic_load_n(&clock_ms,__ATOMIC_SEQ_CST);
 (void)unused;t->tv_sec=clock_now/1000;t->tv_usec=(clock_now%1000)*1000;return 0;
}
static unsigned media_probes; /* every probe of a slot's mount: a worker that rescans without pause shows here */
static int fixture_refresh(const struct xz_shmedia_paths *paths,int slot,struct xz_shmedia_guard *guard,struct xz_shmedia *out) {
 __atomic_add_fetch(&media_probes,1,__ATOMIC_RELAXED);
 (void)paths;
 pthread_mutex_lock(&mount_lock);*out=mounted[slot];pthread_mutex_unlock(&mount_lock);
 guard->bound=*out;
 if(!out->database[0]){memset(out,0,sizeof *out);return 0;}
 return !!out->mount_id;
}
static int fixture_refresh_folders(const struct xz_shmedia_paths *paths,int slot,struct xz_shmedia_guard *guard,struct xz_shmedia *out) {
 (void)paths;
 pthread_mutex_lock(&mount_lock);*out=mounted[slot];pthread_mutex_unlock(&mount_lock);
 guard->bound=*out;
 if(out->database[0]||!out->mount_id){memset(out,0,sizeof *out);return 0;}
 return 1;
}
#define gettimeofday fixture_time
#define xz_shmedia_refresh fixture_refresh
#define xz_shmedia_refresh_folders fixture_refresh_folders
#include "../shell_runtime.c"
#undef xz_shmedia_refresh_folders
#undef xz_shmedia_refresh
#undef gettimeofday
void xz_log(const char *message){(void)message;}
static int seam_up;
int xz_plus_seam_ready(void){return __atomic_load_n(&seam_up,__ATOMIC_ACQUIRE);}
int xz_read_memory(uint32_t address,void *out,size_t length){(void)address;(void)out;(void)length;return -1;}
int xz_usb_release_hidden(const char *point,unsigned long mount_id,unsigned long long dev){(void)point;(void)mount_id;(void)dev;return 0;}
void xz_extra_order_release(struct xz_extra_order *order){(void)order;}
int xz_native_four_mixer_order(void){return 0;}
void xz_native_skin_request_repaint(void){}
unsigned xz_native_browse_mode(void){return 0;}
int xz_extra_deck_input(const struct xz_extra_deck_event *event){(void)event;return 0;}
void xz_extra_order_retain(struct xz_extra_order *order){(void)order;}
struct xz_extra_order *xz_extra_order_create(int source,uint64_t media_generation,const uint32_t *ids,const uint8_t *kinds,
                                             uint32_t count,uint8_t track_kind){
 (void)source;(void)media_generation;(void)ids;(void)kinds;(void)count;(void)track_kind;return NULL;
}
struct xz_oc_open_options;
int xz_oc_bundle_with(const char *source,char *folder,size_t capacity, const struct xz_oc_open_options *options) { (void)options;(void)source;(void)folder;(void)capacity;return -1;}
int xz_extra_order_matches(const struct xz_extra_order *order,int source,uint64_t media_generation,uint32_t row,uint32_t track_id){(void)order;(void)source;(void)media_generation;(void)row;(void)track_id;return 0;}

#define LOAD(v) __atomic_load_n(&(v),__ATOMIC_SEQ_CST)
static const char *base;
static unsigned long next_mount=40;
static double wall_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e3+t.tv_nsec/1e6;}

/* ---- sticks ---- */
static void dir_at(const char *path){char p[2048];snprintf(p,sizeof p,"%s",path);
 for(char *s=p+1;*s;s++)if(*s=='/'){*s=0;mkdir(p,0755);*s='/';}
 mkdir(p,0755);}
static void file_at(const char *stick,const char *rel,const void *data,size_t n){
 char p[2048];snprintf(p,sizeof p,"%s/%s%s",base,stick,rel);
 char d[2048];snprintf(d,sizeof d,"%s",p);*strrchr(d,'/')=0;dir_at(d);
 int fd=open(p,O_WRONLY|O_CREAT|O_TRUNC,0644);assert(fd>=0);if(n)assert(write(fd,data,n)==(ssize_t)n);close(fd);
}
static size_t be(uint8_t *o,uint32_t v){o[0]=(uint8_t)(v>>24);o[1]=(uint8_t)(v>>16);o[2]=(uint8_t)(v>>8);o[3]=(uint8_t)v;return 4;}
/* A rekordbox analysis file for track where stock looks for it (xz_usbf_anlz_path), its PPTH naming the track. */
static void analysis_for(const char *stick,const char *track){
 char rel[256];assert(!xz_usbf_anlz_path(track,rel,sizeof rel));
 uint8_t o[4096];size_t len=0,n=0;
 uint16_t units[512];size_t u=0;
 for(const unsigned char *s=(const unsigned char *)track;*s;){
  uint32_t c=*s++;int extra=0;
  if(c>=0xf0){c&=7;extra=3;}else if(c>=0xe0){c&=15;extra=2;}else if(c>=0xc0){c&=31;extra=1;}
  while(extra--)c=(c<<6)|(*s++&0x3f);
  if(c>=0x10000){c-=0x10000;units[u++]=(uint16_t)(0xd800+(c>>10));units[u++]=(uint16_t)(0xdc00+(c&0x3ff));}
  else units[u++]=(uint16_t)c;
 }
 units[u++]=0;len=u*2;
 memcpy(o,"PMAI",4);be(o+4,28);be(o+8,(uint32_t)(28+16+len));memset(o+12,0,16);n=28;
 memcpy(o+n,"PPTH",4);be(o+n+4,16);be(o+n+8,(uint32_t)(16+len));be(o+n+12,(uint32_t)len);n+=16;
 for(size_t i=0;i<u;i++){o[n++]=(uint8_t)(units[i]>>8);o[n++]=(uint8_t)units[i];}
 file_at(stick,rel,o,n);
}
static void make_sticks(void){
 /* plain: no library; music, other files, hidden names, the root's PIONEER folder, odd names, 10 levels deep */
 static const char *const plain[]={"/top.mp3","/Music/A/one.mp3","/Music/A/two.FLAC","/Music/A/cover.jpg","/Music/A/notes.txt",
  "/Music/B/deep/x.wav","/Music/B/y.aiff","/Music/B/z.m4a","/Music/C/v.AIF","/Music/C/w.fla","/Music/C/clip.mp4","/Music/C/s.aac",
  "/.hidden/h.mp3","/Music/._one.mp3","/PIONEER/rekordbox/x.mp3","/PIONEER REC/REC001.WAV",
  "/Contents/\xc3\x9cn\xc3\xaf" "code \xe2\x9c\x93/\xc3\xbc.mp3","/E\xf0\x9f\x8e\xb5/s.mp3","/With spaces/and, commas & more.mp3",
  "/d1/d2/d3/d4/d5/d6/d7/d8/eight.mp3","/d1/d2/d3/d4/d5/d6/d7/d8/d9/nine.mp3","/d1/d2/d3/d4/d5/d6/d7/d8/d9/d10/ten.mp3"};
 for(size_t i=0;i<sizeof plain/sizeof *plain;i++)file_at("plain",plain[i],"x",1);
 /* a path longer than stock takes for decks 1/2 (260 UTF-16 units) */
 char longp[400];int n=snprintf(longp,sizeof longp,"/Long");
 for(int i=0;i<7;i++)n+=snprintf(longp+n,sizeof longp-(size_t)n,"/%s","folder name that is rather long, as some are");
 snprintf(longp+n,sizeof longp-(size_t)n,"/long.mp3");file_at("plain",longp,"x",1);
 /* anlz: no library, rekordbox analysis for two files (one outside /Contents/), none for the third */
 file_at("anlz","/Contents/x/a.mp3","x",1);file_at("anlz","/Other/b.mp3","x",1);file_at("anlz","/Other/c.mp3","x",1);
 analysis_for("anlz","/Contents/x/a.mp3");analysis_for("anlz","/Other/b.mp3");
 /* broken: a library MODERN cannot read, music in folders */
 file_at("broken","/PIONEER/rekordbox/export.pdb","this is not a rekordbox export",30);
 file_at("broken","/Music/a.mp3","x",1);file_at("broken","/Music/b.mp3","x",1);file_at("broken","/c.wav","x",1);
 /* wide: one folder with more files than stock shows (10,000) */
 char rel[64];
 for(int i=0;i<10005;i++){snprintf(rel,sizeof rel,"/W/f%05d.mp3",i);file_at("wide",rel,NULL,0);}
 /* big: 240 folders of 3 files, for a walk that takes a while */
 for(int i=0;i<240;i++)for(int k=0;k<3;k++){snprintf(rel,sizeof rel,"/G%02d/F%03d/t%d.mp3",i%12,i,k);file_at("big",rel,NULL,0);}
}

/* ---- the runtime ---- */
static void plug(int slot,const char *which,const char *database) {
 struct xz_shmedia m;memset(&m,0,sizeof m);
 m.mount_id=++next_mount;m.root_inode=100+next_mount;m.attachment_inode=200+next_mount;m.root_device=(dev_t)(7+next_mount);
 snprintf(m.root,sizeof m.root,"%s/%s",base,which);
 snprintf(m.source,sizeof m.source,"/dev/sd%c1",(int)('a'+next_mount%20));
 if(database){snprintf(m.database,sizeof m.database,"%s/%s%s",base,which,database);assert(!stat(m.database,&m.file));}
 pthread_mutex_lock(&mount_lock);mounted[slot]=m;pthread_mutex_unlock(&mount_lock);
}
static void unplug(int slot){pthread_mutex_lock(&mount_lock);memset(&mounted[slot],0,sizeof mounted[slot]);pthread_mutex_unlock(&mount_lock);}
static void scan(void){__atomic_add_fetch(&clock_ms,1000,__ATOMIC_SEQ_CST);scan_usb();}
#define SCAN_UNTIL(cond,limit_ms) do{double t0_=wall_ms();while(!(cond)&&wall_ms()-t0_<(limit_ms)){usleep(5000);scan();}}while(0)
static int status_of(int slot){pthread_mutex_lock(&mutex);int s=usb[slot].status;pthread_mutex_unlock(&mutex);return s;}
static struct xz_shlib *lib_of(int slot){pthread_mutex_lock(&mutex);struct xz_shlib *l=usb[slot].lib;pthread_mutex_unlock(&mutex);return l;}
/* Folders the slot's library has not read yet, read under the lock (the worker may replace the library any time). */
static uint32_t unread_of(int slot){pthread_mutex_lock(&mutex);uint32_t v=usb[slot].lib?xz_shlib_folders_unread(usb[slot].lib):UINT32_MAX;pthread_mutex_unlock(&mutex);return v;}
static int walk_state(int slot){return __atomic_load_n(&opener[slot].walk_state,__ATOMIC_ACQUIRE);}
static int idle_openers(void){pthread_mutex_lock(&open_lock);int idle=opener[0].job==OPEN_IDLE&&opener[1].job==OPEN_IDLE;pthread_mutex_unlock(&open_lock);return idle;}
static void reset(void){
 unplug(0);unplug(1);__atomic_store_n(&slow_ms,0,__ATOMIC_RELEASE);
 SCAN_UNTIL(idle_openers()&&!usb[0].lib&&!usb[1].lib,5000);
 assert(idle_openers()&&!usb[0].lib&&!usb[1].lib);
 for(int k=0;k<L_COUNT;k++){pthread_mutex_lock(&mutex);list_reset(&lists[k],k);pthread_mutex_unlock(&mutex);}
 drain_retired();
}
/* A list of the stick on slot, as the worker builds it; asks the opener for a FOLDER level not read yet, as the worker
   does after a build. */
static struct xz_shlib_list *build(int slot,enum xz_shell_screen screen,enum xz_shell_browse_category category,int depth,
                                   const uint32_t *path,const char *query){
 struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=screen;r.category=category;r.depth=depth;
 for(int i=0;i<depth;i++)r.path[i]=path[i];
 if(query)snprintf(r.query,sizeof r.query,"%s",query);
 struct xz_shlib_list *l=NULL;assert(!xz_shlib_build(lib_of(slot),&r,&l)&&l);
 if(l->folder_unread){__atomic_store_n(&opener[slot].want_folder,l->folder_id,__ATOMIC_RELEASE);xz_wake_set(&opener[slot].wake);}
 return l;
}
/* The row of the list called name, or -1. */
static int row_named(const struct xz_shlib *lib,const struct xz_shlib_list *l,const char *name){
 for(int32_t i=0;i<l->total;i++){
  const char *s=l->kind[i]==XZ_SHELL_ROW_FOLDER?l->names+l->name[i]:xz_shlib_text(lib,xz_shlib_track(lib,l->id[i])->title);
  if(!strcmp(s,name))return (int)i;
 }
 return -1;
}
static int tracks_in(const struct xz_shlib_list *l){int n=0;for(int32_t i=0;i<l->total;i++)n+=l->kind[i]==XZ_SHELL_ROW_TRACK;return n;}
static int folders_in(const struct xz_shlib_list *l){int n=0;for(int32_t i=0;i<l->total;i++)n+=l->kind[i]==XZ_SHELL_ROW_FOLDER;return n;}
static uint32_t file_id(int slot,const char *rel){
 struct xz_shlib *lib=lib_of(slot);
 for(uint32_t i=0;i<xz_shlib_track_count(lib);i++){const struct xz_shlib_track *t=xz_shlib_track_at(lib,i);
  if(!strcmp(xz_shlib_text(lib,t->file_path),rel))return t->id;}
 return 0;
}
static int load_keep(int slot,int deck,uint32_t id,char *notice,size_t cap,int keep) {
 pthread_mutex_lock(&mutex);
 browse_source=slot;model.capabilities|=XZ_SHELL_CAP_LOAD;model.deck[deck].caps_off&=~XZ_SHELL_CAP_LOAD;
 notice_text[0]=0;unsigned before=queue.count;
 struct xz_shell_action a;memset(&a,0,sizeof a);a.kind=XZ_SHELL_ACT_LOAD;a.deck=deck;a.id=(int32_t)id;a.value=1;
 execute_locked(&a,1,now_ms());
 /* A file whose header is not read yet: the LOAD waits for the worker's read (finfo_job), as on the unit. */
 int deferred=queue.count==before&&finfo_want.pending&&fload[deck].pending;
 if(deferred)finfo_job();
 int queued=queue.count>before;
 if(!queued&&getenv("XZ_TEST_TRACE"))printf("load: deferred %d want %d fload %d notice '%s' cache %d\n",deferred,finfo_want.pending,fload[deck].pending,notice_text,finfo_find(slot,id)?finfo_find(slot,id)->state:9);
 snprintf(notice,cap,"%s",notice_text);
 if(!keep)xz_shrt_queue_drop_source(&queue,(uint8_t)(2+slot));
 pthread_mutex_unlock(&mutex);
 return queued;
}
static int load(int slot,int deck,uint32_t id,char *notice,size_t cap){return load_keep(slot,deck,id,notice,cap,0);}
/* A FOLDER level of the stick on slot, rebuilt (scanning between) until the walk has read it. */
static struct xz_shlib_list *wait_folder(int slot,int depth,const uint32_t *path,double limit_ms,int *was_unread){
 double t0=wall_ms();struct xz_shlib_list *l=build(slot,XZ_SHELL_BROWSE,XZ_SHELL_CAT_FOLDER,depth,path,NULL);
 *was_unread=l->folder_unread;
 while(l->folder_unread&&wall_ms()-t0<limit_ms){xz_shlib_list_free(l);usleep(5000);scan();l=build(slot,XZ_SHELL_BROWSE,XZ_SHELL_CAT_FOLDER,depth,path,NULL);}
 return l;
}
/* The row stock would be given for (slot, id): the file's path and name, its type, no BPM, the length from its header. */
static int row_is_long(int slot,uint32_t id,const struct xz_shlib *lib,unsigned type,uint32_t seconds) {
 struct xz_plus_answer an;
 if(xz_plus_rows_find(XZ_PLUS_T_CONTENT,slot,id,&an))return 0;
 (void)lib;(void)type;
 return an.ints[XZ_PLUS_COL_SECONDS]==seconds;
}
static int row_is(int slot,uint32_t id,const struct xz_shlib *lib,unsigned type) {
 struct xz_plus_answer an;const struct xz_shlib_track *t=xz_shlib_track(lib,id);
 if(!t||xz_plus_rows_find(XZ_PLUS_T_CONTENT,slot,id,&an))return 0;
 const char *p=xz_shlib_text(lib,t->file_path);uint16_t want[600];
 if(xz_plus_utf16(want,600,p))return 0;
 for(size_t i=0;;i++){if(an.path[i]!=want[i])return 0;if(!want[i])break;}
 const char *name=xz_shlib_text(lib,t->title);uint16_t wt[300];if(xz_plus_utf16(wt,300,name))return 0;
 for(size_t i=0;;i++){if(an.title[i]!=wt[i])return 0;if(!wt[i])break;}
 return an.ints[XZ_PLUS_COL_FILE_TYPE]==type&&an.ints[XZ_PLUS_COL_TEMPO]==0&&an.ints[XZ_PLUS_COL_SECONDS]==0&&an.slot==slot;
}

int main(int argc,char **argv) {
 setvbuf(stdout,NULL,_IOLBF,0);
 assert(argc==2);base=argv[1];(void)&xz_shmedia_refresh;(void)&xz_shmedia_refresh_folders;
 make_sticks();
 /* 0. stock's analysis hash (MAnlz_HashFunc): values from the Python fit that matched 1,559 of 1,559 export rows */
 char a[96];
 assert(!xz_usbf_anlz_path("/Music/A/one.mp3",a,sizeof a)&&!strcmp(a,"/PIONEER/USBANLZ/P05C/00014BD2/ANLZ0000.DAT"));
 assert(!xz_usbf_anlz_path("/Contents/\xc3\x9cn\xc3\xaf" "code \xe2\x9c\x93/\xc3\xbc.mp3",a,sizeof a)&&!strcmp(a,"/PIONEER/USBANLZ/P02D/0002F8C3/ANLZ0000.DAT"));
 assert(!xz_usbf_anlz_path("/E\xf0\x9f\x8e\xb5/s.mp3",a,sizeof a)&&!strcmp(a,"/PIONEER/USBANLZ/P04A/0001C08C/ANLZ0000.DAT"));
 assert(xz_usbf_type_of("a.MP3")==1&&xz_usbf_type_of("a.m4a")==4&&xz_usbf_type_of("a.Flac")==5&&xz_usbf_type_of("a.fla")==5&&
        xz_usbf_type_of("a.wav")==11&&xz_usbf_type_of("a.aif")==12&&xz_usbf_type_of("a.AIFF")==12&&xz_usbf_type_of("a.aac")==4&&
        xz_usbf_type_of("a.mp4")==4&&!xz_usbf_type_of("a.jpg")&&!xz_usbf_type_of("mp3")&&!xz_usbf_type_of(".mp3"));
 puts("PASS stock's analysis path hash (ASCII, accents, a character outside the BMP) and stock's music file types");
 /* 0b. A file's length from its header (usb_file_info.c). */
 {
  static unsigned char h[8192];struct xz_usbfi fi;
  /* FLAC: STREAMINFO 44.1 kHz, 16 bit stereo, 200 s */
  memset(h,0,sizeof h);memcpy(h,"fLaC",4);h[4]=0x80;h[7]=34;
  {unsigned char *s=h+8;uint64_t total=44100ull*200;uint32_t rate=44100;
   s[10]=(unsigned char)(rate>>12);s[11]=(unsigned char)(rate>>4);s[12]=(unsigned char)((rate&15)<<4|(1<<1)|0);s[13]=(unsigned char)(15<<4|(total>>32&15));
   s[14]=(unsigned char)(total>>24);s[15]=(unsigned char)(total>>16);s[16]=(unsigned char)(total>>8);s[17]=(unsigned char)total;}
  assert(!xz_usbfi_parse(h,64,25000000,5,&fi)&&fi.duration_ms==200000&&fi.sample_rate==44100&&fi.bitrate_kbps==1000&&fi.size==25000000);
  /* FLAC behind an ID3v2 tag */
  memmove(h+20,h,64);memcpy(h,"ID3\3\0\0\0\0\0\12",10);memset(h+10,0,10);
  assert(!xz_usbfi_parse(h,100,25000000,5,&fi)&&fi.duration_ms==200000);
  /* WAV: 44.1 kHz 16 bit stereo, a LIST chunk, then 30 s of data */
  memset(h,0,sizeof h);memcpy(h,"RIFF",4);memcpy(h+8,"WAVE",4);
  memcpy(h+12,"fmt ",4);h[16]=16;h[20]=1;h[22]=2;h[24]=0x44;h[25]=0xac;h[28]=0x10;h[29]=0xb1;h[30]=2;h[32]=4;h[34]=16;
  memcpy(h+36,"LIST",4);h[40]=4;memcpy(h+48,"data",4);{uint32_t d=176400u*30;h[52]=(unsigned char)d;h[53]=(unsigned char)(d>>8);h[54]=(unsigned char)(d>>16);h[55]=(unsigned char)(d>>24);}
  assert(!xz_usbfi_parse(h,64,176400u*30+56,11,&fi)&&fi.duration_ms==30000&&fi.sample_rate==44100&&fi.bitrate_kbps==1411);
  /* AIFF: COMM 2 ch, 44,100 x 12 frames, 16 bit, 44.1 kHz as an 80-bit float (0x400E AC44 0000 0000 0000) */
  memset(h,0,sizeof h);memcpy(h,"FORM",4);memcpy(h+8,"AIFF",4);memcpy(h+12,"COMM",4);h[19]=18;
  {unsigned char *c=h+20;uint32_t frames=44100u*12;c[1]=2;c[2]=(unsigned char)(frames>>24);c[3]=(unsigned char)(frames>>16);c[4]=(unsigned char)(frames>>8);c[5]=(unsigned char)frames;
   c[7]=16;c[8]=0x40;c[9]=0x0e;c[10]=0xac;c[11]=0x44;}
  assert(!xz_usbfi_parse(h,64,2000000,12,&fi)&&fi.duration_ms==12000&&fi.sample_rate==44100);
  /* MP3 with a Xing frame count (1,000 frames at 44.1 kHz = 26.122 s), behind an ID3v2 tag */
  memset(h,0,sizeof h);memcpy(h,"ID3\4\0\0\0\0\0\24",10); /* 20 bytes of tag */
  {unsigned char *f=h+30;f[0]=0xff;f[1]=0xfb;f[2]=0x90;f[3]=0x00; /* MPEG1 L3 128 kbit/s 44.1 kHz stereo, 417-byte frames */
   memcpy(f+36,"Xing",4);f[43]=1;f[44]=0;f[45]=0;f[46]=0x03;f[47]=0xe8;
   f[417]=0xff;f[418]=0xfb;f[419]=0x90;}
  assert(!xz_usbfi_parse(h,1024,30+417*1000,1,&fi)&&fi.duration_ms==26122&&fi.sample_rate==44100);
  /* the same without Xing: constant 128 kbit/s over the file */
  memset(h+30+36,0,16);
  assert(!xz_usbfi_parse(h,1024,30+1600000,1,&fi)&&fi.duration_ms==100000&&fi.bitrate_kbps==128);
  /* not music, or cut short: nothing known, no crash */
  assert(!xz_usbfi_parse(h,8,100,5,&fi)&&!fi.duration_ms&&!xz_usbfi_parse(h,0,0,11,&fi)&&!fi.duration_ms&&!xz_usbfi_parse(h,3,3,12,&fi));
  /* a FLAC on the stick, read from the file */
  memset(h,0,sizeof h);memcpy(h,"fLaC",4);h[4]=0x80;h[7]=34;
  {unsigned char *s=h+8;uint64_t total=48000ull*95;uint32_t rate=48000;
   s[10]=(unsigned char)(rate>>12);s[11]=(unsigned char)(rate>>4);s[12]=(unsigned char)((rate&15)<<4|(1<<1));s[13]=(unsigned char)(15<<4|(total>>32&15));
   s[14]=(unsigned char)(total>>24);s[15]=(unsigned char)(total>>16);s[16]=(unsigned char)(total>>8);s[17]=(unsigned char)total;}
  file_at("plain","/Music/A/real.flac",h,4096);
 }
 puts("PASS a file's length from its header: FLAC (also behind an ID3 tag), WAV past a LIST chunk, AIFF, MP3 with Xing and at a constant bitrate; short files read as unknown");
 openers_start();assert(opener[0].created&&opener[1].created);
 /* LOAD as on the unit: switched on, and stock's load-by-id seen (no stock code runs here: the commands only queue) */
 load_enabled=1;guards|=1u<<G_LOAD;
 char notice[80];

 /* 1. A stick without a library: READY with the root read, then the whole stick by the walk. */
 __atomic_store_n(&slow_ms,20,__ATOMIC_RELEASE);
 plug(1,"plain",NULL);scan();
 double t0=wall_ms();SCAN_UNTIL(usb[1].lib,5000);double first_ms=wall_ms()-t0;
 struct xz_shlib *lib=lib_of(1);
 assert(lib&&status_of(1)==USB_READY&&xz_shlib_by_folder(lib)==1);
 assert(xz_shlib_categories_of(lib)==((1u<<XZ_SHELL_CAT_FOLDER)|(1u<<XZ_SHELL_CAT_TRACK)));
 printf("PASS no library: READY in %.0f ms with the root read while the walk goes on (%u folders still unread), FOLDER and TRACK only\n",
        first_ms,xz_shlib_folders_unread(lib));
 struct xz_shlib_list *l=build(1,XZ_SHELL_BROWSE,XZ_SHELL_CAT_FOLDER,0,NULL,NULL);
 assert(row_named(lib_of(1),l,"Music")>=0&&row_named(lib_of(1),l,"top.mp3")>=0&&row_named(lib_of(1),l,"PIONEER REC")>=0);
 assert(row_named(lib_of(1),l,".hidden")<0&&row_named(lib_of(1),l,"PIONEER")<0&&tracks_in(l)==1);
 uint32_t music=l->id[row_named(lib_of(1),l,"Music")];xz_shlib_list_free(l);
 puts("PASS stock's folder rules at the root: names starting with '.' and rekordbox's PIONEER folder left out, PIONEER REC shown, music files only");
 /* the shown list waits for a folder the walk has not reached: it is read next, before the rest */
 __atomic_store_n(&slow_ms,60,__ATOMIC_RELEASE);
 int waited=0,was_unread=0;
 l=wait_folder(1,1,&music,3000,&waited);
 assert(!l->folder_unread&&row_named(lib_of(1),l,"A")>=0&&row_named(lib_of(1),l,"B")>=0&&row_named(lib_of(1),l,"C")>=0);
 uint32_t sub=l->id[row_named(lib_of(1),l,"C")];xz_shlib_list_free(l);
 uint32_t path2[2]={music,sub};
 t0=wall_ms();
 l=wait_folder(1,2,path2,3000,&was_unread);
 double want_ms=wall_ms()-t0;
 assert(!l->folder_unread&&tracks_in(l)==4&&row_named(lib_of(1),l,"clip.mp4")>=0&&row_named(lib_of(1),l,"w.fla")>=0);
 xz_shlib_list_free(l);
 assert(walk_state(1)==1&&"THE WALK IS STILL GOING");
 printf("PASS a folder the shown list waits for is read next (%s, %.0f ms with 60 ms per folder), while the rest of the walk goes on\n",
        was_unread||waited?"it was unread":"already read",want_ms);
 /* a newer library keeps the shown list (its ids are in the newer one) and a queued load */
 __atomic_store_n(&seam_up,1,__ATOMIC_RELEASE);
 uint32_t top=file_id(1,"/top.mp3");
 assert(load_keep(1,0,top,notice,sizeof notice,1)==1);
 __atomic_store_n(&seam_up,0,__ATOMIC_RELEASE);
 unsigned queued_before=queue.count;assert(queued_before>=1);
 /* the BROWSE list shown and built, as the worker leaves it */
 pthread_mutex_lock(&mutex);
 browse_source=1;lists[L_BROWSE].source=1;lists[L_BROWSE].requested=1;lists[L_BROWSE].req.screen=XZ_SHELL_BROWSE;
 lists[L_BROWSE].req.category=XZ_SHELL_CAT_FOLDER;lists[L_BROWSE].req.depth=0;lists[L_BROWSE].wanted=lists[L_BROWSE].built=7;
 struct xz_shlib_request r0={.screen=XZ_SHELL_BROWSE,.category=XZ_SHELL_CAT_FOLDER};
 retire_list(lists[L_BROWSE].result);
 assert(!xz_shlib_build(usb[1].lib,&r0,&lists[L_BROWSE].result));
 struct xz_shlib_list *shown=lists[L_BROWSE].result;struct xz_shlib *had=usb[1].lib;
 pthread_mutex_unlock(&mutex);
 drain_retired();
 SCAN_UNTIL(lib_of(1)!=had,15000);
 pthread_mutex_lock(&mutex);
 int kept=usb[1].lib!=had&&lists[L_BROWSE].result==shown&&lists[L_BROWSE].keep_shown==1&&lists[L_BROWSE].wanted>=8&&queue.count==queued_before;
 xz_shrt_queue_drop_source(&queue,3);
 pthread_mutex_unlock(&mutex);
 assert(kept&&xz_shlib_track(lib_of(1),top));
 puts("PASS a newer library of the same stick: the shown list stays until rebuilt, ids kept, queued loads kept");
 __atomic_store_n(&slow_ms,0,__ATOMIC_RELEASE);
 SCAN_UNTIL(walk_state(1)==2&&unread_of(1)==0,20000);
 assert(walk_state(1)==2&&unread_of(1)==0);
 lib=lib_of(1);
 l=build(1,XZ_SHELL_BROWSE,XZ_SHELL_CAT_TRACK,0,NULL,NULL);
 /* 17 music files: real.flac, top, one, two, x, y, z, v, w, clip, s, REC001, ü, s, and-commas, eight, long; nine and ten are below
    the 8th level; cover.jpg, notes.txt, ._one, .hidden/h, PIONEER/rekordbox/x are not listed */
 assert(l->total==17);
 assert(row_named(lib,l,"eight.mp3")>=0&&row_named(lib,l,"nine.mp3")<0&&row_named(lib,l,"ten.mp3")<0&&row_named(lib,l,"h.mp3")<0&&row_named(lib,l,"x.mp3")<0&&row_named(lib,l,"x.wav")>=0);
 xz_shlib_list_free(l);
 l=build(1,XZ_SHELL_SEARCH,XZ_SHELL_CAT_TRACK,0,NULL,"comma");assert(l->total==1&&row_named(lib,l,"and, commas & more.mp3")>=0);xz_shlib_list_free(l);
 l=build(1,XZ_SHELL_SEARCH,XZ_SHELL_CAT_TRACK,0,NULL,"\xc3\xbc");assert(l->total>=1&&row_named(lib,l,"\xc3\xbc.mp3")>=0);xz_shlib_list_free(l);
 uint32_t d[8];{uint32_t at=0;const char *chain[8]={"d1","d2","d3","d4","d5","d6","d7","d8"};
  for(int i=0;i<8;i++){l=build(1,XZ_SHELL_BROWSE,XZ_SHELL_CAT_FOLDER,i,d,NULL);int k=row_named(lib,l,chain[i]);assert(k>=0);d[i]=at=l->id[k];xz_shlib_list_free(l);}
  (void)at;}
 l=build(1,XZ_SHELL_BROWSE,XZ_SHELL_CAT_FOLDER,8,d,NULL);assert(tracks_in(l)==1&&folders_in(l)==0&&row_named(lib,l,"eight.mp3")>=0);xz_shlib_list_free(l);
 printf("PASS the whole stick: TRACK and SEARCH over every music file (17), file names with accents, commas and a character outside the BMP; 8 folder levels, nothing below\n");
 /* INFO and rows carry the file name only */
 struct xz_shell_info_track info;uint32_t one=file_id(1,"/Music/A/one.mp3");
 assert(xz_shlib_info(lib,one,XZ_SHELL_SRC_USB2,&info)&&!strcmp(info.title,"one.mp3")&&!strcmp(info.file_name,"one.mp3")&&
        !(info.known&XZ_SHELL_KNOWN(XZ_SHELL_I_ARTIST))&&!(info.known&XZ_SHELL_KNOWN(XZ_SHELL_I_BPM)));
 puts("PASS INFO of a file: its name, nothing a library would carry");
 /* decks 1/2: refused with words while the seam is not armed; then the file's row goes to stock first, the LOAD after */
 assert(load(1,0,one,notice,sizeof notice)==0&&!strcmp(notice,FOLDER_FILE_NOTICE));
 printf("PASS seam not armed: deck 1 refuses a file with words: \"%s\"\n",notice);
 __atomic_store_n(&seam_up,1,__ATOMIC_RELEASE);
 assert(load(1,0,one,notice,sizeof notice)==1&&!notice[0]&&row_is(1,one,lib,1));
 uint32_t two=file_id(1,"/Music/A/two.FLAC"),v=file_id(1,"/Music/C/v.AIF"),wav=file_id(1,"/Music/B/deep/x.wav");
 assert(load(1,1,two,notice,sizeof notice)==1&&row_is(1,two,lib,5));
 uint32_t real=file_id(1,"/Music/A/real.flac");
 assert(real&&load(1,1,real,notice,sizeof notice)==1&&row_is_long(1,real,lib,5,95));
 assert(load(1,0,v,notice,sizeof notice)==1&&row_is(1,v,lib,12));
 assert(load(1,1,wav,notice,sizeof notice)==1&&row_is(1,wav,lib,11));
 uint32_t odd=file_id(1,"/E\xf0\x9f\x8e\xb5/s.mp3");assert(odd&&load(1,0,odd,notice,sizeof notice)==1&&row_is(1,odd,lib,1));
 puts("PASS decks 1 and 2 load files: each file's row (path, file name, type MP3/FLAC/AIFF/WAV) goes to stock first, then the LOAD");
 {
  /* A LOAD waiting for its file's header is never lost, and never silent (unit, r190: a deck 1 LOAD never came). The
     highlighted row's read-ahead and a second deck's LOAD used to take the one request slot from it. */
  uint32_t fresh[6];int nf=0;
  pthread_mutex_lock(&mutex);
  for(uint32_t i=0;i<xz_shlib_track_count(lib)&&nf<6;i++){
   const struct xz_shlib_track *t=xz_shlib_track_at(lib,i);
   if(!finfo_find(1,t->id)&&strlen(xz_shlib_text(lib,t->file_path))<200)fresh[nf++]=t->id;
  }
  pthread_mutex_unlock(&mutex);
  assert(nf==6);
  struct xz_shell_action a;memset(&a,0,sizeof a);a.kind=XZ_SHELL_ACT_LOAD;a.value=1;
  pthread_mutex_lock(&mutex);
  browse_source=1;notice_text[0]=0;unsigned before=queue.count;
  a.deck=0;a.id=(int32_t)fresh[0];execute_locked(&a,1,now_ms());
  assert(queue.count==before&&fload[0].pending);
  finfo_ask_locked(1,fresh[1]);                     /* the DJ highlights another row before the worker reads */
  assert(finfo_job()==1&&queue.count==before+1&&!fload[0].pending&&!notice_text[0]);
  assert(finfo_job()==1&&finfo_find(1,fresh[1])&&finfo_job()==0);
  puts("PASS a LOAD waiting for its file's header loads although another row was highlighted meanwhile");
  before=queue.count;
  a.deck=0;a.id=(int32_t)fresh[2];execute_locked(&a,1,now_ms());
  a.deck=1;a.id=(int32_t)fresh[3];execute_locked(&a,1,now_ms());
  assert(queue.count==before&&fload[0].pending&&fload[1].pending);
  assert(finfo_job()==1&&finfo_job()==1&&queue.count==before+2&&!fload[0].pending&&!fload[1].pending&&!notice_text[0]);
  puts("PASS two decks' LOADs pressed before either header is read: both load");
  uint32_t dropped=fload_given_up;
  a.deck=0;a.id=(int32_t)fresh[4];execute_locked(&a,1,now_ms());
  assert(fload[0].pending);
  fload_sweep_locked(fload[0].at+FLOAD_GIVE_UP_MS-1);assert(fload[0].pending&&!notice_text[0]);
  fload_sweep_locked(fload[0].at+FLOAD_GIVE_UP_MS);
  assert(!fload[0].pending&&fload_given_up==dropped+1&&!strcmp(notice_text,"DECK 1 DID NOT LOAD THE TRACK"));
  printf("PASS a LOAD whose header is not read within %u ms says so: \"%s\"\n",FLOAD_GIVE_UP_MS,notice_text);
  notice_text[0]=0;
  a.deck=1;a.id=(int32_t)fresh[5];execute_locked(&a,1,now_ms());
  assert(fload[1].pending);
  usb[1].generation++;fload_sweep_locked(now_ms());usb[1].generation--;
  assert(!fload[1].pending&&!strcmp(notice_text,"USB SOURCE CHANGED: SELECT TRACK AGAIN"));
  printf("PASS a LOAD whose stick changed while it waited says so: \"%s\"\n",notice_text);
  finfo_want.pending=0;notice_text[0]=0;
  xz_shrt_queue_drop_source(&queue,3);
  pthread_mutex_unlock(&mutex);
 }
 uint32_t longf=0;for(uint32_t i=0;i<xz_shlib_track_count(lib);i++)if(!strcmp(xz_shlib_text(lib,xz_shlib_track_at(lib,i)->title),"long.mp3"))longf=xz_shlib_track_at(lib,i)->id;
 assert(longf&&load(1,0,longf,notice,sizeof notice)==0&&!strcmp(notice,FOLDER_FILE_NOTICE));
 struct xz_extra_track resolved;
 assert(!xz_extra_resolve_track(2,longf,&resolved)&&strstr(resolved.path,"/long.mp3")&&!resolved.anlz_dir[0]);
 printf("PASS a path longer than stock takes: decks 1/2 refuse with words (\"%s\"), decks 3/4 resolve it\n",notice);
 assert(!xz_extra_resolve_track(2,one,&resolved)&&!strcmp(resolved.path+strlen(resolved.path)-strlen("/Music/A/one.mp3"),"/Music/A/one.mp3")&&
        !strncmp(resolved.path,mounted[1].root,strlen(mounted[1].root))&&!strcmp(resolved.title,"one.mp3")&&!resolved.artist[0]);
 puts("PASS decks 3/4 resolve a file to its path on the stick, titled by file name");
 /* TRACK FILTER's action reaches the filter the worker builds lists with: DECK 3's BPM as the master, a chosen key,
    an exact rating; without a master deck the BPM condition is left out with a notice, the others stay. */
 pthread_mutex_lock(&mutex);
 {struct xz_shell_deck was[XZ_SHELL_DECKS];memcpy(was,model.deck,sizeof was);
  for(int d=0;d<XZ_SHELL_DECKS;d++){model.deck[d].known|=K(MASTER)|K(BPM);model.deck[d].bpm_x100=10000+1000*d;model.deck[d].master=d==2;}
  struct xz_shell kept=shell;xz_shell_init(&shell);
  shell.filter.bpm=XZ_SHELL_FILTER_BPM_MASTER;shell.filter.bpm_spread=6;shell.filter.key_no=15;shell.filter.rating_min=4;shell.filter.rating_exact=1;
  notice_text[0]=0;browse_action(1,XZ_SHELL_BROWSE_FILTER);
  assert(active_filter.on&&active_filter.bpm_min_x100==11400&&active_filter.bpm_max_x100==12600&&!notice_text[0]);
  assert(!strcmp(active_filter.master_key,"8A")&&active_filter.rating_min==4&&active_filter.rating_exact);
  model.deck[2].master=0;browse_action(1,XZ_SHELL_BROWSE_FILTER);
  assert(active_filter.on&&!active_filter.bpm_max_x100&&active_filter.rating_exact&&!strcmp(notice_text,"NO MASTER DECK: BPM FILTER OFF"));
  browse_action(0,XZ_SHELL_BROWSE_FILTER);assert(!active_filter.on&&!active_filter.rating_min&&!active_filter.master_key[0]);
  shell=kept;memcpy(model.deck,was,sizeof was);notice_text[0]=0;}
 pthread_mutex_unlock(&mutex);
 puts("PASS TRACK FILTER in the runtime: DECK 3 as the master, a chosen key and an exact rating reach the worker's filter; off clears it");
 /* capabilities: nothing to filter, no edits written to a stick without a library */
 pthread_mutex_lock(&mutex);browse_source=1;fill_slots_locked();uint32_t caps=xz_mods_shell_proof_v1.capabilities;
 fill_source();int by_folder=source_model.device[1].by_folder,reading=source_model.device[1].reading;
 pthread_mutex_unlock(&mutex);
 assert((caps&XZ_SHELL_CAP_BROWSE)&&(caps&XZ_SHELL_CAP_SEARCH)&&!(caps&XZ_SHELL_CAP_FILTER)&&!(caps&XZ_SHELL_CAP_TAG_EDIT)&&
        !(caps&XZ_SHELL_CAP_PLAYLIST_EDIT)&&!(caps&XZ_SHELL_CAP_HISTORY_EDIT)&&by_folder==1&&!reading);
 puts("PASS a stick listed by folder: BROWSE and SEARCH; no TRACK FILTER, no playlist, TAG LIST or HISTORY edits; the tile says by folder");
 reset();
 __atomic_store_n(&seam_up,0,__ATOMIC_RELEASE);

 /* 2. Analysis by path: a file rekordbox analysed brings its analysis wherever it lies; one it did not, none. */
 plug(0,"anlz",NULL);scan();SCAN_UNTIL(usb[0].lib&&walk_state(0)==2,5000);SCAN_UNTIL(unread_of(0)==0,5000);
 analysis_build(0,"test");
 char dir[1024];
 assert(analysis[0].index&&!xz_shana_find(analysis[0].index,"/Contents/x/a.mp3",dir,sizeof dir)&&
        !xz_shana_find(analysis[0].index,"/Other/b.mp3",dir,sizeof dir)&&xz_shana_find(analysis[0].index,"/Other/c.mp3",dir,sizeof dir));
 assert(!xz_extra_resolve_track(1,file_id(0,"/Other/b.mp3"),&resolved)&&strstr(resolved.anlz_dir,"/PIONEER/USBANLZ/P028/0000A082"));
 assert(!xz_extra_resolve_track(1,file_id(0,"/Other/c.mp3"),&resolved)&&!resolved.anlz_dir[0]);
 {char root[1024];const char *track;char source[1200];snprintf(source,sizeof source,"%s/Other/b.mp3",mounted[0].root);
  assert(!split_source(source,root,sizeof root,&track)&&!strcmp(track,"/Other/b.mp3")&&!strcmp(root,mounted[0].root));}
 puts("PASS analysis found by stock's path hash, inside and outside /Contents/ (decks 1/2 waveform lookup and decks 3/4), none where rekordbox made none");
 reset();

 /* 3. A library MODERN cannot read: listed by folder, and says so. */
 plug(0,"broken","/PIONEER/rekordbox/export.pdb");scan();
 SCAN_UNTIL(usb[0].lib,5000);
 assert(usb[0].lib&&status_of(0)==USB_READY&&xz_shlib_by_folder(lib_of(0))==2);
 SCAN_UNTIL(walk_state(0)==2,5000);
 l=build(0,XZ_SHELL_BROWSE,XZ_SHELL_CAT_TRACK,0,NULL,NULL);assert(l->total==3);xz_shlib_list_free(l);
 for(int i=0;i<3;i++)scan();
 assert(xz_shlib_by_folder(lib_of(0))==2&&status_of(0)==USB_READY);
 pthread_mutex_lock(&mutex);fill_source();by_folder=source_model.device[0].by_folder;pthread_mutex_unlock(&mutex);
 pthread_mutex_lock(&mutex);const char *why=usb_stock_reason_locked(0);pthread_mutex_unlock(&mutex);
 assert(by_folder==2&&!why);
 puts("PASS a library MODERN cannot read: the stick is listed by folder (3 files), its tile says the library was not read, no hand-off");
 reset();

 /* 4. A folder with more files than stock shows. */
 plug(0,"wide",NULL);scan();SCAN_UNTIL(usb[0].lib&&walk_state(0)==2,20000);SCAN_UNTIL(unread_of(0)==0,5000);
 l=build(0,XZ_SHELL_BROWSE,XZ_SHELL_CAT_TRACK,0,NULL,NULL);assert(l->total==10000);xz_shlib_list_free(l);
 puts("PASS a folder of 10,005 files lists 10,000, as stock shows");
 reset();

 /* 5. Pulled half way through the walk: it stops at its next folder, nothing is installed, nothing is left. */
 __atomic_store_n(&slow_ms,15,__ATOMIC_RELEASE);
 plug(0,"big",NULL);scan();SCAN_UNTIL(usb[0].lib,5000);
 assert(usb[0].lib&&walk_state(0)==1);
 int reads=LOAD(opened_folders);
 unplug(0);scan();
 SCAN_UNTIL(walk_state(0)==3&&idle_openers(),5000);
 for(int i=0;i<3;i++)scan();
 assert(walk_state(0)==3&&!usb[0].lib&&status_of(0)==USB_NONE&&idle_openers()&&LOAD(opened_folders)-reads<20);
 printf("PASS pulled half way through the walk (%u of 252 folders read): it stops, nothing installed\n",
        __atomic_load_n(&opener[0].walk_folders,__ATOMIC_RELAXED));
 /* the same stick back: listed again from its root */
 __atomic_store_n(&slow_ms,0,__ATOMIC_RELEASE);
 plug(0,"big",NULL);scan();SCAN_UNTIL(usb[0].lib&&walk_state(0)==2,10000);SCAN_UNTIL(unread_of(0)==0,5000);
 l=build(0,XZ_SHELL_BROWSE,XZ_SHELL_CAT_TRACK,0,NULL,NULL);assert(l->total==720);xz_shlib_list_free(l);
 puts("PASS plugged again: listed again, 720 files");
 reset();

 /* 6. The runtime's own worker, on the real clock, as on the unit: the stick listed by folder, then BROWSE set to its
    FOLDER category and its root's last folder opened while the walk has not reached it (unit session 2, r184: the
    worker then rescanned without pause and the shell mutex was never free again). The worker must stay idle-ish: a
    few mount probes a second, the mutex free, the folder listed. Then an OPEN of a folder that is not there. */
 __atomic_store_n(&real_clock,1,__ATOMIC_RELEASE);
 __atomic_store_n(&slow_ms,40,__ATOMIC_RELEASE);
 pthread_mutex_lock(&mutex);running=1;xz_shell_init(&shell);for(int k=0;k<L_COUNT;k++)list_reset(&lists[k],k);pthread_mutex_unlock(&mutex);
 assert(!pthread_create(&worker_thread,NULL,worker,NULL));worker_created=1;
 plug(1,"big",NULL);
 {double t1=wall_ms();while(!lib_of(1)&&wall_ms()-t1<5000)usleep(10000);}
 assert(lib_of(1)&&walk_state(1)==1);
 pthread_mutex_lock(&mutex);
 struct xz_shell_action acts[3]={{XZ_SHELL_ACT_SET_SOURCE,-1,0,XZ_SHELL_SRC_USB2},{XZ_SHELL_ACT_BROWSE,-1,XZ_SHELL_CAT_FOLDER,XZ_SHELL_BROWSE_CATEGORY},
  {XZ_SHELL_ACT_BROWSE,-1,12,XZ_SHELL_BROWSE_OPEN}};
 for(int i=0;i<3;i++)execute_locked(&acts[i],1,now_ms()); /* three requests, as the bench sent them */
 pthread_mutex_unlock(&mutex);
 unsigned probes0=__atomic_load_n(&media_probes,__ATOMIC_RELAXED);double t2=wall_ms();int free_mutex=0,tries=0,listed=0;
 while(wall_ms()-t2<3000){
  usleep(20000);tries++;
  if(!pthread_mutex_trylock(&mutex)){
   free_mutex++;
   const struct xz_shlib_list *bl=lists[L_BROWSE].result;
   if(bl&&lists[L_BROWSE].built==lists[L_BROWSE].wanted&&bl->depth==1&&bl->folder_id==12&&!bl->folder_unread)listed=1;
   pthread_mutex_unlock(&mutex);
  }
 }
 unsigned per_s=(unsigned)((__atomic_load_n(&media_probes,__ATOMIC_RELAXED)-probes0)/3);
 printf("worker: %u mount probes a second, shell mutex free %d of %d tries, folder listed %d\n",per_s,free_mutex,tries,listed);
 if(!listed){
  pthread_mutex_lock(&mutex);const struct xz_shlib_list *bl=lists[L_BROWSE].result;
  printf("list: requested %d source %d wanted %u built %u keep %d req cat %d depth %d path0 %u result %p depth %d folder %u unread %d total %d; browse_source %d walk %d unread %u\n",
   lists[L_BROWSE].requested,lists[L_BROWSE].source,lists[L_BROWSE].wanted,lists[L_BROWSE].built,lists[L_BROWSE].keep_shown,
   lists[L_BROWSE].req.category,lists[L_BROWSE].req.depth,lists[L_BROWSE].req.path[0],(const void *)bl,bl?bl->depth:-1,bl?bl->folder_id:0,
   bl?bl->folder_unread:-1,bl?(int)bl->total:-1,browse_source,walk_state(1),xz_shlib_folders_unread(usb[1].lib));
  pthread_mutex_unlock(&mutex);
 }
 assert(per_s<40&&free_mutex*2>tries&&listed);
 /* a folder the walk read after the last library went out (unit r186: listed only at the walk's next hand-over, 6 s):
    asked for, that library goes out at once */
 {
  /* the "big" stick again, from its root: folder 1 is unread in the first library, then read by the walk well before
     the walk's next hand-over (10 s) */
  plug(1,"big",NULL);
  {double t5=wall_ms();while(wall_ms()-t5<5000&&unread_of(1)!=12)usleep(10000);}
  assert(unread_of(1)==12);
  uint32_t snaps=__atomic_load_n(&opener[1].walk_snaps,__ATOMIC_RELAXED);
  double t3=wall_ms();
  while(wall_ms()-t3<5000&&__atomic_load_n(&opener[1].walk_folders,__ATOMIC_RELAXED)<30)usleep(10000);
  assert(__atomic_load_n(&opener[1].walk_snaps,__ATOMIC_RELAXED)==snaps&&"NO HAND-OVER YET");
  uint32_t target=1;
  pthread_mutex_lock(&mutex);
  struct xz_shell_action up={XZ_SHELL_ACT_BROWSE,-1,0,XZ_SHELL_BROWSE_TOP};execute_locked(&up,1,now_ms());
  struct xz_shell_action o1={XZ_SHELL_ACT_BROWSE,-1,(int32_t)target,XZ_SHELL_BROWSE_OPEN};execute_locked(&o1,1,now_ms());
  pthread_mutex_unlock(&mutex);
  double t4=wall_ms();int got=0;
  while(wall_ms()-t4<3000&&!got){
   usleep(10000);
   pthread_mutex_lock(&mutex);const struct xz_shlib_list *bl=lists[L_BROWSE].result;
   got=bl&&lists[L_BROWSE].built==lists[L_BROWSE].wanted&&bl->depth==1&&bl->folder_id==target&&!bl->folder_unread&&bl->total>0;
   pthread_mutex_unlock(&mutex);
  }
  printf("a folder read but not yet handed over: listed %d in %.0f ms\n",got,wall_ms()-t4);
  assert(got&&wall_ms()-t4<2000);
 }
 /* an OPEN of a folder id the stick does not have: the list cannot be built; the runtime stays as it was */
 pthread_mutex_lock(&mutex);
 struct xz_shell_action bad={XZ_SHELL_ACT_BROWSE,-1,999999,XZ_SHELL_BROWSE_OPEN};execute_locked(&bad,1,now_ms());
 pthread_mutex_unlock(&mutex);
 usleep(500000);
 probes0=__atomic_load_n(&media_probes,__ATOMIC_RELAXED);t2=wall_ms();free_mutex=tries=0;
 while(wall_ms()-t2<2000){usleep(20000);tries++;if(!pthread_mutex_trylock(&mutex)){free_mutex++;pthread_mutex_unlock(&mutex);}}
 per_s=(unsigned)((__atomic_load_n(&media_probes,__ATOMIC_RELAXED)-probes0)/2);
 printf("after a folder that is not there: %u mount probes a second, mutex free %d of %d\n",per_s,free_mutex,tries);
 assert(per_s<40&&free_mutex*2>tries);
 puts("PASS the runtime's worker with a stick listed by folder: a folder opened before the walk reaches it is listed, a folder that is not there is refused; the worker stays calm");
 pthread_mutex_lock(&mutex);running=0;xz_wake_set(&wake);pthread_mutex_unlock(&mutex);
 pthread_join(worker_thread,NULL);worker_created=0;
 __atomic_store_n(&real_clock,0,__ATOMIC_RELEASE);
 reset();
 openers_stop();
 for(int s=0;s<2;s++){analysis_drop(s);xz_shpl_free(&edits[s]);}
 pthread_mutex_lock(&resolver_lock);for(int s=0;s<2;s++)if(own[s].lib)own_drop(s);pthread_mutex_unlock(&resolver_lock);
 drain_retired();
 puts("PASS a USB stick without a rekordbox library in MODERN");
 return 0;
}
