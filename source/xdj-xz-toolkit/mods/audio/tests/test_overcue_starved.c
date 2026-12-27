/* SPDX-License-Identifier: MIT */
#define main seek_regression_main
#include "test_overcue_seek.c"
#undef main
int main(void){
    struct xz_oc_stream s;init(&s);float pcm[BLOCK*2];uint32_t trace[16];
    block(&s,15000,pcm,trace);assert(uniform(pcm,0));assert(s.starved==XZ_OC_STARVE_HELD);
    for(unsigned i=0;i<1100;i++)block(&s,15000,pcm,trace);
    for(unsigned i=0;i<4000;i++){assert(s.starved==XZ_OC_STARVE_HELD&&uniform(pcm,0));block(&s,15000,pcm,trace);}
    /* A refused RAM copy: the stems may never come, so 1.5 s without them ends in native unity. */
    s.waiting_ram=1;block(&s,15000,pcm,trace);block(&s,15000,pcm,trace);
    assert(s.starved==XZ_OC_STARVE_UNITY&&uniform(pcm,.75f));cleanup(&s);
    puts("PASS uncovered muted mix holds silence until its stems are decoded; native unity only when they may never come");
    return 0;
}
