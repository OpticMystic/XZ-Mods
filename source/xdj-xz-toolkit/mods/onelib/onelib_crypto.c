/* SPDX-License-Identifier: MIT */
#include "onelib_crypto.h"
#include <pthread.h>
#include <string.h>

/* ---- SHA-512 (FIPS 180-4) ---- */
static const uint64_t K[80]={
 0x428a2f98d728ae22ull,0x7137449123ef65cdull,0xb5c0fbcfec4d3b2full,0xe9b5dba58189dbbcull,0x3956c25bf348b538ull,0x59f111f1b605d019ull,
 0x923f82a4af194f9bull,0xab1c5ed5da6d8118ull,0xd807aa98a3030242ull,0x12835b0145706fbeull,0x243185be4ee4b28cull,0x550c7dc3d5ffb4e2ull,
 0x72be5d74f27b896full,0x80deb1fe3b1696b1ull,0x9bdc06a725c71235ull,0xc19bf174cf692694ull,0xe49b69c19ef14ad2ull,0xefbe4786384f25e3ull,
 0x0fc19dc68b8cd5b5ull,0x240ca1cc77ac9c65ull,0x2de92c6f592b0275ull,0x4a7484aa6ea6e483ull,0x5cb0a9dcbd41fbd4ull,0x76f988da831153b5ull,
 0x983e5152ee66dfabull,0xa831c66d2db43210ull,0xb00327c898fb213full,0xbf597fc7beef0ee4ull,0xc6e00bf33da88fc2ull,0xd5a79147930aa725ull,
 0x06ca6351e003826full,0x142929670a0e6e70ull,0x27b70a8546d22ffcull,0x2e1b21385c26c926ull,0x4d2c6dfc5ac42aedull,0x53380d139d95b3dfull,
 0x650a73548baf63deull,0x766a0abb3c77b2a8ull,0x81c2c92e47edaee6ull,0x92722c851482353bull,0xa2bfe8a14cf10364ull,0xa81a664bbc423001ull,
 0xc24b8b70d0f89791ull,0xc76c51a30654be30ull,0xd192e819d6ef5218ull,0xd69906245565a910ull,0xf40e35855771202aull,0x106aa07032bbd1b8ull,
 0x19a4c116b8d2d0c8ull,0x1e376c085141ab53ull,0x2748774cdf8eeb99ull,0x34b0bcb5e19b48a8ull,0x391c0cb3c5c95a63ull,0x4ed8aa4ae3418acbull,
 0x5b9cca4f7763e373ull,0x682e6ff3d6b2b8a3ull,0x748f82ee5defb2fcull,0x78a5636f43172f60ull,0x84c87814a1f0ab72ull,0x8cc702081a6439ecull,
 0x90befffa23631e28ull,0xa4506cebde82bde9ull,0xbef9a3f7b2c67915ull,0xc67178f2e372532bull,0xca273eceea26619cull,0xd186b8c721c0c207ull,
 0xeada7dd6cde0eb1eull,0xf57d4f7fee6ed178ull,0x06f067aa72176fbaull,0x0a637dc5a2c898a6ull,0x113f9804bef90daeull,0x1b710b35131c471bull,
 0x28db77f523047d84ull,0x32caab7b40c72493ull,0x3c9ebe0a15c9bebcull,0x431d67c49c100d4cull,0x4cc5d4becb3e42b6ull,0x597f299cfc657e2aull,
 0x5fcb6fab3ad6faecull,0x6c44198c4a475817ull};
#define ROR(x,c) (((x)>>(c))|((x)<<(64-(c))))
#define BS0(x) (ROR(x,28)^ROR(x,34)^ROR(x,39))
#define BS1(x) (ROR(x,14)^ROR(x,18)^ROR(x,41))
#define SS0(x) (ROR(x,1)^ROR(x,8)^((x)>>7))
#define SS1(x) (ROR(x,19)^ROR(x,61)^((x)>>6))
#define CH(x,y,z) ((z)^((x)&((y)^(z))))
#define MAJ(x,y,z) (((x)&(y))|((z)&((x)|(y))))
/* Eight rounds per step with the variables renamed instead of moved (no register shuffles: 64-bit values cost two
   registers each on the XZ's 32-bit CPU), the message schedule computed first. */
