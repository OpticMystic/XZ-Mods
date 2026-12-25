#include "jog_display.h"
#include <string.h>

static unsigned get16(const uint8_t *p) { return p[0]|((unsigned)p[1]<<8); }
static void set16(uint8_t *p,unsigned n) { p[0]=(uint8_t)n;p[1]=(uint8_t)(n>>8); }
static void set32(uint8_t *p,uint32_t n) { unsigned i;for(i=0;i<4;i++)p[i]=(uint8_t)(n>>(8*i)); }
static void swap64(uint8_t *out,const uint8_t *in) { unsigned i;for(i=0;i<64;i++)out[i]=in[i^3u]; }
static int family_id(unsigned command) {
    switch(command) { case 0x21:return 0;case 0x2d:return 1;case 0x30:return 2;case 0x3f:return 3;case 0x2c:return 4;case 0x33:return 5;default:return -1; }
}
enum xz_jd_layout xz_jd_layout_for(unsigned native,int setting,int art_shown) {
    if(XZ_JD_AUTO_PREFERS_ARTWORK&&setting==XZ_JD_SETTING_AUTO&&art_shown)return XZ_JD_LAYOUT_ARTWORK;
    return (enum xz_jd_layout)(native&3u);
}
unsigned xz_jd_art_packets(uint32_t bytes) {
    return bytes&&bytes<=XZ_JD_ART_MAX_BYTES?(bytes+3u+XZ_JD_ART_PAYLOAD-1u)/XZ_JD_ART_PAYLOAD:0;
}
int xz_jd_art_packet(const uint8_t *jpeg,uint32_t bytes,unsigned side,unsigned index,uint8_t p[64]) {
    unsigned count=xz_jd_art_packets(bytes);
    if(!jpeg||!p||(side!=1&&side!=2)||index>=count)return 0;
    uint32_t at=index?index*XZ_JD_ART_PAYLOAD-3u:0;
    unsigned head=index?6u:9u,n=64u-head;
    if(n>bytes-at)n=(unsigned)(bytes-at);
    memset(p,0,64);p[0]=(uint8_t)(side<<4);p[1]=0x33;set16(p+2,index+1u);set16(p+4,count);
    if(!index) { p[6]=(uint8_t)bytes;p[7]=(uint8_t)(bytes>>8);p[8]=(uint8_t)(bytes>>16); }
    memcpy(p+head,jpeg+at,n);return 1;
}
uint32_t xz_jd_crc(const uint8_t p[144]) {
    unsigned i,j;uint32_t crc=0xffff;
    for(i=0;i<144;i++) { crc^=p[i^3u];for(j=0;j<8;j++)crc=(crc>>1)^((crc&1)?0x8408u:0u); }
    return ((~crc)&0xffffu)<<16;
}
int xz_jd_init(struct xz_jd *s,unsigned side,void *memory,size_t bytes,uint32_t fresh) {
    unsigned i;uint8_t *p=(uint8_t *)memory;
    if(!s||!memory||bytes<XZ_JD_STORAGE_BYTES||(side!=1&&side!=2)||!fresh)return XZ_JD_BAD_INPUT;
    memset(s,0,sizeof(*s));s->physical_side=(uint8_t)side;s->selected=(uint8_t)side;s->freshness_ms=fresh;s->setting=XZ_JD_SETTING_UNKNOWN;
    for(i=0;i<6;i++) { struct xz_jd_family *f=&s->family[i];f->capacity=(uint16_t)(i<4?1:i==4?XZ_JD_WAVE_PACKETS:XZ_JD_ART_PACKETS);f->bank[0]=p;p+=f->capacity*64u;f->bank[1]=p;p+=f->capacity*64u; }
    return XZ_JD_OK;
}
void xz_jd_native_epoch(struct xz_jd *s,uint64_t epoch) {
    unsigned i;if(s->native_epoch==epoch)return;s->native_epoch=epoch;
    for(i=0;i<6;i++) { s->family[i].complete=0;s->family[i].next=0;s->family[i].replay=0; }
    if(s->phase==XZ_JD_REPLAY)s->replay_family=0;
}
int xz_jd_capture(struct xz_jd *s,const uint8_t p[64]) {
    int kind=family_id(p[1]);unsigned number,count;struct xz_jd_family *f;
    if(kind<0||(p[0]>>4)!=s->physical_side)return XZ_JD_BAD_INPUT;
    f=&s->family[kind];number=kind?get16(p+2):1;count=kind?get16(p+4):1;
    if(!number||!count||number>count||count>f->capacity) { f->complete=0;f->next=0;return XZ_JD_NOT_READY; }
    if(number==1) { f->building_count=(uint16_t)count;f->next=1; }
    if(number!=f->next||count!=f->building_count) { f->next=0;return XZ_JD_NOT_READY; }
    memcpy(f->bank[f->active^1u]+(number-1u)*64u,p,64);f->next++;
    if(number==count) { f->active^=1u;f->count=(uint16_t)count;f->complete=1;f->version++;f->next=0; }
    return XZ_JD_OK;
}
int xz_jd_ready(const struct xz_jd *s) { unsigned i;if(!s->native_epoch)return 0;for(i=0;i<6;i++)if(!s->family[i].complete)return 0;return 1; }
static int fresh(const struct xz_jd *s,const struct xz_jd_snapshot *p,uint64_t now) {
    return p&&p->logical_deck==s->physical_side+2u&&p->paused<=1&&p->remain<=1&&p->tempo_known==1&&p->vinyl_mode<=1&&p->master_tempo<=1&&
        (p->tempo_range==0||p->tempo_range==6||p->tempo_range==10||p->tempo_range==16||p->tempo_range==100)&&
        p->status_known<=1&&(!p->status_known||(p->cued<=1&&p->master<=1&&p->sync_mode<=XZ_JD_SYNC_BLINK&&
        p->loop_active<=1&&p->slip<=1&&p->slip_active<=1&&p->loop_edit<=2&&p->held_playing<=1&&((!p->loop_active&&!p->loop_kept)||p->loop_out_ms>p->loop_in_ms)))&&
        p->generation&&p->captured_ms<=now&&now-p->captured_ms<=s->freshness_ms&&p->position_ms<=p->length_ms&&p->length_ms<128u*60000u;
}
int xz_jd_select_unavailable(struct xz_jd *s,unsigned deck) {
    if(!s||deck!=s->physical_side+2u)return XZ_JD_BAD_INPUT;
    if(!xz_jd_ready(s))return XZ_JD_NOT_READY;
    if(s->selected!=deck||!s->unavailable) {
        s->phase=XZ_JD_EXTRA_CLEAR;s->clear_next=1;
    }
    s->selected=(uint8_t)deck;s->software_generation=0;s->unavailable=1;
    return XZ_JD_STALE;
}
int xz_jd_select(struct xz_jd *s,unsigned deck,const struct xz_jd_snapshot *p,uint64_t now) {
    if(deck!=s->physical_side&&deck!=s->physical_side+2u)return XZ_JD_BAD_INPUT;
    if(deck==s->physical_side) {
        s->selected=(uint8_t)deck;s->unavailable=0;
        if(s->phase!=XZ_JD_NATIVE&&s->phase!=XZ_JD_NATIVE_CLEAR&&s->phase!=XZ_JD_REPLAY) { s->phase=XZ_JD_NATIVE_CLEAR;s->clear_next=1; }
        return XZ_JD_OK;
    }
    if(!fresh(s,p,now))return XZ_JD_BAD_INPUT;
    if(!xz_jd_ready(s))return XZ_JD_NOT_READY;
    if(s->selected!=deck||s->software_generation!=p->generation||s->unavailable) { s->phase=XZ_JD_EXTRA_CLEAR;s->clear_next=1;s->software_generation=p->generation;s->unavailable=0; }
    s->selected=(uint8_t)deck;return XZ_JD_OK;
}
void xz_jd_clear_packet(unsigned deck,unsigned family,uint8_t p[64]) {
    static const uint8_t command[6]={0,0x2d,0x30,0x3f,0x2c,0x33};
    memset(p,0,64);if(family<1||family>5)return;p[0]=(uint8_t)(deck<<4);p[1]=command[family];p[2]=p[4]=1;if(family==4)p[6]=0x80;
}
static void time_ms(uint8_t *p,uint32_t value) { p[0]=(uint8_t)(value/60000u);p[1]=(uint8_t)((value/1000u)%60u);set16(p+2,value%1000u); }
static void encode_bpm(uint8_t *p,unsigned bpm_x100) {
    unsigned tenths=bpm_x100/10u,whole=tenths/10u;
    p[0]=(uint8_t)whole;p[1]=(uint8_t)(((tenths%10u)<<4)|((whole>>8)&0x0fu));
}
static void set24(uint8_t *p,uint32_t n) { p[0]=(uint8_t)n;p[1]=(uint8_t)(n>>8);p[2]=(uint8_t)(n>>16); }
static int plays(const struct xz_jd_snapshot *s) { return !s->paused||s->held_playing; }
/* While a loop edge is adjusted, stock's time, and with it the needle, is the edge (getLoopAdjustTime). */
static uint32_t shown_ms(const struct xz_jd_snapshot *s) {
    uint32_t ms=s->loop_active&&s->loop_edit==1?s->loop_in_ms:s->loop_active&&s->loop_edit==2?s->loop_out_ms:s->position_ms;
    return ms>s->length_ms?s->length_ms:ms;
}
uint8_t xz_jd_loop_size(uint32_t length_ms,uint32_t bpm_x100) {
    /* Beats times 64, and stock's number for them (ComputeBeatLoop, 0xebd64). A pad, 4/8BEAT or quantized loop is a
     * beat size to the millisecond; the BPM's own rounding adds a part in 5000. */
    static const struct { uint16_t beats64; uint8_t size; } sizes[]={{1,4},{2,5},{4,6},{8,7},{16,8},{32,10},{48,11},{64,12},
        {128,13},{256,14},{512,15},{1024,16},{2048,17},{4096,18},{8192,19},{16384,20},{32768,21}};
    uint64_t have=(uint64_t)length_ms*bpm_x100*64u,slack=(uint64_t)(2u+length_ms/5000u)*bpm_x100*64u;
    if(!length_ms||!bpm_x100)return 1;
    for(unsigned i=0;i<sizeof sizes/sizeof *sizes;i++) {
        uint64_t want=(uint64_t)sizes[i].beats64*6000000u;
        if((have>want?have-want:want-have)<=slack)return sizes[i].size;
    }
    /* A third of a beat: the SLIP LOOP pad. */
    have*=3u;slack*=3u;
    return (have>384000000u?have-384000000u:384000000u-have)<=slack?9:1;
}
uint8_t xz_jd_color(uint32_t rgb) {
    static const uint32_t colors[64]={
        0x0000ff,0x001cff,0x0038ff,0x0054ff,0x0070ff,0x008cff,0x00a8ff,0x00c4ff,0x00e0ff,0x00ffff,0x00ffe8,0x00ffd1,0x00ffba,
        0x00ffa3,0x00ff8c,0x00ff75,0x00ff5e,0x00ff47,0x00ff30,0x00ff1a,0x00ff00,0x1aff00,0x33ff00,0x4dff00,0x66ff00,0x80ff00,
        0x99ff00,0xb3ff00,0xccff00,0xe6ff00,0xffff00,0xffe800,0xffd100,0xffba00,0xffa300,0xff8c00,0xff7500,0xff5e00,0xff4700,
        0xff3000,0xff1a00,0xff0000,0xff0017,0xff002e,0xff0045,0xff005c,0xff0073,0xff008a,0xff00a1,0xff00b8,0xff00cf,0xff00e6,
        0xff00ff,0xe600ff,0xcc00ff,0xb300ff,0x9900ff,0x8000ff,0x6600ff,0x4d00ff,0x3300ff,0x1a00ff,0x000000,0xffffff};
    for(unsigned i=0;rgb&&i<64;i++)if(colors[i]==rgb)return (uint8_t)(i+1u);
    return 0;
}
/* The packet stock's setControllerDisplayData (0xf0a30) builds for the same state; tests/jog_stock_vectors.h. */
static void info(const struct xz_jd_snapshot *s,int on_air,uint8_t p[64]) {
    /* A deck with nothing known: no BPM, cue, loop, slip or sync, no track number. */
    static const uint8_t native_neutral[64]={
        0x10,0x21,0x08,0x00,0x10,0x41,0x01,0x00,0x00,0xde,0x80,0x02,0x03,0xc8,0x01,0x05,
        0x00,0x15,0x03,0x00,0x00,0x00,0x00,0x00,0x00,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
        0xff,0xff,0x00,0x00,0x00,0x00,0x99,0x95,0x00,0x00,0x00,0xff,0xff,0x00,0x00,0x99,
        0x59,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x0d,0x00,0x00};
    memcpy(p,native_neutral,64);p[0]=(uint8_t)(s->logical_deck<<4);p[2]=(uint8_t)(s->paused?0x0a:0x08);
    time_ms(p+0xb,shown_ms(s));time_ms(p+0xf,s->length_ms);p[0x13]=p[0x14]=0xbb;set16(p+0x17,(uint16_t)s->tempo_rate);
    p[4]=(uint8_t)((s->tempo_range==6?1:s->tempo_range==10?2:s->tempo_range==16?3:s->tempo_range==100?4:0)<<4);
    p[4]|=(uint8_t)(s->master_tempo<<2);p[5]=(uint8_t)((p[5]&0xfcu)|s->vinyl_mode);
    if(!s->status_known)return;
    p[3]=(uint8_t)(s->remain?0x08u:0u);
    p[0x3c]=s->key_code;
    p[2]=(uint8_t)(0x08u|(plays(s)?0u:s->cued?0x04u:0x02u));
    p[5]=(uint8_t)((p[5]&~0xb8u)|(s->slip?0x08u:0u)|
        (s->sync_mode==XZ_JD_SYNC_LOCKED?0x10u:s->sync_mode==XZ_JD_SYNC_BLINK?0x20u:0u)|
        (s->master?0x80u:0u));
    if(s->bpm_x100>0) {
        /* Stock rounds to the tenth it shows (PlayerInnards::getStat adds 5). */
        unsigned tenths=(s->bpm_x100+5u)/10u,whole=tenths/10u;
        encode_bpm(p+0x15,s->bpm_x100+5u);
        /* The second copy has its halves swapped, and stock takes its tenths digit from the low byte alone. */
        p[0x26]=(uint8_t)whole;p[0x27]=(uint8_t)((whole>>8&0x0fu)<<4|(tenths&0xffu)%10u);
        /* Native producer: bit 4 unavailable, bit 5 valid BPM. */
        p[9]=(uint8_t)((p[9]&~0x10u)|0x20u);
    }
    if(s->track_bpm_x100>0) {
        /* The track's own BPM is sent ten times finer: tenths in 12 bits, then the hundredths digit. */
        unsigned value=s->track_bpm_x100+5u,tenths=value/10u;
        p[0x2f]=(uint8_t)tenths;p[0x30]=(uint8_t)((tenths>>8&0x0fu)|(value%10u)<<4);
    }
    if(s->cue_known&&s->cue_ms<=s->length_ms)set24(p+0x1f,s->cue_ms);
    if(!s->deck_modes)return;
    p[2]|=s->slip;
    p[3]|=(uint8_t)((on_air?0x02u:0u)|(s->auto_cue?0x04u:0u)|(s->touch&&!s->slip_active?0x10u:0u));
    if(s->master&&s->grid)p[5]&=(uint8_t)~0x40u;
    if(s->quantize) {
        unsigned value=s->quantize_den==1?1:s->quantize_den==2?3:s->quantize_den==4?5:s->quantize_den==8?7:0;
        p[6]=(uint8_t)(0x09u|(value?value+(s->grid?0u:1u):0u)<<4);
    }
    /* The loop, still there while RELOOP can return to it; else the cue point without an end. Bit 23: not looping. */
    if(s->loop_active||s->loop_kept) {
        p[10]=xz_jd_loop_size(s->loop_out_ms-s->loop_in_ms,s->track_bpm_x100);
        set24(p+0x19,s->loop_in_ms);set24(p+0x1c,s->loop_out_ms);
    } else memcpy(p+0x19,p+0x1f,3);
    p[0x1b]=(uint8_t)((p[0x1b]&0x7fu)|(s->loop_active?0u:0x80u));
    time_ms(p+0x22,s->slip_active?s->slip_ms:s->position_ms);
}
/* The cue marks: memory cues 0x2d, stored hot cues 0x30, hot cues 0x3f, in the order stock's display thread takes them
 * (JogCpuCom::selLocalInfo, 0x259138). Bytes 6-9 are the track's length. */
