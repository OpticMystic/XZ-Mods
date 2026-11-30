/* SPDX-License-Identifier: MIT */
/* A large library in MODERN's reader as the runtime opens it (3 MiB arena, shell_runtime.c LIBRARY_ARENA):
   every BROWSE category and SEARCH must build. Prints each list's result, row count and the arena after. */
#define _GNU_SOURCE
#include "../shell_library.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef NDEBUG
#error large-library acceptance requires assertions
#endif

/* Lets the same test link against a shell_library.c from before the arena could grow (prints 0 there). */
__attribute__((weak)) size_t xz_shlib_arena_size(const struct xz_shlib *L) { (void)L;return 0; }
static double now_ms(void) { struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e3+t.tv_nsec/1e6; }
int main(int argc, char **argv) {
 assert(argc==3);
 uint32_t want=(uint32_t)strtoul(argv[2],NULL,10);
 struct xz_shlib *L=NULL;
 double began=now_ms();
 assert(!xz_shlib_open(argv[1],(size_t)3u<<20,&L)&&L);
 printf("open: %u tracks in %.0f ms\n",xz_shlib_track_count(L),now_ms()-began);
 assert(xz_shlib_track_count(L)==want);
 static const struct { enum xz_shell_browse_category c; const char *name; } cats[]={
  {XZ_SHELL_CAT_TRACK,"TRACK"},{XZ_SHELL_CAT_ARTIST,"ARTIST"},{XZ_SHELL_CAT_ALBUM,"ALBUM"},{XZ_SHELL_CAT_GENRE,"GENRE"},
  {XZ_SHELL_CAT_KEY,"KEY"},{XZ_SHELL_CAT_BPM,"BPM"},{XZ_SHELL_CAT_RATING,"RATING"},{XZ_SHELL_CAT_COLOR,"COLOR"}};
 int failed=0;
 for(size_t i=0;i<sizeof cats/sizeof *cats;i++){
  struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_BROWSE;r.category=cats[i].c;
  struct xz_shlib_list *l=NULL;began=now_ms();
  int rc=xz_shlib_build(L,&r,&l);
  printf("%s %s rows=%d arena=%zu KiB %.0f ms\n",rc?"FAIL":"PASS",cats[i].name,l?l->total:0,xz_shlib_arena_size(L)>>10,now_ms()-began);
  failed+=rc!=0;
  if(!rc&&cats[i].c==XZ_SHELL_CAT_TRACK)assert(l->total==(int)want);
  xz_shlib_list_free(l);
 }
 struct xz_shlib_request r;memset(&r,0,sizeof r);r.screen=XZ_SHELL_SEARCH;r.category=XZ_SHELL_CAT_TRACK;
 snprintf(r.query,sizeof r.query,"library");
 struct xz_shlib_list *l=NULL;int rc=xz_shlib_build(L,&r,&l);
 printf("%s SEARCH rows=%d\n",rc?"FAIL":"PASS",l?l->total:0);failed+=rc!=0;
 if(!rc)assert(l->total==(int)want);
 xz_shlib_list_free(l);xz_shlib_free(L);
 printf("RESULT %d of %zu lists failed\n",failed,sizeof cats/sizeof *cats+1);
 return failed?1:0;
}
