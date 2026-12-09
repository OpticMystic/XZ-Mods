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
/* A track that is loading on any deck has the USB to itself (ram/budget.h). */
static void usb_stand_back(void){
    if(!(xz_ram_track_load_busy&&xz_ram_track_load_busy()))return;
    __atomic_add_fetch(&xz_oc_usb_waiting,1,__ATOMIC_RELAXED);
    while(xz_ram_track_load_busy&&xz_ram_track_load_busy()){struct timespec wait={0,20000000};nanosleep(&wait,NULL);}
    __atomic_sub_fetch(&xz_oc_usb_waiting,1,__ATOMIC_RELAXED);
}
#else
#define xz_ram_file_unpin xz_ram_file_unpin_absent
static void usb_stand_back(void){}
static void cache_release(FILE *file,uint64_t offset,uint64_t bytes){(void)file;(void)offset;(void)bytes;}
static void (*xz_ram_file_unpin)(struct xz_ram_file_pin *);
#endif
/* Parent links keep sibling-heavy catalog parsing linear. */
#define JSMN_PARENT_LINKS
#define JSMN_STATIC
#include "vendor/jsmn/jsmn.h"
#include "vendor/sha256/sha256.h"
#include "vendor/miniz/miniz_tinfl.h"
#define DR_FLAC_NO_OGG
#include "vendor/dr_libs/dr_flac.h"

struct document { char *text; jsmntok_t *token; int count; };
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3]; }
static uint64_t be64(const unsigned char *p) { return (uint64_t)be32(p)<<32 | be32(p+4); }
static int hex(unsigned char c) { return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1; }
static int digest_matches(const unsigned char digest[32], const char *hexstr) {
    if (strlen(hexstr)!=64) return 0;
    for (unsigned i=0;i<32;i++) if (hex((unsigned char)hexstr[i*2])<0 || hex((unsigned char)hexstr[i*2+1])<0 ||
        digest[i] != (unsigned)(hex((unsigned char)hexstr[i*2])*16+hex((unsigned char)hexstr[i*2+1]))) return 0;
    return 1;
}
static void hash(const void *data,size_t n,unsigned char out[32]) { SHA256_CTX c;sha256_init(&c);sha256_update(&c,data,n);sha256_final(&c,out); }
#if defined(__linux__)
/* Cache SHA-256 of regular source files >= 256 KiB keyed by (path, dev, ino, size, mtime, ctime) so a track
 * loaded on a stick with CDJMODS/index.json is hashed at most once across xz_oc_open, xz_oc_bundle, UI
 * waveform checks, and same-session reloads (instead of 4-5 full 50-100 MB USB reads per load). Small
 * synthetic fixtures (< 256 KiB) always hash fresh. Worker threads only. */
