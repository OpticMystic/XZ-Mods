/* fb1123: does a DECK 3/4 BEAT JUMP on a playing deck keep the beat where it lands?
   Real worker and completed PCM sink (test_sync_engine.c fixtures). The fake transport holds wire_horizon frames
   in flight, as the unit's pump holds its submitted URBs, and starts a new generation one pump turn later. */

#include "engine_body.h"


/* Where the deck is heard now: the last completed block's source frame plus what has completed since. */
static double heard_source(int d){
 const xz_usb_deck_position *s=&f.position.deck[d];
 double rate=1.+view.deck[d].tempo_x100/10000.;
 return (double)s->source_after_completed+(f.wire[d]-(double)s->source_completed_wire_frame)*rate;
}
static void bench_jump(int d,int beats){
 struct xz_extra_deck_event e=event(d,XZ_EXTRA_IN_BEAT_JUMP,1);e.beats=beats;assert(input(e));step();
}
/* A. No SYNC: the heard track after the jump should be the uninterrupted track plus N beats. */
static double free_jump_error_ms(int d,unsigned horizon,int beats){
 engine_begin(0,1);if(d)load(d,1);wire_horizon=horizon;
 seek(d,900);press(d,XZ_EXTRA_IN_PLAY);advance(100);
 double before=heard_source(d);uint64_t wire0=(uint64_t)f.wire[d];
 bench_jump(d,beats);advance(200);
 double after=heard_source(d);double elapsed=f.wire[d]-(double)wire0;
 double expected=before+elapsed+beats*22050.;
 engine_end();
 return (after-expected)/44.1;
}
/* B. SYNC on, locked to a playing stock master: the beat error heard after the jump, and what SYNC does next.
   action: +1/-1 BEAT JUMP; 2 hot cue recall (QUANTIZE on keeps the phase); 3 exit a 1-beat BEAT LOOP. */
static const char *action_name(int a){return a==1?"jump +1":a==-1?"jump -1":a==2?"hot cue":a==3?"loop exit":a==4?"reloop exit":"slip return";}
static int sync_failed;
static void synced_jump(int d,unsigned horizon,int beats){
 snap_begin(d,0,1,1,1);wire_horizon=horizon;
 press(d,XZ_EXTRA_IN_SYNC);advance(1000);
 if(beats==2){mode(d,XZ_EXTRA_PAD_HOT_CUE,0);pad_key(d,3,1);pad_key(d,3,0);assert(debug(d).state==XZ_XP_PLAYING);}
 if(beats==5){press(d,XZ_EXTRA_IN_SLIP);}
 if(beats>=3){struct xz_extra_deck_event e=event(d,XZ_EXTRA_IN_BEAT_LOOP,1);e.hot_cue=2;assert(input(e));step();assert(debug(d).loop_active);}
 advance(1000);
 double locked=actual_native_sync_error(d);int was_locked=view.deck[d].sync.locked;
 unsigned flushes=f.flushes[d];
 if(beats==2){pad_key(d,3,1);pad_key(d,3,0);}
 else if(beats==3||beats==5){struct xz_extra_deck_event e=event(d,XZ_EXTRA_IN_BEAT_LOOP,1);e.hot_cue=2;assert(input(e));step();assert(!debug(d).loop_active);}
 else if(beats==4){press(d,XZ_EXTRA_IN_RELOOP);assert(!debug(d).loop_active);}
 else bench_jump(d,beats);
 advance(60);
 double landed=actual_native_sync_error(d);
 unsigned flushes_jump=f.flushes[d]-flushes;
 double worst=fabs(landed);int unlocked_ms=0,first_lock_ms=-1;int min_ppm=0,max_ppm=0;
 for(int t=60;t<4000;t+=10){
  advance(10);
  double e=fabs(actual_native_sync_error(d));if(e>worst)worst=e;
  if(!view.deck[d].sync.locked)unlocked_ms+=10;else if(first_lock_ms<0)first_lock_ms=t;
  int ppm=view.deck[d].sync.correction_ppm;if(ppm<min_ppm)min_ppm=ppm;if(ppm>max_ppm)max_ppm=ppm;
 }
 printf("  SYNC deck %d horizon %4u frames (%.1f ms) %-9s: before %+.2f ms (locked %d) | 60 ms after landing %+.2f ms |"
  " flushes %u then %u more | relocked after %d ms | trim %d..%d ppm | after 4 s %+.2f ms\n",
  d+3,horizon,horizon/44.1,action_name(beats),locked*1000,was_locked,landed*1000,flushes_jump,f.flushes[d]-flushes-flushes_jump,
  first_lock_ms,min_ppm,max_ppm,actual_native_sync_error(d)*1000);
 /* 0835365a deliberately keeps an ordinary loop exit continuous: if no queued
    audio went round, no replacement generation is needed. SLIP still jumps. */
 unsigned expected_flushes=(beats==3||beats==4)?0:1;
 if(fabs(landed)>.0001||f.flushes[d]-flushes!=expected_flushes)sync_failed=1;
 engine_end();
}
int main(int argc,char **argv){
 assert(argc==2);assert(!pthread_mutex_init(&f.lock,NULL));
 snprintf(fixtures,sizeof fixtures,"%s",argv[1]);snprintf(anlz_dir,sizeof anlz_dir,"%s/anlz",argv[1]);build_analysis();
 int failed=0;
 /* 0: no frames in flight (the old fake); 882: 20 ms; 1411: the unit's 16 URBs x 8 packets x ~11 frames. */
 unsigned horizons[]={0,882,1411};
 for(unsigned h=0;h<3;h++)for(int d=0;d<2;d++)for(int beats=-1;beats<=1;beats+=2){
  double e=free_jump_error_ms(d,horizons[h],beats);
  printf("  free deck %d horizon %4u frames (%.1f ms) jump %+d beat: heard %+.2f ms from the beat-kept position\n",
   d+3,horizons[h],horizons[h]/44.1,beats,e);
  if(fabs(e)>.1)failed=1;
 }
 static const int actions[]={-1,1,2,3,4,5};
 for(unsigned h=0;h<3;h++)for(int d=0;d<2;d++)for(unsigned a=0;a<6;a++)synced_jump(d,horizons[h],actions[a]);
 pthread_mutex_destroy(&f.lock);
 puts(failed?"FAIL a playing DECK 3/4 beat jump does not keep the beat":"PASS a playing DECK 3/4 beat jump keeps the beat");
 puts(sync_failed?"FAIL with SYNC on, a jump, hot cue or loop exit leaves DECK 3/4 off the master's beat or takes a second jump":
  "PASS with SYNC on, a jump, hot cue or loop exit lands on the master's beat in one jump");
 return failed|sync_failed;
}
