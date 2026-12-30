/* SPDX-License-Identifier: MIT */
#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "overcue.h"
#include "../xz_cloexec.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
uint32_t xz_oc_usb_waiting; /* stem readers standing back for a track load or a RAM copy (diagnostics) */
#if defined(__linux__)
extern int xz_ram_files_pin(FILE *const[],struct xz_ram_file_pin[],size_t) __attribute__((weak));
extern void xz_ram_file_unpin(struct xz_ram_file_pin *) __attribute__((weak));
extern void xz_ram_pin_set_poll(int (*)(void *),void *) __attribute__((weak));
extern int xz_ram_track_load_busy(void) __attribute__((weak));
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__GLIBC__)
#include "../xz_mutex.h"
#endif
/* The bytes of a stem page just read from the stick are decoded and not read again in a store build. Left in
   the kernel's file cache they are a second copy of the whole stem set, evicted only under pressure, in the
   middle of the next track load. Whole cache pages only: the last, partial one holds the next stem page's
   head. Drops clean pages; a later read of the same bytes still works and reads the stick again. */
static void cache_release(FILE *file,uint64_t offset,uint64_t bytes){
    uint64_t begin=offset&~UINT64_C(4095),end=(offset+bytes)&~UINT64_C(4095);
    if(end>begin)(void)posix_fadvise(fileno(file),(off_t)begin,(off_t)(end-begin),POSIX_FADV_DONTNEED);
}
static void cache_ask(FILE *file,uint64_t offset,uint64_t bytes){
    (void)posix_fadvise(fileno(file),(off_t)offset,(off_t)bytes,POSIX_FADV_WILLNEED);
}
/* A track that is loading on any deck has the USB to itself (ram/budget.h), and so has a deck whose stems are being
   opened or primed: hashing a whole track is the longest read there is and the least pressing. */
extern int xz_oc_stems_urgent(void) __attribute__((weak));
extern int xz_oc_stems_opening_held(void) __attribute__((weak));
static int hash_cancelled(const struct xz_oc_open_options *o){return o&&o->cancelled&&o->cancelled(o->context);}
static int usb_taken(void){
    if(xz_ram_track_load_busy&&xz_ram_track_load_busy())return 1;
    if(xz_oc_stems_opening_held&&xz_oc_stems_opening_held())return 0;
    return xz_oc_stems_urgent&&xz_oc_stems_urgent();
}
static void usb_stand_back(const struct xz_oc_open_options *o){
    if(!usb_taken())return;
    __atomic_add_fetch(&xz_oc_usb_waiting,1,__ATOMIC_RELAXED);
    while(usb_taken()&&!hash_cancelled(o)){struct timespec wait={0,20000000};nanosleep(&wait,NULL);}
    __atomic_sub_fetch(&xz_oc_usb_waiting,1,__ATOMIC_RELAXED);
}
#else
#define xz_ram_file_unpin xz_ram_file_unpin_absent
static int hash_cancelled(const struct xz_oc_open_options *o){return o&&o->cancelled&&o->cancelled(o->context);}
static void usb_stand_back(const struct xz_oc_open_options *o){(void)o;}
static void cache_release(FILE *file,uint64_t offset,uint64_t bytes){(void)file;(void)offset;(void)bytes;}
static void cache_ask(FILE *file,uint64_t offset,uint64_t bytes){(void)file;(void)offset;(void)bytes;}
static void (*xz_ram_file_unpin)(struct xz_ram_file_pin *);
#endif
/* Parent links keep sibling-heavy catalog parsing linear. */
#define JSMN_PARENT_LINKS
#define JSMN_STATIC
#include "vendor/jsmn/jsmn.h"
#if defined(__linux__)
long syscall(long number, ...); /* not declared under _POSIX_C_SOURCE; as in xz_wake.h */
#endif
#include "../clock_compat.h"
#include "vendor/sha256/sha256.h"
#include "vendor/miniz/miniz_tinfl.h"
#define DR_FLAC_NO_OGG
#include "vendor/dr_libs/dr_flac.h"

struct document { char *text; jsmntok_t *token; int count; };
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3]; }
static uint64_t be64(const unsigned char *p) { return (uint64_t)be32(p)<<32 | be32(p+4); }
static int hex(unsigned char c) { return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1; }
static int parse_hex32(const char *hexstr, unsigned char out[32]) {
    if (!hexstr || strlen(hexstr)!=64) return 0;
    for (unsigned i=0;i<32;i++) {
        int hi=hex((unsigned char)hexstr[i*2]), lo=hex((unsigned char)hexstr[i*2+1]);
        if (hi<0 || lo<0) return 0;
        out[i]=(unsigned char)(hi*16+lo);
    }
    return 1;
}
static int digest_matches(const unsigned char digest[32], const char *hexstr) {
    unsigned char expected[32];
    return parse_hex32(hexstr, expected) && !memcmp(digest, expected, 32);
}
#define XZ_OC_HASH_CACHE_MIN_BYTES 262144
#if defined(__linux__)
/* Cache SHA-256 of regular source files >= 256 KiB keyed by (path, dev, ino, size, mtime, ctime) so a track
 * loaded on a stick with CDJMODS/index.json is hashed at most once across xz_oc_open, xz_oc_bundle, UI
 * waveform checks, and same-session reloads (instead of 4-5 full 50-100 MB USB reads per load). Small
 * synthetic fixtures (< 256 KiB) always hash fresh. Worker threads only. */
#define XZ_OC_HASH_CACHE_CAP 16u
struct hash_cache_entry {
    int valid;
    dev_t dev;
    ino_t ino;
    off_t size;
    time_t mtime_s, ctime_s;
    long mtime_ns, ctime_ns;
    uint64_t used;
    unsigned char sum[32];
    char path[4096];
};
static struct hash_cache_entry hash_cache[XZ_OC_HASH_CACHE_CAP];
static uint64_t hash_cache_clock;
#if defined(__GLIBC__)
static pthread_mutex_t hash_cache_lock = XZ_MUTEX_INITIALIZER;
#define HASH_CACHE_LOCK() pthread_mutex_lock(&hash_cache_lock)
#define HASH_CACHE_UNLOCK() pthread_mutex_unlock(&hash_cache_lock)
#else
#define HASH_CACHE_LOCK() ((void)0)
#define HASH_CACHE_UNLOCK() ((void)0)
#endif
static int hash_cache_lookup(const char *path, const struct stat *st, unsigned char sum[32]) {
    if (!path || strlen(path) >= sizeof(hash_cache[0].path)) return 0;
    int hit = 0;
    HASH_CACHE_LOCK();
    for (unsigned i = 0; i < XZ_OC_HASH_CACHE_CAP; i++) {
        struct hash_cache_entry *e = &hash_cache[i];
        if (e->valid && e->dev == st->st_dev && e->ino == st->st_ino && e->size == st->st_size &&
            e->mtime_s == st->st_mtim.tv_sec && e->mtime_ns == st->st_mtim.tv_nsec &&
            e->ctime_s == st->st_ctim.tv_sec && e->ctime_ns == st->st_ctim.tv_nsec &&
            !strcmp(e->path, path)) {
            memcpy(sum, e->sum, 32);
            e->used = ++hash_cache_clock;
            hit = 1;
            break;
        }
    }
    HASH_CACHE_UNLOCK();
    return hit;
}
static void hash_cache_store(const char *path, const struct stat *st, const unsigned char sum[32]) {
    if (!path || strlen(path) >= sizeof(hash_cache[0].path)) return;
    HASH_CACHE_LOCK();
    int existing = -1, empty = -1;
    unsigned lru = 0;
    for (unsigned i = 0; i < XZ_OC_HASH_CACHE_CAP; i++) {
        if (hash_cache[i].valid) {
            if (!strcmp(hash_cache[i].path, path)) { existing = (int)i; break; }
            if (hash_cache[i].used < hash_cache[lru].used) lru = i;
        } else if (empty < 0) {
            empty = (int)i;
        }
    }
    unsigned slot = existing >= 0 ? (unsigned)existing : empty >= 0 ? (unsigned)empty : lru;
    struct hash_cache_entry *e = &hash_cache[slot];
    e->valid = 1;
    e->dev = st->st_dev; e->ino = st->st_ino; e->size = st->st_size;
    e->mtime_s = st->st_mtim.tv_sec; e->mtime_ns = st->st_mtim.tv_nsec;
    e->ctime_s = st->st_ctim.tv_sec; e->ctime_ns = st->st_ctim.tv_nsec;
    e->used = ++hash_cache_clock;
    memcpy(e->sum, sum, 32);
    strcpy(e->path, path);
    HASH_CACHE_UNLOCK();
}
static void hash_cache_evict_path(const char *path) {
    if (!path) return;
    HASH_CACHE_LOCK();
    for (unsigned i = 0; i < XZ_OC_HASH_CACHE_CAP; i++) {
        if (hash_cache[i].valid && !strcmp(hash_cache[i].path, path)) hash_cache[i].valid = 0;
    }
    HASH_CACHE_UNLOCK();
}
#include "../usb_stick.h"
static int stat_same_version(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}
static void hash_cache_invalidate(const char *prefix) {
    size_t plen = prefix ? strlen(prefix) : 0;
    HASH_CACHE_LOCK();
    for (unsigned i = 0; i < XZ_OC_HASH_CACHE_CAP; i++) {
        if (hash_cache[i].valid && (!plen || xz_usb_on_stick(hash_cache[i].path, prefix))) {
            hash_cache[i].valid = 0;
        }
    }
    HASH_CACHE_UNLOCK();
}
#endif
static int file_hash(const char *path,unsigned char sum[32],const struct xz_oc_open_options *o) {
#if defined(__linux__)
    struct stat st, st_after;
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= XZ_OC_HASH_CACHE_MIN_BYTES &&
        hash_cache_lookup(path, &st, sum))
        return 1;
#endif
    if(hash_cancelled(o)||(o&&o->cached_hash_only))return 0;
    FILE *f=fopen(path,XZ_FOPEN_READ_CLOEXEC);
    if(!f){
#if defined(__linux__)
        hash_cache_evict_path(path);
#endif
        return 0;
    }
#if defined(__linux__)
    int have_st = fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode);
#endif
    SHA256_CTX c;sha256_init(&c);unsigned char data[32768];size_t n;uint64_t total=0;
    while((n=fread(data,1,sizeof(data),f))){
        sha256_update(&c,data,n);total+=n;
        if(total>UINT64_C(2147483648)){
            fclose(f);
#if defined(__linux__)
            hash_cache_evict_path(path);
#endif
            return 0;
        }
        /* A small file is read through: an open that holds the stick (xz_oc_stems_opening) hashes one itself. */
        if(total>=XZ_OC_HASH_CACHE_MIN_BYTES)usb_stand_back(o);
        if(hash_cancelled(o)){fclose(f);return 0;}
    }
    int ok=!ferror(f);
#if defined(__linux__)
    if (ok && have_st && ((uint64_t)st.st_size != total || fstat(fileno(f), &st_after) != 0 || !stat_same_version(&st, &st_after)))
        ok = 0;
#endif
    fclose(f);
    if(!ok){
#if defined(__linux__)
        hash_cache_evict_path(path);
#endif
        return 0;
    }
    sha256_final(&c,sum);
#if defined(__linux__)
    if (have_st && st.st_size >= XZ_OC_HASH_CACHE_MIN_BYTES) hash_cache_store(path, &st, sum);
    else hash_cache_evict_path(path);
#endif
    return 1;
}
int xz_oc_file_hash(const char *path,unsigned char sum[32],const struct xz_oc_open_options *options) {
    return path?file_hash(path,sum,options):0;
}
static int file_hash_matches(const char *path,const char *expected,const struct xz_oc_open_options *o) {
    unsigned char sum[32];return file_hash(path,sum,o)&&digest_matches(sum,expected);
}
/* ---- the source's hash once the stems play (xz_oc_open_with defer_source_hash) ---- */
#define XZ_OC_CHECK_PIECE 131072u
struct xz_oc_source_check {
    FILE *file; uint64_t done; SHA256_CTX sha;
#if defined(__linux__)
    struct stat before;
#endif
    unsigned char piece[XZ_OC_CHECK_PIECE];
};
/* Single-lookup cache check or deferral for defer_source_hash && by_path: 1 handled (*verified = 1 cached match,
   *verified = 0 defer), -1 cached mismatch, 0 small/non-Linux file that hashes synchronously. */