#define ROUND(a,b,c,d,e,f,g,h,i) do{uint64_t t_=h+BS1(e)+CH(e,f,g)+K[i]+w[i];d+=t_;h=t_+BS0(a)+MAJ(a,b,c);}while(0)
static void compress(uint64_t s[8], const uint8_t *p) {
 uint64_t w[80],a=s[0],b=s[1],c=s[2],d=s[3],e=s[4],f=s[5],g=s[6],h=s[7];
 for(int i=0;i<16;i++)w[i]=(uint64_t)p[8*i]<<56|(uint64_t)p[8*i+1]<<48|(uint64_t)p[8*i+2]<<40|(uint64_t)p[8*i+3]<<32|
                          (uint64_t)p[8*i+4]<<24|(uint64_t)p[8*i+5]<<16|(uint64_t)p[8*i+6]<<8|(uint64_t)p[8*i+7];
 for(int i=16;i<80;i++)w[i]=SS1(w[i-2])+w[i-7]+SS0(w[i-15])+w[i-16];
 for(int i=0;i<80;i+=8){
  ROUND(a,b,c,d,e,f,g,h,i);ROUND(h,a,b,c,d,e,f,g,i+1);ROUND(g,h,a,b,c,d,e,f,i+2);ROUND(f,g,h,a,b,c,d,e,i+3);
  ROUND(e,f,g,h,a,b,c,d,i+4);ROUND(d,e,f,g,h,a,b,c,i+5);ROUND(c,d,e,f,g,h,a,b,i+6);ROUND(b,c,d,e,f,g,h,a,i+7);
 }
 s[0]+=a;s[1]+=b;s[2]+=c;s[3]+=d;s[4]+=e;s[5]+=f;s[6]+=g;s[7]+=h;
}
void xz_sha512_init(struct xz_sha512 *s) {
 static const uint64_t iv[8]={0x6a09e667f3bcc908ull,0xbb67ae8584caa73bull,0x3c6ef372fe94f82bull,0xa54ff53a5f1d36f1ull,
  0x510e527fade682d1ull,0x9b05688c2b3e6c1full,0x1f83d9abfb41bd6bull,0x5be0cd19137e2179ull};
 memcpy(s->h,iv,sizeof iv);s->bytes=0;s->used=0;
}
void xz_sha512_update(struct xz_sha512 *s, const void *data, size_t n) {
 const uint8_t *p=data;s->bytes+=n;
 if(s->used){
  size_t take=128-s->used<n?128-s->used:n;
  memcpy(s->block+s->used,p,take);s->used+=take;p+=take;n-=take;
  if(s->used<128)return;
  compress(s->h,s->block);s->used=0;
 }
 for(;n>=128;p+=128,n-=128)compress(s->h,p);
 memcpy(s->block,p,n);s->used=n;
}
void xz_sha512_final(struct xz_sha512 *s, uint8_t out[64]) {
 uint64_t bits=s->bytes*8u;
 s->block[s->used++]=0x80;
 if(s->used>112){memset(s->block+s->used,0,128-s->used);compress(s->h,s->block);s->used=0;}
 memset(s->block+s->used,0,120-s->used);
 for(int i=0;i<8;i++)s->block[120+i]=(uint8_t)(bits>>(56-8*i));
 compress(s->h,s->block);
 for(int i=0;i<8;i++)for(int j=0;j<8;j++)out[8*i+j]=(uint8_t)(s->h[i]>>(56-8*j));
}

