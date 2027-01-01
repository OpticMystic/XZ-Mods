/* SPDX-License-Identifier: MIT */
/* Real worker estimator, with only the PCM file read replaced by immutable fixture memory. */
#define _POSIX_C_SOURCE 200809L
#define xz_oc_read rate_fixture_read
#ifndef XZ_STREAM_SOURCE
#define XZ_STREAM_SOURCE "../overcue_stream.c"
#endif
#include XZ_STREAM_SOURCE
#undef xz_oc_read
#include <assert.h>
#ifdef NDEBUG
#error assertions must be enabled
#endif
int rate_fixture_read(struct xz_oc_file *f,int64_t first,size_t count,int16_t *out){
    const int16_t *pcm=f->live_context;
    for(size_t i=0;i<count;i++)for(unsigned c=0;c<2;c++)
        out[i*2+c]=pcm&&first+(int64_t)i>=0&&(uint64_t)(first+(int64_t)i)<f->bytes/4?pcm[(first+(int64_t)i)*2+c]:0;
    return 0;
}
static void read_exact(FILE *f,void *p,size_t n){assert(fread(p,1,n,f)==n);}
static uint32_t u32(FILE *f){uint32_t n;read_exact(f,&n,4);return n;}
int main(int argc,char **argv){
    setvbuf(stdout,NULL,_IOLBF,0);
    assert(argc>=2);
    if(!strcmp(argv[1],"native")){
        assert(argc==3);struct xz_oc_stream s={0};s.rate=s.source_rate=44100;
        snprintf(s.source,sizeof s.source,"%s",argv[2]);
        struct xz_stem_media *m=xz_stem_media_open(s.source,XZ_STEM_MEDIA_UNTRIMMED_ALL);
        assert(m&&xz_stem_media_rate(m)==48000);xz_stem_media_close(m);
        assert(!file_align_step(&s)&&s.file_align==-1&&!s.media);
        puts("PASS native 48 kHz file / 44.1 kHz output: file alignment defers to the output-rate capture; equal-rate estimator");
        return 0;
    }
    FILE *f=fopen(argv[1],"rb");assert(f);char magic[4];read_exact(f,magic,4);assert(!memcmp(magic,"R3A1",4));
    struct xz_oc_stream s={0};s.rate=u32(f);uint32_t frames=u32(f);s.capture.runs=u32(f);
    double want;read_exact(f,&want,8);unsigned disposition=u32(f),reach=u32(f);
    s.capture.count=u32(f);assert(s.capture.runs<=CAPTURE_RUNS&&s.capture.count<=CAPTURE);
    for(unsigned r=0;r<s.capture.runs;r++){
        read_exact(f,&s.capture.run[r].position,8);s.capture.run[r].at=u32(f);s.capture.run[r].count=u32(f);
    }
    s.capture.low=s.capture.run[0].position;
    s.capture.high=s.capture.run[s.capture.runs-1].position+s.capture.run[s.capture.runs-1].count;
    read_exact(f,s.capture.pcm,s.capture.count*2*sizeof(float));
    int16_t *stem=malloc((size_t)frames*4);assert(stem);read_exact(f,stem,(size_t)frames*4);assert(fgetc(f)==EOF);fclose(f);
    s.assets.roles=s.role_count=4;s.assets.sample_rate=s.source_rate=44100;s.assets.frames=frames;
    for(unsigned r=0;r<4;r++)s.assets.role[r].bytes=(uint64_t)frames*4;
    s.assets.role[0].live_context=stem;
    int passes=argc>2?atoi(argv[2]):1,got=0,missing=0;double offset=0,scale=1,score=0;
    /* A warm estimate keeps decoder/I/O setup out of the before/after instruction difference. */
    if(argc>2)align_estimate_within(&s,&s.capture,(int)reach,&offset,&scale,&score,&missing);
    for(int p=0;p<passes;p++)got=align_estimate_within(&s,&s.capture,(int)reach,&offset,&scale,&score,&missing);
    printf("%s rate=%u accepted=%d want=%.3f offset=%.3f error=%.4f score=%.6f bits=%a/%a/%a\n",argv[1],s.rate,got,want,offset,fabs(offset-want),(double)s.diag_best,offset,scale,score);
    if(argc<=2){
        assert(got>=0&&!missing);
        if(disposition==1)assert(got==1);
        if(disposition==0)assert(got==0);
        if(got){
            assert(fabs(offset-want)<=0.100001&&score>=0.995);
            s.offset=offset;s.scale=scale;publish_alignment(&s);
            assert(stream_scale(&s)==1.0); /* common-band attenuation is not a stem gain */
        }
    }
    free(stem);return 0;
}
