/* SPDX-License-Identifier: MIT */
/* Stem rows on the unthemed CLASSIC waveform surface are laid out in place (native_wave.c
   xz_native_wave_finish_styled_after): the same pixels as the route through the scratch, without the two
   whole-surface copies, and stock's pixels untouched when the rows' renderer declines. */
#include "native_wave.h"
#include "wave_viewport.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef NDEBUG
#error "In-place stem row acceptance requires active assertions"
#endif
enum { GUARD=16 };
static uint16_t surface[XZ_NATIVE_WAVE_PIXELS+GUARD],scratch[XZ_NATIVE_WAVE_PIXELS+GUARD],expect[XZ_NATIVE_WAVE_PIXELS];
static int render_calls,render_ok=1,style_calls,after_calls;
static const uint16_t *render_saw;
/* The rows: a pattern that depends on position, so a misplaced or swapped row shows. */
static int render(void *context,uint16_t *out,size_t count,size_t stride,int width,int height){
    (void)context;render_calls++;render_saw=out;
    assert(stride==536&&width==536&&count==(size_t)536*(size_t)height);
    if(!render_ok){for(size_t i=0;i<count;i++)out[i]=0xdead;return 0;} /* a declining renderer may scribble */
    for(size_t i=0;i<count;i++)out[i]=(uint16_t)(0x8000u|(i*7u&0x7fffu));
    return 1;
}
static void tint(uint16_t *p,uint32_t count){style_calls++;for(uint32_t i=0;i<count;i++)p[i]^=0x0421;}
static void mark(uint16_t *p,uint32_t count){after_calls++;assert(count==XZ_NATIVE_WAVE_PIXELS);p[0]=0xfeed;p[count-1]=0xfeed;}
/* The DECK 3/4 pass of a four-deck frame: writes that depend on what the lane move left under them. */
static int four_calls;static const uint16_t *four_saw;
static void four_lanes(uint16_t *p,uint32_t count){
    four_calls++;four_saw=p;assert(count==XZ_NATIVE_WAVE_PIXELS);
    for(uint32_t i=0;i<count;i+=7)p[i]=(uint16_t)(p[i]*3u+(i&0xffu));
}
static struct xz_native_wave_scene scene(void){
    return (struct xz_native_wave_scene){1,0,0x4d200c,0x4d1f30,0x1fc2fc,0x1fdbe4,
        2,1,100,200,536,268,9,0x41000000,131,18,667,286,1};
}
/* Stock's frame: every pixel distinct by row and column. */
static void stock(void){
    for(unsigned y=0;y<268;y++)for(unsigned x=0;x<536;x++)surface[y*536+x]=(uint16_t)((y*131u+x*3u)&0x7fffu);
    for(unsigned i=0;i<GUARD;i++)surface[XZ_NATIVE_WAVE_PIXELS+i]=0xcafe;
    for(unsigned i=0;i<XZ_NATIVE_WAVE_PIXELS+GUARD;i++)scratch[i]=0xbeef;
}
static int scratch_untouched(void){for(unsigned i=0;i<XZ_NATIVE_WAVE_PIXELS+GUARD;i++)if(scratch[i]!=0xbeef)return 0;return 1;}
static void guards(void){
    for(unsigned i=0;i<GUARD;i++)assert(surface[XZ_NATIVE_WAVE_PIXELS+i]==0xcafe&&scratch[XZ_NATIVE_WAVE_PIXELS+i]==0xbeef);
}
/* What the frame must be, built the way the scratch route builds it: a copy, the lanes moved, the rows placed. */
static void reference(int layout,int style,int after){
    static uint16_t made[536*XZ_NATIVE_WAVE_ROW_HEIGHT*2];
    struct xz_wave_layout g;assert(xz_wave_layout_get(layout,&g));
    memcpy(expect,surface,sizeof expect);
    if(style)for(unsigned i=0;i<XZ_NATIVE_WAVE_PIXELS;i++)expect[i]^=0x0421;
    if(layout){
        size_t row_pixels=536*g.control_height;
        assert(xz_wave_layout_pixels(expect,XZ_NATIVE_WAVE_PIXELS,536,layout));
        for(size_t i=0;i<row_pixels*2;i++)made[i]=(uint16_t)(0x8000u|(i*7u&0x7fffu));
        memcpy(expect+536*g.control_y[0],made,row_pixels*sizeof *made);
        memcpy(expect+536*g.control_y[1],made+row_pixels,row_pixels*sizeof *made);
    }
    if(after){expect[0]=0xfeed;expect[XZ_NATIVE_WAVE_PIXELS-1]=0xfeed;}
}
static int finish(struct xz_native_wave_pair *pair,int layout,int style,int after){
    struct xz_native_wave_scene s=scene();
    assert(xz_native_wave_capture(pair,&s,0x1fd058,7,surface,1072));
    return xz_native_wave_finish_styled_after(pair,&s,7,200,scratch,XZ_NATIVE_WAVE_PIXELS,render,NULL,
        style?tint:NULL,layout,after?mark:NULL);
}
int main(void){
    struct xz_native_wave_pair pair={0};
    unsigned in_place=0,through_scratch=0;
    for(int layout=0;layout<XZ_STEM_LAYOUT_COUNT;layout++)for(int style=0;style<2;style++)for(int after=0;after<2;after++){
        stock();reference(layout,style,after);
        render_calls=style_calls=after_calls=0;render_ok=1;
        int drawn=finish(&pair,layout,style,after);
        if(!layout&&!style&&!after){
            /* Nothing to add: stock's frame is left exactly as it was drawn. */
            assert(!drawn&&!render_calls&&scratch_untouched());
            assert(!memcmp(surface,expect,sizeof expect));guards();continue;
        }
        assert(drawn&&!pair.captured&&!pair.pixels);
        assert(render_calls==(layout?1:0)&&style_calls==style&&after_calls==after);
        assert(!memcmp(surface,expect,sizeof expect));guards();
        if(layout&&!style&&!after){
            /* The usual CLASSIC frame: no whole-surface copy, in either direction. */
            assert(scratch_untouched());
            assert(render_saw<surface||render_saw>=surface+XZ_NATIVE_WAVE_PIXELS); /* rendered apart from the surface */
            in_place++;
        }else{assert(!scratch_untouched());through_scratch++;}
    }
    assert(in_place==XZ_STEM_LAYOUT_COUNT-1&&through_scratch==3*XZ_STEM_LAYOUT_COUNT);
    /* A renderer that declines: stock's pixels are untouched, in place as through the scratch. */
    for(int layout=1;layout<XZ_STEM_LAYOUT_COUNT;layout++)for(int style=0;style<2;style++){
        static uint16_t before[XZ_NATIVE_WAVE_PIXELS];
        stock();memcpy(before,surface,sizeof before);render_calls=0;render_ok=0;
        assert(!finish(&pair,layout,style,0)&&render_calls==1);
        assert(!memcmp(surface,before,sizeof before)&&!pair.captured);guards();
    }
    render_ok=1;
    /* A changed identity rejects before the renderer runs or a pixel moves, in place too. */
    for(int mode=0;mode<8;mode++){
        static uint16_t before[XZ_NATIVE_WAVE_PIXELS];
        struct xz_native_wave_scene s=scene();
        stock();memcpy(before,surface,sizeof before);
        assert(xz_native_wave_capture(&pair,&s,0x1fd058,7,surface,1072));
        uintptr_t thread=7,hw=200;size_t count=XZ_NATIVE_WAVE_PIXELS;uint16_t *buffer=scratch;int layout=XZ_STEM_LAYOUT_BELOW;
        switch(mode){
        case 0:s.enabled=0;break;case 1:s.scene_index=13;break;case 2:s.gr++;break;case 3:s.lifecycle_epoch++;break;
        case 4:thread++;break;case 5:hw++;break;case 6:count--;break;case 7:buffer=surface+1;break;
        }
        render_calls=0;
        assert(!xz_native_wave_finish_styled_after(&pair,&s,thread,hw,buffer,count,render,NULL,NULL,layout,NULL));
        assert(!render_calls&&!memcmp(surface,before,sizeof before)&&!pair.captured);
    }
    {
        struct xz_native_wave_scene s=scene();
        static uint16_t before[XZ_NATIVE_WAVE_PIXELS];
        stock();memcpy(before,surface,sizeof before);
        assert(xz_native_wave_capture(&pair,&s,0x1fd058,7,surface,1072));
        assert(!xz_native_wave_finish_styled_after(&pair,&s,7,200,scratch,XZ_NATIVE_WAVE_PIXELS,NULL,NULL,NULL,XZ_STEM_LAYOUT_BELOW,NULL));
        assert(xz_native_wave_capture(&pair,&s,0x1fd058,7,surface,1072));
        assert(!xz_native_wave_finish_styled_after(&pair,&s,7,200,scratch,XZ_NATIVE_WAVE_PIXELS,render,NULL,NULL,XZ_STEM_LAYOUT_COUNT,NULL));
        assert(!memcmp(surface,before,sizeof before));
    }
    /* Four decks (xz_native_wave_finish_four): the lanes move and the DECK 3/4 pass and the theme pass run on stock's
       surface itself. The same pixels as the route through the scratch, in every lane order, with and without the
       second pass, and no whole-surface copy: the scratch is never written. A bad order moves nothing. */
    unsigned four=0;
    for(int order=0;order<XZ_FOUR_ORDER_COUNT;order++)for(int style=0;style<2;style++){
        struct xz_native_wave_scene s=scene();
        stock();
        memcpy(expect,surface,sizeof expect);
        assert(xz_four_layout_pixels(expect,XZ_NATIVE_WAVE_PIXELS,536,order));
        four_lanes(expect,XZ_NATIVE_WAVE_PIXELS);
        if(style)for(unsigned i=0;i<XZ_NATIVE_WAVE_PIXELS;i++)expect[i]^=0x0421;
        style_calls=0;four_calls=0;
        assert(xz_native_wave_capture(&pair,&s,0x1fd058,7,surface,1072));
        assert(xz_native_wave_finish_four(&pair,&s,7,200,scratch,XZ_NATIVE_WAVE_PIXELS,order,four_lanes,style?tint:NULL));
        assert(four_calls==1&&style_calls==style&&four_saw==surface&&!pair.captured);
        assert(!memcmp(surface,expect,sizeof expect));guards();
        if(!scratch_untouched()){fprintf(stderr,"FAIL four decks, order %d: the frame went through the scratch (two whole-surface copies)\n",order);assert(0);}
        four++;
    }
    {
        struct xz_native_wave_scene s=scene();static uint16_t before[XZ_NATIVE_WAVE_PIXELS];
        stock();memcpy(before,surface,sizeof before);four_calls=0;
        assert(xz_native_wave_capture(&pair,&s,0x1fd058,7,surface,1072));
        assert(!xz_native_wave_finish_four(&pair,&s,7,200,scratch,XZ_NATIVE_WAVE_PIXELS,XZ_FOUR_ORDER_COUNT,four_lanes,tint));
        assert(!four_calls&&!memcmp(surface,before,sizeof before)&&scratch_untouched());
    }
    printf("PASS four decks in place: %u frames pixel-identical to the scratch route with no whole-surface copy\n",four);
    printf("PASS stem rows in place: %u layouts pixel-identical to the scratch route with no whole-surface copy, %u themed or overlaid frames still through the scratch, a declining renderer and a changed identity leave stock's pixels untouched\n",
        in_place,through_scratch);
    return 0;
}