/* ---- HMAC-SHA512 and PBKDF2 ---- */
void xz_hmac512_key(struct xz_hmac512 *m, const uint8_t *key, size_t n) {
 uint8_t k[128]={0},pad[128];
 if(n>128){struct xz_sha512 s;xz_sha512_init(&s);xz_sha512_update(&s,key,n);xz_sha512_final(&s,k);}
 else memcpy(k,key,n);
 for(int i=0;i<128;i++)pad[i]=k[i]^0x36;
 xz_sha512_init(&m->inner);xz_sha512_update(&m->inner,pad,128);
 for(int i=0;i<128;i++)pad[i]=k[i]^0x5c;
 xz_sha512_init(&m->outer);xz_sha512_update(&m->outer,pad,128);
}
void xz_hmac512_finish(const struct xz_hmac512 *m, struct xz_sha512 *inner, uint8_t out[64]) {
 uint8_t d[64];xz_sha512_final(inner,d);
 struct xz_sha512 o=m->outer;xz_sha512_update(&o,d,64);xz_sha512_final(&o,out);
}
void xz_hmac512(const struct xz_hmac512 *m, const void *data, size_t n, uint8_t out[64]) {
 struct xz_sha512 in=m->inner;xz_sha512_update(&in,data,n);xz_hmac512_finish(m,&in,out);
}
/* One 64-byte message after the keyed state: both hashes are one block each, so a round costs two compressions. */
static void round64(const struct xz_hmac512 *m, const uint8_t in[64], uint8_t out[64]) {
 uint64_t h[8];uint8_t block[128],d[64];
 memcpy(block,in,64);block[64]=0x80;memset(block+65,0,63);
 /* the length counts the 128-byte key block too: 192 bytes = 1536 bits */
 block[126]=0x06;block[127]=0x00;
 memcpy(h,m->inner.h,sizeof h);compress(h,block);
 for(int i=0;i<8;i++)for(int j=0;j<8;j++)d[8*i+j]=(uint8_t)(h[i]>>(56-8*j));
 memcpy(block,d,64);
 memcpy(h,m->outer.h,sizeof h);compress(h,block);
 for(int i=0;i<8;i++)for(int j=0;j<8;j++)out[8*i+j]=(uint8_t)(h[i]>>(56-8*j));
}
int xz_pbkdf2_sha512(const uint8_t *password, size_t password_n, const uint8_t *salt, size_t salt_n,
                     uint32_t rounds, uint8_t *out, size_t out_n, const int *cancel) {
 if(out_n>64||!rounds)return -1;
 struct xz_hmac512 m;xz_hmac512_key(&m,password,password_n);
 uint8_t u[64],t[64];
 struct xz_sha512 in=m.inner;xz_sha512_update(&in,salt,salt_n);
 static const uint8_t one[4]={0,0,0,1};xz_sha512_update(&in,one,4);xz_hmac512_finish(&m,&in,u);
 memcpy(t,u,64);
 for(uint32_t r=1;r<rounds;r++){
  if(cancel&&!(r&1023)&&__atomic_load_n(cancel,__ATOMIC_ACQUIRE))return -1;
  round64(&m,u,u);
  for(int i=0;i<64;i++)t[i]^=u[i];
 }
 memcpy(out,t,out_n);return 0;
}

