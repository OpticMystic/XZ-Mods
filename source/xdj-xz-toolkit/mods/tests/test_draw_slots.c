/* SPDX-License-Identifier: MIT */
/* xz_draw_slots.h: a thread that never draws holds and touches nothing; a drawing thread gets its own zeroed buffer
   without an allocation; a fifth drawing thread, or one that never drew, does no harm; an exiting thread hands its
   buffer back cleared. The stem rows (ui/native_wave.c) run on top of it from several threads at once. */
#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#ifdef NDEBUG
#error Draw slot acceptance requires active assertions
#endif
#include "../ui/native_wave.c"

#ifdef XZ_COUNT_ALLOCATIONS
/* Every allocation in the process, the C library's own included. */
extern void *__libc_malloc(size_t);
extern void *__libc_calloc(size_t,size_t);
extern void *__libc_realloc(void *,size_t);
static _Thread_local unsigned allocations;
void *malloc(size_t n){allocations++;return __libc_malloc(n);}
void *calloc(size_t n,size_t m){allocations++;return __libc_calloc(n,m);}
void *realloc(void *p,size_t n){allocations++;return __libc_realloc(p,n);}
#endif

#define BIG (64u*4096u)
struct big { _Alignas(4096) unsigned char bytes[BIG]; };
XZ_DRAW_SLOT_POOL(struct big,big)

static unsigned taken(void){
 unsigned n=0;for(unsigned i=0;i<XZ_DRAW_SLOTS;i++)n+=__atomic_load_n(&big_taken[i],__ATOMIC_ACQUIRE);
 return n;
}
#ifdef XZ_COUNT_ALLOCATIONS
static unsigned resident(void){
 unsigned char seen[XZ_DRAW_SLOTS*BIG/4096];unsigned n=0;
 assert(sysconf(_SC_PAGESIZE)==4096&&!mincore(big_slots,sizeof big_slots,seen));
 for(unsigned i=0;i<sizeof seen;i++)n+=seen[i]&1;
 return n;
}
#endif
static int all(const struct big *b,unsigned char v){for(unsigned i=0;i<BIG;i++)if(b->bytes[i]!=v)return 0;return 1;}

static void *idle(void *unused){(void)unused;assert(!big_held()&&!wave_rows_held());return NULL;}
static void idle_threads(void){
 pthread_t t[48];
 for(unsigned i=0;i<48;i++)assert(!pthread_create(&t[i],NULL,idle,NULL));
 for(unsigned i=0;i<48;i++)pthread_join(t[i],NULL);
 assert(!taken());
}

static pthread_barrier_t claimed,checked;
static struct big *got[XZ_DRAW_SLOTS+1];
static void *drawer(void *argument){
 unsigned me=(unsigned)(uintptr_t)argument;
 assert(!big_held());
#ifdef XZ_COUNT_ALLOCATIONS
 unsigned before=allocations;
#endif
 struct big *b=big();
#ifdef XZ_COUNT_ALLOCATIONS
 assert(allocations==before);
#endif
 got[me]=b;
 if(b){assert(all(b,0)&&big()==b&&big_held()==b);memset(b,(int)me+1,sizeof *b);}
 else assert(!big_held());
 pthread_barrier_wait(&claimed);
 if(b)assert(all(b,(unsigned char)(me+1)));   /* nobody else wrote here */
 else assert(!big());                         /* still full: asking again is harmless */
 pthread_barrier_wait(&checked);
 return NULL;
}
static void full_house(void){
 pthread_t t[XZ_DRAW_SLOTS+1];unsigned refused=0;
 for(unsigned i=0;i<=XZ_DRAW_SLOTS;i++)assert(!pthread_create(&t[i],NULL,drawer,(void*)(uintptr_t)i));
 pthread_barrier_wait(&claimed);
 for(unsigned i=0;i<=XZ_DRAW_SLOTS;i++){
  refused+=!got[i];
  for(unsigned k=0;k<i;k++)assert(!got[i]||got[i]!=got[k]);
 }
 assert(refused==1&&taken()==XZ_DRAW_SLOTS);
 pthread_barrier_wait(&checked);
 for(unsigned i=0;i<=XZ_DRAW_SLOTS;i++)pthread_join(t[i],NULL);
 assert(!taken());                            /* every exit handed its slot back; drawer() checks it is zero again */
}
static void *churn(void *argument){
 for(unsigned i=0;i<3;i++){struct big *b=big();if(b){assert(all(b,0)||i);memset(b,(int)(uintptr_t)argument,sizeof *b);}}
 return NULL;
}

