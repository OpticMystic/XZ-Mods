/* SPDX-License-Identifier: MIT */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "onelib.h"
#include "onelib_crypto.h"
#include "../xz_mutex.h"
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#define PAGE 4096u
#define SALT 16u
#define IV 16u
#define TAG 64u
#define USABLE (PAGE-IV-TAG)   /* 4016: the encrypted part of a page ends here */
#define KDF_ROUNDS 256000u
#define HMAC_SALT_MASK 0x3a
#define WAL_MAGIC 0x377f0682u
#define MAX_DEPTH 24
#define MAX_PAYLOAD ((size_t)1u<<20) /* one record */

/* The export passphrase is the same on every rekordbox install (builder/onelibrary.py, from pyrekordbox, MIT,
   Dylan Jones). Kept masked with that file's BLOB_KEY, as the Python keeps it obfuscated. */
static const unsigned char masked[]={
 0x44,0x0d,0x50,0x02,0x50,0x56,0x14,0x0c,0x5f,0x5b,0x00,0x04,0x0f,0x50,0x53,0x50,
 0x44,0x03,0x54,0x17,0x4e,0x5a,0x0d,0x53,0x04,0x06,0x58,0x05,0x46,0x1a,0x17,0x5c,
 0x54,0x06,0x43,0x14,0x56,0x5a,0x1e,0x00,0x04,0x56,0x5e,0x5e,0x00,0x57,0x15,0x54,
 0x4c,0x03,0x03,0x0f,0x01,0x57,0x5e,0x5e,0x5a,0x11,0x45,0x41,0x4e,0x12,0x0f,0x42,
};
static const char mask_key[]="657f48f84c437cc1";
static char passphrase[sizeof masked+1];
static pthread_once_t passphrase_once=PTHREAD_ONCE_INIT;
static void unmask(void) { for(size_t i=0;i<sizeof masked;i++)passphrase[i]=(char)(masked[i]^(unsigned char)mask_key[i%16]); }
const char *xz_onelib_passphrase(void) { pthread_once(&passphrase_once,unmask);return passphrase; }

/* Derived keys by salt: a stick reopened (stock rewrites export.pdb for HISTORY) does not derive them again. */
struct keys { uint8_t salt[SALT], cipher[32], mac[32]; int used; };
static struct keys key_cache[4];
static unsigned key_next;
static pthread_mutex_t key_lock=XZ_MUTEX_INITIALIZER; /* opener threads only; priority-inheriting as every MODS lock */

struct frame { uint32_t page; uint32_t order; uint64_t offset; };
struct xz_onelib {
 FILE *db, *wal; const int *cancel;
 struct xz_onelib_stats st;
 struct xz_aes256 aes; struct xz_hmac512 mac;
 struct frame *frames; uint32_t frame_count; /* the committed WAL pages: latest copy each, sorted by page */
 unsigned usable;                             /* the page's usable size for the B-tree (page minus reserved) */
 /* sqlite_master */
 struct object { char *name, *sql; uint32_t root; int table; } *objects; uint32_t object_count;
 uint8_t *payload; size_t payload_cap;
};

const char *xz_onelib_error_text(int code) {
 switch(code){
 case XZ_OL_OK:return "ok";
 case XZ_OL_MISSING:return "missing";
 case XZ_OL_LOCKED:return "locked";
 case XZ_OL_DAMAGED:return "damaged";
 case XZ_OL_TOO_LARGE:return "too large";
 case XZ_OL_NOMEM:return "out of memory";
 case XZ_OL_CANCELLED:return "cancelled";
 case XZ_OL_NO_TABLE:return "no such table";
 case XZ_OL_UNSUPPORTED:return "unsupported";
 }
 return "error";
}
/* gettimeofday, not clock_gettime: on the XZ's glibc 2.13 that one lives in librt, which the runtime does not link. */
static uint32_t ms_now(void) { struct timeval t;gettimeofday(&t,NULL);return (uint32_t)(t.tv_sec*1000u+t.tv_usec/1000u); }
static int cancelled(const struct xz_onelib *L) { return L->cancel&&__atomic_load_n(L->cancel,__ATOMIC_ACQUIRE); }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0]<<8|p[1]); }
static int read_at(FILE *f, uint64_t offset, void *buf, size_t n) {
 if(offset>(uint64_t)LONG_MAX||fseek(f,(long)offset,SEEK_SET))return -1;
 return fread(buf,1,n,f)==n?0:-1;
}
static uint64_t file_size(FILE *f) {
 if(fseek(f,0,SEEK_END))return UINT64_MAX;
 long n=ftell(f);
 return n<0?UINT64_MAX:(uint64_t)n;
}

