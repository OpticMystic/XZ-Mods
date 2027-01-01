/* SPDX-License-Identifier: MIT */
/* The database seam for tracks only in Device Library Plus (plus_rows_hook.c + plus_rows.c), on the host: stock's
   select and row accessors are stand-ins that count their calls; the seam's own code runs as on the unit. Checks: no
   row put = stock untouched; a listed caller with a Plus id gets one row whose columns are the track's (text as a
   fresh copy, flag 1; integers flag 0; the "internal" accessor); any other caller, operator, id or table goes to
   stock; the drive decides between two sticks with the same id; HISTORY add / on air and TAG TRACK add are kept off
   the export for Plus ids only; the pool never hands out a row twice; the store keeps rows on decks 1/2; concurrent
   selects and puts (TSan run). */
#define _GNU_SOURCE
#ifdef NDEBUG
#error requires assertions
#endif
#define XZ_PLUS_SEAM_TEST 1
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../plus_rows_hook.c"
#include "../shell_library.h"

static int stock_selects, stock_nexts, stock_columns, stock_pickleds, stock_closes, stock_histories, stock_prepares;
static int frees;
static uint32_t fake_stock_select(int *err, const char *t, const char *i, void *a3, void *a4, void *a5, const char *op, int n, void **k) {
 (void)t;(void)i;(void)a3;(void)a4;(void)a5;(void)op;(void)n;(void)k;__atomic_add_fetch(&stock_selects,1,__ATOMIC_RELAXED);
  if(err){*err=0;}
 return 20; /* stock's handles are small numbers */
}
static void *fake_stock_next(uint32_t rs, int *err) { (void)rs;__atomic_add_fetch(&stock_nexts,1,__ATOMIC_RELAXED);if(err)*err=0;return NULL; }
static void *fake_stock_column(void *row, int c, unsigned char *f) { (void)row;(void)c;__atomic_add_fetch(&stock_columns,1,__ATOMIC_RELAXED);if(f)*f=0;return NULL; }
static void *fake_stock_pickled(void *row, int c) { (void)row;(void)c;__atomic_add_fetch(&stock_pickleds,1,__ATOMIC_RELAXED);return NULL; }
static int fake_stock_close(uint32_t rs) { (void)rs;__atomic_add_fetch(&stock_closes,1,__ATOMIC_RELAXED);return 0; }
static int fake_stock_history(void *c, unsigned char *m) { (void)c;(void)m;__atomic_add_fetch(&stock_histories,1,__ATOMIC_RELAXED);return 7; }
static int fake_stock_prepare(uint32_t a, uint32_t d, uint32_t id, int add) { (void)a;(void)d;(void)id;(void)add;__atomic_add_fetch(&stock_prepares,1,__ATOMIC_RELAXED);return 3; }

int xz_hook_arm(uint32_t address, const unsigned char expected[8], void *replacement, void **original) {
 (void)expected;(void)replacement;
 switch(address){
  case 0x373a7cu:*original=(void *)fake_stock_select;break;
  case 0x374390u:*original=(void *)fake_stock_next;break;
  case 0x374428u:*original=(void *)fake_stock_column;break;
  case 0x36d064u:*original=(void *)fake_stock_pickled;break;
  case 0x37413cu:*original=(void *)fake_stock_close;break;
  case 0x10b35cu:*original=(void *)fake_stock_history;break;
  case 0x12a130u:*original=(void *)fake_stock_prepare;break;
  default:return -1;
 }
 return 0;
}
/* edbmalloc stand-in: freed by the test as stock's caller would (edbfree_core) */
static void *test_malloc(size_t n) { return malloc(n); }
static void test_free(void *p) { if(p){free(p);__atomic_add_fetch(&frees,1,__ATOMIC_RELAXED);} }

/* The DBSMain context: drive d's handle at (0x162 + d) * 4; the service global {registered, fn, ctx, db}. */
static uint32_t *ctx_block;
static uint32_t service[4];
static uint32_t now_db;
static uint32_t test_current_db(void) { return __atomic_load_n(&now_db,__ATOMIC_RELAXED); }