/* The stem rows from XZ_DRAW_SLOTS+1 threads whose render callbacks all overlap: each surface gets its own thread's
   rows, and the thread without a buffer leaves its stock frame exactly as it was. */
static pthread_barrier_t rendering;
struct job { uint16_t *surface,*scratch,ink; int drawn; };
static int render(void *context,uint16_t *rows,size_t count,size_t stride,int width,int height){
 struct job *j=context;(void)stride;assert(width==536&&count>=(size_t)536*(size_t)height);
 for(size_t i=0;i<(size_t)536*(size_t)height;i++)rows[i]=j->ink;
 pthread_barrier_wait(&rendering);
 return 1;
}
static void *wave_thread(void *argument){
 struct job *j=argument;
 struct xz_native_wave_scene s={.enabled=1,.window_table=0x4d200c,.control_table=0x4d1f30,.control_set=0x1fc2fc,
  .control_clear=0x1fdbe4,.scene_index=2,.visible=1,.gr=0x5000,.hw=0x6000,.width=536,.height=268,.pixel_type=9,
  .flags=0x41000000u,.x=131,.y=18,.right=667,.bottom=286};
 struct xz_native_wave_pair p;uintptr_t me=(uintptr_t)pthread_self();
 assert(xz_native_wave_capture(&p,&s,0x1fd058u,me,j->surface,1072));
 j->drawn=xz_native_wave_finish(&p,&s,me,s.hw,j->scratch,XZ_NATIVE_WAVE_PIXELS,render,j);
 if(!j->drawn)pthread_barrier_wait(&rendering); /* lets the others out, and holds this thread until they have drawn */
 return NULL;
}
static void overlapping_rows(void){
 struct xz_wave_layout g;assert(xz_wave_layout_get(1,&g));
 struct job job[XZ_DRAW_SLOTS+1];pthread_t t[XZ_DRAW_SLOTS+1];unsigned drawn=0;
 for(unsigned i=0;i<=XZ_DRAW_SLOTS;i++){
  uint16_t *pixels=malloc(2*XZ_NATIVE_WAVE_PIXELS*sizeof *pixels);assert(pixels);
  job[i]=(struct job){pixels,pixels+XZ_NATIVE_WAVE_PIXELS,(uint16_t)(0x1100u*(i+1)),0};
  for(unsigned k=0;k<XZ_NATIVE_WAVE_PIXELS;k++)pixels[k]=(uint16_t)(k*7u+1u);
  assert(!pthread_create(&t[i],NULL,wave_thread,&job[i]));
 }
 for(unsigned i=0;i<=XZ_DRAW_SLOTS;i++){
  pthread_join(t[i],NULL);drawn+=!!job[i].drawn;
  if(job[i].drawn)for(unsigned d=0;d<2;d++)for(unsigned k=0;k<536*g.control_height;k++)
   assert(job[i].surface[536*g.control_y[d]+k]==job[i].ink);
  else for(unsigned k=0;k<XZ_NATIVE_WAVE_PIXELS;k++)assert(job[i].surface[k]==(uint16_t)(k*7u+1u));
  free(job[i].surface);
 }
 assert(drawn==XZ_DRAW_SLOTS);
}

int main(void){
 assert(!pthread_barrier_init(&claimed,NULL,XZ_DRAW_SLOTS+2)&&!pthread_barrier_init(&checked,NULL,XZ_DRAW_SLOTS+2));
 assert(!pthread_barrier_init(&rendering,NULL,XZ_DRAW_SLOTS+1));
#ifdef XZ_COUNT_ALLOCATIONS
 assert(!resident());
#endif
 idle_threads();
#ifdef XZ_COUNT_ALLOCATIONS
 assert(!resident());
 big_prepare(1);assert(resident()==BIG/4096);          /* exactly the slots asked for */
#endif
 big_prepare(1);big_prepare(99);xz_native_wave_prepare(); /* again, and more than there are: harmless */
 assert(!taken());idle_threads();
 puts("PASS 48 threads that never draw hold no slot and touch no page");
 full_house();full_house();
 puts("PASS each drawing thread has its own zeroed buffer, no allocation; one too many is refused; exits hand back");
 for(unsigned round=0;round<40;round++){
  pthread_t t[3];
  for(unsigned i=0;i<3;i++)assert(!pthread_create(&t[i],NULL,churn,(void*)(uintptr_t)(round+i+1)));
  for(unsigned i=0;i<3;i++)pthread_join(t[i],NULL);
 }
 assert(!taken());
 puts("PASS 120 short-lived drawing threads never run out");
 overlapping_rows();overlapping_rows();
 puts("PASS overlapping stem rows stay per thread; without a buffer the stock frame is untouched");
 return 0;
}