/* ---- WAL: the committed frames ---- */
static void wal_sum(const uint8_t *p, size_t n, int big, uint32_t *s1, uint32_t *s2) {
 for(size_t i=0;i+8<=n;i+=8){
  uint32_t a,b;
  if(big){a=be32(p+i);b=be32(p+i+4);}
  else{a=(uint32_t)p[i]|(uint32_t)p[i+1]<<8|(uint32_t)p[i+2]<<16|(uint32_t)p[i+3]<<24;
       b=(uint32_t)p[i+4]|(uint32_t)p[i+5]<<8|(uint32_t)p[i+6]<<16|(uint32_t)p[i+7]<<24;}
  *s1+=a+*s2;*s2+=b+*s1;
 }
}
static int by_page_then_order(const void *a, const void *b) {
 const struct frame *x=a,*y=b;
 if(x->page!=y->page)return x->page<y->page?-1:1;
 return x->order<y->order?-1:x->order>y->order;
}
/* A WAL that does not check out is ignored, as SQLite does (the database alone is read). */
static int wal_index(struct xz_onelib *L, uint32_t *db_pages) {
 *db_pages=0;
 if(!L->wal)return 0;
 uint64_t size=L->st.wal_bytes;
 uint8_t head[32];
 if(size<32||read_at(L->wal,0,head,32))return 0;
 uint32_t magic=be32(head);int big=magic&1u;
 if((magic&~1u)!=WAL_MAGIC||be32(head+8)!=PAGE)return 0;
 uint32_t s1=0,s2=0;wal_sum(head,24,big,&s1,&s2);
 if(s1!=be32(head+24)||s2!=be32(head+28))return 0;
 uint32_t salt1=be32(head+16),salt2=be32(head+20);
 size_t cap=0,count=0,committed=0;struct frame *f=NULL;
 uint8_t *buf=malloc(24+PAGE);
 if(!buf)return XZ_OL_NOMEM;
 if(fseek(L->wal,32,SEEK_SET)){free(buf);return 0;}
 uint64_t at=32;int rc=0;
 while(at+24+PAGE<=size){
  if(cancelled(L)){rc=XZ_OL_CANCELLED;break;}
  if(fread(buf,1,24+PAGE,L->wal)!=24+PAGE)break;
  uint32_t page=be32(buf),commit=be32(buf+4);
  if(!page||be32(buf+8)!=salt1||be32(buf+12)!=salt2)break;
  wal_sum(buf,8,big,&s1,&s2);wal_sum(buf+24,PAGE,big,&s1,&s2);
  if(s1!=be32(buf+16)||s2!=be32(buf+20))break;
  if(count==cap){
   size_t next=cap?cap*2:256;struct frame *q=realloc(f,next*sizeof *f);
   if(!q){rc=XZ_OL_NOMEM;break;}
   f=q;cap=next;
  }
  f[count]=(struct frame){page,(uint32_t)count,at+24};count++;
  if(commit){committed=count;*db_pages=commit;}
  at+=24+PAGE;
 }
 free(buf);
 if(rc){free(f);*db_pages=0;return rc;}
 L->st.wal_frames=(uint32_t)committed;
 if(!committed){free(f);*db_pages=0;return 0;}
 qsort(f,committed,sizeof *f,by_page_then_order);
 size_t u=0;
 for(size_t i=0;i<committed;i++){if(u&&f[u-1].page==f[i].page)f[u-1]=f[i];else f[u++]=f[i];}
 L->frames=f;L->frame_count=(uint32_t)u;L->st.wal_pages=(uint32_t)u;
 return 0;
}
static const struct frame *wal_find(const struct xz_onelib *L, uint32_t page) {
 uint32_t lo=0,hi=L->frame_count;
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(L->frames[mid].page<page)lo=mid+1;else hi=mid;}
 return lo<L->frame_count&&L->frames[lo].page==page?&L->frames[lo]:NULL;
}

