/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
#include "../overcue.h"
#include "../../shell_analysis.h"
#include "../../ui/layered_wave_source.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
/* On the original source, exercise the indexed route that resolve_stems used. */
extern int xz_shana_stems_source(const char *,struct xz_wave_load *,uint32_t [3],int (*)(void *),void *) __attribute__((weak));
/* Metadata resolution may read tables but must not allocate decoder/page-cache buffers or read PGZ payloads. */
static int resolving,no_track_read;
void *__real_malloc(size_t);
void *__real_calloc(size_t,size_t);
size_t __real_fread(void *,size_t,size_t,FILE *);
void *__wrap_malloc(size_t n){if(resolving)assert(n<1024u*1024u);return __real_malloc(n);}
void *__wrap_calloc(size_t n,size_t size){if(resolving)assert(!n||size<(1024u*1024u)/n);return __real_calloc(n,size);}
size_t __wrap_fread(void *p,size_t size,size_t n,FILE *f){
    if(resolving){
        char fd[64],path[4096];snprintf(fd,sizeof fd,"/proc/self/fd/%d",fileno(f));
        ssize_t len=readlink(fd,path,sizeof path-1);
        if(len>0){path[len]=0;assert(!no_track_read||!strstr(path,".wav"));if(strstr(path,".pgz")){
            unsigned char h[24];ssize_t got=pread(fileno(f),h,sizeof h,0);
            if(got==24){uint32_t pages=(uint32_t)h[12]<<24|(uint32_t)h[13]<<16|(uint32_t)h[14]<<8|h[15];
                assert((uint64_t)ftell(f)+(uint64_t)size*n<=24u+(uint64_t)pages*48u);}
        }}
    }
    return __real_fread(p,size,n,f);
}
static int cancelled(void *unused){(void)unused;return 1;}
static void check_wave(struct xz_wave_load *w,int rc,int value){
    if(value<0){assert(rc&&!w->bands);return;}
    assert(!rc&&w->count==8&&w->bands);
    for(unsigned i=0;i<w->count;i++)for(unsigned r=0;r<3;r++)assert(w->bands[i*3+r]==value+(int)r);
    xz_wave_load_free(w);
}
int main(int argc,char **argv){
    assert(argc==4);char error[256],root[4096],folder[4096];struct xz_oc_assets a;
    int roles=atoi(argv[2]),value=atoi(argv[3]);
    if(xz_shana_stems_source){ /* the shell asks before the audio has hashed the track: it must not do so itself */
        struct xz_wave_load early={0};uint32_t took[3];resolving=no_track_read=1;
        if(!xz_shana_stems_source(argv[1],&early,took,NULL,NULL))xz_wave_load_free(&early);
        resolving=no_track_read=0;
    }
    int opened=xz_oc_open(argv[1],&a,error,sizeof error);
    if(roles){assert(!opened&&xz_oc_roles(&a)==(unsigned)roles);xz_oc_close(&a);}else assert(opened);
    resolving=1;
    struct xz_wave_load w={0};check_wave(&w,xz_wave_load_stems_with(argv[1],&w,NULL,NULL),value);
    uint32_t ms[3];int rc;
    if(xz_shana_stems_source){no_track_read=1;rc=xz_shana_stems_source(argv[1],&w,ms,NULL,NULL);no_track_read=0;}
    else{
        snprintf(root,sizeof root,"%s",argv[1]);char *p=strstr(root,"/Contents/");assert(p);*p=0;
        struct xz_shana_stems *map=NULL;assert(!xz_shana_stems_build(root,&map));
        const char *track=strstr(argv[1],"/Contents/");
        rc=xz_shana_stems_find(map,track,folder,sizeof folder);
        if(!rc)rc=xz_shana_stems_load(folder,&w,ms);
        xz_shana_stems_free(map);
    }
    check_wave(&w,rc,value);
    check_wave(&w,xz_wave_load_stems_with(argv[1],&w,cancelled,NULL),-1);
    if(xz_shana_stems_source)check_wave(&w,xz_shana_stems_source(argv[1],&w,ms,cancelled,NULL),-1);
    resolving=0;
    printf("PASS audio roles=%d, waveform=%d, generic and indexed readers\n",roles,value);return 0;
}
