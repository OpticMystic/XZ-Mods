/* SPDX-License-Identifier: MIT */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L /* fileno, fstat with -std=c11 */
#endif
#include "usb_file_info.h"
#include "xz_cloexec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define HEAD_CAP (256u*1024u)

static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3]; }
static uint32_t le32(const unsigned char *p) { return (uint32_t)p[3]<<24|(uint32_t)p[2]<<16|(uint32_t)p[1]<<8|p[0]; }

/* An ID3v2 tag in front of the audio: its length (header, body, footer), 0 when there is none. */
static uint32_t id3v2_length(const unsigned char *h, uint32_t n) {
 if(n<10||memcmp(h,"ID3",3)||(h[6]|h[7]|h[8]|h[9])&0x80)return 0;
 uint32_t size=(uint32_t)h[6]<<21|(uint32_t)h[7]<<14|(uint32_t)h[8]<<7|h[9];
 return 10u+size+((h[5]&0x10)?10u:0u);
}

/* ---- MP3 ---- */
struct mp3_frame { int version; /* 3 MPEG1, 2 MPEG2, 0 MPEG2.5 */ uint32_t bitrate, rate, length, samples; int mono; };
static int mp3_header(const unsigned char *p, struct mp3_frame *f) {
 static const uint16_t br1[16]={0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0};
 static const uint16_t br2[16]={0,8,16,24,32,40,48,56,64,80,96,112,128,144,160,0};
 static const uint32_t sr[3]={44100,48000,32000};
 if(p[0]!=0xff||(p[1]&0xe0)!=0xe0)return -1;
 int version=(p[1]>>3)&3,layer=(p[1]>>1)&3,bri=p[2]>>4,sri=(p[2]>>2)&3,pad=(p[2]>>1)&1;
 if(version==1||layer!=1||bri==0||bri==15||sri==3)return -1; /* Layer III only (stock's MP3) */
 f->version=version;
 f->bitrate=version==3?br1[bri]:br2[bri];
 f->rate=sr[sri]>>(version==3?0:version==2?1:2);
 f->samples=version==3?1152u:576u;
 f->length=(version==3?144000u:72000u)*f->bitrate/f->rate+(uint32_t)pad;
 f->mono=((p[3]>>6)&3)==3;
 return f->length>4?0:-1;
}
static void mp3(const unsigned char *h, uint32_t n, uint64_t size, struct xz_usbfi *o) {
 uint32_t at=id3v2_length(h,n);
 struct mp3_frame f;
 /* The first frame header that a second one follows (a false sync in leftover tag bytes does not count). */
 for(;at+4<=n;at++){
  if(mp3_header(h+at,&f))continue;
  struct mp3_frame g;
  if(at+f.length+4<=n&&mp3_header(h+at+f.length,&g))continue;
  break;
 }
 if(at+4>n)return;
 o->sample_rate=f.rate;
 /* Xing / Info after the side information, or VBRI 32 bytes in: the frame count. */
 uint32_t side=f.version==3?(f.mono?17u:32u):(f.mono?9u:17u),frames=0;
 const unsigned char *x=h+at+4+side;
 if(at+4+side+12<=n&&(!memcmp(x,"Xing",4)||!memcmp(x,"Info",4))&&(be32(x+4)&1u))frames=be32(x+8);
 else if(at+4+32+18<=n&&!memcmp(h+at+36,"VBRI",4))frames=be32(h+at+36+14);
 uint64_t audio=size>at?size-at:0;
 if(frames){
  o->duration_ms=(uint32_t)((uint64_t)frames*f.samples*1000u/f.rate);
  if(o->duration_ms)o->bitrate_kbps=(uint32_t)(audio*8u/o->duration_ms);
 }else if(f.bitrate){
  o->bitrate_kbps=f.bitrate;
  o->duration_ms=(uint32_t)(audio*8u/f.bitrate); /* bytes * 8 / kbit/s = ms */
 }
}