/* ---- pages ---- */
static int raw_page(struct xz_onelib *L, uint32_t number, uint8_t raw[PAGE]) {
 if(!number||number>L->st.pages)return XZ_OL_DAMAGED;
 const struct frame *f=wal_find(L,number);
 if(f)return read_at(L->wal,f->offset,raw,PAGE)?XZ_OL_DAMAGED:0;
 if(number>L->st.stored_pages)return XZ_OL_DAMAGED;
 return read_at(L->db,(uint64_t)(number-1)*PAGE,raw,PAGE)?XZ_OL_DAMAGED:0;
}
/* Page number's plain bytes: tag checked, decrypted; page 1 gets SQLite's header text in place of the salt. */
static int plain_page(struct xz_onelib *L, uint32_t number, uint8_t out[PAGE]) {
 if(cancelled(L))return XZ_OL_CANCELLED;
 uint8_t raw[PAGE];
 int rc=raw_page(L,number,raw);
 if(rc)return rc;
 unsigned start=number==1?SALT:0;
 uint8_t tag[64],le[4]={(uint8_t)number,(uint8_t)(number>>8),(uint8_t)(number>>16),(uint8_t)(number>>24)};
 struct xz_sha512 in=L->mac.inner;
 xz_sha512_update(&in,raw+start,USABLE+IV-start);xz_sha512_update(&in,le,4);xz_hmac512_finish(&L->mac,&in,tag);
 unsigned diff=0;for(unsigned i=0;i<TAG;i++)diff|=tag[i]^raw[USABLE+IV+i];
 if(diff)return number==1?XZ_OL_LOCKED:XZ_OL_DAMAGED;
 xz_aes256_cbc_decrypt(&L->aes,raw+USABLE,raw+start,out+start,USABLE-start);
 if(number==1)memcpy(out,"SQLite format 3",16);
 memcpy(out+USABLE,raw+USABLE,PAGE-USABLE);
 L->st.pages_read++;
 return 0;
}


/* The keys for salt: from the cache, else derived (found = 0, kept by the caller once page 1 proves them). */
static int derive(struct xz_onelib *L, const uint8_t salt[SALT], struct keys *k) {
 int found=0;
 pthread_mutex_lock(&key_lock);
 for(unsigned i=0;i<4;i++)if(key_cache[i].used&&!memcmp(key_cache[i].salt,salt,SALT)){*k=key_cache[i];found=1;break;}
 pthread_mutex_unlock(&key_lock);
 if(!found){
  uint32_t began=ms_now();
  const char *pass=xz_onelib_passphrase();
  memcpy(k->salt,salt,SALT);
  if(xz_pbkdf2_sha512((const uint8_t *)pass,strlen(pass),salt,SALT,KDF_ROUNDS,k->cipher,32,L->cancel))return XZ_OL_CANCELLED;
  uint8_t mac_salt[SALT];for(unsigned i=0;i<SALT;i++)mac_salt[i]=salt[i]^HMAC_SALT_MASK;
  xz_pbkdf2_sha512(k->cipher,32,mac_salt,SALT,2,k->mac,32,NULL);
  k->used=1;L->st.kdf_ms=ms_now()-began;
 }
 L->st.key_cached=found;
 xz_aes256_decrypt_key(&L->aes,k->cipher);xz_hmac512_key(&L->mac,k->mac,32);
 return found;
}
static void keep_keys(const struct keys *k) {
 pthread_mutex_lock(&key_lock);
 key_cache[key_next++%4]=*k;
 pthread_mutex_unlock(&key_lock);
}

