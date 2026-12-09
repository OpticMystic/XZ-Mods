/* SPDX-License-Identifier: MIT */
/* Test tool for mods/onelib (verify.py compares its output with builder/onelibrary.py, the oracle).
     onelib_dump DB            reads "table col col ..." lines on stdin; per line prints "T table", one line per row
                               ("rowid|value|value..."; N null, I<int>, F<%.17g>, S<hex>, B<hex>), then "E <code>"
     onelib_dump --stats DB    open statistics as one line
     onelib_dump --crypto HEX  SHA-512, HMAC-SHA512 (key "key"), PBKDF2 (salt "salt", 1000 rounds, 32 bytes) of the
                               bytes, and AES-256-CBC decryption of them under key 00..1f, iv 00..0f */
#include "onelib.h"
#include "onelib_crypto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void hex(const void *p, size_t n) { const unsigned char *b=p;for(size_t i=0;i<n;i++)printf("%02x",b[i]); }
static int row(void *user, int64_t rowid, const struct xz_onelib_value *v) {
 int n=*(int *)user;
 printf("%lld",(long long)rowid);
 for(int i=0;i<n;i++){
  putchar('|');
  switch(v[i].type){
  case XZ_OL_NULL:putchar('N');break;
  case XZ_OL_INT:printf("I%lld",(long long)v[i].i);break;
  case XZ_OL_REAL:printf("F%.17g",v[i].r);break;
  case XZ_OL_TEXT:putchar('S');hex(v[i].s,v[i].n);break;
  case XZ_OL_BLOB:putchar('B');hex(v[i].s,v[i].n);break;
  }
 }
 putchar('\n');
 return 0;
}
static int unhex(const char *s, unsigned char *out, size_t cap) {
 size_t n=strlen(s)/2;
 if(n>cap)return -1;
 for(size_t i=0;i<n;i++){unsigned v;if(sscanf(s+2*i,"%2x",&v)!=1)return -1;out[i]=(unsigned char)v;}
 return (int)n;
}
int main(int argc, char **argv) {
 if(argc==3&&!strcmp(argv[1],"--crypto")){
  static unsigned char in[1<<16];int n=unhex(argv[2],in,sizeof in);
  if(n<0)return 2;
  struct xz_sha512 s;unsigned char out[64];
  xz_sha512_init(&s);xz_sha512_update(&s,in,(size_t)n);xz_sha512_final(&s,out);printf("sha512 ");hex(out,64);putchar('\n');
  struct xz_hmac512 m;xz_hmac512_key(&m,(const unsigned char *)"key",3);xz_hmac512(&m,in,(size_t)n,out);printf("hmac ");hex(out,64);putchar('\n');
  xz_pbkdf2_sha512(in,(size_t)n,(const unsigned char *)"salt",4,1000,out,32,NULL);printf("pbkdf2 ");hex(out,32);putchar('\n');
  unsigned char key[32],iv[16];for(int i=0;i<32;i++)key[i]=(unsigned char)i;for(int i=0;i<16;i++)iv[i]=(unsigned char)i;
  struct xz_aes256 a;xz_aes256_decrypt_key(&a,key);
  static unsigned char plain[1<<16];size_t m16=(size_t)n/16*16;xz_aes256_cbc_decrypt(&a,iv,in,plain,m16);
  printf("aes ");hex(plain,m16);putchar('\n');
  return 0;
 }
 int stats=argc==3&&!strcmp(argv[1],"--stats");
 if(argc!=2&&!stats){fprintf(stderr,"usage: onelib_dump [--stats] DB\n");return 2;}
 struct xz_onelib *L;int rc=xz_onelib_open(argv[stats?2:1],NULL,&L);
 if(rc){printf("OPEN %d %s\n",rc,xz_onelib_error_text(rc));return 1;}
 if(stats){
  const struct xz_onelib_stats *st=xz_onelib_stats(L);
  printf("pages=%u stored=%u wal_frames=%u wal_pages=%u read=%u kdf_ms=%u cached=%d\n",st->pages,st->stored_pages,st->wal_frames,
   st->wal_pages,st->pages_read,st->kdf_ms,st->key_cached);
  xz_onelib_close(L);return 0;
 }
 char line[8192];
 while(fgets(line,sizeof line,stdin)){
  const char *names[128];int n=0;char *save=NULL,*table=strtok_r(line," \r\n",&save);
  if(!table)continue;
  for(char *t;n<128&&(t=strtok_r(NULL," \r\n",&save));)names[n++]=t;
  printf("T %s\n",table);
  rc=xz_onelib_scan(L,table,names,n,row,&n);
  printf("E %d\n",rc);
 }
 xz_onelib_close(L);
 return 0;
}
