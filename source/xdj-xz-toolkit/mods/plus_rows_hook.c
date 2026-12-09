/* SPDX-License-Identifier: MIT */
/* The database seam for tracks only in Device Library Plus on decks 1 and 2 (plus_rows.h), rbp 1.26.

   Stock's keyed select (edb_dyn_Select) is answered from plus_rows.c when, and only when: a row was put since start,
   the caller is one of the call sites below (traced on the unit: a load, a play, the hot cues, the info lines and the
   Pro DJ Link metadata use them), the select has one key with the "=" operator, the key is a Plus row id
   (>= 0x40000000, which no export.pdb row has), the table is the track or one of its name tables, and a row for that
   id was put for the drive stock is reading. Everything else goes to stock unchanged; for any other caller stock finds
   no such row, as before. The answer is a rowset handle stock never makes (FAKE_BASE + n) whose single row is a slot of
   a small pool; the row accessors answer for it and pass every other row to stock. Text comes back the way stock's own
   GetColumnValue returns it: a fresh edbmalloc'd copy that the caller frees.

   Two writes by id are kept off the stick for Plus rows: HISTORY (DBSMain_OnHistoryCmd 0x3001 add / 0x3201 on air:
   answered the way stock answers a message it does nothing for) and TAG TRACK's add (UpdatePrepare: refused the way
   stock refuses a full tag list). Ratings need no hook: Dsql_ModTrackRate's select is not a call site here, so stock
   finds no row and changes nothing.

   Costs: the fast path for every select is one load of a flag (no Plus row put yet) or a compare of the return
   address; the row accessors compare one pointer. No lock on any of these paths; the store's lock (priority
   inheriting) is taken only for a Plus row id at a listed call site, for one copy. */
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "plus_rows.h"

extern int xz_hook_arm(uint32_t address, const unsigned char expected[8], void *replacement, void **original);

#define PLUS_BASE 0x40000000u
#define FAKE_BASE 0x7ff00000u
#define POOL 8

typedef uint32_t (*select_fn)(int *, const char *, const char *, void *, void *, void *, const char *, int, void **);
typedef void *(*next_fn)(uint32_t, int *);
typedef void *(*column_fn)(void *, int, unsigned char *);
typedef void *(*pickled_fn)(void *, int);
typedef int (*close_fn)(uint32_t);
typedef int (*history_fn)(void *, unsigned char *);
typedef int (*prepare_fn)(uint32_t, uint32_t, uint32_t, int);

static select_fn stock_select;
static next_fn stock_next;
static column_fn stock_column;
static pickled_fn stock_pickled;
static close_fn stock_close;
static history_fn stock_history;
static prepare_fn stock_prepare;
static int ready;

static struct fake { int used, consumed; struct xz_plus_answer a; } pool[POOL];

/* Stock's own pieces the seam uses (rbp 1.26): TEGetCurrentDB, edbmalloc_core, and the edb handle-service global
   {u8 registered, fn, ctx, db} that StartupDB filled. Pointers so the host test (tests/test_plus_seam.c) can stand in. */
static uint32_t (*current_db)(void)=(uint32_t (*)(void))(uintptr_t)0x389080u;
static void *(*db_malloc)(size_t)=(void *(*)(size_t))(uintptr_t)0x12a518u;
static const volatile uint32_t *db_service=(const volatile uint32_t *)(uintptr_t)0x1c8bed8u;
#ifdef XZ_PLUS_SEAM_TEST
static __thread uintptr_t test_lr; /* the test's stand-in for the caller's return address */
#define CALLER() (test_lr?test_lr:(uintptr_t)__builtin_return_address(0))
#else
#define CALLER() ((uintptr_t)__builtin_return_address(0))
#endif

/* Return addresses of the listed selects (call site + 4), rbp 1.26. */
static int listed(uintptr_t lr) {
 switch(lr){
  case 0x1201d0: /* DsqlContent_GetSongInf: the deck's play and display record, Pro DJ Link metadata */
  case 0x120fa8: /* DsqlContent_GetFilePath: the file for the decoder and the analysis (grid, waveform, cues) */
  case 0x153c08: /* Get_DsqlTableString: title, comment, dates; artist/album/genre/key/label names by id */
  case 0x120b00: /* DsqlContent_GetAutoLoadHotcue */
  case 0x1536e4: /* ContentAnalyzed_Check */
  case 0x12150c: /* DsqlContent_GetImageID */
  case 0x119490: /* Dsql_getContentNewKeyID */
  case 0x119294: /* Dsql_transNewKeyID */
  case 0x121618: /* DsqlContent_GetBPM */
   return 1;
  default:return 0;
 }
}

