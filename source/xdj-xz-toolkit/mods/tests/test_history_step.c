/* SPDX-License-Identifier: MIT */
/* Decks 3/4 HISTORY: the stock registerer's rule (shell_runtime.h xz_shrt_history_step). */
#include "shell_runtime.h"
#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(c) do{if(!(c)){fprintf(stderr,"FAIL %s:%d %s\n",__FILE__,__LINE__,#c);failures++;}}while(0)

/* Steps every 250 ms (the owner tick's history cadence) from t to t+ms; returns how many registrations. */
static int run(struct xz_shrt_history *h, int playing, int source, uint32_t id, uint32_t *t, uint32_t ms) {
 int n=0;
 for(uint32_t k=0;k<ms/250u;k++,*t+=250u)n+=xz_shrt_history_step(h,playing,source,id,*t);
 return n;
}

int main(void) {
 uint32_t t=1000;struct xz_shrt_history h={0};
 /* 59.5 s of play: nothing; past the minute: exactly one registration. */
 CHECK(run(&h,1,1,42,&t,59500)==0);
 CHECK(run(&h,1,1,42,&t,1000)==1);
 CHECK(run(&h,1,1,42,&t,300000)==0);
 /* The same track after a pause and more play: still once. */
 CHECK(run(&h,0,1,42,&t,5000)==0);CHECK(run(&h,1,1,42,&t,120000)==0);
 /* A pause restarts the minute: 40 s + pause + 40 s registers nothing, then 20 s more does. */
 CHECK(run(&h,1,1,43,&t,40000)==0);CHECK(run(&h,0,1,43,&t,3000)==0);
 CHECK(run(&h,1,1,43,&t,40000)==0);CHECK(run(&h,1,1,43,&t,21000)==1);
 /* Same id on the other stick is another track. */
 CHECK(run(&h,1,2,43,&t,61000)==1);
 /* Ejected, then the same track loaded again: a new load, registered again (stock clears its flag on eject). */
 CHECK(run(&h,0,0,0,&t,1000)==0);CHECK(run(&h,1,2,43,&t,61000)==1);
 /* No track id (resolver gave none): never. */
 struct xz_shrt_history z={0};CHECK(run(&z,1,1,0,&t,120000)==0);
 /* Multi-guest USB hub slots 3..10 register after 60 s; out-of-range sources never register. */
 for(int src=3;src<=XZ_EXTRA_MAX_SOURCES;src++){
  struct xz_shrt_history hub={0};
  CHECK(run(&hub,1,src,100u+(uint32_t)src,&t,59500)==0);
  CHECK(run(&hub,1,src,100u+(uint32_t)src,&t,1000)==1);
  CHECK(run(&hub,1,src,100u+(uint32_t)src,&t,60000)==0);
 }
 {struct xz_shrt_history bad={0};CHECK(run(&bad,1,XZ_EXTRA_MAX_SOURCES+1,99,&t,120000)==0);}
 /* Clock wrap. */
 struct xz_shrt_history w={0};uint32_t u=UINT32_MAX-30000u;CHECK(run(&w,1,1,7,&u,61000)==1);
 if(failures){fprintf(stderr,"%d failures\n",failures);return 1;}
 puts("PASS history step: one registration per load after 60 s of unbroken play");
 return 0;
}