static int source_hash_check_or_defer(const char *path,const char *expected,int *verified) {
#if defined(__linux__)
    struct stat st;unsigned char sum[32];
    if(stat(path,&st)==0&&S_ISREG(st.st_mode)&&st.st_size>=XZ_OC_HASH_CACHE_MIN_BYTES){
        if(hash_cache_lookup(path,&st,sum)){
            if(!digest_matches(sum,expected))return -1;
            *verified=1;
            return 1;
        }
        *verified=0;
        return 1;
    }
#else
    (void)path;(void)expected;(void)verified;
#endif
    return 0;
}
void xz_oc_source_check_stop(struct xz_oc_assets *a) {
    a->source_hash_pending=0;
    if(!a->source_check)return;
    fclose(a->source_check->file);free(a->source_check);a->source_check=NULL;
}
int xz_oc_source_check(struct xz_oc_assets *a,const char *source) {
    if(!a->source_hash_pending)return 1;
#if defined(__linux__)
    struct xz_oc_source_check *c=a->source_check;unsigned char sum[32];struct stat after;
    if(!c) {
        FILE *f=fopen(source,XZ_FOPEN_READ_CLOEXEC);
        if(!f||!(c=malloc(sizeof(*c)))){if(f)fclose(f);xz_oc_source_check_stop(a);return -2;}
        c->file=f;c->done=0;sha256_init(&c->sha);a->source_check=c;
        if(fstat(fileno(f),&c->before)){xz_oc_source_check_stop(a);return -2;}
        if(hash_cache_lookup(source,&c->before,sum)) { /* another deck hashed it meanwhile */
            a->source_hash_verified=!memcmp(sum,a->source_sha,32);
            xz_oc_source_check_stop(a);return a->source_hash_verified?1:-1;
        }
    }
    size_t n=fread(c->piece,1,sizeof(c->piece),c->file);
    if(n){sha256_update(&c->sha,c->piece,n);cache_release(c->file,c->done,n);c->done+=n;}
    if(n==sizeof(c->piece))return 0;
    /* The end, or an error: only a complete read of an unchanged file gives a verdict. */
    if(ferror(c->file)||c->done!=(uint64_t)c->before.st_size||fstat(fileno(c->file),&after)||!stat_same_version(&c->before,&after)) {
        xz_oc_source_check_stop(a);return -2;
    }
    sha256_final(&c->sha,sum);hash_cache_store(source,&c->before,sum);
    a->source_hash_verified=!memcmp(sum,a->source_sha,32);
    xz_oc_source_check_stop(a);return a->source_hash_verified?1:-1;
#else
    (void)source;xz_oc_source_check_stop(a);return -2;
#endif
}
/* OverCue Desktop 2.2.40+ can grow index.json past the 4 MiB older OverCue firmware reads. */
#define XZ_OC_DOCUMENT_MAX (16*1024*1024)
static int document_parse_loaded(struct document *d, size_t size) {
    jsmn_parser parser;jsmn_init(&parser);
    int count=jsmn_parse(&parser,d->text,size,NULL,0);
    if(count<1)return -1;
    d->token=calloc((size_t)count,sizeof(*d->token));if(!d->token)return -1;
    jsmn_init(&parser);
    d->count=jsmn_parse(&parser,d->text,size,d->token,(unsigned)count);
    return d->count>0&&d->token[0].type==JSMN_OBJECT?0:-1;
}
static int document_open(const char *path,struct document *d) {
    memset(d,0,sizeof(*d));FILE *f=fopen(path,XZ_FOPEN_READ_CLOEXEC);if(!f)return -1;
    if(fseek(f,0,SEEK_END)){fclose(f);return -1;}long size=ftell(f);rewind(f);
    if(size<2||size>XZ_OC_DOCUMENT_MAX){fclose(f);return -1;}
    d->text=calloc((size_t)size+1,1);
    if(!d->text){fclose(f);return -1;}
    int ok=fread(d->text,1,(size_t)size,f)==(size_t)size&&fgetc(f)==EOF&&!ferror(f);fclose(f);if(!ok)return -1;
    return document_parse_loaded(d,(size_t)size);
}
#if defined(__linux__)
static int document_open_stat(const char *path, struct document *d, struct stat *st_out) {
    memset(d, 0, sizeof(*d));
    FILE *f = fopen(path, XZ_FOPEN_READ_CLOEXEC);
    if (!f) return -1;
    struct stat st, st_after;
    if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 2 || st.st_size > XZ_OC_DOCUMENT_MAX) {
        fclose(f);
        return -1;
    }
    size_t size = (size_t)st.st_size;
    d->text = calloc(size + 1, 1);
    if (!d->text) { fclose(f); return -1; }
    int ok = fread(d->text, 1, size, f) == size && fgetc(f) == EOF && !ferror(f) &&
             fstat(fileno(f), &st_after) == 0 && stat_same_version(&st, &st_after);
    fclose(f);
    if (!ok) return -1;
    if (document_parse_loaded(d, size)) return -1;
    *st_out = st;
    return 0;
}
#endif
static void document_close(struct document *d){free(d->text);free(d->token);memset(d,0,sizeof(*d));}
static int equal(const struct document *d,int t,const char *s){return t>=0&&t<d->count&&(size_t)(d->token[t].end-d->token[t].start)==strlen(s)&&!memcmp(d->text+d->token[t].start,s,strlen(s));}
static int next(const struct document *d,int t){int end=d->token[t].end;while(++t<d->count&&d->token[t].start<end){}return t;}
static int field(const struct document *d,int object,const char *name){
    if(object<0||object>=d->count||d->token[object].type!=JSMN_OBJECT)return -1;
    for(int t=object+1;t<d->count&&d->token[t].start<d->token[object].end;){
        int value=t+1;if(value>=d->count)return -1;
        if(equal(d,t,name))return value;t=next(d,value);
    }return -1;
}
static int string(const struct document *d,int t,char *out,size_t cap){
    if(t<0||t>=d->count||d->token[t].type!=JSMN_STRING||!cap)return -1;
    size_t n=0;int end=d->token[t].end;
    for(int p=d->token[t].start;p<end;){
        unsigned c=(unsigned char)d->text[p++];
        if(c=='\\'){
            if(p>=end)return -1;c=(unsigned char)d->text[p++];
            if(c=='u'){
                if(p+4>end)return -1;c=0;
                for(int k=0;k<4;k++){int h=hex((unsigned char)d->text[p++]);if(h<0)return -1;c=c*16+(unsigned)h;}
                if(c>=0xd800&&c<=0xdbff){
                    if(p+6>end||d->text[p++]!='\\'||d->text[p++]!='u')return -1;unsigned low=0;
                    for(int k=0;k<4;k++){int h=hex((unsigned char)d->text[p++]);if(h<0)return -1;low=low*16+(unsigned)h;}
                    if(low<0xdc00||low>0xdfff)return -1;c=0x10000+(c-0xd800)*1024+low-0xdc00;
                }else if(c>=0xdc00&&c<=0xdfff)return -1;
                unsigned char utf[4];size_t count;
                if(c<0x80){utf[0]=(unsigned char)c;count=1;}
                else if(c<0x800){utf[0]=(unsigned char)(0xc0|(c>>6));utf[1]=(unsigned char)(0x80|(c&63));count=2;}
                else if(c<0x10000){utf[0]=(unsigned char)(0xe0|(c>>12));utf[1]=(unsigned char)(0x80|((c>>6)&63));utf[2]=(unsigned char)(0x80|(c&63));count=3;}
                else{utf[0]=(unsigned char)(0xf0|(c>>18));utf[1]=(unsigned char)(0x80|((c>>12)&63));utf[2]=(unsigned char)(0x80|((c>>6)&63));utf[3]=(unsigned char)(0x80|(c&63));count=4;}
                if(!c||n+count>=cap)return -1;memcpy(out+n,utf,count);n+=count;continue;
            }
            if(c!='/'&&c!='\\'&&c!='"')return -1;
        }
        if(c<32||n+1>=cap)return -1;out[n++]=(char)c;
    }out[n]=0;return 0;
}
static double number(const struct document *d,int t){
    if(t<0||t>=d->count||d->token[t].type!=JSMN_PRIMITIVE)return -1;
    char *end;double n=strtod(d->text+d->token[t].start,&end);
    return end==d->text+d->token[t].end&&isfinite(n)?n:-1;
}
static int path_join(char out[4096],const char *a,const char *b){return snprintf(out,4096,"%s/%s",a,b)>=4096?-1:0;}
static int open_pgz_digest_mode(const char *path,const unsigned char expected_sha[32],uint64_t frames,struct xz_oc_file *f,int metadata){
    unsigned char header[24],sum[32];for(unsigned i=0;i<XZ_OC_PAGE_SLOTS;i++)f->cached_page[i]=UINT32_MAX;
    f->file=fopen(path,XZ_FOPEN_READ_CLOEXEC);if(!f->file)return -1;
    if(fread(header,1,24,f->file)!=24||be32(header+8)!=XZ_OC_PAGE)return -1;
    if(!memcmp(header,"OVPGZ001",8))f->codec=1;
    else if(!memcmp(header,"OVPGZ003",8))f->codec=3;
    else if(!memcmp(header,"OVPGZ004",8))f->codec=4;
    else return -1;
    f->sample_rate=f->codec==4?44100u:XZ_OC_RATE;
    f->page_count=be32(header+12);f->bytes=be64(header+16);
    if(f->bytes!=frames*4||!f->page_count||f->page_count>XZ_OC_MAX_PAGES||f->page_count!=(f->bytes+XZ_OC_PAGE-1)/XZ_OC_PAGE)return -1;
    size_t table_bytes=(size_t)f->page_count*48;unsigned char *table=malloc(table_bytes);if(!table)return -1;
    if(fread(table,1,table_bytes,f->file)!=table_bytes){free(table);return -1;}
    SHA256_CTX ctx;sha256_init(&ctx);sha256_update(&ctx,header,24);sha256_update(&ctx,table,table_bytes);sha256_final(&ctx,sum);
    if(memcmp(sum,expected_sha,32)){free(table);return -1;}
    if(fseek(f->file,0,SEEK_END)){free(table);return -1;}long file_bytes=ftell(f->file);if(file_bytes<0){free(table);return -1;}
    if(!metadata){
        f->pages=calloc(f->page_count,sizeof(*f->pages));f->raw=malloc(XZ_OC_PAGE*XZ_OC_PAGE_SLOTS);f->compressed=malloc(XZ_OC_COMPRESSED_MAX);
        f->arena=f->codec>=3?malloc(XZ_OC_DECODER_AREA):NULL;
        if(!f->pages||!f->raw||!f->compressed||(f->codec>=3&&!f->arena)){free(table);return -1;}
    }
    uint64_t previous=24+table_bytes,total=0;
    for(uint32_t i=0;i<f->page_count;i++){
        const unsigned char *p=table+(size_t)i*48;struct xz_oc_page local,*page=metadata?&local:f->pages+i;
        page->offset=be64(p);page->compressed=be32(p+8);page->bytes=be32(p+12);memcpy(page->sha,p+16,32);
        uint32_t limit=f->codec>=3?page->bytes+65536u:XZ_OC_COMPRESSED_MAX;
        if(page->offset!=previous||!page->compressed||page->compressed>limit||!page->bytes||page->bytes>XZ_OC_PAGE||page->bytes%4||
           (i+1<f->page_count&&page->bytes!=XZ_OC_PAGE)||page->offset+page->compressed>(uint64_t)file_bytes){free(table);return -1;}
        total+=page->bytes;previous=page->offset+page->compressed;
    }free(table);return total==f->bytes&&previous==(uint64_t)file_bytes?0:-1;
}
static int open_pgz_digest(const char *path,const unsigned char expected_sha[32],uint64_t frames,struct xz_oc_file *f){
    return open_pgz_digest_mode(path,expected_sha,frames,f,0);
}
static int open_pgz(const char *path,const char *table_sha,uint64_t frames,struct xz_oc_file *f){
    unsigned char expected[32];
    return parse_hex32(table_sha,expected)?open_pgz_digest(path,expected,frames,f):-1;
}
/* The FLAC decoder asks for its working memory once per page. Served from a fixed area per file: no heap
   traffic while stems are decoded (a request that does not fit falls back to the heap). */
static void *decoder_take(size_t bytes,void *user){
    struct xz_oc_file *f=user;size_t at=(f->arena_used+15u)&~(size_t)15u;
    if(f->arena&&bytes<=XZ_OC_DECODER_AREA&&at<=XZ_OC_DECODER_AREA-bytes){f->arena_used=at+bytes;return f->arena+at;}
    return malloc(bytes);
}
static void decoder_give(void *memory,void *user){
    struct xz_oc_file *f=user;unsigned char *p=memory;
    if(!p||(f->arena&&p>=f->arena&&p<f->arena+XZ_OC_DECODER_AREA))return;
    free(p);
}
static int kept(const struct xz_oc_file *f,uint32_t piece){return f->kept&&f->kept[piece>>3]>>(piece&7u)&1u;}
/* The page is decoded: its bytes leave the kernel's cache, unless the file is on its way into memory (xz_oc_hold): the piece
   is then copied from there, and that copy takes them out. */
