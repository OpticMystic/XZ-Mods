/* The real native.c, ARM, against a player built in memory: a deck that is still loading is not sought (qemu-arm). */
#include "native.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
int xz_read_memory(uint32_t address,void *out,size_t size){if(address<0x10000u)return -1;memcpy(out,(void *)(uintptr_t)address,size);return 0;}
static int seeks,sought_deck;static int32_t sought_at;
static int stock_seek(void *self,int deck,int32_t at){(void)self;seeks++;sought_deck=deck;sought_at=at;return 1;}
static void place(uintptr_t at){void *p=mmap((void *)at,0x1000,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED,-1,0);assert(p==(void *)at);}
static _Alignas(8) unsigned char player[2][0xf80];
static uint32_t engine[5],players[2],reader;
int main(void){
    place(0x40000);place(0x10e9000);
    uint32_t jump[2]={0xe51ff004u,(uint32_t)(uintptr_t)stock_seek}; /* ldr pc,[pc,#-4] */
    memcpy((void *)0x40210,jump,8);__builtin___clear_cache((char *)0x40210,(char *)0x40218);
    *(uint32_t *)0x10e9688=(uint32_t)(uintptr_t)engine;
    engine[3]=(uint32_t)(uintptr_t)players;engine[4]=engine[3]+8;
    uint32_t r=(uint32_t)(uintptr_t)&reader;
    for(int d=0;d<2;d++){players[d]=(uint32_t)(uintptr_t)player[d];memcpy(player[d]+0xc8,&r,4);player[d][0xe66]=1;}
    struct xz_cue_native n={{engine,engine},1,{0,0}};struct xz_cue_api api=xz_cue_native_api(&n);
    for(int d=0;d<2;d++){
        seeks=0;assert(xz_cue_native_loaded(d)&&api.seek_ms(&n,d,120000)==1&&seeks==1&&sought_deck==d&&sought_at==120000);
        player[d][0xe66]=0;assert(!xz_cue_native_loaded(d)&&!api.seek_ms(&n,d,120000)&&seeks==1); /* loading */
        assert(xz_cue_native_loaded(!d)); /* the other deck does not matter */
        player[d][0xe66]=1;memset(player[d]+0xc8,0,4);assert(!api.seek_ms(&n,d,1)&&seeks==1); /* no reader */
        memcpy(player[d]+0xc8,&r,4);assert(api.seek_ms(&n,d,1)==1&&seeks==2);
    }
    *(uint32_t *)0x10e9688=0;assert(!xz_cue_native_loaded(0)&&!api.seek_ms(&n,0,1));
    assert(!xz_cue_native_loaded(-1)&&!xz_cue_native_loaded(2));
    puts("PASS a deck that is still loading is not sought");return 0;
}
