/* SPDX-License-Identifier: MIT */
/* The rows MODERN gives stock for tracks only in Device Library Plus (plus_rows.h). Pure data: no stock calls. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "plus_rows.h"
#include <pthread.h>
#include <string.h>
#include "xz_mutex.h"

#define PLUS_BASE 0x40000000u

struct xz_plus_counters xz_plus_counters;
static pthread_mutex_t lock = XZ_MUTEX_INITIALIZER;
static struct { struct xz_plus_row row; uint64_t age; int used; } rows[XZ_PLUS_ROWS];
static uint64_t clock_age;
static int active;

enum xz_plus_table xz_plus_table_of(const char *name) {
 if(!name)return XZ_PLUS_T_NONE;
 static const char *const names[XZ_PLUS_T_COUNT]={"djdbContent","djdbArtist","djdbAlbum","djdbGenre","djdbKey","djdbLabel"};
 for(int t=0;t<XZ_PLUS_T_COUNT;t++)if(!strcmp(name,names[t]))return (enum xz_plus_table)t;
 return XZ_PLUS_T_NONE;
}

unsigned xz_plus_file_type(const char *file_name) {
 const char *dot=file_name?strrchr(file_name,'.'):NULL;
 if(!dot)return 0;
 char e[8];size_t n=strlen(dot+1);
 if(!n||n>=sizeof e)return 0;
 for(size_t i=0;i<=n;i++){char c=dot[1+i];e[i]=(char)(c>='A'&&c<='Z'?c+32:c);}
 if(!strcmp(e,"mp3"))return 1;
 if(!strcmp(e,"m4a")||!strcmp(e,"mp4")||!strcmp(e,"aac"))return 4;
 if(!strcmp(e,"flac"))return 5;
 if(!strcmp(e,"wav"))return 11;
 if(!strcmp(e,"aif")||!strcmp(e,"aiff"))return 12;
 return 0;
}

int xz_plus_utf16(uint16_t *out, size_t cap, const char *s) {
 if(!out||!cap)return -1;
 size_t n=0;out[0]=0;
 if(!s)return 0;
 const unsigned char *p=(const unsigned char *)s;
 while(*p){
  uint32_t c;int more;
  if(*p<0x80){c=*p;more=0;}
  else if((*p&0xe0)==0xc0){c=*p&0x1f;more=1;}
  else if((*p&0xf0)==0xe0){c=*p&0x0f;more=2;}
  else if((*p&0xf8)==0xf0){c=*p&0x07;more=3;}
  else {out[0]=0;return -1;}
  p++;
  for(int k=0;k<more;k++){if((*p&0xc0)!=0x80){out[0]=0;return -1;}c=c<<6|(*p&0x3f);p++;}
  if((more==1&&c<0x80)||(more==2&&c<0x800)||(more==3&&(c<0x10000||c>0x10ffff))||(c>=0xd800&&c<=0xdfff)){out[0]=0;return -1;}
  if(c>=0x10000){
   if(n+2>=cap){out[0]=0;return -1;}
   c-=0x10000;out[n++]=(uint16_t)(0xd800|c>>10);out[n++]=(uint16_t)(0xdc00|(c&0x3ff));
  }else{
   if(n+1>=cap){out[0]=0;return -1;}
   out[n++]=(uint16_t)c;
  }
 }
 out[n]=0;
 return 0;
}

/* Text that does not fit is cut at a character boundary (titles, names); only the path must be whole. */
static void text_cut(uint16_t *out, size_t cap, const char *s) {
 if(!xz_plus_utf16(out,cap,s))return;
 char tmp[XZ_PLUS_TEXT_UNITS*3+4];
 size_t n=s?strlen(s):0;if(n>=sizeof tmp)n=sizeof tmp-1;
 memcpy(tmp,s?s:"",n);tmp[n]=0;
 while(n){
  n--;while(n&&((unsigned char)tmp[n]&0xc0)==0x80)n--;
  tmp[n]=0;
  if(!xz_plus_utf16(out,cap,tmp))return;
 }
 out[0]=0;
}