static int near(const struct xz_oc_file *f,uint32_t piece){return f->near_kept&&f->near_kept[piece>>3]>>(piece&7u)&1u;}
static void page_release(struct xz_oc_file *f,const struct xz_oc_page *p){
    uint64_t at=p->offset,end=at+p->compressed;
    if((f->kept&&f->keep_room)||(f->near_kept&&f->near_room))return;
    while(at<end){ /* but for the pieces that are left in the cache on purpose (xz_oc_near) */
        const uint32_t piece=(uint32_t)(at/XZ_OC_KEEP_PIECE);uint64_t to=(uint64_t)(piece+1u)*XZ_OC_KEEP_PIECE;
        if(to>end)to=end;
        if(!near(f,piece))cache_release(f->file,at,to-at);
        at=to;
    }
}
static uint32_t keep_pieces(const struct xz_oc_file *f){
    const struct xz_oc_page *last=f->pages+f->page_count-1;
    return (uint32_t)((last->offset+last->compressed+XZ_OC_KEEP_PIECE-1)/XZ_OC_KEEP_PIECE);
}
/* For the line that says where a wait after a jump went (overcue_stream.c, STEM_WAIT): the worker's own clock. */
static uint32_t read_clock_ms(void){struct timespec t;if(xz_clock_gettime_compat(CLOCK_MONOTONIC,&t))return 0;return (uint32_t)((uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u);}
/* A short mapping of the range tells which of its pages are in memory (mincore); nothing is read through it. */
/* Asking for later is in use for this file: it has a window, and its stick has not been found to read nothing ahead. */
static int later_on(const struct xz_oc_file *f){return f->probe&&!(f->later&&f->later->off);}
static void later_came(struct xz_oc_file *f){if(f->later)f->later->missed=0;}
static void later_missed(struct xz_oc_file *f){if(f->later&&++f->later->missed>=XZ_OC_LATER_MISSES)f->later->off=1;}
#if defined(__linux__)
#include <sys/mman.h>
int mincore(void *start,size_t length,unsigned char *vec); /* not declared under _POSIX_C_SOURCE */
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS 0x20
#endif
__attribute__((weak)) int xz_oc_cache_has(void *window,int fd,uint64_t offset,uint64_t bytes){
    const uint64_t page=4096,from=offset&~(page-1u),to=(offset+bytes+page-1u)&~(page-1u);
    unsigned char there[XZ_OC_PROBE_BYTES/4096u];const size_t span=(size_t)(to-from),pages=span/4096u;
    if(!window||!bytes||span>XZ_OC_PROBE_BYTES)return 1;
    if(mmap(window,span,PROT_READ,MAP_SHARED|MAP_FIXED,fd,(off_t)from)!=window)return 1; /* on a failure the window is as it was */
    int all=!mincore(window,span,there);
    for(size_t i=0;all&&i<pages;i++)all=there[i]&1;
    (void)mmap(window,span,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED,-1,0); /* the file is let go of; the window stays the owner's */
    return all;
}
#else
int xz_oc_cache_has(void *window,int fd,uint64_t offset,uint64_t bytes){(void)window;(void)fd;(void)offset;(void)bytes;return 1;}
#endif
/* ---- a stem file left in the kernel's cache, where memory has no room for it (xz_oc_near) ---- */
static void near_give(struct xz_oc_file *f,uint32_t piece){
    f->near_kept[piece>>3]&=(unsigned char)~(1u<<(piece&7u));f->near_count--;
    cache_release(f->file,(uint64_t)piece*XZ_OC_KEEP_PIECE,XZ_OC_KEEP_PIECE);
}
void xz_oc_near_over(struct xz_oc_file *f){
    if(!f||!f->near_kept)return;
    if(f->file&&!f->ram.mapping)cache_release(f->file,0,(uint64_t)keep_pieces(f)*XZ_OC_KEEP_PIECE);
    free(f->near_kept);f->near_kept=NULL;f->near_count=0;f->near_room=0;
}
int xz_oc_near(struct xz_oc_file *f,int64_t frame,uint32_t most,int read){
    if(!f||!f->file||f->live||f->ram.mapping||!f->page_count)return 0;
    const uint32_t pieces=keep_pieces(f),none=UINT32_MAX;
    if(!f->near_kept){
        if(!most)return 0;
        f->near_kept=calloc(pieces/8u+1u,1);if(!f->near_kept)return 0;
        f->near_count=0;
    }
    uint64_t page=frame<0?0:(uint64_t)frame*4u/XZ_OC_PAGE;if(page>=f->page_count)page=f->page_count-1;
    const uint32_t here=(uint32_t)(f->pages[page].offset/XZ_OC_KEEP_PIECE);
    uint32_t want,far,want_cost,far_cost;int gave=0;
    for(;;){ /* what is too much goes at once: a pass of the worker can take a second, and giving back needs no stick */
        want=far=want_cost=none;far_cost=0;
        for(uint32_t i=0;i<pieces;i++){
            const uint32_t cost=i>=here?i-here:(here-i)*3u;
            if(near(f,i)){if(kept(f,i)){near_give(f,i);continue;}if(far==none||cost>far_cost){far=i;far_cost=cost;}} /* in memory by now: no second copy */
            else if(!kept(f,i)&&cost<want_cost){want=i;want_cost=cost;}
        }
        if(f->near_count<=most)break;
        near_give(f,far);gave=1;
    }
    f->near_room=f->near_count<most&&want!=none;
    if(gave)return 1;
    if(want==none||!most||!read)return 0;
    if(f->near_count==most){ /* full: only for a place that is clearly nearer, so a deck that plays on does not swap all the time */
        if(want_cost+8u>=far_cost)return 0;
        near_give(f,far);
    }
    const struct xz_oc_page *last=f->pages+f->page_count-1;
    const uint64_t at=(uint64_t)want*XZ_OC_KEEP_PIECE,length=last->offset+last->compressed;
    const uint64_t bytes=length-at<XZ_OC_KEEP_PIECE?length-at:XZ_OC_KEEP_PIECE;
    /* Asked for in one command, and not waited for: the caller comes back, and the piece counts when it is there. Never a
       second one in the stick's queue. */
    if(!later_on(f)){ /* no way to tell: asked for in one command, and its last byte waited for, as it was */
        cache_ask(f->file,at,bytes);
#if defined(__linux__)
        char byte;if(pread(fileno(f->file),&byte,1,(off_t)(at+bytes-1))!=1)return -1;
#endif
    }else if(!xz_oc_cache_has(f->probe,fileno(f->file),at,bytes)){
        const uint32_t now=read_clock_ms();
        if(f->later_piece!=want+1u){f->later_piece=want+1u;f->later_ms=f->later_again_ms=now;cache_ask(f->file,at,bytes);}
        else if((uint32_t)(now-f->later_again_ms)>=XZ_OC_LATER_AGAIN_MS){f->later_again_ms=now;cache_ask(f->file,at,bytes);}
        if((uint32_t)(now-f->later_ms)<XZ_OC_LATER_MS)return 4;
        later_missed(f);
#if defined(__linux__)
        char byte;if(pread(fileno(f->file),&byte,1,(off_t)(at+bytes-1))!=1)return -1; /* asking brought nothing: waited for, as it was */
#endif
    }else if(f->later_piece==want+1u)later_came(f);
    f->later_piece=0;
    f->near_kept[want>>3]|=(unsigned char)(1u<<(want&7u));f->near_count++;
    return 2;
}
/* ---- a stem file held in memory, packed (xz_oc_hold) ---- */
#define HOLD_PER XZ_OC_HOLD_PIECES
static uint32_t hold_blocks(const struct xz_oc_file *f){return (keep_pieces(f)+HOLD_PER-1u)/HOLD_PER;}
uint32_t xz_oc_hold_need(const struct xz_oc_file *f){return f&&f->file&&!f->live&&f->page_count?hold_blocks(f):0;}
uint32_t xz_oc_hold_have(const struct xz_oc_file *f){
    uint32_t n=0;
    if(f&&f->held_at)for(uint32_t e=0;e<hold_blocks(f);e++)n+=f->held_at[e]!=NULL;
    return n;
}
int xz_oc_hold_whole(const struct xz_oc_file *f){return f&&f->kept&&f->page_count&&f->kept_count==keep_pieces(f);}
int xz_oc_hold_has(const struct xz_oc_file *f,int64_t first,size_t frames){
    if(!f||!f->kept||!f->page_count||!frames)return 0;
    if(first<0)first=0;
    const uint64_t page=XZ_OC_PAGE/4u,low=(uint64_t)first/page;uint64_t high=((uint64_t)first+frames-1u)/page;
    if(low>=f->page_count)return 1; /* past the end: silence, and no read */
    if(high>=f->page_count)high=f->page_count-1u;
    const uint64_t from=f->pages[low].offset,to=f->pages[high].offset+f->pages[high].compressed;
    for(uint64_t i=from/XZ_OC_KEEP_PIECE;to>from&&i<=(to-1u)/XZ_OC_KEEP_PIECE;i++)if(!kept(f,(uint32_t)i))return 0;
    return 1;
}
/* The pages with a byte in [from, to) are no longer proven: what is read there next is other memory. */
static void hold_unproven(struct xz_oc_file *f,uint64_t from,uint64_t to){
    for(uint32_t i=0;i<f->page_count;i++)
        if(f->pages[i].offset<to&&f->pages[i].offset+f->pages[i].compressed>from)f->proven[i>>3]&=(unsigned char)~(1u<<(i&7u));
}
static void hold_give_block(struct xz_oc_file *f,uint32_t e){
    for(uint32_t i=e*HOLD_PER;i<(e+1u)*HOLD_PER&&i<keep_pieces(f);i++)
        if(kept(f,i)){f->kept[i>>3]&=(unsigned char)~(1u<<(i&7u));f->kept_count--;}
    hold_unproven(f,(uint64_t)e*HOLD_PER*XZ_OC_KEEP_PIECE,(uint64_t)(e+1u)*HOLD_PER*XZ_OC_KEEP_PIECE);
    if(f->held_at[e]){f->room.give(f->room.context,f->held_at[e]);f->held_at[e]=NULL;}
}
static int hold_block_empty(const struct xz_oc_file *f,uint32_t e){
    for(uint32_t i=e*HOLD_PER;i<(e+1u)*HOLD_PER&&i<keep_pieces(f);i++)if(kept(f,i))return 0;
    return 1;
}
/* A page that was wrong in memory: its pieces go, and it is read from the stick. */
static void hold_drop_page(struct xz_oc_file *f,uint32_t index){
    const struct xz_oc_page *p=f->pages+index;
    if(!f->held_at||!p->compressed)return;
    for(uint64_t i=p->offset/XZ_OC_KEEP_PIECE;i<=(p->offset+p->compressed-1u)/XZ_OC_KEEP_PIECE;i++){
        if(!kept(f,(uint32_t)i))continue;
        f->kept[i>>3]&=(unsigned char)~(1u<<(i&7u));f->kept_count--;
        hold_unproven(f,i*XZ_OC_KEEP_PIECE,(i+1u)*XZ_OC_KEEP_PIECE);
        const uint32_t e=(uint32_t)(i/HOLD_PER);
        if(hold_block_empty(f,e)&&f->held_at[e]){f->room.give(f->room.context,f->held_at[e]);f->held_at[e]=NULL;}
    }
}
void xz_oc_hold_over(struct xz_oc_file *f){
    if(!f||!f->kept)return;
    if(f->held_at)for(uint32_t e=0;e<hold_blocks(f);e++)if(f->held_at[e])f->room.give(f->room.context,f->held_at[e]);
    if(f->file&&!f->ram.mapping)cache_release(f->file,0,(uint64_t)keep_pieces(f)*XZ_OC_KEEP_PIECE); /* what was left there for pieces to come */
    free(f->kept);free(f->held_at);free(f->proven);f->kept=NULL;f->held_at=NULL;f->proven=NULL;f->kept_count=0;f->keep_room=0;
}
/* The page's packed bytes out of memory, when all of them are there. */
static int hold_copy(const struct xz_oc_file *f,const struct xz_oc_page *p){
    if(!f->held_at||!p->compressed)return 0;
    uint64_t at=p->offset;const uint64_t end=at+p->compressed;
    for(uint64_t i=at/XZ_OC_KEEP_PIECE;i<=(end-1u)/XZ_OC_KEEP_PIECE;i++)if(!kept(f,(uint32_t)i))return 0;
    for(unsigned char *out=f->compressed;at<end;){
        const uint32_t piece=(uint32_t)(at/XZ_OC_KEEP_PIECE);const size_t within=(size_t)(at%XZ_OC_KEEP_PIECE);
        const size_t n=end-at<XZ_OC_KEEP_PIECE-within?(size_t)(end-at):XZ_OC_KEEP_PIECE-within;
        memcpy(out,(const unsigned char *)f->held_at[piece/HOLD_PER]+(size_t)(piece%HOLD_PER)*XZ_OC_KEEP_PIECE+within,n);
        out+=n;at+=n;
    }
    return 1;
}
#if defined(__linux__)
static int hold_read(struct xz_oc_file *f,uint64_t at,unsigned char *out,size_t bytes){
    if(!later_on(f))cache_ask(f->file,at,bytes); /* no way to tell: in one command, and the read below waits for it */
    else if(!xz_oc_cache_has(f->probe,fileno(f->file),at,bytes)){ /* in one command; not waited for, unless asking brings nothing */
        const uint32_t piece=(uint32_t)(at/XZ_OC_KEEP_PIECE),now=read_clock_ms();
        if(f->later_piece!=piece+1u){f->later_piece=piece+1u;f->later_ms=f->later_again_ms=now;cache_ask(f->file,at,bytes);}
        else if((uint32_t)(now-f->later_again_ms)>=XZ_OC_LATER_AGAIN_MS){f->later_again_ms=now;cache_ask(f->file,at,bytes);}
        if((uint32_t)(now-f->later_ms)<XZ_OC_LATER_MS)return 4;
        later_missed(f);
    }else if(f->later_piece==(uint32_t)(at/XZ_OC_KEEP_PIECE)+1u)later_came(f);
    f->later_piece=0;
    for(size_t done=0;done<bytes;){
        ssize_t got;do got=pread(fileno(f->file),out+done,bytes-done,(off_t)(at+done));while(got<0&&errno==EINTR);
        if(got<=0)return -1;
        done+=(size_t)got;
    }
    cache_release(f->file,at,bytes); /* memory has it now: no second copy in the kernel's cache */
    return 0;
}
#else
static int hold_read(struct xz_oc_file *f,uint64_t at,unsigned char *out,size_t bytes){(void)f;(void)at;(void)out;(void)bytes;return -1;}
#endif
static uint32_t hold_cost(uint32_t i,uint32_t here){return i>=here?i-here:(here-i)*3u;}
int xz_oc_hold(struct xz_oc_file *f,const struct xz_oc_room *room,int64_t frame,uint32_t most,int read){
    if(!f||!f->file||f->live||f->ram.mapping||!f->page_count||!room||!room->take||!room->give)return 0;
    const uint32_t pieces=keep_pieces(f),blocks=hold_blocks(f),none=UINT32_MAX;
    if(!f->kept){
        if(!most)return 0;
        f->kept=calloc(pieces/8u+1u,1);f->held_at=calloc(blocks,sizeof *f->held_at);f->proven=calloc(f->page_count/8u+1u,1);
        if(!f->kept||!f->held_at||!f->proven){free(f->kept);free(f->held_at);free(f->proven);f->kept=NULL;f->held_at=NULL;f->proven=NULL;return 0;}
        f->room=*room;f->kept_count=0;
    }
    if(most>blocks)most=blocks;
    uint64_t page=frame<0?0:(uint64_t)frame*4u/XZ_OC_PAGE;if(page>=f->page_count)page=f->page_count-1;
    const uint32_t here=(uint32_t)(f->pages[page].offset/XZ_OC_KEEP_PIECE),here_block=here/HOLD_PER;
    /* The `most` blocks that are wanted: nearest first, and of two that are as near, the one further on in the file. */
    int gave=0,more=0;
    for(uint32_t e=0;e<blocks;e++){
        uint32_t before=0;const uint32_t cost=hold_cost(e,here_block);
        for(uint32_t o=0;o<blocks;o++){const uint32_t c=hold_cost(o,here_block);before+=c<cost||(c==cost&&o>e);}
        const int wanted=before<most;
        if(!wanted){if(f->held_at[e]||!hold_block_empty(f,e)){hold_give_block(f,e);gave=1;}continue;}
        for(uint32_t i=e*HOLD_PER;i<(e+1u)*HOLD_PER&&i<pieces&&!more;i++)more=!kept(f,i);
    }
    f->keep_room=more;
    if(gave)return 1;
    if(!more||!read)return 0;
    uint32_t want=none,want_cost=none;
    for(uint32_t i=0;i<pieces;i++){
        if(kept(f,i))continue;
        const uint32_t e=i/HOLD_PER,cost=hold_cost(e,here_block);uint32_t before=0;
        for(uint32_t o=0;o<blocks;o++){const uint32_t c=hold_cost(o,here_block);before+=c<cost||(c==cost&&o>e);}
        if(before<most&&hold_cost(i,here)<want_cost){want=i;want_cost=hold_cost(i,here);}
    }
    if(want==none)return 0;
    const uint32_t e=want/HOLD_PER;
    if(!f->held_at[e]&&!(f->held_at[e]=room->take(room->context)))return 3;
    const struct xz_oc_page *last=f->pages+f->page_count-1;
    const uint64_t at=(uint64_t)want*XZ_OC_KEEP_PIECE,length=last->offset+last->compressed;
    const size_t bytes=length-at<XZ_OC_KEEP_PIECE?(size_t)(length-at):XZ_OC_KEEP_PIECE;
    const int got=hold_read(f,at,(unsigned char *)f->held_at[e]+(size_t)(want%HOLD_PER)*XZ_OC_KEEP_PIECE,bytes);
    if(got==4)return 4; /* on its way from the stick: its extent waits for it */
    if(got){
        if(hold_block_empty(f,e)){room->give(room->context,f->held_at[e]);f->held_at[e]=NULL;}
        return -1;
    }
    f->kept[want>>3]|=(unsigned char)(1u<<(want&7u));f->kept_count++;
    return 2;
}
static int page_look(struct xz_oc_file *f,uint32_t index){
    if(index>=f->page_count)return -1;
    unsigned slot=0;
    for(unsigned i=0;i<XZ_OC_PAGE_SLOTS;i++){
        if(index==f->cached_page[i]){f->age[i]=++f->clock;return (int)i;}
        if(f->age[i]<f->age[slot])slot=i;
    }
    f->cached_page[slot]=UINT32_MAX;f->from_hold=0;
    unsigned char *raw=f->raw+(size_t)slot*XZ_OC_PAGE;
    struct xz_oc_page *p=f->pages+index;unsigned char sum[32];
    if(f->live){
        /* A live file: the page and its table entry come from the source. The entry is held to what a stick's
           entry is held to (open_pgz); the decoded page is checked against its SHA-256 below, as always. */
        struct xz_oc_page entry;
        int got=f->live->page(f->live_context,f->live_role,index,&entry,f->compressed,XZ_OC_COMPRESSED_MAX);
        if(got>0)return -2;
        if(got<0)return -1;
        uint32_t whole=index+1<f->page_count?XZ_OC_PAGE:(uint32_t)(f->bytes-(uint64_t)index*XZ_OC_PAGE);
        uint32_t limit=f->codec>=3?entry.bytes+65536u:XZ_OC_COMPRESSED_MAX;
        if(!entry.compressed||entry.compressed>limit||entry.compressed>XZ_OC_COMPRESSED_MAX||entry.bytes!=whole||entry.bytes%4)return -1;
        *p=entry;
    }else if((f->from_hold=hold_copy(f,p))){
    if(f->later_page==index+1u){f->later_page=0;cache_release(f->file,p->offset,p->compressed);} /* asked for later, and memory has it now */
    }else{
    /* Not for ever: where asking brings nothing (a file system that reads nothing ahead), the page is read as before. */
    if(f->patient&&later_on(f)&&f->damaged_now!=index+1u&&!xz_oc_cache_has(f->probe,fileno(f->file),p->offset,p->compressed)){
        const uint32_t now=read_clock_ms();
        if(f->later_page!=index+1u){
            f->later_page=index+1u;f->later_ms=f->later_again_ms=now;
            if(!(f->asked_to&&index>=f->asked_from&&index<f->asked_to))cache_ask(f->file,p->offset,p->compressed); /* xz_oc_ask has not */
        }else if((uint32_t)(now-f->later_again_ms)>=XZ_OC_LATER_AGAIN_MS){f->later_again_ms=now;cache_ask(f->file,p->offset,p->compressed);}
        if((uint32_t)(now-f->later_ms)<XZ_OC_LATER_MS)return -2;
        later_missed(f);
    }else if(f->later_page==index+1u&&later_on(f)){
        /* Asked for later and read now: has the asking brought it? */
        if(xz_oc_cache_has(f->probe,fileno(f->file),p->offset,p->compressed))later_came(f);
        else if((uint32_t)(read_clock_ms()-f->later_ms)>=XZ_OC_LATER_SLOW_MS)later_missed(f);
    }
    f->later_page=0;
    if(f->note){f->noted=1;f->note(f->note_context,1);}
    const uint32_t before=read_clock_ms();
    if(p->offset>LONG_MAX||fseek(f->file,(long)p->offset,SEEK_SET)||fread(f->compressed,1,p->compressed,f->file)!=p->compressed)return -1;
    f->stick_ms+=read_clock_ms()-before;f->stick_bytes+=p->compressed;
    if(!f->ram.mapping)page_release(f,p); /* a RAM copy has no second copy */
    }
    size_t n;
    if(f->note){f->noted=1;f->note(f->note_context,2);}
    if(f->codec>=3){
        if(p->compressed<42||memcmp(f->compressed,"fLaC",4)||(f->compressed[4]&127)!=0||
           f->compressed[5]!=0||f->compressed[6]!=0||f->compressed[7]!=34)return XZ_OC_DAMAGED;
        f->arena_used=0;
        drflac_allocation_callbacks room={f,decoder_take,NULL,decoder_give};
        drflac *decoder=drflac_open_memory(f->compressed,p->compressed,&room);
        if(!decoder)return XZ_OC_DAMAGED;
        uint64_t frames=p->bytes/4;
        int valid=decoder->sampleRate==f->sample_rate&&decoder->channels==2&&decoder->bitsPerSample==16&&
                  decoder->totalPCMFrameCount==frames;
        uint64_t got=0;
        while(valid&&got<frames){ /* a FLAC frame at a time, about: the worker's deck may jump in the meantime */
            if(f->poll)f->poll(f->poll_context);
            const uint64_t left=frames-got,n4=left<4096u?left:4096u,now=drflac_read_pcm_frames_s16(decoder,n4,(int16_t *)raw+got*2);
            got+=now;if(now!=n4)break;
        }
        int16_t extra[2];
        if(got!=frames||drflac_read_pcm_frames_s16(decoder,1,extra))valid=0;
        drflac_close(decoder);if(!valid)return XZ_OC_DAMAGED;
        n=(size_t)frames*4;
#if !((defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__) || defined(_WIN32))
        for(size_t i=0;i<n/2;i++){uint16_t sample=(uint16_t)((int16_t *)raw)[i];raw[i*2]=(unsigned char)sample;raw[i*2+1]=(unsigned char)(sample>>8);}
#endif
    }else n=tinfl_decompress_mem_to_mem(raw,XZ_OC_PAGE,f->compressed,p->compressed,TINFL_FLAG_PARSE_ZLIB_HEADER);
    if(n!=p->bytes)return XZ_OC_DAMAGED;
#if defined(DR_FLAC_NO_CRC)
#error the frame checksums are all that a page read in a hurry is held to
#endif
    /* Bytes out of memory (xz_oc_hold) are held to the page's SHA-256 the first time they are decoded, in a hurry or not, and
       not again: they do not change there. */
    if(f->from_hold?!(f->proven[index>>3]>>(index&7u)&1u):!(f->hurry&&f->codec>=3&&!f->live)){
        if(f->note){f->noted=1;f->note(f->note_context,3);}
        SHA256_CTX c;sha256_init(&c);
        for(size_t at=0;at<n;at+=16384u){if(f->poll)f->poll(f->poll_context);sha256_update(&c,raw+at,n-at<16384u?n-at:16384u);}
        sha256_final(&c,sum);if(memcmp(sum,p->sha,32))return XZ_OC_DAMAGED;
        if(f->from_hold)f->proven[index>>3]|=(unsigned char)(1u<<(index&7u));
    }
    f->cached_page[slot]=index;f->age[slot]=++f->clock;return (int)slot;
}
/* A read that failed or came back wrong is done once more: the page was dropped from the kernel's cache, so the stick is
   asked again. One such read used to end the stems of the track. */
static int page_read_once_more(struct xz_oc_file *f,uint32_t index);
static int page_read(struct xz_oc_file *f,uint32_t index){
    const int slot=page_read_once_more(f,index);
    if(f->noted){f->noted=0;f->note(f->note_context,0);}
    return slot;
}
static int page_read_once_more(struct xz_oc_file *f,uint32_t index){
    int slot=page_look(f,index);
    if(slot==XZ_OC_DAMAGED&&f->from_hold){hold_drop_page(f,index);slot=page_look(f,index);} /* wrong in memory: from the stick */
    if((slot!=-1&&slot!=XZ_OC_DAMAGED)||f->live||index>=f->page_count)return slot;
    clearerr(f->file);
#if defined(__linux__)
    struct timespec moment={0,20000000};nanosleep(&moment,NULL);
#endif
    const int patient=f->patient;f->patient=0; /* the second read says whether the page is damaged: it is waited for */
    slot=page_look(f,index);f->patient=patient;
    /* Damaged: whoever asks for this page next (the reader that silences it) gets the same answer at once. */
    f->damaged_now=slot==XZ_OC_DAMAGED?index+1u:0u;
    return slot;
}
static void ask_pages(struct xz_oc_file *f,uint32_t from,uint32_t to){
    cache_ask(f->file,f->pages[from].offset,f->pages[to-1].offset+f->pages[to-1].compressed-f->pages[from].offset);
}
void xz_oc_ask(struct xz_oc_file *f,int64_t first,size_t frames){
    if(!f||!f->file||f->live||f->ram.mapping||!frames||!f->page_count)return;
    if(first<0){if((uint64_t)-first>=frames)return;frames-=(size_t)-first;first=0;}
    const uint64_t page=XZ_OC_PAGE/4u,low=(uint64_t)first/page,high=((uint64_t)first+frames-1)/page+1;
    if(low>=f->page_count)return;
    uint32_t from=(uint32_t)low,to=high<f->page_count?(uint32_t)high:f->page_count;
    if(to-from>XZ_OC_ASK_PAGES)to=from+XZ_OC_ASK_PAGES;
    if(f->asked_to&&from<=f->asked_to&&to>=f->asked_from){ /* beside or over what was asked for: only what is missing at its ends */
        if(from<f->asked_from){ask_pages(f,from,f->asked_from);f->asked_from=from;}
        if(to>f->asked_to){ask_pages(f,f->asked_to,to);f->asked_to=to;}
    }else{f->asked_from=from;f->asked_to=to;ask_pages(f,from,to);}
}
int xz_oc_verify(struct xz_oc_file *f){
    if(!f||!f->file)return -1;
    SHA256_CTX ctx;unsigned char sum[32];sha256_init(&ctx);
    for(uint32_t i=0;i<f->page_count;i++){
        int slot=page_read(f,i);if(slot<0)return -1;
        sha256_update(&ctx,f->raw+(size_t)slot*XZ_OC_PAGE,f->pages[i].bytes);
    }
    sha256_final(&ctx,sum);return f->has_pcm_sha&&memcmp(sum,f->pcm_sha,32)?-1:0;
}
int xz_oc_read(struct xz_oc_file *f,int64_t first,size_t count,int16_t *out){
    if(!f||!out||count>96000*4)return -1;
    uint64_t total_frames=f->bytes/4;
    for(size_t done=0;done<count;){
        if(first>INT64_MAX-(int64_t)done){out[done*2]=out[done*2+1]=0;done++;continue;}
        int64_t at=first+(int64_t)done;
        if(at<0||(uint64_t)at>=total_frames){out[done*2]=out[done*2+1]=0;done++;continue;}
        uint64_t byte=(uint64_t)at*4;uint32_t page=(uint32_t)(byte/XZ_OC_PAGE);size_t offset=(size_t)(byte%XZ_OC_PAGE);
        int slot=page_read(f,page);if(slot<0)return slot==-2?1:slot;
        if(offset>=f->pages[page].bytes||f->pages[page].bytes>XZ_OC_PAGE)return -1;
        size_t n=(f->pages[page].bytes-offset)/4;if(!n)return -1;
        if(n>count-done)n=count-done;
#if (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__) || defined(_WIN32)
        memcpy(out+done*2,f->raw+(size_t)slot*XZ_OC_PAGE+offset,n*4);
#else
        for(size_t i=0;i<n*2;i++){unsigned char *p=f->raw+(size_t)slot*XZ_OC_PAGE+offset+i*2;out[done*2+i]=(int16_t)((unsigned)p[0]|(unsigned)p[1]<<8);}
#endif
        done+=n;
    }return 0;
}
/* A RAM copy is unmapped, emptied and only then closed, so its pages return whatever still names the file. */
static void close_file(struct xz_oc_file *f){
    int copied=f->ram.mapping!=NULL;
    xz_oc_hold_over(f);xz_oc_near_over(f);
    if(copied&&xz_ram_file_unpin)xz_ram_file_unpin(&f->ram);
    if(f->file){
#if defined(__linux__)
        if(copied&&ftruncate(fileno(f->file),0)){}
#endif
        fclose(f->file);
    }
    free(f->pages);free(f->raw);free(f->compressed);free(f->arena);memset(f,0,sizeof(*f));
}
int xz_oc_assets_pin_supported(void){
#if defined(__linux__)
    return xz_ram_files_pin!=NULL;
#else
    return 0;
#endif
}
int xz_oc_assets_pin_polled(struct xz_oc_assets *a,int (*poll)(void *),void *context){
#if defined(__linux__)
    if(xz_ram_pin_set_poll)xz_ram_pin_set_poll(poll,context);
    int result=xz_oc_assets_pin(a);
    if(xz_ram_pin_set_poll)xz_ram_pin_set_poll(NULL,NULL);
    return result;
#else
    (void)poll;(void)context;return xz_oc_assets_pin(a);
#endif
}
int xz_oc_assets_pin(struct xz_oc_assets *a){
#if defined(__linux__)
    if(!a||!xz_ram_files_pin)return 0;
    struct xz_oc_file *members[4]={&a->role[0],&a->role[1],&a->role[2],xz_oc_roles(a)==4?&a->role[3]:&a->reference};
    FILE *files[4];struct xz_ram_file_pin pins[4]={{0}};
    for(unsigned i=0;i<4;i++){if(members[i]->ram.mapping)return 1;files[i]=members[i]->file;}
    int result=xz_ram_files_pin(files,pins,4);
    if(result==1)for(unsigned i=0;i<4;i++)members[i]->ram=pins[i];
    return result;
#else
    (void)a;return 0;
#endif
}
void xz_oc_assets_release_audio(struct xz_oc_assets *a){
    if(!a)return;
    xz_oc_source_check_stop(a);
    for(unsigned i=0;i<XZ_OC_MAX_ROLES;i++)close_file(&a->role[i]);
    close_file(&a->reference);
}
size_t xz_oc_assets_ram_bytes(const struct xz_oc_assets *a){
    if(!a)return 0;size_t total=a->reference.ram.bytes;
    for(unsigned i=0;i<XZ_OC_MAX_ROLES;i++)total+=a->role[i].ram.bytes;
    return total;
}
int xz_oc_verify_role(const char *path,uint64_t frames,const char *table_sha,const char *pcm_sha){
    struct xz_oc_file file={0};int rc=-1;
    if(!frames||frames>XZ_OC_MAX_PAGES*(XZ_OC_PAGE/4u)||!pcm_sha||strlen(pcm_sha)!=64)return -1;
    for(unsigned i=0;i<32;i++){
        int hi=hex((unsigned char)pcm_sha[i*2]),lo=hex((unsigned char)pcm_sha[i*2+1]);if(hi<0||lo<0)return -1;
        file.pcm_sha[i]=(unsigned char)(hi*16+lo);
    }file.has_pcm_sha=1;
    if(!open_pgz(path,table_sha,frames,&file))rc=xz_oc_verify(&file);
    close_file(&file);return rc;
}
void xz_oc_close(struct xz_oc_assets *a){if(!a)return;xz_oc_source_check_stop(a);for(unsigned i=0;i<XZ_OC_MAX_ROLES;i++)close_file(a->role+i);for(unsigned i=0;i<3;i++)free(a->wave[i]);close_file(&a->reference);memset(a,0,sizeof(*a));}
struct xz_oc_file *xz_oc_mix_file(struct xz_oc_assets *a,unsigned mask){
    int raw=xz_oc_roles(a)==4;
    switch(mask){case 1:return a->role;case 2:return a->role+1;case 4:return a->role+2;case 7:return raw?NULL:&a->reference;
        case 8:return raw?a->role+3:NULL;default:return NULL;}
}
float xz_oc_mix_gain(const struct xz_oc_assets *a,unsigned mask){
    switch(mask){case 1:return a->gain[0];case 2:return a->gain[1];case 4:return a->gain[2];case 8:return xz_oc_roles(a)==4?a->gain[3]:1;default:return 1;}
}
static void load_wave(const char *path,unsigned char **wave,uint32_t *count){
    FILE *f=fopen(path,XZ_FOPEN_READ_CLOEXEC);if(!f)return;unsigned char h[24];
    if(fread(h,1,12,f)!=12||memcmp(h,"PMAI",4)||be32(h+4)<12||be32(h+8)>4*1024*1024){fclose(f);return;}
    uint32_t total=be32(h+8),offset=be32(h+4);
    while(offset+12<=total){
        if(fseek(f,(long)offset,SEEK_SET)||fread(h,1,12,f)!=12)break;
        uint32_t header=be32(h+4),length=be32(h+8);if(header<12||length<header||length>total-offset)break;
        if(!memcmp(h,"PWV3",4)&&header==24&&fread(h+12,1,12,f)==12&&be32(h+12)==1){
            uint32_t n=be32(h+16);if(n&&n<=length-header&&n<=2000000){
                unsigned char *data=malloc(n);if(data&&fread(data,1,n,f)==n){for(uint32_t i=0;i<n;i++)data[i]&=31;*wave=data;*count=n;}else free(data);
            }break;
        }offset+=length;
    }fclose(f);
}
/* ---- Compact, hash-indexed RAM cache for CDJMODS/index.json ----
 * Parses the multi-MB JSON catalog once per mounted USB into a compact entry table + open-chained
 * hash tables (~460 B/track vs ~1.5-6 MiB of JSON text + jsmn tokens) and discards the raw JSON
 * immediately. Validated by (dev, ino, size, mtime, ctime) on every lookup and explicitly flushed
 * on USB STOP / unmount via xz_oc_index_cache_invalidate(). Worker/control threads only. */
static uint64_t fnv1a_bytes(const void *data, size_t n) {
    const unsigned char *p = data;
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= UINT64_C(1099511628211); }
    return h;
}
struct oc_index_entry {
    uint64_t path_hash;
    uint32_t path_off, path_len;
    uint32_t next_path, next_sha; /* 1-based next entry index in bucket chain, 0 = end */
    char bundle[17];
    uint8_t has_path, bundle_valid;
    uint8_t has_source_sha, source_sha_str_ok, source_sha_bin_ok;
    char source_sha_hex[65];
    unsigned char source_sha_bin[32];
    uint8_t has_source_size;
    double source_size;
    uint8_t indexed, has_sample_rate, pair_files;
    double frames, page_bytes, sample_rate;
    uint8_t role_table_ok[4], role_pcm_ok[4];
    unsigned char role_table_sha[4][32];
    unsigned char role_pcm_sha[4][32];
    unsigned char identity_sha[32];
};
struct oc_index {
    int refcount;
    unsigned stems; /* the catalog's schema: 3 overcue-index/1, 4 xz-raw4-index/1 (RAW4.md) */
    int schema_ok, corrupt_map, any_source_sha;
    struct oc_index_entry *entries;
    uint32_t count;
    char *strings;
    size_t strings_bytes;
    uint32_t *path_buckets;
    uint32_t *sha_buckets;
    uint32_t bucket_mask;
    size_t approx_bytes;
};
static void oc_index_free(struct oc_index *ci) {
    if (!ci) return;
    free(ci->entries);
    free(ci->strings);
    free(ci->path_buckets);
    free(ci->sha_buckets);
    free(ci);
}
static void oc_index_release(struct oc_index *ci) {
    if (!ci) return;
    if (__atomic_sub_fetch(&ci->refcount, 1, __ATOMIC_ACQ_REL) == 0) oc_index_free(ci);
}
/* Keys checked for exact identity agreement when duplicate entries match a track or source hash. */
enum oc_tok_key {
    TOK_BUNDLE, TOK_FRAMES, TOK_THREE_PART, TOK_PAGE_BYTES, TOK_SAMPLE_RATE, TOK_SOURCE_SHA256,
    TOK_VOCAL_SHA256, TOK_VOCAL_PT_SHA256, TOK_INST_SHA256, TOK_INST_PT_SHA256,
    TOK_DRUMS_SHA256, TOK_DRUMS_PT_SHA256, TOK_HARM_SHA256, TOK_HARM_PT_SHA256,
    TOK_VD_SHA256, TOK_VD_PT_SHA256, TOK_VH_SHA256, TOK_VH_PT_SHA256,
    TOK_FULL_SHA256, TOK_FULL_PT_SHA256,
    TOK_BASS_SHA256, TOK_BASS_PT_SHA256, /* raw sets; their "instrumental" is the track without vocal, drums and bass */
    TOK_IDENTITY_COUNT,
    TOK_FILE_PATH = TOK_IDENTITY_COUNT, TOK_SOURCE_SIZE,
    TOK_TOTAL_COUNT
};
static int match_entry_key(const char *s, size_t len) {
    switch (len) {
    case 6:
        if (!memcmp(s, "bundle", 6)) return TOK_BUNDLE;
        if (!memcmp(s, "frames", 6)) return TOK_FRAMES;
        return -1;
    case 9:
        if (!memcmp(s, "file_path", 9)) return TOK_FILE_PATH;
        return -1;
    case 10:
        if (!memcmp(s, "three_part", 10)) return TOK_THREE_PART;
        if (!memcmp(s, "page_bytes", 10)) return TOK_PAGE_BYTES;
        return -1;
    case 11:
        if (!memcmp(s, "sample_rate", 11)) return TOK_SAMPLE_RATE;
        if (!memcmp(s, "bass_sha256", 11)) return TOK_BASS_SHA256;
        if (!memcmp(s, "source_size", 11)) return TOK_SOURCE_SIZE;
        return -1;
    case 12:
        if (!memcmp(s, "vocal_sha256", 12)) return TOK_VOCAL_SHA256;
        if (!memcmp(s, "drums_sha256", 12)) return TOK_DRUMS_SHA256;
        return -1;
    case 13:
        if (!memcmp(s, "source_sha256", 13)) return TOK_SOURCE_SHA256;
        return -1;
    case 15:
        if (!memcmp(s, "full_mix_sha256", 15)) return TOK_FULL_SHA256;
        return -1;
    case 16:
        if (!memcmp(s, "harmonics_sha256", 16)) return TOK_HARM_SHA256;
        return -1;
    case 19:
        if (!memcmp(s, "instrumental_sha256", 19)) return TOK_INST_SHA256;
        if (!memcmp(s, "vocals_drums_sha256", 19)) return TOK_VD_SHA256;
        return -1;
    case 22:
        if (!memcmp(s, "bass_page_table_sha256", 22)) return TOK_BASS_PT_SHA256;
        return -1;
    case 23:
        if (!memcmp(s, "vocal_page_table_sha256", 23)) return TOK_VOCAL_PT_SHA256;
        if (!memcmp(s, "drums_page_table_sha256", 23)) return TOK_DRUMS_PT_SHA256;
        if (!memcmp(s, "vocals_harmonics_sha256", 23)) return TOK_VH_SHA256;
        return -1;
    case 26:
        if (!memcmp(s, "full_mix_page_table_sha256", 26)) return TOK_FULL_PT_SHA256;
        return -1;
    case 27:
        if (!memcmp(s, "harmonics_page_table_sha256", 27)) return TOK_HARM_PT_SHA256;
        return -1;
    case 30:
        if (!memcmp(s, "instrumental_page_table_sha256", 30)) return TOK_INST_PT_SHA256;
        if (!memcmp(s, "vocals_drums_page_table_sha256", 30)) return TOK_VD_PT_SHA256;
        return -1;
    case 34:
        if (!memcmp(s, "vocals_harmonics_page_table_sha256", 34)) return TOK_VH_PT_SHA256;
        return -1;
    default:
        return -1;
    }
}
/* Bound entry-count amplification against crafted empty-object JSON (a real 16 MiB OverCue catalog with
 * SHA-256 fields holds ~22k entries; 65,536 caps worst-case entry table RAM at ~30 MiB instead of 1.25 GiB). */