/* ---- records ---- */
static int varint(const uint8_t *p, const uint8_t *end, uint64_t *v) {
 uint64_t x=0;
 for(int i=0;i<9;i++){
  if(p+i>=end)return -1;
  if(i==8){x=(x<<8)|p[i];*v=x;return 9;}
  x=(x<<7)|(p[i]&0x7f);
  if(!(p[i]&0x80)){*v=x;return i+1;}
 }
 return -1;
}
static int serial_value(uint64_t type, const uint8_t *p, const uint8_t *end, struct xz_onelib_value *v, size_t *used) {
 static const unsigned size[10]={0,1,2,3,4,6,8,8,0,0};
 memset(v,0,sizeof *v);
 if(type<10){
  unsigned n=size[type];
  if((size_t)(end-p)<n)return -1;
  *used=n;
  if(!type){v->type=XZ_OL_NULL;return 0;}
  if(type==8||type==9){v->type=XZ_OL_INT;v->i=type==9;return 0;}
  uint64_t x=0;for(unsigned i=0;i<n;i++)x=x<<8|p[i];
  if(type==7){v->type=XZ_OL_REAL;memcpy(&v->r,&x,8);return 0;}
  if(n<8&&(x>>(8*n-1))&1u)x|=~(uint64_t)0<<(8*n); /* sign */
  v->type=XZ_OL_INT;v->i=(int64_t)x;return 0;
 }
 if(type<12)return -1;
 size_t n=(size_t)((type-12)/2);
 if((size_t)(end-p)<n)return -1;
 v->type=type&1?XZ_OL_TEXT:XZ_OL_BLOB;v->s=(const char *)p;v->n=n;*used=n;
 return 0;
}