/* The drive stock's database layer is reading on this thread: TEGetCurrentDB() against the per-drive handles of the
   DBSMain context that StartupDB registered (edb_RegisterDBHandleService(DBSMain_GetDBHandle, ctx); the handle of
   drive d is ctx[(0x162 + d) * 4]; drive 2 = USB 1, 3 = USB 2). -1 when it cannot tell. */
static int current_slot(void) {
 const volatile uint32_t *g=db_service;
 if(!*(const volatile uint8_t *)g)return -1;
 uintptr_t ctx=g[2];
 if(!ctx||(ctx&3))return -1;
 uint32_t db=current_db();
 uint32_t h2=*(const volatile uint32_t *)(ctx+(0x162u+2u)*4u),h3=*(const volatile uint32_t *)(ctx+(0x162u+3u)*4u);
 if(db&&db==h2&&h2!=h3)return 0;
 if(db&&db==h3&&h2!=h3)return 1;
 return -1;
}

static struct fake *fake_of_rowset(uint32_t rowset) {
 return rowset>=FAKE_BASE&&rowset<FAKE_BASE+POOL?&pool[rowset-FAKE_BASE]:NULL;
}
static struct fake *fake_of_row(const void *row) {
 uintptr_t p=(uintptr_t)row;
 if(p<(uintptr_t)&pool[0].a||p>(uintptr_t)&pool[POOL-1].a)return NULL;
 for(int i=0;i<POOL;i++)if(p==(uintptr_t)&pool[i].a)return &pool[i];
 return NULL;
}

static uint32_t hook_select(int *err, const char *table, const char *index, void *a3, void *a4, void *a5,
                            const char *op, int nkeys, void **keys) {
 if(__builtin_expect(xz_plus_rows_active(),0)&&listed(CALLER())&&
    nkeys==1&&keys&&keys[0]&&op&&op[0]=='='&&!op[1]){
  uint32_t id;memcpy(&id,keys[0],4);
  enum xz_plus_table t=id>=PLUS_BASE?xz_plus_table_of(table):XZ_PLUS_T_NONE;
  if(t!=XZ_PLUS_T_NONE){
   int slot=current_slot();
   if(slot<0)__atomic_add_fetch(&xz_plus_counters.slot_unknown,1u,__ATOMIC_RELAXED);
   for(int i=0;i<POOL;i++){
    int free_slot=0;
    if(!__atomic_compare_exchange_n(&pool[i].used,&free_slot,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))continue;
    pool[i].consumed=0;
    if(!xz_plus_rows_find(t,slot,id,&pool[i].a)){
     if(err)*err=0;
     return FAKE_BASE+(uint32_t)i;
    }
    __atomic_store_n(&pool[i].used,0,__ATOMIC_RELEASE);
    break;
   }
  }
 }
 return stock_select(err,table,index,a3,a4,a5,op,nkeys,keys);
}
static void *hook_next(uint32_t rowset, int *err) {
 struct fake *f=fake_of_rowset(rowset);
 if(__builtin_expect(!f,1))return stock_next(rowset,err);
 if(err)*err=0;
 if(f->consumed)return NULL;
 f->consumed=1;
 return &f->a;
}
static void *hook_column(void *row, int column, unsigned char *flag) {
 struct fake *f=fake_of_row(row);
 if(__builtin_expect(!f,1))return stock_column(row,column,flag);
 const uint32_t *value=NULL;const uint16_t *text=NULL;size_t units=0;
 if(xz_plus_column(&f->a,column,&value,&text,&units)==XZ_PLUS_TEXT){
  /* stock's GetColumnValue hands text out as a converted copy the caller owns (flag 1), freed with edbfree_core */
  uint16_t *copy=db_malloc(units*2u);
  if(!copy){if(flag)*flag=0;return NULL;}
  memcpy(copy,text,units*2u);
  if(flag)*flag=1;
  return copy;
 }
 if(flag)*flag=0;
 return (void *)(uintptr_t)value;
}
static void *hook_pickled(void *row, int column) {
 struct fake *f=fake_of_row(row);
 if(__builtin_expect(!f,1))return stock_pickled(row,column);
 const uint32_t *value=NULL;
 if(xz_plus_column(&f->a,column,&value,NULL,NULL)==XZ_PLUS_TEXT){static const uint32_t zero;return (void *)(uintptr_t)&zero;}
 return (void *)(uintptr_t)value;
}
static int hook_close(uint32_t rowset) {
 struct fake *f=fake_of_rowset(rowset);
 if(__builtin_expect(!f,1))return stock_close(rowset);
 __atomic_store_n(&f->used,0,__ATOMIC_RELEASE);
 return 0;
}
static int hook_history(void *context, unsigned char *message) {
 if(xz_plus_rows_active()&&message){
  const unsigned char *in;memcpy(&in,message+0x1c,sizeof in);
  if(in){
   uint32_t word,id;uint16_t command;
   memcpy(&word,in+0x14,4);memcpy(&command,in+4,2);memcpy(&id,in+0x18,4);
   if((word&0xffu)==1u&&(command==0x3001u||command==0x3201u)&&id>=PLUS_BASE){
    /* What stock does with a message it has nothing to do for: marked answered, 0. */
    message[0xf]=6;
    __atomic_add_fetch(&xz_plus_counters.history_skipped,1u,__ATOMIC_RELAXED);
    return 0;
   }
  }
 }
 return stock_history(context,message);
}
static int hook_prepare(uint32_t a, uint32_t drive, uint32_t id, int add) {
 if(add>0&&id>=PLUS_BASE){
  __atomic_add_fetch(&xz_plus_counters.tag_refused,1u,__ATOMIC_RELAXED);
  return -1; /* stock's answer for a tag list it cannot add to */
 }
 return stock_prepare(a,drive,id,add);
}