static const uint8_t mark_command[XZ_JD_MARK_FAMILIES]={0x2d,0x3f,0x30};
static void mark_packet(const struct xz_jd_snapshot *s,unsigned family,uint8_t p[64]) {
    memset(p,0,64);p[0]=(uint8_t)(s->logical_deck<<4);p[1]=mark_command[family];p[2]=p[4]=1;
    time_ms(p+6,s->length_ms);
    if(!family) {
        for(unsigned i=0;i<XZ_JD_MEMORY_MARKS;i++) {
            const struct xz_jd_mark *m=&s->marks.memory[i];
            if(!m->kind)continue;
            uint8_t *entry=p+11u+5u*p[10]++;entry[0]=(uint8_t)m->color;time_ms(entry+1,m->ms);
        }
        return;
    }
    const struct xz_jd_mark *list=family==1?s->marks.hot:s->marks.stored;
    for(unsigned i=0;i<XZ_JD_HOT_MARKS;i++)if(list[i].kind) {
        uint8_t *entry=p+10u+6u*i;
        entry[0]=(uint8_t)list[i].kind;
        /* Without a colour of its own a stored hot cue has stock's default: 22, or 36 (orange) for a loop. */
        entry[1]=(uint8_t)(list[i].color?list[i].color:family==1?21u:list[i].kind==XZ_JD_MARK_LOOP?36u:22u);
        time_ms(entry+2,list[i].ms);
    }
}
uint8_t xz_jd_key_code(const char key[8]) {
    static const char names[][4]={
        "C","Am","Db","Bbm","D","Bm","Eb","Cm","E","Dbm","F","Dm",
        "F#","Ebm","G","Em","Ab","Fm","A","F#m","Bb","Gm","B","Abm",
        "C#","A#m","D#","C#m","Gb","D#m","G#","Gbm","A#","G#m"
    };
    static const uint8_t wheel_b[12]={23,13,3,17,7,21,11,1,15,5,19,9};
    if(!key||!memchr(key,0,8))return 0;
    for(unsigned i=0;i<sizeof names/sizeof names[0];i++)if(!strcmp(key,names[i]))return (uint8_t)(i+1u);
    unsigned n=0,i=0;
    while(i<2&&key[i]>='0'&&key[i]<='9'){n=n*10u+(unsigned)(key[i]-'0');i++;}
    if(n>=1&&n<=12&&(key[i]=='A'||key[i]=='B')&&!key[i+1])
        return (uint8_t)(0x80u|(wheel_b[n-1]+(key[i]=='A')));
    return 0;
}
static void quiet_status(uint8_t *p) {
    /* Exact native LED differential proof identifies these status fields.
     * The needle fields are off, as stock has them outside a scan: the display turns the needle from INFO's time.
     * JOG RING stays lit, as on a stock deck without a track. */
    p[0]=0;p[3]&=(uint8_t)~2u;p[4]=(uint8_t)((p[4]&~7u)|1u);p[5]&=(uint8_t)~15u;
    p[0x50]=0;p[0x51]&=(uint8_t)~0x21u;p[0x56]&=(uint8_t)~0x90u;p[0x57]=1;
    p[0x5d]=p[0x5e]=0x7f;p[0x84]=p[0x8b]=0;
}
/* half_ms 0: not flashing. Returns whether the lamp is lit now. */
static uint8_t flash(struct xz_jd *s,enum xz_jd_flasher which,unsigned half_ms,uint64_t now) {
    struct xz_jd_flash *f=&s->flash[which];
    if(f->half_ms!=half_ms) { f->half_ms=(uint16_t)half_ms;f->since_ms=(uint32_t)now; }
    return !half_ms||!(((uint32_t)now-f->since_ms)/half_ms&1u);
}
/* Turned by the clock at one of five steps, not by the position: a scan would only make the needle flicker. Outside a
 * scan stock leaves the needle to the display, which takes it from INFO's time. As in Player::checkLedStat (0x27ff80). */