/* ---- the schema ---- */
static int fold_eq(const char *a, size_t an, const char *b) {
 size_t bn=strlen(b);
 if(an!=bn)return 0;
 for(size_t i=0;i<an;i++){int x=(unsigned char)a[i],y=(unsigned char)b[i];if(x>='A'&&x<='Z')x+=32;if(y>='A'&&y<='Z')y+=32;if(x!=y)return 0;}
 return 1;
}
/* One column or constraint definition of a CREATE TABLE, split at top-level commas. */
struct def { const char *s; size_t n; };
static int split_defs(const char *sql, struct def *defs, int cap) {
 const char *open=strchr(sql,'(');
 if(!open)return -1;
 int depth=0,count=0;const char *start=open+1;char quote=0;
 for(const char *p=open+1;*p;p++){
  if(quote){if(*p==quote)quote=0;continue;}
  if(*p=='"'||*p=='\''||*p=='`'){quote=*p;continue;}
  if(*p=='['){quote=']';continue;}
  if(*p=='(')depth++;
  else if(*p==')'){
   if(!depth){if(count<cap)defs[count]=(struct def){start,(size_t)(p-start)};return count+1;}
   depth--;
  }else if(*p==','&&!depth){if(count<cap)defs[count]=(struct def){start,(size_t)(p-start)};count++;start=p+1;}
 }
 return -1;
}
/* The next token of a definition: a quoted or bare identifier, or one punctuation character. */
static const char *token(const char *p, const char *end, const char **t, size_t *n) {
 while(p<end&&(*p==' '||*p=='\t'||*p=='\n'||*p=='\r'))p++;
 if(p>=end){*t=p;*n=0;return p;}
 char close=*p=='"'?'"':*p=='`'?'`':*p=='['?']':*p=='\''?'\'':0;
 if(close){const char *q=p+1;while(q<end&&*q!=close)q++;*t=p+1;*n=(size_t)(q-p-1);return q<end?q+1:q;}
 const char *q=p;
 while(q<end&&((*q>='a'&&*q<='z')||(*q>='A'&&*q<='Z')||(*q>='0'&&*q<='9')||*q=='_'||(unsigned char)*q>=0x80))q++;
 if(q==p)q++;
 *t=p;*n=(size_t)(q-p);return q;
}
#define MAX_COLUMNS 128
struct columns { int count, rowid_alias; struct { const char *s; size_t n; int integer; } c[MAX_COLUMNS]; };
static int parse_columns(const char *sql, struct columns *out) {
 struct def defs[MAX_COLUMNS+16];
 int n=split_defs(sql,defs,MAX_COLUMNS+16);
 if(n<0||n>MAX_COLUMNS+16)return -1;
 out->count=0;out->rowid_alias=-1;
 /* WITHOUT ROWID tables keep rows in an index tree: not read (rekordbox does not write them). */
 const char *tail=strrchr(sql,')');
 if(tail){const char *t;size_t tn;const char *p=token(tail+1,tail+strlen(tail),&t,&tn);
  if(tn&&fold_eq(t,tn,"without")){(void)p;return -2;}}
 for(int i=0;i<n;i++){
  const char *p=defs[i].s,*end=defs[i].s+defs[i].n,*t;size_t tn;
  p=token(p,end,&t,&tn);
  if(!tn)continue;
  if(fold_eq(t,tn,"constraint")||fold_eq(t,tn,"primary")||fold_eq(t,tn,"unique")||fold_eq(t,tn,"check")||fold_eq(t,tn,"foreign")){
   /* A table constraint: PRIMARY KEY (one column) makes that column the rowid when it is declared INTEGER. */
   const char *q=p,*u;size_t un;
   if(fold_eq(t,tn,"constraint")){q=token(q,end,&u,&un);q=token(q,end,&t,&tn);}
   if(!fold_eq(t,tn,"primary"))continue;
   q=token(q,end,&u,&un);if(!fold_eq(u,un,"key"))continue;
   q=token(q,end,&u,&un);if(un!=1||*u!='(')continue;
   const char *name;size_t nn;q=token(q,end,&name,&nn);
   const char *after;size_t an;q=token(q,end,&after,&an);
   if(fold_eq(after,an,"asc"))q=token(q,end,&after,&an);
   if(an!=1||*after!=')')continue;
   for(int c=0;c<out->count;c++)
    if(out->c[c].n==nn&&!strncmp(out->c[c].s,name,nn)&&out->c[c].integer)out->rowid_alias=c;
   continue;
  }
  if(out->count>=MAX_COLUMNS)return -1;
  int c=out->count++;
  out->c[c].s=t;out->c[c].n=tn;out->c[c].integer=0;
  /* The declared type is exactly INTEGER (any case); a column PRIMARY KEY on it is the rowid. */
  const char *ty;size_t yn;const char *q=token(p,end,&ty,&yn);
  out->c[c].integer=fold_eq(ty,yn,"integer");
  int primary=0,desc=0;
  for(const char *w;q<end;){
   size_t wn;q=token(q,end,&w,&wn);
   if(!wn)break;
   if(fold_eq(w,wn,"primary"))primary=1;
   if(primary&&fold_eq(w,wn,"desc"))desc=1;
  }
  if(primary&&!desc&&out->c[c].integer)out->rowid_alias=c;
 }
 return 0;
}