int xz_plus_row_build(struct xz_plus_row *o, const struct xz_plus_source *in) {
 if(!o||!in)return -1;
 memset(o,0,sizeof *o);
 if((in->slot!=0&&in->slot!=1)||in->id<PLUS_BASE||!in->path||in->path[0]!='/')return -1;
 o->slot=in->slot;o->id=in->id;
 if(xz_plus_utf16(o->path,XZ_PLUS_PATH_UNITS,in->path))return -1;
 text_cut(o->title,XZ_PLUS_TEXT_UNITS,in->title);
 text_cut(o->date_added,sizeof o->date_added/sizeof o->date_added[0],in->date_added);
 xz_plus_utf16(o->autoload,sizeof o->autoload/sizeof o->autoload[0],in->autoload_hot_cues?"ON":"");
 uint32_t *v=o->ints;
 v[XZ_PLUS_COL_ARTIST]=in->artist_id;v[XZ_PLUS_COL_ALBUM]=in->album_id;v[XZ_PLUS_COL_GENRE]=in->genre_id;
 v[XZ_PLUS_COL_KEY]=in->key_id;
 v[XZ_PLUS_COL_TEMPO]=in->bpm_x100;
 uint32_t s=in->duration_ms/1000u;v[XZ_PLUS_COL_SECONDS]=s>65535u?65535u:s;
 v[XZ_PLUS_COL_BITRATE]=in->bitrate;
 v[XZ_PLUS_COL_FILE_TYPE]=in->file_type?in->file_type:xz_plus_file_type(in->file_name?in->file_name:in->path);
 v[XZ_PLUS_COL_RATING]=in->rating>5?5:in->rating;
 v[XZ_PLUS_COL_COLOR]=in->color_id<=8?in->color_id:0;
 v[XZ_PLUS_COL_FILE_SIZE]=in->file_size;
 v[XZ_PLUS_COL_ANALYSED]=XZ_PLUS_ANALYSED;
 const struct { int t; uint32_t id; const char *name; } names[]={
  {XZ_PLUS_T_ARTIST,in->artist_id,in->artist},{XZ_PLUS_T_ALBUM,in->album_id,in->album},
  {XZ_PLUS_T_GENRE,in->genre_id,in->genre},{XZ_PLUS_T_KEY,in->key_id,in->key}};
 for(size_t k=0;k<sizeof names/sizeof names[0];k++){
  if(names[k].id<PLUS_BASE)continue; /* the export's own name row, or none */
  o->names[names[k].t].id=names[k].id;
  text_cut(o->names[names[k].t].text,XZ_PLUS_TEXT_UNITS,names[k].name);
 }
 return 0;
}

int xz_plus_rows_put(const struct xz_plus_row *row, const uint32_t *keep, int keep_count) {
 if(!row||row->id<PLUS_BASE||(row->slot!=0&&row->slot!=1))return -1;
 pthread_mutex_lock(&lock);
 int at=-1;
 for(int i=0;i<XZ_PLUS_ROWS&&at<0;i++)if(rows[i].used&&rows[i].row.slot==row->slot&&rows[i].row.id==row->id)at=i;
 for(int i=0;i<XZ_PLUS_ROWS&&at<0;i++)if(!rows[i].used)at=i;
 if(at<0){
  uint64_t oldest=UINT64_MAX;
  for(int i=0;i<XZ_PLUS_ROWS;i++){
   int kept=0;
   for(int k=0;k<keep_count;k++)if(keep&&keep[k]==rows[i].row.id)kept=1;
   if(!kept&&rows[i].age<oldest){oldest=rows[i].age;at=i;}
  }
 }
 if(at>=0){rows[at].row=*row;rows[at].used=1;rows[at].age=++clock_age;xz_plus_counters.put++;}
 if(at>=0)__atomic_store_n(&active,1,__ATOMIC_RELEASE);
 pthread_mutex_unlock(&lock);
 return at>=0?0:-1;
}