static unsigned scan_turn(uint32_t ms,unsigned x10) { return ms/(x10>40?2u:x10>=30?3u:x10>10?6u:x10>5?12u:24u)%255u; }
static void scan_needle(struct xz_jd_needle *n,uint8_t *p,const struct xz_jd_snapshot *s,uint64_t now) {
    unsigned x10=(unsigned)(s->scan_x10<0?-s->scan_x10:s->scan_x10);
    if(!x10||!s->position_ms||s->position_ms>=s->length_ms) {
        n->since_ms=(uint32_t)now;n->from=(uint8_t)(s->position_ms%1800u*255u/1800u);n->shift=0;return;
    }
    uint32_t ms=(uint32_t)now-n->since_ms;
    unsigned turn=scan_turn(ms,x10),at=(n->from+(s->scan_x10>0?turn:255u-turn))%255u;
    if(n->scan&&n->scan!=x10) {
        unsigned was=scan_turn(ms,n->scan),old=(n->from+(s->scan_x10>0?was:255u-was)+n->shift)%255u;
        n->shift=(uint8_t)((old+255u-at)%255u);
    }
    n->scan=(uint16_t)x10;
    at=(at+n->shift+32u)%255u;
    p[0]=(uint8_t)at;p[3]|=2u;p[0x5d]=(uint8_t)(at>>7);p[0x5e]=(uint8_t)(at&0x7fu);
}
static void extra_status(struct xz_jd *state,uint8_t *p,const struct xz_jd_snapshot *s,uint64_t now) {
    /* The lamps as stock's Player::checkLedStat (0x27f074) sets them, on the wires JogCpuCom::assemble (0x2591e0) gives
     * them: byte 5 is PLAY, CUE, LOOP IN, LOOP OUT, byte 4 JOG RING, VINYL, SLIP. No other processor has these four keys. */
    int playing=plays(s)&&!s->cue_play,adjust=s->loop_active&&s->loop_edit;
    uint32_t left=s->length_ms-s->position_ms;
    uint8_t vinyl=s->vinyl_mode?1u:0u,slip=s->slip?1u:0u;
    uint8_t play_led=flash(state,XZ_JD_FLASH_PLAY,playing?0u:500u,now);
    /* Flashing where CUE would set a new cue point, off at the track's end, else lit whenever one is set. */
    int away=!plays(s)&&!s->cued;
    uint8_t cue_led=flash(state,XZ_JD_FLASH_CUE,away&&left?250u:0u,now)&&(away?left!=0:s->cue_known);
    uint8_t loop_led=flash(state,XZ_JD_FLASH_LOOP,adjust?150u:s->loop_active?300u:0u,now);
    /* JOG RING INDICATOR: the ring flashes over the last 30 seconds, faster over the last 15. */
    uint8_t ring=flash(state,XZ_JD_FLASH_RING,!s->ring_flash||!left||left>30000u?0u:left>15000u?450u:100u,now);
    uint8_t slip_lamp=slip&&(!s->slip_active||!((uint32_t)now/250u&1u));
    scan_needle(&state->needle,p,s,now);
    uint8_t sync_led=s->sync_mode==XZ_JD_SYNC_BLINK?!((uint32_t)now/250u&1u):s->sync_mode!=XZ_JD_SYNC_OFF;
    p[4]=(uint8_t)((p[4]&~7u)|ring|(vinyl<<1)|(slip<<2));
    p[5]=(uint8_t)((p[5]&~15u)|play_led|(cue_led<<1)|(adjust&&s->loop_edit!=1?0:loop_led<<2)|(adjust&&s->loop_edit!=2?0:loop_led<<3));
    p[0x50]=vinyl;p[0x57]=ring;
    p[0x51]=(uint8_t)((p[0x51]&~0x21u)|slip_lamp);
    p[0x56]=(uint8_t)((p[0x56]&~0x90u)|(sync_led?0x10u:0u)|(s->master?0x80u:0u));
}
/* No track, or nothing known about it. The deck's modes stay lit without a track, as on a stock deck. */
static void unavailable(const struct xz_jd *s,unsigned deck,uint8_t packet[64]) {
    struct xz_jd_snapshot empty={0};
    empty.logical_deck=(uint8_t)deck;
    if(s->idle.known&&deck==s->physical_side+2u) {
        empty.status_known=empty.deck_modes=1;empty.vinyl_mode=s->idle.vinyl;empty.slip=s->idle.slip;
        empty.master_tempo=s->idle.master_tempo;empty.remain=s->idle.remain;empty.auto_cue=s->idle.auto_cue;
    }
    info(&empty,0,packet);
    packet[9]&=0x7f;packet[0x13]=packet[0x14]=0;
}
static int replay(struct xz_jd *s,uint8_t packet[64]) {
    while(s->replay_family<6) {
        struct xz_jd_family *f=&s->family[s->replay_family];
        if(!f->complete)return 0;
        if(f->replay_version!=f->version) { f->replay=0;f->replay_version=f->version; }
        if(f->replay<f->count) { memcpy(packet,f->bank[f->active]+f->replay*64u,64);f->replay++;if(f->replay==f->count)s->replay_family++;return 1; }
        s->replay_family++;
    }
    s->phase=XZ_JD_NATIVE;return 0;
}
static void observe_native(struct xz_jd *s,const uint8_t native[148]){
    unsigned sequence=get16(native+8);
    if(!s->observed||sequence!=s->observed_sequence){
        uint8_t packet[64];swap64(packet,native+12);(void)xz_jd_capture(s,packet);
        s->observed_sequence=(uint16_t)sequence;s->observed=1;s->native_pending=1;
    }
}
static int info_changed(const struct xz_jd_snapshot *a,const struct xz_jd_snapshot *b){
    return a->paused!=b->paused||a->remain!=b->remain||a->tempo_rate!=b->tempo_rate||a->tempo_range!=b->tempo_range||
        a->master_tempo!=b->master_tempo||a->vinyl_mode!=b->vinyl_mode||a->status_known!=b->status_known||
        a->cued!=b->cued||a->master!=b->master||a->sync_mode!=b->sync_mode||a->slip!=b->slip||
        a->bpm_x100!=b->bpm_x100||a->track_bpm_x100!=b->track_bpm_x100||a->key_code!=b->key_code||a->cue_known!=b->cue_known||a->cue_ms!=b->cue_ms||
        a->held_playing!=b->held_playing||a->loop_active!=b->loop_active||a->loop_kept!=b->loop_kept||a->loop_edit!=b->loop_edit||
        a->loop_in_ms!=b->loop_in_ms||a->loop_out_ms!=b->loop_out_ms||a->slip_active!=b->slip_active||a->touch!=b->touch||
        a->auto_cue!=b->auto_cue||a->grid!=b->grid||a->quantize!=b->quantize||a->quantize_den!=b->quantize_den||a->on_air!=b->on_air;
}
/* The next cue mark packet that changed since it was sent, or 0. Stock compares and sends them the same way. */
static int next_mark(struct xz_jd *s,const struct xz_jd_snapshot *snapshot,uint8_t packet[64]){
    if(!snapshot->deck_modes)return 0;
    if(s->marks_length_ms!=snapshot->length_ms){s->marks_length_ms=snapshot->length_ms;s->marks_sent=0;}
    for(unsigned family=0;family<XZ_JD_MARK_FAMILIES;family++){
        const struct xz_jd_marks *now=&snapshot->marks;struct xz_jd_marks *shown=&s->marks_shown;
        const void *from=family==0?(const void *)now->memory:family==1?now->hot:now->stored;
        void *to=family==0?(void *)shown->memory:family==1?shown->hot:shown->stored;
        size_t bytes=family?sizeof now->hot:sizeof now->memory;
        if((s->marks_sent>>family&1u)&&!memcmp(to,from,bytes))continue;
        memcpy(to,from,bytes);s->marks_sent|=(uint8_t)(1u<<family);
        mark_packet(snapshot,family,packet);return 1;
    }
    return 0;
}
static void software_packet(struct xz_jd *s,const struct xz_jd_snapshot *snapshot,uint64_t now,const struct xz_jd_art *art,uint8_t packet[64]){
    int wave=s->software_wave&&s->wave_next<XZ_JD_RGB_WAVE_PACKETS;
    /* The cover follows the waveform in the same gaps, so INFO keeps its rate. */
    int cover=!wave&&art&&art->state==XZ_JD_ART_READY&&s->art_next<xz_jd_art_packets(s->art_bytes);
    int due=!s->have_info||now<s->last_info_ms||now-s->last_info_ms>=20u||s->wave_since_info>=7u||
        info_changed(snapshot,&s->last_info);
    int gap=s->have_info&&(s->after_info||!due);
    /* Stock's order in the gaps: cue marks, waveform, cover. */
    if(gap&&next_mark(s,snapshot,packet)){
        s->wave_since_info++;s->after_info=0;
    }else if(gap&&(wave||cover)){
        if(wave)(void)xz_jd_wave_packet(s->software_wave,s->physical_side,s->wave_next++,packet);
        else(void)xz_jd_art_packet(art->jpeg,art->bytes,s->physical_side,s->art_next++,packet);
        s->wave_since_info++;s->after_info=0;
    }else{
        info(snapshot,snapshot->on_air&&flash(s,XZ_JD_FLASH_ON_AIR,250u,now),packet);
        s->last_info=*snapshot;s->last_info_ms=now;s->have_info=1;
        s->wave_since_info=0;s->after_info=1;
    }
    if(!snapshot->on_air)s->flash[XZ_JD_FLASH_ON_AIR].half_ms=0;
}
static int local_display(const uint8_t frame[148]){
    /* LINK selection alone retains native local commands (captured 0xa0/0xb0,
     * secondary kind 0xc0). A certified host or USB-owned secondary block does
     * not belong to this adapter. */
    return !(frame[2]&0x40u)&&(frame[0x4e]&0x7fu)==0x40u&&
        (!(frame[2]&0x80u)||frame[0x4e]==0xc0u);
}
static void choose_layout(struct xz_jd *s,const uint8_t native[148],int app_mode){
    unsigned count=xz_jd_art_packets(s->art_bytes);
    uint8_t layout=app_mode?XZ_JD_LAYOUT_INFO:(uint8_t)xz_jd_layout_for((native[7]>>4)&3u,s->setting,count&&s->art_next>=count);
    if(layout!=s->layout) { s->layout=layout;s->have_info=0; }
}
static int step_internal(struct xz_jd *s,const uint8_t native[148],const struct xz_jd_snapshot *snapshot,uint64_t now,int app_mode,const uint8_t *art_packet_64,const struct xz_jd_art *art,uint8_t out[148]) {
    uint8_t packet[64];unsigned sequence,new_packet;int emitted=0,result=XZ_JD_OK;
    memcpy(out,native,148);
    if(!local_display(native))return XZ_JD_UNSUPPORTED;
    observe_native(s,native);new_packet=s->native_pending;s->native_pending=0;
    if(s->phase==XZ_JD_EXTRA||s->phase==XZ_JD_EXTRA_CLEAR) {
        int valid=fresh(s,snapshot,now);
        if(!valid) {
            if(!s->unavailable) { s->unavailable=1;s->phase=XZ_JD_EXTRA_CLEAR;s->clear_next=1; }
            result=XZ_JD_STALE;
        } else if(s->unavailable||snapshot->generation!=s->software_generation) {
            s->unavailable=0;s->software_generation=snapshot->generation;s->phase=XZ_JD_EXTRA_CLEAR;s->clear_next=1;
        }
    }
    if(s->phase==XZ_JD_EXTRA_CLEAR||s->phase==XZ_JD_NATIVE_CLEAR) {
        s->have_info=0;s->after_info=0;s->wave_since_info=0;s->wave_next=0;s->art_next=0;
        s->marks_sent=0;
        choose_layout(s,native,app_mode);
        unsigned deck=s->phase==XZ_JD_EXTRA_CLEAR?(app_mode?s->physical_side:s->physical_side+2u):s->physical_side;
        xz_jd_clear_packet(deck,s->clear_next++,packet);emitted=1;
        if(s->clear_next==6) { s->phase=s->phase==XZ_JD_EXTRA_CLEAR?XZ_JD_EXTRA:XZ_JD_REPLAY;s->replay_family=0;for(sequence=0;sequence<6;sequence++){s->family[sequence].replay=0;s->family[sequence].replay_version=s->family[sequence].version;} }
    } else if(s->phase==XZ_JD_EXTRA) {
        choose_layout(s,native,app_mode);
        if(s->unavailable)unavailable(s,app_mode?s->physical_side:s->selected,packet);
        else if(app_mode&&art_packet_64&&art_packet_64[1]==0x33u)memcpy(packet,art_packet_64,64);
        else software_packet(s,snapshot,now,art,packet);
        emitted=1;
    } else if(s->phase==XZ_JD_REPLAY) {
        if((++s->replay_ticks&7u)==0&&s->family[0].complete) { memcpy(packet,s->family[0].bank[s->family[0].active],64);emitted=1; }
        else emitted=replay(s,packet);
        if(!emitted&&s->phase!=XZ_JD_NATIVE) {
            /* Remain in truthful native INFO while an invalidated media epoch
             * is being recaptured. Never replay partial old artwork. */
            if(s->family[0].complete)memcpy(packet,s->family[0].bank[s->family[0].active],64);
            else unavailable(s,s->physical_side,packet);
            emitted=1;
            result=XZ_JD_RESTORING;
        }
    }
    if(emitted) {
        if(!s->ever_owned)s->wire_sequence=(uint16_t)get16(native+8);
        s->ever_owned=1;
        /* Local commands address the physical receiver; frame 0x53 carries the selected deck (or physical side for foreground USB app takeovers). */
        packet[0]=(uint8_t)((packet[0]&15u)|(s->physical_side<<4));
        swap64(out+12,packet);
        /* Stock decks keep stock's own layout, also while their pictures are restored. */
        if(app_mode||s->selected==s->physical_side+2u)
            out[7]=(uint8_t)((out[7]&0xcfu)|(s->layout<<4));
        out[0x53]=(uint8_t)((out[0x53]&15u)|((app_mode?s->physical_side:s->selected)<<4));
        if(!app_mode&&s->selected==s->physical_side+2u) {
            quiet_status(out);
            if(!s->unavailable&&snapshot&&snapshot->status_known)extra_status(s,out,snapshot,now);
            else if(s->unavailable&&s->idle.known) {
                out[4]|=(uint8_t)(s->idle.vinyl<<1|s->idle.slip<<2);out[5]|=0x0cu; /* LOOP IN and OUT are lit without a loop */
                out[0x50]=s->idle.vinyl;out[0x51]|=s->idle.slip;
            }
        }
    }
    if(s->ever_owned) {
        if(emitted||new_packet)s->wire_sequence++;
        set16(out+8,s->wire_sequence);set32(out+144,xz_jd_crc(out));
    }
    return result;
}
int xz_jd_step(struct xz_jd *s,const uint8_t native[148],const struct xz_jd_snapshot *snapshot,uint64_t now,uint8_t out[148]) {
    return step_internal(s,native,snapshot,now,0,NULL,NULL,out);
}
/* Follow the owner's cover. A new one is sent from its first packet; a withdrawn one is cleared from the display. */
static void follow_art(struct xz_jd *s,const struct xz_jd_art *art){
    if(art&&art->state==XZ_JD_ART_BUSY)return;
    uint32_t bytes=art&&art->state==XZ_JD_ART_READY&&art->jpeg&&xz_jd_art_packets(art->bytes)?art->bytes:0;
    uint32_t revision=bytes?art->revision:0;
    if(s->art_bytes==bytes&&s->art_revision==revision)return;
    if(s->art_next&&!bytes&&s->phase==XZ_JD_EXTRA){s->phase=XZ_JD_EXTRA_CLEAR;s->clear_next=1;}
    s->art_bytes=bytes;s->art_revision=revision;s->art_next=0;
}
int xz_jd_prepare(struct xz_jd *s,const uint8_t native[148],unsigned selected,const struct xz_jd_snapshot *snapshot,
 uint64_t now,const struct xz_jd_wave *wave,uint32_t wave_revision,struct xz_jd_transaction *tx){
    return xz_jd_prepare_assets(s,native,selected,snapshot,now,wave,wave_revision,NULL,XZ_JD_SETTING_UNKNOWN,tx);
}
int xz_jd_prepare_assets(struct xz_jd *s,const uint8_t native[148],unsigned selected,const struct xz_jd_snapshot *snapshot,
 uint64_t now,const struct xz_jd_wave *wave,uint32_t wave_revision,const struct xz_jd_art *art,int setting,
 struct xz_jd_transaction *tx){
    if(!local_display(native))return XZ_JD_UNSUPPORTED;
    observe_native(s,native);tx->next=*s;
    tx->selected=selected==s->physical_side?xz_jd_select(&tx->next,selected,NULL,now):
        snapshot?xz_jd_select(&tx->next,selected,snapshot,now):xz_jd_select_unavailable(&tx->next,selected);
    if(tx->next.software_wave!=wave||tx->next.wave_revision!=wave_revision){
        if(tx->next.software_wave&&!wave&&tx->next.phase==XZ_JD_EXTRA){tx->next.phase=XZ_JD_EXTRA_CLEAR;tx->next.clear_next=1;}
        tx->next.software_wave=wave;tx->next.wave_revision=wave_revision;tx->next.wave_next=0;tx->next.have_info=0;
    }
    follow_art(&tx->next,art);tx->next.setting=(int8_t)setting;
    tx->phase_before=tx->next.phase;
    tx->result=step_internal(&tx->next,native,snapshot,now,0,NULL,art,tx->frame);return tx->result;
}
int xz_jd_prepare_app(struct xz_jd *s,const uint8_t native[148],const struct xz_jd_snapshot *snapshot,
 uint64_t now,const struct xz_jd_wave *wave,uint32_t wave_revision,const uint8_t *art_packet_64,
 struct xz_jd_transaction *tx){
    if(!local_display(native))return XZ_JD_UNSUPPORTED;
    observe_native(s,native);tx->next=*s;
    unsigned selected=s->physical_side+2u;
    tx->selected=snapshot?xz_jd_select(&tx->next,selected,snapshot,now):xz_jd_select_unavailable(&tx->next,selected);
    if(tx->next.software_wave!=wave||tx->next.wave_revision!=wave_revision){
        if(tx->next.software_wave&&!wave&&tx->next.phase==XZ_JD_EXTRA){tx->next.phase=XZ_JD_EXTRA_CLEAR;tx->next.clear_next=1;}
        tx->next.software_wave=wave;tx->next.wave_revision=wave_revision;tx->next.wave_next=0;tx->next.have_info=0;
    }
    tx->next.art_bytes=tx->next.art_revision=0;tx->next.art_next=0; /* the app sends its own pictures */
    tx->phase_before=tx->next.phase;
    tx->result=step_internal(&tx->next,native,snapshot,now,1,art_packet_64,NULL,tx->frame);return tx->result;
}
void xz_jd_commit(struct xz_jd *s,const struct xz_jd_transaction *tx){*s=tx->next;}