/* ---- FLAC: STREAMINFO ---- */
static void flac(const unsigned char *h, uint32_t n, uint64_t size, struct xz_usbfi *o) {
 uint32_t at=id3v2_length(h,n);
 if(at+4+4+34>n||memcmp(h+at,"fLaC",4)||(h[at+4]&0x7f)!=0)return;
 const unsigned char *s=h+at+8;
 uint32_t rate=(uint32_t)s[10]<<12|(uint32_t)s[11]<<4|s[12]>>4;
 uint64_t total=(uint64_t)(s[13]&15)<<32|(uint64_t)s[14]<<24|(uint64_t)s[15]<<16|(uint64_t)s[16]<<8|s[17];
 if(!rate)return;
 o->sample_rate=rate;
 if(total){o->duration_ms=(uint32_t)(total*1000u/rate);if(o->duration_ms)o->bitrate_kbps=(uint32_t)(size*8u/o->duration_ms);}
}

/* ---- WAV: fmt and data chunks ---- */
static void wav(const unsigned char *h, uint32_t n, struct xz_usbfi *o) {
 if(n<12||memcmp(h,"RIFF",4)||memcmp(h+8,"WAVE",4))return;
 uint32_t byterate=0;
 for(uint32_t at=12;at+8<=n;){
  uint32_t len=le32(h+at+4);
  if(!memcmp(h+at,"fmt ",4)&&at+8+16<=n){o->sample_rate=le32(h+at+12);byterate=le32(h+at+16);}
  else if(!memcmp(h+at,"data",4)){
   if(byterate){o->duration_ms=(uint32_t)((uint64_t)len*1000u/byterate);o->bitrate_kbps=byterate*8u/1000u;}
   return;
  }
  if(len>n)return; /* a chunk past what was read (or damaged): stop */
  at+=8+len+(len&1u);
 }
}

/* ---- AIFF: COMM chunk ---- */
static void aiff(const unsigned char *h, uint32_t n, struct xz_usbfi *o) {
 if(n<12||memcmp(h,"FORM",4)||(memcmp(h+8,"AIFF",4)&&memcmp(h+8,"AIFC",4)))return;
 for(uint32_t at=12;at+8<=n;){
  uint32_t len=be32(h+at+4);
  if(!memcmp(h+at,"COMM",4)&&at+8+18<=n){
   const unsigned char *c=h+at+8;
   uint32_t channels=(uint32_t)c[0]<<8|c[1],frames=be32(c+2),bits=(uint32_t)c[6]<<8|c[7];
   int exponent=((c[8]&0x7f)<<8|c[9])-16383;
   uint64_t mantissa=(uint64_t)be32(c+10)<<32|be32(c+14);
   if(exponent<0||exponent>63)return;
   uint32_t rate=(uint32_t)(mantissa>>(63-exponent));
   if(!rate)return;
   o->sample_rate=rate;
   o->duration_ms=(uint32_t)((uint64_t)frames*1000u/rate);
   o->bitrate_kbps=(uint32_t)((uint64_t)rate*channels*bits/1000u);
   return;
  }
  if(len>n)return;
  at+=8+len+(len&1u);
 }
}

int xz_usbfi_parse(const unsigned char *head, uint32_t n, uint64_t size, unsigned type, struct xz_usbfi *out) {
 if(!out)return -1;
 memset(out,0,sizeof *out);
 out->size=size;
 if(!head)return -1;
 switch(type){
 case 1:mp3(head,n,size,out);break;
 case 5:flac(head,n,size,out);break;
 case 11:wav(head,n,out);break;
 case 12:aiff(head,n,out);break;
 default:break;
 }
 return 0;
}
int xz_usbfi_read(const char *path, unsigned type, struct xz_usbfi *out) {
 if(!out)return -1;
 memset(out,0,sizeof *out);
 FILE *f=path?fopen(path,XZ_FOPEN_READ_CLOEXEC):NULL;
 if(!f)return -1;
 struct stat st;
 if(fstat(fileno(f),&st)||st.st_size<0){fclose(f);return -1;}
 uint64_t size=(uint64_t)st.st_size;
 uint32_t want=size<HEAD_CAP?(uint32_t)size:HEAD_CAP;
 unsigned char *head=malloc(want?want:1);
 if(!head){fclose(f);return -1;}
 uint32_t n=(uint32_t)fread(head,1,want,f);
 fclose(f);
 int rc=xz_usbfi_parse(head,n,size,type,out);
 free(head);
 return rc;
}