int xz_plus_seam_ready(void) { return __atomic_load_n(&ready,__ATOMIC_ACQUIRE); }

/* From the runtime's start, after the application check. The accessors and the two write guards first, the select
   last: no fake rowset can exist before every function that may see one is hooked. 0 armed, -1 not (the refusal
   stays then). XZ_MODS_PLUS_DECKS=0 leaves stock untouched. */
int xz_plus_seam_start(void) {
 const char *off=getenv("XZ_MODS_PLUS_DECKS");
 if(off&&!strcmp(off,"0"))return -1;
 static const unsigned char g_next[8]={0xf0,0x41,0x2d,0xe9,0x20,0xd0,0x4d,0xe2};
 static const unsigned char g_column[8]={0xf8,0x40,0x2d,0xe9,0x02,0x60,0xa0,0xe1};
 static const unsigned char g_pickled[8]={0x08,0x40,0x2d,0xe9,0x00,0x30,0xa0,0xe1};
 static const unsigned char g_close[8]={0xf0,0x40,0x2d,0xe9,0x1c,0xd0,0x4d,0xe2};
 static const unsigned char g_history[8]={0x30,0x40,0x2d,0xe9,0x24,0xd0,0x4d,0xe2};
 static const unsigned char g_prepare[8]={0xf0,0x4f,0x2d,0xe9,0x00,0x00,0x53,0xe3};
 static const unsigned char g_select[8]={0xf0,0x4f,0x2d,0xe9,0x4c,0xd0,0x4d,0xe2};
 if(stock_select)return 0;
 if(xz_hook_arm(0x374390u,g_next,(void *)hook_next,(void **)&stock_next)||
    xz_hook_arm(0x374428u,g_column,(void *)hook_column,(void **)&stock_column)||
    xz_hook_arm(0x36d064u,g_pickled,(void *)hook_pickled,(void **)&stock_pickled)||
    xz_hook_arm(0x37413cu,g_close,(void *)hook_close,(void **)&stock_close)||
    xz_hook_arm(0x10b35cu,g_history,(void *)hook_history,(void **)&stock_history)||
    xz_hook_arm(0x12a130u,g_prepare,(void *)hook_prepare,(void **)&stock_prepare))
  return -1; /* hooks already armed stay harmless: no fake rowset is ever made without the select */
 if(xz_hook_arm(0x373a7cu,g_select,(void *)hook_select,(void **)&stock_select))return -1;
 __atomic_store_n(&ready,1,__ATOMIC_RELEASE);
 return 0;
}