static uint32_t sel(uintptr_t lr, const char *table, uint32_t id, const char *op, int *err) {
 test_lr=lr;void *key=&id;
 uint32_t rs=hook_select(err,table,"idxContent",NULL,NULL,NULL,op,1,&key);
 test_lr=0;return rs;
}
static void put(int slot, uint32_t id, const char *path, const char *title, uint32_t artist, const char *artist_name) {
 struct xz_plus_row r;
 struct xz_plus_source s={.slot=slot,.id=id,.path=path,.title=title,.date_added="2026-11-30",.file_name=strrchr(path,'/')+1,
  .artist_id=artist,.album_id=7,.genre_id=XZ_SHLIB_PLUS_BASE+3,.key_id=2,.artist=artist_name,.album="Album",.genre="Genre Plus",
  .key="8A",.bpm_x100=12450,.duration_ms=215400,.bitrate=320,.file_size=8123456,.file_type=0,.rating=4,.color_id=3,
  .autoload_hot_cues=1};
 assert(!xz_plus_row_build(&r,&s));
 assert(!xz_plus_rows_put(&r,NULL,0));
}
static int same16(const uint16_t *a, const char *ascii) {
 size_t i=0;for(;ascii[i];i++)if(a[i]!=(uint16_t)(unsigned char)ascii[i])return 0;
 return a[i]==0;
}

static void *hammer(void *arg) {
 int k=(int)(intptr_t)arg;
 for(int i=0;i<4000;i++){
  if(k==0){
   char p[64];snprintf(p,sizeof p,"/Contents/x/%d.mp3",i%50);
   put(i%2,XZ_SHLIB_PLUS_BASE+100+(uint32_t)(i%50),p,"T",1,"A");
  }else{
   int err=-1;uint32_t rs=sel(0x1201d0,"djdbContent",XZ_SHLIB_PLUS_BASE+100+(uint32_t)(i%50),"=",&err);
   if(rs>=FAKE_BASE){
    void *row=hook_next(rs,&err);assert(row);
    unsigned char f=9;void *v=hook_column(row,XZ_PLUS_COL_PATH,&f);assert(f==1&&v);test_free(v);
    assert(!hook_next(rs,&err));
    hook_close(rs);
   }
  }
 }
 return NULL;
}