/* ---- B-tree scans ---- */
struct scan {
 struct xz_onelib *L; int want; const int *map; /* map[i]: schema column of asked column i, -1 none, -2 rowid */
 xz_onelib_row_fn fn; void *user; int stop;
 struct xz_onelib_value values[MAX_COLUMNS];
 uint32_t visited;
};
static int need_payload(struct xz_onelib *L, size_t n) {
 if(n<=L->payload_cap)return 0;
 if(n>MAX_PAYLOAD)return XZ_OL_DAMAGED;
 size_t next=L->payload_cap?L->payload_cap:8192;while(next<n)next*=2;
 uint8_t *q=realloc(L->payload,next);
 if(!q)return XZ_OL_NOMEM;
 L->payload=q;L->payload_cap=next;return 0;
}
/* One table-leaf cell: the record assembled (local part, then overflow pages), its values handed to fn. */
static int leaf_cell(struct scan *s, const uint8_t *page, unsigned at) {
 struct xz_onelib *L=s->L;
 const uint8_t *end=page+L->usable,*p=page+at;
 uint64_t size,rowid;int a,b;
 if(p>=end||(a=varint(p,end,&size))<0||(b=varint(p+a,end,&rowid))<0)return XZ_OL_DAMAGED;
 p+=a+b;
 unsigned U=L->usable,X=U-35,M=((U-12)*32/255)-23;
 size_t local=size<=X?(size_t)size:0;
 if(size>X){size_t k=M+(size_t)((size-M)%(U-4));local=k<=X?k:M;}
 if(size>MAX_PAYLOAD)return XZ_OL_DAMAGED;
 const uint8_t *record;
 if(local==size){
  if((size_t)(end-p)<local)return XZ_OL_DAMAGED;
  record=p;
 }else{
  int rc=need_payload(L,(size_t)size);
  if(rc)return rc;
  if((size_t)(end-p)<local+4)return XZ_OL_DAMAGED;
  memcpy(L->payload,p,local);
  uint32_t next=be32(p+local);size_t got=local;
  uint8_t over[PAGE];
  while(got<size){
   if(!next||++s->visited>L->st.pages)return XZ_OL_DAMAGED;
   if((rc=plain_page(L,next,over)))return rc;
   size_t take=size-got<U-4?(size_t)(size-got):U-4;
   memcpy(L->payload+got,over+4,take);got+=take;next=be32(over);
  }
  record=L->payload;
 }
 /* The record: header size, serial types, then the values. */
 const uint8_t *rend=record+size;uint64_t head;int h=varint(record,rend,&head);
 if(h<0||head>size||head<(uint64_t)h)return XZ_OL_DAMAGED;
 const uint8_t *types=record+h,*types_end=record+head,*body=record+head;
 struct xz_onelib_value all[MAX_COLUMNS];int count=0;
 while(types<types_end){
  uint64_t t;int n=varint(types,types_end,&t);
  if(n<0)return XZ_OL_DAMAGED;
  types+=n;size_t used;
  struct xz_onelib_value v;
  if(serial_value(t,body,rend,&v,&used))return XZ_OL_DAMAGED;
  body+=used;
  if(count<MAX_COLUMNS)all[count]=v;
  count++;
 }
 for(int i=0;i<s->want;i++){
  int c=s->map[i];
  if(c==-2){s->values[i]=(struct xz_onelib_value){XZ_OL_INT,(int64_t)rowid,0,NULL,0};continue;}
  if(c<0||c>=count||c>=MAX_COLUMNS)s->values[i]=(struct xz_onelib_value){XZ_OL_NULL,0,0,NULL,0};
  else s->values[i]=all[c];
 }
 int r=s->fn(s->user,(int64_t)rowid,s->values);
 if(r){s->stop=r;return r;}
 return 0;
}
static int walk(struct scan *s, uint32_t number, int depth) {
 struct xz_onelib *L=s->L;
 if(depth>MAX_DEPTH||++s->visited>L->st.pages)return XZ_OL_DAMAGED;
 uint8_t page[PAGE];
 int rc=plain_page(L,number,page);
 if(rc)return rc;
 unsigned h=number==1?100:0;
 uint8_t kind=page[h];unsigned cells=be16(page+h+3);
 if(kind==0x0d){
  if(h+8+cells*2u>L->usable)return XZ_OL_DAMAGED;
  for(unsigned i=0;i<cells;i++){
   unsigned at=be16(page+h+8+2*i);
   if(at<h+8||at>=L->usable)return XZ_OL_DAMAGED;
   if((rc=leaf_cell(s,page,at)))return rc;
  }
  return 0;
 }
 if(kind!=0x05||h+12+cells*2u>L->usable)return XZ_OL_DAMAGED;
 /* Children first copied out: the page buffer is reused below this level. */
 uint32_t *children=malloc((cells+1u)*sizeof *children);
 if(!children)return XZ_OL_NOMEM;
 for(unsigned i=0;i<cells&&!rc;i++){
  unsigned at=be16(page+h+12+2*i);
  if(at<h+12||at+4>L->usable)rc=XZ_OL_DAMAGED;
  else children[i]=be32(page+at);
 }
 children[cells]=be32(page+h+8);
 for(unsigned i=0;i<=cells&&!rc;i++)rc=walk(s,children[i],depth+1);
 free(children);
 return rc;
}
static int raw_scan(struct xz_onelib *L, uint32_t root, const int *map, int want, xz_onelib_row_fn fn, void *user) {
 struct scan s;memset(&s,0,sizeof s);
 s.L=L;s.map=map;s.want=want;s.fn=fn;s.user=user;
 int rc=walk(&s,root,0);
 return s.stop?s.stop:rc;
}