void xz_plus_rows_clear_slot(int slot) {
 pthread_mutex_lock(&lock);
 for(int i=0;i<XZ_PLUS_ROWS;i++)if(rows[i].used&&rows[i].row.slot==slot)rows[i].used=0;
 pthread_mutex_unlock(&lock);
}

int xz_plus_rows_count(void) {
 pthread_mutex_lock(&lock);
 int n=0;for(int i=0;i<XZ_PLUS_ROWS;i++)n+=rows[i].used;
 pthread_mutex_unlock(&lock);
 return n;
}

int xz_plus_rows_active(void) { return __atomic_load_n(&active,__ATOMIC_ACQUIRE); }

/* lock held: the row of (slot, id) whose table holds id; slot -1 = the only one there is. */
static const struct xz_plus_row *pick(enum xz_plus_table t, int slot, uint32_t id) {
 const struct xz_plus_row *hit=NULL;int hits=0;
 for(int i=0;i<XZ_PLUS_ROWS;i++){
  if(!rows[i].used||(slot>=0&&rows[i].row.slot!=slot))continue;
  const struct xz_plus_row *r=&rows[i].row;
  int match=t==XZ_PLUS_T_CONTENT?r->id==id:r->names[t].id==id;
  if(!match)continue;
  /* Names: rows of one slot carry the same name for the same id (one Plus library per slot). */
  if(hit&&(t==XZ_PLUS_T_CONTENT||hit->slot!=r->slot))hits++;
  else if(!hit)hits=1;
  if(!hit)hit=r;
 }
 return hits==1?hit:NULL;
}

int xz_plus_rows_find(enum xz_plus_table t, int slot, uint32_t id, struct xz_plus_answer *out) {
 if(!out||t<0||t>=XZ_PLUS_T_COUNT||id<PLUS_BASE)return -1;
 int rc=-1;
 pthread_mutex_lock(&lock);
 const struct xz_plus_row *r=pick(t,slot,id);
 if(r){
  memset(out,0,sizeof *out);
  out->table=t;out->slot=r->slot;out->id=id;
  if(t==XZ_PLUS_T_CONTENT){
   memcpy(out->ints,r->ints,sizeof out->ints);
   memcpy(out->path,r->path,sizeof out->path);memcpy(out->title,r->title,sizeof out->title);
   memcpy(out->date_added,r->date_added,sizeof out->date_added);memcpy(out->autoload,r->autoload,sizeof out->autoload);
  }else{
   out->ints[0]=id;
   memcpy(out->name,r->names[t].text,sizeof out->name);
  }
  rc=0;
 }
 if(rc)xz_plus_counters.missed++;else xz_plus_counters.answers++;
 pthread_mutex_unlock(&lock);
 return rc;
}

static const uint16_t empty_text[1];
enum xz_plus_kind xz_plus_column(const struct xz_plus_answer *a, int c, const uint32_t **value,
                                 const uint16_t **text, size_t *units) {
 static const uint32_t zero;
 const uint16_t *s=NULL;
 if(a->table==XZ_PLUS_T_CONTENT){
  switch(c){
   case XZ_PLUS_COL_PATH:s=a->path;break;
   case XZ_PLUS_COL_TITLE:s=a->title;break;
   case XZ_PLUS_COL_DATE_ADDED:case XZ_PLUS_COL_DATE2:s=a->date_added;break;
   case XZ_PLUS_COL_AUTOLOAD:s=a->autoload;break;
   case XZ_PLUS_COL_COMMENT:s=empty_text;break;
   default:break;
  }
 }else if(c==1)s=a->name;
 if(s){
  size_t n=0;while(s[n])n++;
  if(text)*text=s;
  if(units)*units=n+1;
  return XZ_PLUS_TEXT;
 }
 if(value)*value=c>=0&&c<XZ_PLUS_INTS?&a->ints[c]:&zero;
 return XZ_PLUS_INT;
}