/* ---- AES-256 decryption (FIPS 197, the equivalent inverse cipher with 32-bit tables) ---- */
static uint8_t sbox[256],inv_sbox[256];
static uint32_t td[4][256];
static pthread_once_t tables_once=PTHREAD_ONCE_INIT;
static uint8_t xtime(uint8_t x) { return (uint8_t)((x<<1)^((x&0x80)?0x1b:0)); }
static uint8_t mul(uint8_t a, uint8_t b) { uint8_t r=0;while(b){if(b&1)r^=a;a=xtime(a);b>>=1;}return r; }
static void make_tables(void) {
 /* S-box: multiplicative inverse in GF(2^8), then the affine map. */
 uint8_t p=1,q=1;
 do{
  p=(uint8_t)(p^(p<<1)^((p&0x80)?0x1b:0));
  q^=(uint8_t)(q<<1);q^=(uint8_t)(q<<2);q^=(uint8_t)(q<<4);if(q&0x80)q^=0x09;
  uint8_t x=(uint8_t)(q^(uint8_t)((q<<1)|(q>>7))^(uint8_t)((q<<2)|(q>>6))^(uint8_t)((q<<3)|(q>>5))^(uint8_t)((q<<4)|(q>>4)));
  sbox[p]=x^0x63;
 }while(p!=1);
 sbox[0]=0x63;
 for(int i=0;i<256;i++)inv_sbox[sbox[i]]=(uint8_t)i;
 for(int i=0;i<256;i++){
  uint8_t s=inv_sbox[i];
  uint32_t w=(uint32_t)mul(s,0x0e)<<24|(uint32_t)mul(s,0x09)<<16|(uint32_t)mul(s,0x0d)<<8|mul(s,0x0b);
  td[0][i]=w;td[1][i]=w>>8|w<<24;td[2][i]=w>>16|w<<16;td[3][i]=w>>24|w<<8;
 }
}
static uint32_t sub_word(uint32_t w) {
 return (uint32_t)sbox[w>>24]<<24|(uint32_t)sbox[(w>>16)&255]<<16|(uint32_t)sbox[(w>>8)&255]<<8|sbox[w&255];
}
void xz_aes256_decrypt_key(struct xz_aes256 *a, const uint8_t key[32]) {
 pthread_once(&tables_once,make_tables);
 uint32_t w[60];uint8_t rcon=1;
 for(int i=0;i<8;i++)w[i]=(uint32_t)key[4*i]<<24|(uint32_t)key[4*i+1]<<16|(uint32_t)key[4*i+2]<<8|key[4*i+3];
 for(int i=8;i<60;i++){
  uint32_t t=w[i-1];
  if(i%8==0){t=sub_word(t<<8|t>>24)^(uint32_t)rcon<<24;rcon=xtime(rcon);}
  else if(i%8==4)t=sub_word(t);
  w[i]=w[i-8]^t;
 }
 /* Round keys in reverse order; the middle ones through InvMixColumns. */
 for(int r=0;r<=14;r++)for(int j=0;j<4;j++){
  uint32_t k=w[4*(14-r)+j];
  if(r&&r<14)k=td[0][sbox[k>>24]]^td[1][sbox[(k>>16)&255]]^td[2][sbox[(k>>8)&255]]^td[3][sbox[k&255]];
  a->rk[4*r+j]=k;
 }
}
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3]; }
static void put32(uint8_t *p, uint32_t v) { p[0]=(uint8_t)(v>>24);p[1]=(uint8_t)(v>>16);p[2]=(uint8_t)(v>>8);p[3]=(uint8_t)v; }
static void block_decrypt(const uint32_t *rk, const uint8_t in[16], uint8_t out[16]) {
 uint32_t s0=be32(in)^rk[0],s1=be32(in+4)^rk[1],s2=be32(in+8)^rk[2],s3=be32(in+12)^rk[3],t0,t1,t2,t3;
 for(int r=1;r<14;r++){
  const uint32_t *k=rk+4*r;
  t0=td[0][s0>>24]^td[1][(s3>>16)&255]^td[2][(s2>>8)&255]^td[3][s1&255]^k[0];
  t1=td[0][s1>>24]^td[1][(s0>>16)&255]^td[2][(s3>>8)&255]^td[3][s2&255]^k[1];
  t2=td[0][s2>>24]^td[1][(s1>>16)&255]^td[2][(s0>>8)&255]^td[3][s3&255]^k[2];
  t3=td[0][s3>>24]^td[1][(s2>>16)&255]^td[2][(s1>>8)&255]^td[3][s0&255]^k[3];
  s0=t0;s1=t1;s2=t2;s3=t3;
 }
 const uint32_t *k=rk+56;
#define LAST(a,b,c,d) ((uint32_t)inv_sbox[(a)>>24]<<24|(uint32_t)inv_sbox[((b)>>16)&255]<<16|(uint32_t)inv_sbox[((c)>>8)&255]<<8|inv_sbox[(d)&255])
 put32(out,LAST(s0,s3,s2,s1)^k[0]);put32(out+4,LAST(s1,s0,s3,s2)^k[1]);
 put32(out+8,LAST(s2,s1,s0,s3)^k[2]);put32(out+12,LAST(s3,s2,s1,s0)^k[3]);
#undef LAST
}
void xz_aes256_cbc_decrypt(const struct xz_aes256 *a, const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n) {
 uint8_t prev[16],cur[16];memcpy(prev,iv,16);
 for(size_t at=0;at+16<=n;at+=16){
  memcpy(cur,in+at,16);block_decrypt(a->rk,cur,out+at);
  for(int i=0;i<16;i++)out[at+i]^=prev[i];
  memcpy(prev,cur,16);
 }
}
