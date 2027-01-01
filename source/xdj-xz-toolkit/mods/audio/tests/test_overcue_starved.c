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
    /* Decks 3/4: lined up and with room in the store they hold for as long as it takes, like decks 1/2; without that the stems may
       never come. Room that goes away in the middle of a wait counts from the start of the wait. */
    init(&s);s.owned=1;s.store_coming=1;
    for(unsigned i=0;i<5000;i++){block(&s,15000,pcm,trace);assert(s.starved==XZ_OC_STARVE_HELD&&uniform(pcm,0));}
    s.store_coming=0;block(&s,15000,pcm,trace);block(&s,15000,pcm,trace);
    assert(s.starved==XZ_OC_STARVE_UNITY&&uniform(pcm,.75f));cleanup(&s);
    init(&s);s.owned=1;unsigned held=0;
    for(block(&s,15000,pcm,trace);s.starved==XZ_OC_STARVE_HELD&&held<5000;held++)block(&s,15000,pcm,trace);
    assert(s.starved==XZ_OC_STARVE_UNITY&&(uint64_t)held*BLOCK*1000>=(uint64_t)s.rate*1400&&(uint64_t)held*BLOCK*1000<=(uint64_t)s.rate*1600);cleanup(&s);
    puts("PASS uncovered muted mix holds silence until its stems are decoded; native unity only when they may never come");
    return 0;
}