int main(void) {
 current_db=test_current_db;db_malloc=test_malloc;
 /* Stock stores this pointer in a 32-bit slot. Linux honours the low hint on
    AArch64; x86's MAP_32BIT is not defined there. Verify before narrowing. */
#ifdef MAP_32BIT
 ctx_block=mmap(NULL,0x2000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_32BIT,-1,0);
#else
 ctx_block=mmap((void *)0x10000000,0x2000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
#endif
 assert(ctx_block!=MAP_FAILED&&(uintptr_t)ctx_block<=UINT32_MAX-0x2000);
 ctx_block[0x162+2]=0x1000;ctx_block[0x162+3]=0x2000; /* drive 2 = USB 1, drive 3 = USB 2 */
 service[0]=1;service[2]=(uint32_t)(uintptr_t)ctx_block;db_service=service;
 now_db=0x2000;
 assert(!xz_plus_seam_start()&&xz_plus_seam_ready());
 int err=-1;
 /* 1. Nothing put: every select is stock's, whoever asks. */
 uint32_t plus=XZ_SHLIB_PLUS_BASE+707;
 assert(sel(0x1201d0,"djdbContent",plus,"=",&err)==20&&stock_selects==1);
 puts("PASS no Device Library Plus row given: stock answers every select");
 /* 2. A row for USB 2: the play record's select gets one row with the track's columns. */
 put(1,plus,"/Contents/Artist/Album/Track 707.mp3","Track 707",XZ_SHLIB_PLUS_BASE+9,"Plus Artist");
 uint32_t rs=sel(0x1201d0,"djdbContent",plus,"=",&err);
 assert(rs>=FAKE_BASE&&rs<FAKE_BASE+POOL&&err==0&&stock_selects==1);
 void *row=hook_next(rs,&err);assert(row&&err==0);
 unsigned char f=9;uint16_t *text=hook_column(row,XZ_PLUS_COL_PATH,&f);
 assert(f==1&&text&&same16(text,"/Contents/Artist/Album/Track 707.mp3"));test_free(text);
 text=hook_column(row,XZ_PLUS_COL_TITLE,&f);assert(f==1&&same16(text,"Track 707"));test_free(text);
 text=hook_column(row,XZ_PLUS_COL_AUTOLOAD,&f);assert(f==1&&same16(text,"ON"));test_free(text);
 text=hook_column(row,XZ_PLUS_COL_DATE_ADDED,&f);assert(f==1&&same16(text,"2026-11-30"));test_free(text);
 text=hook_column(row,XZ_PLUS_COL_COMMENT,&f);assert(f==1&&text[0]==0);test_free(text);
 const uint32_t *v=hook_column(row,XZ_PLUS_COL_TEMPO,&f);assert(f==0&&*v==12450);
 v=hook_column(row,XZ_PLUS_COL_SECONDS,&f);assert(f==0&&*v==215);
 v=hook_column(row,XZ_PLUS_COL_FILE_TYPE,&f);assert(f==0&&*v==1);
 v=hook_column(row,XZ_PLUS_COL_RATING,&f);assert(f==0&&*(const uint8_t *)v==4);
 v=hook_column(row,XZ_PLUS_COL_COLOR,&f);assert(f==0&&*(const uint8_t *)v==3);
 v=hook_column(row,XZ_PLUS_COL_ARTIST,&f);assert(f==0&&*v==XZ_SHLIB_PLUS_BASE+9);
 v=hook_column(row,XZ_PLUS_COL_ALBUM,&f);assert(f==0&&*v==7);
 v=hook_column(row,XZ_PLUS_COL_KEY,&f);assert(f==0&&*v==2);
 v=hook_column(row,XZ_PLUS_COL_FILE_SIZE,&f);assert(f==0&&*v==8123456);
 v=hook_column(row,XZ_PLUS_COL_ANALYSED,&f);assert(f==0&&*v==XZ_PLUS_ANALYSED);
 v=hook_column(row,30,&f);assert(f==0&&*v==0);
 v=hook_column(row,200,&f);assert(f==0&&*v==0);
 v=hook_pickled(row,XZ_PLUS_COL_KEY);assert(*v==2);
 v=hook_pickled(row,XZ_PLUS_COL_ARTWORK);assert(*v==0);
 v=hook_pickled(row,XZ_PLUS_COL_PATH);assert(*v==0);
 assert(!hook_next(rs,&err)&&err==0);
 assert(!hook_close(rs)&&!pool[rs-FAKE_BASE].used);
 assert(stock_nexts==0&&stock_columns==0&&stock_pickleds==0&&stock_closes==0&&frees==5);
 puts("PASS a listed caller gets the Plus row: path, title, autoload, dates as copies (flag 1), integers (flag 0)");
 /* Name rows: the Plus-only artist and genre by id; the export's album id is stock's. */
 rs=sel(0x153c08,"djdbArtist",XZ_SHLIB_PLUS_BASE+9,"=",&err);assert(rs>=FAKE_BASE);
 row=hook_next(rs,&err);text=hook_column(row,1,&f);assert(f==1&&same16(text,"Plus Artist"));test_free(text);hook_close(rs);
 rs=sel(0x153c08,"djdbGenre",XZ_SHLIB_PLUS_BASE+3,"=",&err);assert(rs>=FAKE_BASE);
 row=hook_next(rs,&err);text=hook_column(row,1,&f);assert(f==1&&same16(text,"Genre Plus"));test_free(text);hook_close(rs);
 int s0=stock_selects;
 assert(sel(0x153c08,"djdbAlbum",7,"=",&err)==20&&stock_selects==s0+1);
 puts("PASS names only in Device Library Plus answered by id; the export's own name ids stay stock's");
 /* 3. Everything else is stock's: another caller (the rating change), another operator, an export id, another table. */
 s0=stock_selects;
 assert(sel(0x11bd90,"djdbContent",plus,"=",&err)==20);   /* Dsql_ModTrackRate: not listed */
 assert(sel(0x1201d0,"djdbContent",plus,">=",&err)==20);
 assert(sel(0x1201d0,"djdbContent",5,"=",&err)==20);
 assert(sel(0x1201d0,"djdbSongHistory",plus,"=",&err)==20);
 assert(sel(0x1201d0,"djdbContentPrepare",plus,"=",&err)==20);
 assert(stock_selects==s0+5);
 puts("PASS other callers, operators, export ids and tables go to stock unchanged");
 /* 4. The drive decides: the row is USB 2's; stock reading USB 1 finds nothing of it. Two sticks, the same id. */
 now_db=0x1000;s0=stock_selects;
 assert(sel(0x1201d0,"djdbContent",plus,"=",&err)==20&&stock_selects==s0+1);
 put(0,plus,"/Contents/Other/Track B.mp3","Track B",4,"A");
 rs=sel(0x1201d0,"djdbContent",plus,"=",&err);row=hook_next(rs,&err);
 text=hook_column(row,XZ_PLUS_COL_TITLE,&f);assert(same16(text,"Track B"));test_free(text);hook_close(rs);
 now_db=0x2000;rs=sel(0x1201d0,"djdbContent",plus,"=",&err);row=hook_next(rs,&err);
 text=hook_column(row,XZ_PLUS_COL_TITLE,&f);assert(same16(text,"Track 707"));test_free(text);hook_close(rs);
 now_db=0x3000;s0=stock_selects;unsigned unknown=xz_plus_counters.slot_unknown;
 assert(sel(0x1201d0,"djdbContent",plus,"=",&err)==20&&stock_selects==s0+1&&xz_plus_counters.slot_unknown==unknown+1);
 xz_plus_rows_clear_slot(0);
 rs=sel(0x1201d0,"djdbContent",plus,"=",&err);assert(rs>=FAKE_BASE);hook_close(rs); /* one slot holds it: answered */
 now_db=0x2000;
 puts("PASS the drive stock reads decides between two sticks with the same Plus id; unknown and ambiguous go to stock");
 /* 5. HISTORY add / on air and TAG TRACK add are kept off the export for a Plus id; everything else is stock's. */
 unsigned char inner[0x20],msg[0x28];uint32_t w=0x0301,id=plus;uint16_t cmd=0x3001;
 memset(inner,0,sizeof inner);memset(msg,0,sizeof msg);
 memcpy(inner+0x14,&w,4);memcpy(inner+4,&cmd,2);memcpy(inner+0x18,&id,4);unsigned char *ip=inner;memcpy(msg+0x1c,&ip,sizeof ip);
 assert(hook_history(NULL,msg)==0&&msg[0xf]==6&&stock_histories==0);
 cmd=0x3201;memcpy(inner+4,&cmd,2);msg[0xf]=0;assert(hook_history(NULL,msg)==0&&msg[0xf]==6&&stock_histories==0);
 cmd=0x3301;memcpy(inner+4,&cmd,2);assert(hook_history(NULL,msg)==7&&stock_histories==1);
 cmd=0x3001;memcpy(inner+4,&cmd,2);id=12;memcpy(inner+0x18,&id,4);assert(hook_history(NULL,msg)==7&&stock_histories==2);
 assert(xz_plus_counters.history_skipped==2);
 assert(hook_prepare(0,0x0301,plus,1)==-1&&stock_prepares==0&&xz_plus_counters.tag_refused==1);
 assert(hook_prepare(0,0x0301,plus,0)==3&&hook_prepare(0,0x0301,12,1)==3&&stock_prepares==2);
 puts("PASS HISTORY (add, on air) and TAG TRACK (add) of a Plus id never reach the export; export ids are stock's");
 /* 6. The pool: rowsets left open keep their rows; with all in use the next select is stock's. */
 uint32_t open[POOL];
 for(int i=0;i<POOL;i++){open[i]=sel(0x120fa8,"djdbContent",plus,"=",&err);assert(open[i]>=FAKE_BASE);}
 for(int i=0;i<POOL;i++)for(int j=i+1;j<POOL;j++)assert(open[i]!=open[j]);
 s0=stock_selects;assert(sel(0x120fa8,"djdbContent",plus,"=",&err)==20&&stock_selects==s0+1);
 for(int i=0;i<POOL;i++)hook_close(open[i]);
 puts("PASS eight rowsets at once, each its own row; a ninth is stock's (no row is handed out twice)");
 /* 7. The store keeps the rows of decks 1/2 and makes room with the oldest. */
 for(uint32_t i=0;i<XZ_PLUS_ROWS*2;i++){
  char p[64];snprintf(p,sizeof p,"/Contents/fill/%u.mp3",i);
  struct xz_plus_row r;struct xz_plus_source s={.slot=1,.id=XZ_SHLIB_PLUS_BASE+1000+i,.path=p,.title="t"};
  assert(!xz_plus_row_build(&r,&s));uint32_t keep[2]={plus,XZ_SHLIB_PLUS_BASE+1000};
  assert(!xz_plus_rows_put(&r,keep,2));
 }
 struct xz_plus_answer a;
 assert(!xz_plus_rows_find(XZ_PLUS_T_CONTENT,1,plus,&a)&&!xz_plus_rows_find(XZ_PLUS_T_CONTENT,1,XZ_SHLIB_PLUS_BASE+1000,&a));
 assert(xz_plus_rows_find(XZ_PLUS_T_CONTENT,1,XZ_SHLIB_PLUS_BASE+1001,&a)==-1);
 assert(!xz_plus_rows_find(XZ_PLUS_T_CONTENT,1,XZ_SHLIB_PLUS_BASE+1000+XZ_PLUS_ROWS*2-1,&a));
 assert(xz_plus_rows_count()==XZ_PLUS_ROWS);
 puts("PASS 32 rows kept; the rows on decks 1/2 stay, the oldest other row makes room");
 /* 8. Rows stock cannot take: a path over stock's 0x104 characters, no path, an export id, bad UTF-8. */
 char longp[400];memset(longp,'a',sizeof longp);longp[0]='/';longp[sizeof longp-1]=0;
 struct xz_plus_row r;struct xz_plus_source s={.slot=0,.id=plus,.path=longp};
 assert(xz_plus_row_build(&r,&s)==-1);
 s.path=NULL;assert(xz_plus_row_build(&r,&s)==-1);
 s.path="/Contents/x.mp3";s.id=5;assert(xz_plus_row_build(&r,&s)==-1);
 s.id=plus;s.path="/Contents/\xff.mp3";assert(xz_plus_row_build(&r,&s)==-1);
 s.path="/Contents/\xc3\xa9\xf0\x9f\x8e\xb5.flac";assert(!xz_plus_row_build(&r,&s));
 assert(r.path[10]==0xe9&&r.path[11]==0xd83c&&r.path[12]==0xdfb5&&r.ints[XZ_PLUS_COL_FILE_TYPE]==5);
 assert(xz_plus_file_type("a.M4A")==4&&xz_plus_file_type("a.wav")==11&&xz_plus_file_type("a.aiff")==12&&xz_plus_file_type("a")==0);
 puts("PASS a path over stock's limit, an export id or broken UTF-8 is refused; UTF-16 surrogates and file types right");
 /* 9. Concurrent: one thread puts, two select through the seam (the TSan run checks the store and the pool). */
 pthread_t t[3];
 for(int i=0;i<3;i++)assert(!pthread_create(&t[i],NULL,hammer,(void *)(intptr_t)i));
 for(int i=0;i<3;i++)pthread_join(t[i],NULL);
 for(int i=0;i<POOL;i++)assert(!pool[i].used);
 puts("PASS concurrent puts and selects: every rowset closed, nothing leaked");
 return 0;
}