#define XZ_OC_HASH_CACHE_CAP 16u
#define XZ_OC_HASH_CACHE_MIN_BYTES 262144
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
    unsigned slot = 0;
    for (unsigned i = 0; i < XZ_OC_HASH_CACHE_CAP; i++) {
        if (!hash_cache[i].valid || !strcmp(hash_cache[i].path, path)) { slot = i; break; }
        if (hash_cache[i].used < hash_cache[slot].used) slot = i;
    }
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
#endif
static int file_hash(const char *path,unsigned char sum[32]) {
#if defined(__linux__)
    struct stat st;
    int cacheable = stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= XZ_OC_HASH_CACHE_MIN_BYTES;
    if (cacheable && hash_cache_lookup(path, &st, sum)) return 1;
#endif
    FILE *f=fopen(path,"rb"); if(!f)return 0;
    SHA256_CTX c;sha256_init(&c);unsigned char data[32768];size_t n;uint64_t total=0;
    while((n=fread(data,1,sizeof(data),f))){sha256_update(&c,data,n);total+=n;if(total>UINT64_C(2147483648)){fclose(f);return 0;}usb_stand_back();}
    int ok=!ferror(f);fclose(f);sha256_final(&c,sum);
#if defined(__linux__)
    if (ok && cacheable) hash_cache_store(path, &st, sum);
#endif
    return ok;
}
static int file_hash_matches(const char *path,const char *expected) {
    unsigned char sum[32];return file_hash(path,sum)&&digest_matches(sum,expected);
}
/* OverCue Desktop 2.2.40+ can grow index.json past the 4 MiB older OverCue firmware reads. */
#define XZ_OC_DOCUMENT_MAX (16*1024*1024)
static int document_open(const char *path,struct document *d) {
    memset(d,0,sizeof(*d));FILE *f=fopen(path,"rb");if(!f)return -1;
    if(fseek(f,0,SEEK_END)){fclose(f);return -1;}long size=ftell(f);rewind(f);
    if(size<2||size>XZ_OC_DOCUMENT_MAX){fclose(f);return -1;}
    d->text=calloc((size_t)size+1,1);
    if(!d->text){fclose(f);return -1;}
    int ok=fread(d->text,1,(size_t)size,f)==(size_t)size;fclose(f);if(!ok)return -1;
    jsmn_parser parser;jsmn_init(&parser);
    int count=jsmn_parse(&parser,d->text,(size_t)size,NULL,0);
    if(count<1)return -1;
    d->token=calloc((size_t)count,sizeof(*d->token));if(!d->token)return -1;
    jsmn_init(&parser);
    d->count=jsmn_parse(&parser,d->text,(size_t)size,d->token,(unsigned)count);
    return d->count>0&&d->token[0].type==JSMN_OBJECT?0:-1;
}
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
static int open_pgz(const char *path,const char *table_sha,uint64_t frames,struct xz_oc_file *f){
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
    if(!digest_matches(sum,table_sha)){free(table);return -1;}
    if(fseek(f->file,0,SEEK_END)){free(table);return -1;}long file_bytes=ftell(f->file);if(file_bytes<0){free(table);return -1;}
    f->pages=calloc(f->page_count,sizeof(*f->pages));f->raw=malloc(XZ_OC_PAGE*XZ_OC_PAGE_SLOTS);f->compressed=malloc(XZ_OC_COMPRESSED_MAX);
    f->arena=f->codec>=3?malloc(XZ_OC_DECODER_AREA):NULL;
    if(!f->pages||!f->raw||!f->compressed||(f->codec>=3&&!f->arena)){free(table);return -1;}
    uint64_t previous=24+table_bytes,total=0;
    for(uint32_t i=0;i<f->page_count;i++){
        const unsigned char *p=table+(size_t)i*48;struct xz_oc_page *page=f->pages+i;
        page->offset=be64(p);page->compressed=be32(p+8);page->bytes=be32(p+12);memcpy(page->sha,p+16,32);
        uint32_t limit=f->codec>=3?page->bytes+65536u:XZ_OC_COMPRESSED_MAX;
        if(page->offset!=previous||!page->compressed||page->compressed>limit||!page->bytes||page->bytes>XZ_OC_PAGE||page->bytes%4||
           (i+1<f->page_count&&page->bytes!=XZ_OC_PAGE)||page->offset+page->compressed>(uint64_t)file_bytes){free(table);return -1;}
        total+=page->bytes;previous=page->offset+page->compressed;
    }free(table);return total==f->bytes&&previous==(uint64_t)file_bytes?0:-1;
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
static int page_read(struct xz_oc_file *f,uint32_t index){
    if(index>=f->page_count)return -1;
    unsigned slot=0;
    for(unsigned i=0;i<XZ_OC_PAGE_SLOTS;i++){
        if(index==f->cached_page[i]){f->age[i]=++f->clock;return (int)i;}
        if(f->age[i]<f->age[slot])slot=i;
    }
    f->cached_page[slot]=UINT32_MAX;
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
    }else{
    if(p->offset>LONG_MAX||fseek(f->file,(long)p->offset,SEEK_SET)||fread(f->compressed,1,p->compressed,f->file)!=p->compressed)return -1;
    if(!f->ram.mapping)cache_release(f->file,p->offset,p->compressed); /* a RAM copy has no second copy */
    }
    size_t n;
    if(f->codec>=3){
        if(p->compressed<42||memcmp(f->compressed,"fLaC",4)||(f->compressed[4]&127)!=0||
           f->compressed[5]!=0||f->compressed[6]!=0||f->compressed[7]!=34)return -1;
        f->arena_used=0;
        drflac_allocation_callbacks room={f,decoder_take,NULL,decoder_give};
        drflac *decoder=drflac_open_memory(f->compressed,p->compressed,&room);
        if(!decoder)return -1;
        uint64_t frames=p->bytes/4;
        int valid=decoder->sampleRate==f->sample_rate&&decoder->channels==2&&decoder->bitsPerSample==16&&
                  decoder->totalPCMFrameCount==frames;
        uint64_t got=valid?drflac_read_pcm_frames_s16(decoder,frames,(int16_t *)raw):0;
        int16_t extra[2];
        if(got!=frames||drflac_read_pcm_frames_s16(decoder,1,extra))valid=0;
        drflac_close(decoder);if(!valid)return -1;
        n=(size_t)frames*4;
        for(size_t i=0;i<n/2;i++){uint16_t sample=(uint16_t)((int16_t *)raw)[i];raw[i*2]=(unsigned char)sample;raw[i*2+1]=(unsigned char)(sample>>8);}
    }else n=tinfl_decompress_mem_to_mem(raw,XZ_OC_PAGE,f->compressed,p->compressed,TINFL_FLAG_PARSE_ZLIB_HEADER);
    if(n!=p->bytes)return -1;hash(raw,n,sum);if(memcmp(sum,p->sha,32))return -1;
    f->cached_page[slot]=index;f->age[slot]=++f->clock;return (int)slot;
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
    for(size_t done=0;done<count;){
        int64_t at=first+(int64_t)done;
        if(at<0||((uint64_t)at)>=f->bytes/4){out[done*2]=out[done*2+1]=0;done++;continue;}
        uint64_t byte=(uint64_t)at*4;uint32_t page=(uint32_t)(byte/XZ_OC_PAGE);size_t offset=(size_t)(byte%XZ_OC_PAGE);
        int slot=page_read(f,page);if(slot<0)return slot==-2?1:-1;
        size_t n=(f->pages[page].bytes-offset)/4;if(n>count-done)n=count-done;
        for(size_t i=0;i<n*2;i++){unsigned char *p=f->raw+(size_t)slot*XZ_OC_PAGE+offset+i*2;out[done*2+i]=(int16_t)((unsigned)p[0]|(unsigned)p[1]<<8);}done+=n;
    }return 0;
}
/* A RAM copy is unmapped, emptied and only then closed, so its pages return whatever still names the file. */
static void close_file(struct xz_oc_file *f){
    int copied=f->ram.mapping!=NULL;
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
    struct xz_oc_file *members[4]={&a->role[0],&a->role[1],&a->role[2],&a->reference};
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
    for(unsigned i=0;i<3;i++)close_file(&a->role[i]);
    close_file(&a->reference);
}
size_t xz_oc_assets_ram_bytes(const struct xz_oc_assets *a){
    if(!a)return 0;size_t total=a->reference.ram.bytes;
    for(unsigned i=0;i<3;i++)total+=a->role[i].ram.bytes;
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
void xz_oc_close(struct xz_oc_assets *a){if(!a)return;for(unsigned i=0;i<3;i++){close_file(a->role+i);free(a->wave[i]);}close_file(&a->reference);memset(a,0,sizeof(*a));}
struct xz_oc_file *xz_oc_mix_file(struct xz_oc_assets *a,unsigned mask){
    switch(mask){case 1:return a->role;case 2:return a->role+1;case 4:return a->role+2;case 7:return &a->reference;default:return NULL;}
}
float xz_oc_mix_gain(const struct xz_oc_assets *a,unsigned mask){
    switch(mask){case 1:return a->gain[0];case 2:return a->gain[1];case 4:return a->gain[2];default:return 1;}
}
static void load_wave(const char *path,unsigned char **wave,uint32_t *count){
    FILE *f=fopen(path,"rb");if(!f)return;unsigned char h[24];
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
static int same_token(const struct document *d,int left,int right){
    if(left<0||right<0)return left==right;
    size_t length=(size_t)(d->token[left].end-d->token[left].start);
    return length==(size_t)(d->token[right].end-d->token[right].start)&&
           !memcmp(d->text+d->token[left].start,d->text+d->token[right].start,length);
}
/* -1 means no matching entry; -2 means a matching identity is invalid or ambiguous. */
static int find_entry(const struct document *d,const char *track,const unsigned char *source_sha,char bundle[17]){
    const char *maps[]={"tracks","tracks_onelibrary"};int found=-1;char value[4096];
    const char *keys[]={"bundle","frames","three_part","page_bytes","sample_rate","source_sha256",
        "vocal_sha256","vocal_page_table_sha256","instrumental_sha256","instrumental_page_table_sha256",
        "drums_sha256","drums_page_table_sha256","harmonics_sha256","harmonics_page_table_sha256",
        "vocals_drums_sha256","vocals_drums_page_table_sha256","vocals_harmonics_sha256","vocals_harmonics_page_table_sha256",
        "full_mix_sha256","full_mix_page_table_sha256"};
    for(unsigned m=0;m<2;m++){
        int map=field(d,0,maps[m]);if(map<0)continue;if(d->token[map].type!=JSMN_OBJECT)return -2;
        for(int key=map+1;key<d->count&&d->token[key].start<d->token[map].end;){
            int entry=key+1;if(entry>=d->count)return -2;
            int match=source_sha?(!string(d,field(d,entry,"source_sha256"),value,sizeof(value))&&digest_matches(source_sha,value)):
                (!string(d,field(d,entry,"file_path"),value,sizeof(value))&&!strcmp(value,track));
            if(match){
                if(string(d,field(d,entry,"bundle"),value,sizeof(value))||strlen(value)!=16)return -2;
                for(unsigned i=0;i<16;i++)if(!((value[i]>='0'&&value[i]<='9')||(value[i]>='a'&&value[i]<='f')))return -2;
                if(found>=0)for(unsigned i=0;i<sizeof(keys)/sizeof(*keys);i++)
                    if(!same_token(d,field(d,found,keys[i]),field(d,entry,keys[i])))return -2;
                found=entry;memcpy(bundle,value,17);
            }key=next(d,entry);
        }
    }return found;
}
/* 1 when index.json contains at least one entry with source_sha256 whose optional source_size does not rule
 * out `source` (missing source_size stays eligible). Avoids hashing 50-100 MB audio files when no indexed
 * entry can possibly match by content hash. */
static int index_may_match_hash(const struct document *d, const char *source) {
    const char *maps[] = {"tracks", "tracks_onelibrary"};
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
    for (unsigned m = 0; m < 2; m++) {
        int map = field(d, 0, maps[m]);
        if (map < 0) continue;
        if (d->token[map].type != JSMN_OBJECT) return 1;
        for (int key = map + 1; key < d->count && d->token[key].start < d->token[map].end;) {
            int entry = key + 1;
            if (entry >= d->count) return 1;
            if (field(d, entry, "source_sha256") >= 0) {
                int sz = field(d, entry, "source_size");
                if (!have_size || sz < 0) return 1;
                double declared = number(d, sz);
                if (declared < 0 || declared == file_size) return 1;
            }
            key = next(d, entry);
        }
    }
    return 0;
}
static int source_entry(const struct document *d,const char *track,const char *source,char bundle[17]){
    int entry=find_entry(d,track,NULL,bundle);
    if(entry!=-1)return entry;
    if(!index_may_match_hash(d,source))return -1;
    /* Exporters can assign another ID/path to an identical source. Resolve only
     * by its complete bytes, on the worker, without trusting names or metadata. */
    unsigned char sum[32];
    return file_hash(source,sum)?find_entry(d,track,sum,bundle):-1;
}
int xz_oc_open(const char *source,struct xz_oc_assets *a,char *error,size_t capacity){
    struct document index={0},manifest={0};char path[4096],root[4096],bundle[32]="",value[4096],expected[65];int rc=-1;
    memset(a,0,sizeof(*a));snprintf(error,capacity,"Overcue cache is missing or invalid");
    if(strlen(source)>=sizeof(root))goto done;strcpy(root,source);for(char *p=root;*p;p++)if(*p=='\\')*p='/';
    char *relative=strstr(root,"/Contents/");if(!relative)goto done;char track[4096];strcpy(track,relative);*relative=0;
    if(path_join(path,root,"CDJMODS/index.json")||document_open(path,&index))goto done;
    if(!equal(&index,field(&index,0,"schema"),"overcue-index/1"))goto done;
    int entry=source_entry(&index,track,source,bundle);if(entry<0)goto done;
    char folder[4096];if(snprintf(folder,sizeof(folder),"%s/CDJMODS/stems/%s",root,bundle)>=(int)sizeof(folder))goto done;
    if(path_join(path,folder,"overcue-manifest.json"))goto done;
    int has_manifest=!document_open(path,&manifest);
    int indexed=field(&index,entry,"frames")>=0;
    if(!indexed&&(!has_manifest||!equal(&manifest,field(&manifest,0,"schema"),"overcue-stems/4")))goto done;
    int runtime=field(&manifest,0,"runtime"),src=field(&manifest,0,"source"),roles=field(&manifest,0,"roles");
    double frames=indexed?number(&index,field(&index,entry,"frames")):number(&manifest,field(&manifest,runtime,"frames"));
    if(frames<1||frames>XZ_OC_MAX_PAGES*(XZ_OC_PAGE/4u)||frames!=floor(frames))goto done;
    if(indexed){
        if(number(&index,field(&index,entry,"page_bytes"))!=XZ_OC_PAGE)goto done;
    }else if((number(&manifest,field(&manifest,runtime,"sample_rate"))!=XZ_OC_RATE&&number(&manifest,field(&manifest,runtime,"sample_rate"))!=44100)||number(&manifest,field(&manifest,runtime,"channels"))!=2||
             !equal(&manifest,field(&manifest,runtime,"format"),"s16le"))goto done;
    a->frames=(uint64_t)frames;
    int source_digest=field(&index,entry,"source_sha256"),manifest_digest=field(&manifest,src,"sha256");
    if(source_digest>=0||manifest_digest>=0||!indexed){
        if((source_digest>=0?(string(&index,source_digest,expected,sizeof(expected))):
             string(&manifest,manifest_digest,expected,sizeof(expected)))||!file_hash_matches(source,expected)){
            snprintf(error,capacity,"Overcue stems do not match this source file");goto done;
        }a->source_hash_verified=1;
        if(source_digest>=0&&manifest_digest>=0){
            if(string(&manifest,manifest_digest,value,sizeof(value))||strcmp(value,expected))goto done;
        }
    }
    const char *names[]={"drums","harmonics","vocal","full-mix"};
    const unsigned masks[]={1,2,4,7};
    const char *pair_keys[]={"instrumental_sha256","vocals_drums_sha256","vocals_harmonics_sha256"};
    const char *pair_roles[]={"instrumental","vocals-drums","vocals-harmonics"};
    for(unsigned i=0;i<3;i++)a->pair_files+=indexed?field(&index,entry,pair_keys[i])>=0:field(&manifest,roles,pair_roles[i])>=0;
    for(unsigned i=0;i<4;i++){
        int role=field(&manifest,roles,names[i]);double gain=1;
        struct xz_oc_file *file=xz_oc_mix_file(a,masks[i]);
        if(indexed){
            char key[80];snprintf(key,sizeof(key),"%s_page_table_sha256",names[i]);
            for(char *p=key;*p;p++)if(*p=='-')*p='_';
            if(string(&index,field(&index,entry,key),expected,sizeof(expected)))goto done;
            snprintf(key,sizeof(key),"%s_sha256",names[i]);for(char *p=key;*p;p++)if(*p=='-')*p='_';
            if(string(&index,field(&index,entry,key),value,sizeof(value))||strlen(value)!=64)goto done;
            for(unsigned k=0;k<32;k++){
                int hi=hex((unsigned char)value[k*2]),lo=hex((unsigned char)value[k*2+1]);if(hi<0||lo<0)goto done;
                file->pcm_sha[k]=(unsigned char)(hi*16+lo);
            }file->has_pcm_sha=1;
            if(has_manifest&&equal(&manifest,field(&manifest,0,"schema"),"overcue-stems/4")&&
               number(&manifest,field(&manifest,role,"bytes"))==frames*4){
                double declared=number(&manifest,field(&manifest,role,"loudness_gain"));
                if(declared>0&&declared<=8)gain=declared;
            }
        }else{
            gain=number(&manifest,field(&manifest,role,"loudness_gain"));
            if(role<0||gain<=0||gain>8||number(&manifest,field(&manifest,role,"bytes"))!=frames*4||
               string(&manifest,field(&manifest,role,"page_table_sha256"),expected,sizeof(expected)))goto done;
        }
        if(snprintf(path,sizeof(path),"%s/stems-sidecar-%s.s16le.pgz",folder,names[i])>=(int)sizeof(path)||
           open_pgz(path,expected,a->frames,file))goto done;
        if(!a->sample_rate)a->sample_rate=file->sample_rate;
        if(file->sample_rate!=a->sample_rate){snprintf(error,capacity,"Stem mixes use different sample rates");goto done;}
        if(i<3){a->gain[i]=(float)gain;
            if(snprintf(path,sizeof(path),"%s/stems-%s-waveform.EXT",folder,names[i])<(int)sizeof(path))load_wave(path,&a->wave[i],&a->wave_count[i]);}
    }
    int declared_rate=field(&index,entry,"sample_rate");
    /* An indexed entry without sample_rate is the 96 kHz profile: OVPGZ004 never stands in for it. */
    if((declared_rate>=0&&number(&index,declared_rate)!=a->sample_rate)||(indexed&&declared_rate<0&&a->sample_rate!=XZ_OC_RATE)||
       (runtime>=0&&field(&manifest,runtime,"sample_rate")>=0&&number(&manifest,field(&manifest,runtime,"sample_rate"))!=a->sample_rate)){
        snprintf(error,capacity,"Stem sample rate does not match its index");goto done;
    }
    error[0]=0;rc=0;
done:
    document_close(&index);document_close(&manifest);if(rc)xz_oc_close(a);return rc;
}
int xz_oc_bundle(const char *source,char *folder,size_t capacity){
    struct document index={0};char path[4096],root[4096],track[4096],bundle[17]="";int rc=-1;
    if(!source||!folder||strlen(source)>=sizeof(root))return -1;
    strcpy(root,source);for(char *p=root;*p;p++)if(*p=='\\')*p='/';
    char *relative=strstr(root,"/Contents/");if(!relative)return -1;strcpy(track,relative);*relative=0;
    if(path_join(path,root,"CDJMODS/index.json")||document_open(path,&index))goto done;
    if(!equal(&index,field(&index,0,"schema"),"overcue-index/1"))goto done;
    if(source_entry(&index,track,source,bundle)<0)goto done;
    if(bundle[0]&&snprintf(folder,capacity,"%s/CDJMODS/stems/%s",root,bundle)<(int)capacity)rc=0;
done:
    document_close(&index);return rc;
}