#define XZ_OC_INDEX_MAX_ENTRIES 65536u
#define XZ_OC_INDEX_MAX_STRINGS (32u * 1024u * 1024u)
static int strings_append(char **buf, size_t *len, size_t *cap, const char *s, size_t slen, uint32_t *off_out) {
    if (slen >= XZ_OC_INDEX_MAX_STRINGS || *len > XZ_OC_INDEX_MAX_STRINGS - slen - 1u) return -1;
    size_t need = *len + slen + 1u;
    if (need > *cap) {
        size_t next_cap = *cap ? *cap * 2u : 4096u;
        while (next_cap < need) {
            if (next_cap >= XZ_OC_INDEX_MAX_STRINGS) { next_cap = XZ_OC_INDEX_MAX_STRINGS; break; }
            next_cap *= 2u;
        }
        if (next_cap < need) return -1;
        char *grown = realloc(*buf, next_cap);
        if (!grown) return -1;
        *buf = grown; *cap = next_cap;
    }
    *off_out = (uint32_t)*len;
    memcpy(*buf + *len, s, slen);
    (*buf)[*len + slen] = 0;
    *len = need;
    return 0;
}
static struct oc_index *oc_index_build(const struct document *d) {
    struct oc_index *ci = calloc(1, sizeof(*ci));
    if (!ci) return NULL;
    ci->refcount = 1;
    int schema = field(d, 0, "schema");
    ci->stems = equal(d, schema, "overcue-index/1") ? 3u : equal(d, schema, "xz-raw4-index/1") ? 4u : 0u;
    ci->schema_ok = ci->stems != 0;
    if (!ci->schema_ok) { ci->approx_bytes = sizeof(*ci); return ci; }
    const char *maps[] = {"tracks", "tracks_onelibrary"};
    int map_tok[2] = {-1, -1};
    uint32_t total = 0;
    for (unsigned m = 0; m < 2; m++) {
        map_tok[m] = field(d, 0, maps[m]);
        if (map_tok[m] < 0) continue;
        if (d->token[map_tok[m]].type != JSMN_OBJECT) { ci->corrupt_map = 1; ci->approx_bytes = sizeof(*ci); return ci; }
        for (int key = map_tok[m] + 1; key < d->count && d->token[key].start < d->token[map_tok[m]].end;) {
            int entry = key + 1;
            if (d->token[key].type != JSMN_STRING || entry >= d->count) { ci->corrupt_map = 1; ci->approx_bytes = sizeof(*ci); return ci; }
            if (d->token[entry].type == JSMN_OBJECT) {
                if (total >= XZ_OC_INDEX_MAX_ENTRIES) { ci->corrupt_map = 1; ci->approx_bytes = sizeof(*ci); return ci; }
                total++;
            }
            key = next(d, entry);
        }
    }
    if (!total) { ci->approx_bytes = sizeof(*ci); return ci; }
    ci->entries = calloc(total, sizeof(*ci->entries));
    if (!ci->entries) { oc_index_free(ci); return NULL; }
    size_t str_cap = 0;
    char value[4096];
    /* The files in the reader's order: drums, harmonics, vocal, full mix; of a raw set drums, inst, vocal, bass. */
    const int raw = ci->stems == 4;
    const int role_pt_keys[4] = {TOK_DRUMS_PT_SHA256, raw ? TOK_INST_PT_SHA256 : TOK_HARM_PT_SHA256, TOK_VOCAL_PT_SHA256,
                                 raw ? TOK_BASS_PT_SHA256 : TOK_FULL_PT_SHA256};
    const int role_pcm_keys[4] = {TOK_DRUMS_SHA256, raw ? TOK_INST_SHA256 : TOK_HARM_SHA256, TOK_VOCAL_SHA256,
                                  raw ? TOK_BASS_SHA256 : TOK_FULL_SHA256};
    for (unsigned m = 0; m < 2; m++) {
        int map = map_tok[m];
        if (map < 0) continue;
        for (int key = map + 1; key < d->count && d->token[key].start < d->token[map].end;) {
            int entry = key + 1;
            if (entry >= d->count) break;
            if (d->token[entry].type == JSMN_OBJECT) {
                int tok[TOK_TOTAL_COUNT];
                for (unsigned k = 0; k < TOK_TOTAL_COUNT; k++) tok[k] = -1;
                for (int t = entry + 1; t < d->count && d->token[t].start < d->token[entry].end;) {
                    int val = t + 1;
                    if (d->token[t].type != JSMN_STRING || val >= d->count) {
                        ci->corrupt_map = 1;
                        break;
                    }
                    int idx = match_entry_key(d->text + d->token[t].start, (size_t)(d->token[t].end - d->token[t].start));
                    if (idx >= 0 && tok[idx] < 0) tok[idx] = val;
                    t = next(d, val);
                }
                struct oc_index_entry *e = &ci->entries[ci->count++];
                e->frames = -1; e->page_bytes = -1; e->sample_rate = -1; e->source_size = -1;
                if (tok[TOK_FILE_PATH] >= 0 && !string(d, tok[TOK_FILE_PATH], value, sizeof(value))) {
                    size_t slen = strlen(value);
                    if (strings_append(&ci->strings, &ci->strings_bytes, &str_cap, value, slen, &e->path_off)) {
                        oc_index_free(ci); return NULL;
                    }
                    e->has_path = 1;
                    e->path_len = (uint32_t)slen;
                    e->path_hash = fnv1a_bytes(value, slen);
                }
                if (tok[TOK_BUNDLE] >= 0 && !string(d, tok[TOK_BUNDLE], value, sizeof(value)) && strlen(value) == 16) {
                    int ok = 1;
                    for (unsigned i = 0; i < 16; i++)
                        if (!((value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f'))) ok = 0;
                    if (ok) { e->bundle_valid = 1; memcpy(e->bundle, value, 17); }
                }
                if (tok[TOK_SOURCE_SHA256] >= 0) {
                    e->has_source_sha = 1;
                    ci->any_source_sha = 1;
                    if (!string(d, tok[TOK_SOURCE_SHA256], e->source_sha_hex, sizeof(e->source_sha_hex))) {
                        e->source_sha_str_ok = 1;
                        if (parse_hex32(e->source_sha_hex, e->source_sha_bin)) e->source_sha_bin_ok = 1;
                    }
                }
                if (tok[TOK_SOURCE_SIZE] >= 0) {
                    e->has_source_size = 1;
                    e->source_size = number(d, tok[TOK_SOURCE_SIZE]);
                }
                if (tok[TOK_FRAMES] >= 0) {
                    e->indexed = 1;
                    e->frames = number(d, tok[TOK_FRAMES]);
                }
                if (tok[TOK_PAGE_BYTES] >= 0) e->page_bytes = number(d, tok[TOK_PAGE_BYTES]);
                if (tok[TOK_SAMPLE_RATE] >= 0) {
                    e->has_sample_rate = 1;
                    e->sample_rate = number(d, tok[TOK_SAMPLE_RATE]);
                }
                e->pair_files = (uint8_t)((tok[TOK_INST_SHA256] >= 0) + (tok[TOK_VD_SHA256] >= 0) + (tok[TOK_VH_SHA256] >= 0));
                for (unsigned r = 0; r < 4; r++) {
                    if (tok[role_pt_keys[r]] >= 0 && !string(d, tok[role_pt_keys[r]], value, sizeof(value)) &&
                        parse_hex32(value, e->role_table_sha[r])) e->role_table_ok[r] = 1;
                    if (tok[role_pcm_keys[r]] >= 0 && !string(d, tok[role_pcm_keys[r]], value, sizeof(value)) &&
                        parse_hex32(value, e->role_pcm_sha[r])) e->role_pcm_ok[r] = 1;
                }
                SHA256_CTX idctx;
                sha256_init(&idctx);
                for (unsigned k = 0; k < TOK_IDENTITY_COUNT; k++) {
                    unsigned char hdr[5] = {0};
                    if (tok[k] >= 0) {
                        uint32_t tlen = (uint32_t)(d->token[tok[k]].end - d->token[tok[k]].start);
                        hdr[0] = 1;
                        hdr[1] = (unsigned char)(tlen >> 24); hdr[2] = (unsigned char)(tlen >> 16);
                        hdr[3] = (unsigned char)(tlen >> 8);  hdr[4] = (unsigned char)tlen;
                        sha256_update(&idctx, hdr, 5);
                        sha256_update(&idctx, (const unsigned char *)d->text + d->token[tok[k]].start, tlen);
                    } else {
                        sha256_update(&idctx, hdr, 5);
                    }
                }
                sha256_final(&idctx, e->identity_sha);
            }
            key = next(d, entry);
        }
    }
    uint32_t buckets = 16;
    while (buckets < ci->count * 2u && buckets < (1u << 20)) buckets <<= 1;
    ci->path_buckets = calloc(buckets, sizeof(*ci->path_buckets));
    ci->sha_buckets = calloc(buckets, sizeof(*ci->sha_buckets));
    if (!ci->path_buckets || !ci->sha_buckets) { oc_index_free(ci); return NULL; }
    ci->bucket_mask = buckets - 1u;
    /* Insert in reverse so bucket chains traverse in forward 0 .. count-1 document order,
     * preserving exact duplicate-entry precedence across tracks and tracks_onelibrary. */
    for (uint32_t i = ci->count; i-- > 0;) {
        struct oc_index_entry *e = &ci->entries[i];
        if (e->has_path) {
            uint32_t b = (uint32_t)(e->path_hash & ci->bucket_mask);
            e->next_path = ci->path_buckets[b];
            ci->path_buckets[b] = i + 1u;
        }
        if (e->source_sha_bin_ok) {
            uint32_t b = (uint32_t)(fnv1a_bytes(e->source_sha_bin, 32) & ci->bucket_mask);
            e->next_sha = ci->sha_buckets[b];
            ci->sha_buckets[b] = i + 1u;
        }
    }
    ci->approx_bytes = sizeof(*ci) + (size_t)ci->count * sizeof(*ci->entries) + ci->strings_bytes +
                       (size_t)buckets * 2u * sizeof(uint32_t);
    return ci;
}
static int oc_index_find_entry(const struct oc_index *ci, const char *track, const unsigned char *source_sha, char bundle[17]) {
    if (!ci || ci->corrupt_map) return -2;
    if (!ci->count) return -1;
    int found = -1;
    if (!source_sha) {
        if (!ci->path_buckets || !track) return -1;
        size_t tlen = strlen(track);
        uint64_t h = fnv1a_bytes(track, tlen);
        for (uint32_t link = ci->path_buckets[h & ci->bucket_mask]; link; link = ci->entries[link - 1u].next_path) {
            uint32_t idx = link - 1u;
            const struct oc_index_entry *e = &ci->entries[idx];
            if (e->path_hash == h && e->path_len == tlen && !memcmp(ci->strings + e->path_off, track, tlen)) {
                if (!e->bundle_valid) return -2;
                if (found >= 0 && memcmp(ci->entries[found].identity_sha, e->identity_sha, 32)) return -2;
                found = (int)idx;
                memcpy(bundle, e->bundle, 17);
            }
        }
        return found;
    }
    if (!ci->sha_buckets) return -1;
    uint64_t sh = fnv1a_bytes(source_sha, 32);
    for (uint32_t link = ci->sha_buckets[sh & ci->bucket_mask]; link; link = ci->entries[link - 1u].next_sha) {
        uint32_t idx = link - 1u;
        const struct oc_index_entry *e = &ci->entries[idx];
        if (e->source_sha_bin_ok && !memcmp(e->source_sha_bin, source_sha, 32)) {
            if (!e->bundle_valid) return -2;
            if (found >= 0 && memcmp(ci->entries[found].identity_sha, e->identity_sha, 32)) return -2;
            found = (int)idx;
            memcpy(bundle, e->bundle, 17);
        }
    }
    return found;
}
/* 1 when index.json contains at least one entry with source_sha256 whose optional source_size does not rule
 * out `source` (missing source_size stays eligible). Avoids hashing 50-100 MB audio files when no indexed
 * entry can possibly match by content hash. */
static int oc_index_may_match_hash(const struct oc_index *ci, const char *source) {
    if (!ci) return 0;
    if (ci->corrupt_map) return 1;
    if (!ci->any_source_sha) return 0;
    int have_size = 0;
    double file_size = 0;
#if defined(__linux__)
    struct stat st;
    if (source && stat(source, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 0) {
        have_size = 1;
        file_size = (double)st.st_size;
    }
#else
    (void)source;
#endif
    for (uint32_t i = 0; i < ci->count; i++) {
        const struct oc_index_entry *e = &ci->entries[i];
        if (e->has_source_sha) {
            if (!have_size || !e->has_source_size || e->source_size < 0 || e->source_size == file_size) return 1;
        }
    }
    return 0;
}
static int oc_index_source_entry(const struct oc_index *ci, const char *track, const char *source, char bundle[17],
                                 const struct xz_oc_open_options *o, int *by_path) {
    int entry = oc_index_find_entry(ci, track, NULL, bundle);
    if (by_path) *by_path = entry >= 0;
    if (entry != -1) return entry;
    if (!oc_index_may_match_hash(ci, source)) return -1;
    /* Exporters can assign another ID/path to an identical source. Resolve only
     * by its complete bytes, on the worker, without trusting names or metadata. */
    unsigned char sum[32];
    return file_hash(source, sum, o) ? oc_index_find_entry(ci, track, sum, bundle) : -1;
}
#if defined(__linux__)
#define XZ_OC_INDEX_CACHE_CAP 8u /* four sticks (two hubs), each with an OverCue and a raw catalog */
struct index_cache_slot {
    int valid;
    dev_t dev;
    ino_t ino;
    off_t size;
    time_t mtime_s, ctime_s;
    long mtime_ns, ctime_ns;
    uint64_t used;
    char path[4096];
    struct oc_index *index;
};
static struct index_cache_slot index_cache[XZ_OC_INDEX_CACHE_CAP];
static uint64_t index_cache_clock, index_cache_gen;
static uint64_t index_cache_hits, index_cache_misses, index_cache_invalidations;
#if defined(__GLIBC__)
static pthread_mutex_t index_cache_lock = XZ_MUTEX_INITIALIZER;
#define INDEX_CACHE_LOCK() pthread_mutex_lock(&index_cache_lock)
#define INDEX_CACHE_UNLOCK() pthread_mutex_unlock(&index_cache_lock)
#else
#define INDEX_CACHE_LOCK() ((void)0)
#define INDEX_CACHE_UNLOCK() ((void)0)
#endif
static void index_cache_evict_path(const char *path) {
    struct oc_index *drop[XZ_OC_INDEX_CACHE_CAP] = {0};
    unsigned dropped = 0;
    INDEX_CACHE_LOCK();
    for (unsigned i = 0; i < XZ_OC_INDEX_CACHE_CAP; i++) {
        if (index_cache[i].valid && !strcmp(index_cache[i].path, path)) {
            drop[dropped++] = index_cache[i].index;
            index_cache[i].valid = 0;
            index_cache[i].index = NULL;
        }
    }
    INDEX_CACHE_UNLOCK();
    for (unsigned i = 0; i < dropped; i++) oc_index_release(drop[i]);
}
static struct oc_index *index_cache_find(const char *path, const struct stat *st) {
    struct oc_index *hit = NULL;
    INDEX_CACHE_LOCK();
    for (unsigned i = 0; i < XZ_OC_INDEX_CACHE_CAP && !hit; i++) {
        struct index_cache_slot *s = &index_cache[i];
        if (s->valid && s->dev == st->st_dev && s->ino == st->st_ino && s->size == st->st_size &&
            s->mtime_s == st->st_mtim.tv_sec && s->mtime_ns == st->st_mtim.tv_nsec &&
            s->ctime_s == st->st_ctim.tv_sec && s->ctime_ns == st->st_ctim.tv_nsec &&
            !strcmp(s->path, path)) {
            s->used = ++index_cache_clock;
            index_cache_hits++;
            hit = s->index;
            __atomic_add_fetch(&hit->refcount, 1, __ATOMIC_RELAXED);
        }
    }
    INDEX_CACHE_UNLOCK();
    return hit;
}
/* One worker parses at a time: the two decks' workers ask for the same catalog at the same moment after a load, and
 * the second takes what the first read. Stem workers only; nothing that must not wait asks for a catalog. */
#if defined(__GLIBC__)
static pthread_mutex_t index_parse_lock = XZ_MUTEX_INITIALIZER;
#define INDEX_PARSE_LOCK() pthread_mutex_lock(&index_parse_lock)
#define INDEX_PARSE_UNLOCK() pthread_mutex_unlock(&index_parse_lock)
#else
#define INDEX_PARSE_LOCK() ((void)0)
#define INDEX_PARSE_UNLOCK() ((void)0)
#endif
static struct oc_index *oc_index_parse(const char *path);
static struct oc_index *oc_index_acquire(const char *path) {
    if (!path || strlen(path) >= sizeof(index_cache[0].path)) return NULL;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        /* Missing or unmounted: evict any cached slot for this path immediately. */
        index_cache_evict_path(path);
        return NULL;
    }
    struct oc_index *ci = index_cache_find(path, &st);
    if (ci) return ci;
    INDEX_PARSE_LOCK();
    ci = index_cache_find(path, &st);
    if (!ci) ci = oc_index_parse(path);
    INDEX_PARSE_UNLOCK();
    return ci;
}
static struct oc_index *oc_index_parse(const char *path) {
    INDEX_CACHE_LOCK();
    uint64_t gen = index_cache_gen;
    index_cache_misses++;
    INDEX_CACHE_UNLOCK();
    /* Parse completely outside the lock so concurrent lookups or invalidations never block on USB I/O.
     * Stamp metadata from fstat() on the actual opened descriptor and evict any stale cached slot if the
     * new file is corrupt, truncated, oversized, or fails to parse. */
    struct document doc = {0};
    struct stat opened_st;
    if (document_open_stat(path, &doc, &opened_st)) {
        document_close(&doc);
        index_cache_evict_path(path);
        return NULL;
    }
    struct oc_index *ci = oc_index_build(&doc);
    document_close(&doc);
    if (!ci) {
        index_cache_evict_path(path);
        return NULL;
    }
    struct oc_index *drop = NULL;
    INDEX_CACHE_LOCK();
    if (index_cache_gen == gen) {
        int existing = -1, empty = -1;
        unsigned lru = 0;
        for (unsigned i = 0; i < XZ_OC_INDEX_CACHE_CAP; i++) {
            if (index_cache[i].valid) {
                if (!strcmp(index_cache[i].path, path)) { existing = (int)i; break; }
                if (index_cache[i].used < index_cache[lru].used) lru = i;
            } else if (empty < 0) {
                empty = (int)i;
            }
        }
        unsigned slot = existing >= 0 ? (unsigned)existing : empty >= 0 ? (unsigned)empty : lru;
        struct index_cache_slot *s = &index_cache[slot];
        drop = s->valid ? s->index : NULL;
        s->valid = 1;
        s->dev = opened_st.st_dev; s->ino = opened_st.st_ino; s->size = opened_st.st_size;
        s->mtime_s = opened_st.st_mtim.tv_sec; s->mtime_ns = opened_st.st_mtim.tv_nsec;
        s->ctime_s = opened_st.st_ctim.tv_sec; s->ctime_ns = opened_st.st_ctim.tv_nsec;
        s->used = ++index_cache_clock;
        strcpy(s->path, path);
        s->index = ci;
        __atomic_add_fetch(&ci->refcount, 1, __ATOMIC_RELAXED);
    }
    INDEX_CACHE_UNLOCK();
    oc_index_release(drop);
    return ci;
}
void xz_oc_index_cache_invalidate(const char *prefix) {
    size_t plen = prefix ? strlen(prefix) : 0;
    struct oc_index *drop[XZ_OC_INDEX_CACHE_CAP] = {0};
    unsigned dropped = 0;
    INDEX_CACHE_LOCK();
    index_cache_gen++;
    index_cache_invalidations++;
    for (unsigned i = 0; i < XZ_OC_INDEX_CACHE_CAP; i++) {
        if (index_cache[i].valid && (!plen || xz_usb_on_stick(index_cache[i].path, prefix))) {
            drop[dropped++] = index_cache[i].index;
            index_cache[i].valid = 0;
            index_cache[i].index = NULL;
        }
    }
    INDEX_CACHE_UNLOCK();
    for (unsigned i = 0; i < dropped; i++) oc_index_release(drop[i]);
    hash_cache_invalidate(prefix);
}
void xz_oc_index_cache_stats(struct xz_oc_index_cache_stats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    INDEX_CACHE_LOCK();
    out->hits = index_cache_hits;
    out->misses = index_cache_misses;
    out->invalidations = index_cache_invalidations;
    for (unsigned i = 0; i < XZ_OC_INDEX_CACHE_CAP; i++) {
        if (index_cache[i].valid && index_cache[i].index) {
            out->slots_used++;
            out->entries += index_cache[i].index->count;
            out->bytes += index_cache[i].index->approx_bytes;
        }
    }
    INDEX_CACHE_UNLOCK();
}
#else
static struct oc_index *oc_index_acquire(const char *path) {
    struct document doc = {0};
    if (document_open(path, &doc)) { document_close(&doc); return NULL; }
    struct oc_index *ci = oc_index_build(&doc);
    document_close(&doc);
    return ci;
}
void xz_oc_index_cache_invalidate(const char *prefix) { (void)prefix; }
void xz_oc_index_cache_stats(struct xz_oc_index_cache_stats *out) { if (out) memset(out, 0, sizeof(*out)); }
#endif
/* A catalog that gives the source's size settles most wrong files without reading them. */
static int source_size_agrees(const struct oc_index_entry *e,const char *source){
#if defined(__linux__)
    struct stat st;
    return !e->has_source_size||e->source_size<0||stat(source,&st)||(double)st.st_size==e->source_size;
#else
    (void)e;(void)source;return 1;
#endif
}
/* The stick's root ("/media/usb1/sdb1") and the track's path on it ("/Contents/..."). -1: not a track of a library. */
static int split_source(const char *source,char root[4096],char track[4096]){
    if(!source||strlen(source)>=4096)return -1;
    strcpy(root,source);for(char *p=root;*p;p++)if(*p=='\\')*p='/';
    char *relative=strstr(root,"/Contents/");if(!relative)return -1;
    strcpy(track,relative);*relative=0;return 0;
}
/* ---- raw four-stem sets (RAW4.md) ---- */
#define RAW4_FOLDER "XZ_STEMS"
static const char *const raw4_files[4]={"drums","inst","vocal","bass"};
static struct oc_index *raw4_catalog(const char *root){
    char path[4096];
    struct oc_index *index=path_join(path,root,RAW4_FOLDER "/index.json")?NULL:oc_index_acquire(path);
    if(index&&(!index->schema_ok||index->stems!=4)){oc_index_release(index);index=NULL;}
    return index;
}
/* The entry of a raw set for this track, below 0 none. by_hash 0: only by its path, no read of the track. 1: by its
   content, for a track no path names (the caller has looked by path); the hash is shared with the OverCue lookup. */
static int raw4_entry(const struct oc_index *index,const char *track,const char *source,int by_hash,char bundle[17],
                      const struct xz_oc_open_options *o){
    if(!by_hash)return oc_index_find_entry(index,track,NULL,bundle);
    unsigned char sum[32];
    if(!oc_index_may_match_hash(index,source)||!file_hash(source,sum,o))return -1;
    return oc_index_find_entry(index,track,sum,bundle);
}
/* 0 opened; 1 no raw set names the track; 2 the stick has no raw catalog; -1 a set names it and cannot be used (error
   says why). */
static int raw4_open(const char *source,struct xz_oc_assets *a,char *error,size_t capacity,const struct xz_oc_open_options *options,int by_hash,int metadata,char resolved[4096]){
    char root[4096],track[4096],bundle[17]="",folder[4096],path[4096];int rc=-1;
    if(split_source(source,root,track))return 1;
    struct oc_index *index=raw4_catalog(root);
    if(!index)return 2;
    int found=raw4_entry(index,track,source,by_hash,bundle,options);
    if(found<0){oc_index_release(index);return found==-1?1:-1;}
    const struct oc_index_entry *e=&index->entries[found];
    snprintf(error,capacity,"Four-stem set is missing or invalid");
    if(!e->indexed||e->frames<1||e->frames>XZ_OC_MAX_PAGES*(XZ_OC_PAGE/4u)||e->frames!=floor(e->frames)||e->page_bytes!=XZ_OC_PAGE||
       !e->has_sample_rate||snprintf(folder,sizeof folder,"%s/" RAW4_FOLDER "/%s",root,bundle)>=(int)sizeof folder)goto done;
    a->roles=4;a->frames=(uint64_t)e->frames;
    /* The track's own identity, as for an OverCue set: its size settles most wrong files; its SHA-256 is compared now,
       or once the stick is idle for a track its path names (source_hash_pending). */
    if(!e->source_sha_bin_ok||!source_size_agrees(e,source)){
        snprintf(error,capacity,"The four stems do not match this source file");goto done;
    }
    memcpy(a->source_sha,e->source_sha_bin,32);
    int cached=0,defer=options&&options->defer_source_hash&&!by_hash?source_hash_check_or_defer(source,e->source_sha_hex,&cached):0;
    if(defer>0){a->source_hash_verified=(unsigned)cached;a->source_hash_pending=!cached;}
    else if(!defer&&file_hash_matches(source,e->source_sha_hex,options))a->source_hash_verified=1;
    else{snprintf(error,capacity,"The four stems do not match this source file");goto done;}
    for(unsigned i=0;i<4;i++){
        struct xz_oc_file *file=&a->role[i];
        if(!e->role_table_ok[i]||!e->role_pcm_ok[i])goto done;
        memcpy(file->pcm_sha,e->role_pcm_sha[i],32);file->has_pcm_sha=1;a->gain[i]=1;
        if(snprintf(path,sizeof path,"%s/stem-%s.s16le.pgz",folder,raw4_files[i])>=(int)sizeof path||
           open_pgz_digest_mode(path,e->role_table_sha[i],a->frames,file,metadata)||file->codec<3||file->sample_rate!=e->sample_rate)goto done;
    }
    a->sample_rate=a->role[0].sample_rate;
    const char *const waves[3]={"drums","harmonics","vocal"}; /* the three layers screens draw: harmonics is inst with bass */
    if(!metadata)for(unsigned i=0;i<3;i++)
        if(snprintf(path,sizeof path,"%s/stems-%s-waveform.EXT",folder,waves[i])<(int)sizeof path)load_wave(path,&a->wave[i],&a->wave_count[i]);
    if(resolved)strcpy(resolved,folder);
    error[0]=0;rc=0;
done:
    oc_index_release(index);if(rc)xz_oc_close(a);return rc;
}
/* The folder of the raw set that names the track; 0 written, 1 no such set, 2 the stick has no raw catalog. */
static int raw4_bundle(const char *source,char *folder,size_t capacity,const struct xz_oc_open_options *options,int by_hash){
    char root[4096],track[4096],bundle[17]="";int rc=1;
    if(split_source(source,root,track))return 2;
    struct oc_index *index=raw4_catalog(root);
    if(!index)return 2;
    if(raw4_entry(index,track,source,by_hash,bundle,options)>=0&&
       snprintf(folder,capacity,"%s/" RAW4_FOLDER "/%s",root,bundle)<(int)capacity)rc=0;
    oc_index_release(index);return rc;
}
static int overcue_listed(const char *source){
    char path[4096],root[4096],track[4096],bundle[17]="";
    if(split_source(source,root,track))return 0;
    struct oc_index *index=path_join(path,root,"CDJMODS/index.json")?NULL:oc_index_acquire(path);
    /* -2 (an entry for this path that cannot be used) counts: such a binding is never bypassed. */
    int listed=index&&index->schema_ok&&index->stems==3&&oc_index_find_entry(index,track,NULL,bundle)!=-1;
    oc_index_release(index);return listed;
}
static int overcue_open(const char *source,struct xz_oc_assets *a,char *error,size_t capacity,const struct xz_oc_open_options *options,int metadata,char resolved[4096]);
int xz_oc_open(const char *source,struct xz_oc_assets *a,char *error,size_t capacity){return xz_oc_open_with(source,a,error,capacity,NULL);}
static int oc_open_mode(const char *source,struct xz_oc_assets *a,char *error,size_t capacity,const struct xz_oc_open_options *options,int metadata,char resolved[4096]){
    memset(a,0,sizeof(*a));
    char why[160]="";
    int raw=raw4_open(source,a,why,sizeof why,options,0,metadata,resolved);
    if(!raw){error[0]=0;return 0;}
    /* No raw set by its path. One found by content comes after an OverCue set that names the path: that one needs no hash. */
    if(raw==1&&!overcue_listed(source)&&!hash_cancelled(options)&&!(raw=raw4_open(source,a,why,sizeof why,options,1,metadata,resolved))){error[0]=0;return 0;}
    int rc=overcue_open(source,a,error,capacity,options,metadata,resolved);
    if(rc&&raw<0&&why[0])snprintf(error,capacity,"%s",why);
    return rc;
}
static int overcue_open(const char *source,struct xz_oc_assets *a,char *error,size_t capacity,const struct xz_oc_open_options *options,int metadata,char resolved[4096]){
    struct oc_index *index=NULL;struct document manifest={0};char path[4096],root[4096],bundle[32]="",value[4096],expected[65];int rc=-1;
    memset(a,0,sizeof(*a));snprintf(error,capacity,"Overcue cache is missing or invalid");
    if(strlen(source)>=sizeof(root))goto done;strcpy(root,source);for(char *p=root;*p;p++)if(*p=='\\')*p='/';
    char *relative=strstr(root,"/Contents/");if(!relative)goto done;char track[4096];strcpy(track,relative);*relative=0;
    if(path_join(path,root,"CDJMODS/index.json")||!(index=oc_index_acquire(path)))goto done;
    if(!index->schema_ok||index->stems!=3)goto done;
    int by_path=0,entry_idx=oc_index_source_entry(index,track,source,bundle,options,&by_path);if(entry_idx<0)goto done;
    const struct oc_index_entry *ie=&index->entries[entry_idx];
    char folder[4096];if(snprintf(folder,sizeof(folder),"%s/CDJMODS/stems/%s",root,bundle)>=(int)sizeof(folder))goto done;
    if(path_join(path,folder,"overcue-manifest.json"))goto done;
    int has_manifest=!document_open(path,&manifest);
    int indexed=ie->indexed;
    if(!indexed&&(!has_manifest||!equal(&manifest,field(&manifest,0,"schema"),"overcue-stems/4")))goto done;
    int runtime=field(&manifest,0,"runtime"),src=field(&manifest,0,"source"),roles=field(&manifest,0,"roles");
    double frames=indexed?ie->frames:number(&manifest,field(&manifest,runtime,"frames"));
    if(frames<1||frames>XZ_OC_MAX_PAGES*(XZ_OC_PAGE/4u)||frames!=floor(frames))goto done;
    if(indexed){
        if(ie->page_bytes!=XZ_OC_PAGE)goto done;
    }else if((number(&manifest,field(&manifest,runtime,"sample_rate"))!=XZ_OC_RATE&&number(&manifest,field(&manifest,runtime,"sample_rate"))!=44100)||number(&manifest,field(&manifest,runtime,"channels"))!=2||
             !equal(&manifest,field(&manifest,runtime,"format"),"s16le"))goto done;
    a->frames=(uint64_t)frames;
    int has_source_digest=ie->has_source_sha,manifest_digest=field(&manifest,src,"sha256");
    if(has_source_digest||manifest_digest>=0||!indexed){
        if((has_source_digest?(!ie->source_sha_str_ok||(strcpy(expected,ie->source_sha_hex),0)):
             string(&manifest,manifest_digest,expected,sizeof(expected)))||!parse_hex32(expected,a->source_sha)||
           !source_size_agrees(ie,source)){
            snprintf(error,capacity,"Overcue stems do not match this source file");goto done;
        }
        int deferred_verified=0,defer_rc=(options&&options->defer_source_hash&&by_path)
            ?source_hash_check_or_defer(source,expected,&deferred_verified):0;
        if(defer_rc<0){snprintf(error,capacity,"Overcue stems do not match this source file");goto done;}
        if(defer_rc>0){
            if(deferred_verified)a->source_hash_verified=1;
            else a->source_hash_pending=1;
        }else if(file_hash_matches(source,expected,options))a->source_hash_verified=1;
        else{snprintf(error,capacity,"Overcue stems do not match this source file");goto done;}
        if(has_source_digest&&manifest_digest>=0){
            if(string(&manifest,manifest_digest,value,sizeof(value))||strcmp(value,expected))goto done;
        }
    }
    const char *names[]={"drums","harmonics","vocal","full-mix"};
    const unsigned masks[]={1,2,4,7};
    const char *pair_roles[]={"instrumental","vocals-drums","vocals-harmonics"};
    if(indexed)a->pair_files=ie->pair_files;
    else for(unsigned i=0;i<3;i++)a->pair_files+=field(&manifest,roles,pair_roles[i])>=0;
    for(unsigned i=0;i<4;i++){
        int role=field(&manifest,roles,names[i]);double gain=1;
        struct xz_oc_file *file=xz_oc_mix_file(a,masks[i]);
        unsigned char table_sha_bin[32];
        if(indexed){
            if(!ie->role_table_ok[i]||!ie->role_pcm_ok[i])goto done;
            memcpy(table_sha_bin,ie->role_table_sha[i],32);
            memcpy(file->pcm_sha,ie->role_pcm_sha[i],32);
            file->has_pcm_sha=1;
            if(has_manifest&&equal(&manifest,field(&manifest,0,"schema"),"overcue-stems/4")&&
               number(&manifest,field(&manifest,role,"bytes"))==frames*4){
                double declared=number(&manifest,field(&manifest,role,"loudness_gain"));
                if(declared>0&&declared<=8)gain=declared;
            }
        }else{
            gain=number(&manifest,field(&manifest,role,"loudness_gain"));
            if(role<0||gain<=0||gain>8||number(&manifest,field(&manifest,role,"bytes"))!=frames*4||
               string(&manifest,field(&manifest,role,"page_table_sha256"),expected,sizeof(expected))||
               !parse_hex32(expected,table_sha_bin))goto done;
        }
        if(snprintf(path,sizeof(path),"%s/stems-sidecar-%s.s16le.pgz",folder,names[i])>=(int)sizeof(path)||
           open_pgz_digest_mode(path,table_sha_bin,a->frames,file,metadata))goto done;
        if(!a->sample_rate)a->sample_rate=file->sample_rate;
        if(file->sample_rate!=a->sample_rate){snprintf(error,capacity,"Stem mixes use different sample rates");goto done;}
        if(i<3){a->gain[i]=(float)gain;
            if(!metadata&&snprintf(path,sizeof(path),"%s/stems-%s-waveform.EXT",folder,names[i])<(int)sizeof(path))load_wave(path,&a->wave[i],&a->wave_count[i]);}
    }
    /* An indexed entry without sample_rate is the 96 kHz profile: OVPGZ004 never stands in for it. */
    if((ie->has_sample_rate&&ie->sample_rate!=a->sample_rate)||(indexed&&!ie->has_sample_rate&&a->sample_rate!=XZ_OC_RATE)||
       (runtime>=0&&field(&manifest,runtime,"sample_rate")>=0&&number(&manifest,field(&manifest,runtime,"sample_rate"))!=a->sample_rate)){
        snprintf(error,capacity,"Stem sample rate does not match its index");goto done;
    }
    if(resolved)strcpy(resolved,folder);
    error[0]=0;rc=0;
done:
    oc_index_release(index);document_close(&manifest);if(rc)xz_oc_close(a);return rc;
}
int xz_oc_open_with(const char *source,struct xz_oc_assets *a,char *error,size_t capacity,const struct xz_oc_open_options *options){
    return oc_open_mode(source,a,error,capacity,options,0,NULL);
}
/* Same identity, table and format decisions as audio; no decoder buffers or stem payload reads. */
int xz_oc_wave_folder(const char *source,int after,char folder[4096],const struct xz_oc_open_options *options){
    if(!source||!folder)return 0;
    folder[0]=0;
    struct xz_oc_assets a={0};char error[160];int rc;
    struct xz_oc_open_options o=options?*options:(struct xz_oc_open_options){0};o.defer_source_hash=1;
    if(hash_cancelled(&o))return 0;
    if(!after)rc=oc_open_mode(source,&a,error,sizeof error,&o,1,folder);
    else{
        o.cached_hash_only=1; /* a spare picture is not worth reading the whole track from the stick */
        rc=after==4?overcue_open(source,&a,error,sizeof error,&o,1,folder):raw4_open(source,&a,error,sizeof error,&o,0,1,folder);
        if(after!=4&&rc==1)rc=raw4_open(source,&a,error,sizeof error,&o,1,1,folder);
    }
    int stems=rc?0:xz_oc_roles(&a)==4?4:3;
    xz_oc_close(&a);
    if(!stems||hash_cancelled(&o)){folder[0]=0;return 0;}
    return stems;
}
static int folder_there(const char *folder){
#if defined(__linux__)
    struct stat st;return !stat(folder,&st)&&S_ISDIR(st.st_mode);
#else
    (void)folder;return 1;
#endif
}
int xz_oc_bundle(const char *source,char *folder,size_t capacity){return xz_oc_bundle_with(source,folder,capacity,NULL);}
int xz_oc_bundle_with(const char *source,char *folder,size_t capacity,const struct xz_oc_open_options *options){
    if(source&&folder){
        int raw=raw4_bundle(source,folder,capacity,options,0);
        /* A raw set whose folder is gone leaves the track its OverCue set, here as in xz_oc_open_with. */
        if(!raw&&(folder_there(folder)||!overcue_listed(source)))return 0;
        if(raw==1&&!overcue_listed(source)&&!hash_cancelled(options)&&!raw4_bundle(source,folder,capacity,options,1))return 0;
    }
    struct oc_index *index=NULL;char path[4096],root[4096],track[4096],bundle[17]="";int rc=-1;
    if(!source||!folder||strlen(source)>=sizeof(root))return -1;
    strcpy(root,source);for(char *p=root;*p;p++)if(*p=='\\')*p='/';
    char *relative=strstr(root,"/Contents/");if(!relative)return -1;strcpy(track,relative);*relative=0;
    if(path_join(path,root,"CDJMODS/index.json")||!(index=oc_index_acquire(path)))goto done;
    if(!index->schema_ok||index->stems!=3)goto done;
    if(oc_index_source_entry(index,track,source,bundle,options,NULL)<0)goto done;
    if(bundle[0]&&snprintf(folder,capacity,"%s/CDJMODS/stems/%s",root,bundle)<(int)capacity)rc=0;
done:
    oc_index_release(index);return rc;
}
int xz_oc_listed(const char *source){
    char path[4096],root[4096],track[4096],bundle[17]="";
    if(split_source(source,root,track))return 0;
    struct oc_index *index=raw4_catalog(root);
    int listed=index&&oc_index_find_entry(index,track,NULL,bundle)>=0;
    oc_index_release(index);if(listed)return 1;
    index=path_join(path,root,"CDJMODS/index.json")?NULL:oc_index_acquire(path);
    listed=index&&index->schema_ok&&index->stems==3&&oc_index_find_entry(index,track,NULL,bundle)>=0;
    oc_index_release(index);return listed;
}