static int on_master(void *user, int64_t rowid, const struct xz_onelib_value *v) {
 (void)rowid;struct xz_onelib *L=user;
 if(v[0].type!=XZ_OL_TEXT||v[1].type!=XZ_OL_TEXT)return 0;
 int table=v[0].n==5&&!memcmp(v[0].s,"table",5);
 if(!table)return 0;
 struct object *q=realloc(L->objects,(L->object_count+1)*sizeof *q);
 if(!q)return XZ_OL_NOMEM;
 L->objects=q;struct object *o=&q[L->object_count];memset(o,0,sizeof *o);
 o->table=1;o->root=v[2].type==XZ_OL_INT&&v[2].i>0&&v[2].i<=UINT32_MAX?(uint32_t)v[2].i:0;
 o->name=malloc(v[1].n+1);o->sql=malloc(v[3].type==XZ_OL_TEXT?v[3].n+1:1);
 if(!o->name||!o->sql){free(o->name);free(o->sql);return XZ_OL_NOMEM;}
 memcpy(o->name,v[1].s,v[1].n);o->name[v[1].n]=0;
 if(v[3].type==XZ_OL_TEXT)memcpy(o->sql,v[3].s,v[3].n);
 o->sql[v[3].type==XZ_OL_TEXT?v[3].n:0]=0;
 L->object_count++;
 return 0;
}
static const struct object *find_table(const struct xz_onelib *L, const char *name) {
 for(uint32_t i=0;i<L->object_count;i++)if(fold_eq(L->objects[i].name,strlen(L->objects[i].name),name))return &L->objects[i];
 return NULL;
}
int xz_onelib_has_column(struct xz_onelib *L, const char *table, const char *column) {
 const struct object *o=L?find_table(L,table):NULL;struct columns c;
 if(!o||parse_columns(o->sql,&c))return 0;
 for(int i=0;i<c.count;i++)if(fold_eq(c.c[i].s,c.c[i].n,column))return 1;
 return 0;
}
int xz_onelib_scan(struct xz_onelib *L, const char *table, const char *const *names, int count, xz_onelib_row_fn fn, void *user) {
 if(!L||!table||count<0||count>MAX_COLUMNS||!fn)return XZ_OL_DAMAGED;
 const struct object *o=find_table(L,table);
 if(!o)return XZ_OL_NO_TABLE;
 struct columns c;int rc=parse_columns(o->sql,&c);
 if(rc==-2)return XZ_OL_UNSUPPORTED;
 if(rc||!o->root)return XZ_OL_DAMAGED;
 int map[MAX_COLUMNS];
 for(int i=0;i<count;i++){
  map[i]=-1;
  if(fold_eq(names[i],strlen(names[i]),"rowid")){map[i]=-2;continue;}
  for(int k=0;k<c.count;k++)if(fold_eq(c.c[k].s,c.c[k].n,names[i])){map[i]=k==c.rowid_alias?-2:k;break;}
 }
 return raw_scan(L,o->root,map,count,fn,user);
}

int xz_onelib_open(const char *path, const int *cancel, struct xz_onelib **out) {
 if(!out)return XZ_OL_DAMAGED;
 *out=NULL;
 struct xz_onelib *L=calloc(1,sizeof *L);
 if(!L)return XZ_OL_NOMEM;
 L->cancel=cancel;
 int rc=0;
 L->db=fopen(path,"rb");
 if(!L->db){free(L);return XZ_OL_MISSING;}
 L->st.file_bytes=file_size(L->db);
 if(L->st.file_bytes==UINT64_MAX)rc=XZ_OL_DAMAGED;
 else if(L->st.file_bytes>XZ_ONELIB_MAX_BYTES)rc=XZ_OL_TOO_LARGE;
 else if(L->st.file_bytes%PAGE)rc=XZ_OL_DAMAGED; /* as the Python: not a whole number of pages */
 if(!rc){
  size_t n=strlen(path);char *wal=malloc(n+5);
  if(!wal)rc=XZ_OL_NOMEM;
  else{
   memcpy(wal,path,n);memcpy(wal+n,"-wal",5);
   L->wal=fopen(wal,"rb");free(wal);
   if(L->wal){
    L->st.wal_bytes=file_size(L->wal);
    if(L->st.wal_bytes==UINT64_MAX){fclose(L->wal);L->wal=NULL;L->st.wal_bytes=0;}
    else if(L->st.wal_bytes>XZ_ONELIB_MAX_BYTES)rc=XZ_OL_TOO_LARGE;
   }
  }
 }
 uint32_t wal_pages=0;
 L->st.stored_pages=(uint32_t)(L->st.file_bytes/PAGE);
 if(!rc)rc=wal_index(L,&wal_pages);
 if(!rc){
  L->st.pages=wal_pages?wal_pages:L->st.stored_pages;
  if(!L->st.pages)rc=XZ_OL_DAMAGED; /* empty */
 }
 /* Page 1's first 16 bytes are the salt, from the WAL's copy when it has one. */
 uint8_t raw[PAGE];
 if(!rc)rc=raw_page(L,1,raw);
 struct keys keys;int found=0;
 if(!rc){found=derive(L,raw,&keys);if(found<0)rc=found;}
 uint8_t first[PAGE];
 if(!rc)rc=plain_page(L,1,first);
 if(!rc){
  if(!found)keep_keys(&keys);
  unsigned size=be16(first+16);if(size==1)size=65536;
  unsigned reserved=first[20];
  if(size!=PAGE||reserved<PAGE-USABLE||reserved>=PAGE/2)rc=XZ_OL_UNSUPPORTED;
  else if(be32(first+56)!=1)rc=XZ_OL_UNSUPPORTED; /* text not UTF-8 */
  L->usable=PAGE-reserved;
 }
 if(!rc){
  static const int map[4]={0,1,3,4}; /* type, name, rootpage, sql */
  rc=raw_scan(L,1,map,4,on_master,L);
 }
 if(rc){xz_onelib_close(L);return rc;}
 *out=L;return 0;
}
void xz_onelib_close(struct xz_onelib *L) {
 if(!L)return;
 if(L->db)fclose(L->db);
 if(L->wal)fclose(L->wal);
 for(uint32_t i=0;i<L->object_count;i++){free(L->objects[i].name);free(L->objects[i].sql);}
 free(L->objects);free(L->frames);free(L->payload);free(L);
}
const struct xz_onelib_stats *xz_onelib_stats(const struct xz_onelib *L) { return L?&L->st:NULL; }
