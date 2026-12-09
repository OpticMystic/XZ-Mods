/* SPDX-License-Identifier: MIT */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* fstatat, dirfd, DT_* with -std=c11 */
#endif
#include "usb_folders.h"
#include "xz_cloexec.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

struct xz_usbf {
 char root[1024];
 struct xz_usbf_folder *folders; uint32_t folder_count, folder_cap;
 struct xz_usbf_file *files; uint32_t file_count, file_cap;
 char *text; size_t text_used, text_cap;
 uint32_t next;        /* breadth-first: the lowest folder id that may still be unread */
 uint32_t want;        /* UINT32_MAX: none */
 uint32_t unread;
 uint32_t too_deep;    /* folders below the 8th level left out */
 int bounded;
};

unsigned xz_usbf_type_of(const char *name) {
 const char *dot=name?strrchr(name,'.'):NULL;
 if(!dot||dot==name)return 0;
 static const struct { const char *ext; unsigned type; } map[]={
  {"mp3",1},{"m4a",4},{"aac",4},{"mp4",4},{"flac",5},{"fla",5},{"wav",11},{"aif",12},{"aiff",12}};
 for(size_t i=0;i<sizeof map/sizeof map[0];i++)if(!strcasecmp(dot+1,map[i].ext))return map[i].type;
 return 0;
}

/* MAnlz_HashFunc (rbp 1.26, 0x1f2a9c) over the path's UTF-16 code units: h = h*0x5bc9 + c, h = h*0x93b5 + c, then
   mod 200003. Malformed UTF-8 bytes count as one unit each (stock never sees them: its paths come from UTF-16). */
uint32_t xz_usbf_anlz_hash(const char *path) {
 uint32_t h=0;
 const unsigned char *s=(const unsigned char *)(path?path:"");
 while(*s){
  uint32_t c=*s++;int extra=0;
  if(c>=0xf0&&c<0xf8){c&=7;extra=3;}else if(c>=0xe0){c&=15;extra=2;}else if(c>=0xc0){c&=31;extra=1;}
  for(;extra&&(*s&0xc0)==0x80;extra--)c=(c<<6)|(*s++&0x3fu);
  if(c>=0x10000u&&c<0x110000u){
   uint32_t hi=0xd800u+((c-0x10000u)>>10),lo=0xdc00u+((c-0x10000u)&0x3ffu);
   h=h*0x5bc9u+hi;h=h*0x93b5u+hi;h=h*0x5bc9u+lo;h=h*0x93b5u+lo;
  }else{h=h*0x5bc9u+c;h=h*0x93b5u+c;}
 }
 return h%200003u;
}
/* The P folder: hash bits 0, 2, 6, 7, 9, 13, 16 as its bits 0..6 (fitted on 1,559 of 1,559 export rows). */
int xz_usbf_anlz_path(const char *path, char *out, size_t capacity) {
 static const int bits[7]={0,2,6,7,9,13,16};
 uint32_t h=xz_usbf_anlz_hash(path),p=0;
 for(int i=0;i<7;i++)p|=((h>>bits[i])&1u)<<i;
 int n=snprintf(out,capacity,"/PIONEER/USBANLZ/P%03X/%08X/ANLZ0000.DAT",(unsigned)p,(unsigned)h);
 return n<0||(size_t)n>=capacity?-1:0;
}

static int grow(void **p, uint32_t *cap, uint32_t need, size_t size) {
 if(need<=*cap)return 0;
 uint32_t next=*cap?*cap:256;
 while(next<need){if(next>UINT32_MAX/2)return -1;next*=2;}
 void *q=realloc(*p,(size_t)next*size);if(!q)return -1;
 *p=q;*cap=next;return 0;
}
static uint32_t text_add(struct xz_usbf *w, const char *s, size_t n) {
 if(w->text_used+n+1>w->text_cap){
  size_t next=w->text_cap?w->text_cap:65536;
  while(next<w->text_used+n+1){if(next>(size_t)UINT32_MAX/2)return UINT32_MAX;next*=2;}
  char *q=realloc(w->text,next);if(!q)return UINT32_MAX;
  w->text=q;w->text_cap=next;
 }
 uint32_t at=(uint32_t)w->text_used;
 memcpy(w->text+at,s,n);w->text[at+n]=0;w->text_used+=n+1;
 return at;
}
int xz_usbf_begin(const char *root, struct xz_usbf **out) {
 if(!out)return -1;
 *out=NULL;
 if(!root||!*root||strlen(root)>=sizeof((struct xz_usbf *)0)->root)return -1;
 struct xz_usbf *w=calloc(1,sizeof *w);
 if(!w)return -1;
 snprintf(w->root,sizeof w->root,"%s",root);
 size_t n=strlen(w->root);while(n>1&&w->root[n-1]=='/')w->root[--n]=0;
 w->want=UINT32_MAX;
 if(text_add(w,"",0)!=0||grow((void **)&w->folders,&w->folder_cap,1,sizeof *w->folders)){xz_usbf_free(w);return -1;}
 w->folders[0]=(struct xz_usbf_folder){0,0,XZ_USBF_UNREAD,0,0,0,0};
 w->folder_count=1;w->unread=1;
 *out=w;return 0;
}
void xz_usbf_free(struct xz_usbf *w) {
 if(!w)return;
 free(w->folders);free(w->files);free(w->text);free(w);
}
uint32_t xz_usbf_folder_count(const struct xz_usbf *w) { return w?w->folder_count:0; }
uint32_t xz_usbf_file_count(const struct xz_usbf *w) { return w?w->file_count:0; }
uint32_t xz_usbf_unread(const struct xz_usbf *w) { return w?w->unread:0; }
int xz_usbf_bounded(const struct xz_usbf *w) { return w?w->bounded:0; }
uint32_t xz_usbf_too_deep(const struct xz_usbf *w) { return w?w->too_deep:0; }
const char *xz_usbf_root(const struct xz_usbf *w) { return w?w->root:""; }
const struct xz_usbf_folder *xz_usbf_folder(const struct xz_usbf *w, uint32_t id) {
 return w&&id<w->folder_count?&w->folders[id]:NULL;
}
const struct xz_usbf_file *xz_usbf_file(const struct xz_usbf *w, uint32_t i) {
 return w&&i<w->file_count?&w->files[i]:NULL;
}
const char *xz_usbf_text(const struct xz_usbf *w, uint32_t at) {
 return w&&at<w->text_used?w->text+at:"";
}
void xz_usbf_want(struct xz_usbf *w, uint32_t folder) {
 if(w&&folder<w->folder_count&&w->folders[folder].state==XZ_USBF_UNREAD)w->want=folder;
}
uint32_t xz_usbf_wanted(const struct xz_usbf *w) {
 return w&&w->want<w->folder_count&&w->folders[w->want].state==XZ_USBF_UNREAD?w->want:UINT32_MAX;
}
int xz_usbf_folder_path(const struct xz_usbf *w, uint32_t folder, char *out, size_t capacity) {
 if(!w||!out||!capacity||folder>=w->folder_count)return -1;
 uint32_t chain[XZ_USBF_MAX_DEPTH+2];int n=0;
 for(uint32_t f=folder;f;f=w->folders[f].parent){
  if(n>=(int)(sizeof chain/sizeof chain[0]))return -1;
  chain[n++]=f;
 }
 size_t used=0;out[0]=0;
 while(n--){
  const char *s=w->text+w->folders[chain[n]].name;size_t len=strlen(s);
  if(used+1+len+1>capacity)return -1;
  out[used++]='/';memcpy(out+used,s,len);used+=len;out[used]=0;
 }
 return (int)used;
}
int xz_usbf_file_path(const struct xz_usbf *w, uint32_t i, char *out, size_t capacity) {
 if(!w||i>=w->file_count)return -1;
 int n=xz_usbf_folder_path(w,w->files[i].folder,out,capacity);
 if(n<0)return -1;
 const char *s=w->text+w->files[i].name;size_t len=strlen(s);
 if((size_t)n+1+len+1>capacity)return -1;
 out[n]='/';memcpy(out+n+1,s,len);out[n+1+len]=0;
 return n+1+(int)len;
}

/* One folder's entries. */
static int read_folder(struct xz_usbf *w, uint32_t id, const int *cancel) {
 char rel[3000],path[4096];
 struct xz_usbf_folder *f=&w->folders[id];
 int n=xz_usbf_folder_path(w,id,rel,sizeof rel);
 if(n<0||snprintf(path,sizeof path,"%s%s",w->root,rel)>=(int)sizeof path){f->state=XZ_USBF_UNREADABLE;return 0;}
 DIR *d=opendir(path[0]?path:"/");
 if(!d){w->folders[id].state=XZ_USBF_UNREADABLE;return 0;}
#ifndef _WIN32
 int fd=dirfd(d);
#endif
 uint8_t depth=w->folders[id].depth;
 uint32_t files=0,folders=0,seen=0;int cut=0,stopped=0;
 struct dirent *e;
 while((e=readdir(d))){
  if(!(++seen&63u)&&cancel&&__atomic_load_n(cancel,__ATOMIC_ACQUIRE)){stopped=1;break;}
  const char *name=e->d_name;
  if(name[0]=='.')continue;  /* ".", "..", and hidden names (DBSA_dir_name_check) */
  int dir;
#ifdef _WIN32
  /* Host tools built for Windows: no d_type, no fstatat; a stat by path. */
  {char entry[4096+256];struct stat st;
   if(snprintf(entry,sizeof entry,"%s/%s",path,name)>=(int)sizeof entry||stat(entry,&st))continue;
   dir=S_ISDIR(st.st_mode);
   if(!dir&&!S_ISREG(st.st_mode))continue;}
#else
  if(e->d_type==DT_DIR)dir=1;
  else if(e->d_type==DT_REG)dir=0;
  else if(e->d_type==DT_UNKNOWN){
   struct stat st;
   if(fstatat(fd,name,&st,0))continue;
   dir=S_ISDIR(st.st_mode);
   if(!dir&&!S_ISREG(st.st_mode))continue;
  }else continue;          /* links, devices, sockets: stock plays files only */
#endif
  size_t len=strlen(name);
  if(dir){
   if(!id&&!strcmp(name,"PIONEER"))continue; /* rekordbox's own folder, not music */
   /* Stock plays files down to the 8th folder level: a folder below it has nothing to load, so it is not shown. */
   if(depth+1>XZ_USBF_MAX_DEPTH){w->too_deep++;continue;}
   if(folders>=XZ_USBF_PER_FOLDER){cut=1;continue;}
   if(w->folder_count>=XZ_USBF_MAX_FOLDERS){w->bounded=1;cut=1;continue;}
   if(grow((void **)&w->folders,&w->folder_cap,w->folder_count+1,sizeof *w->folders)){stopped=1;break;}
   uint32_t at=text_add(w,name,len);
   if(at==UINT32_MAX){stopped=1;break;}
   w->folders[w->folder_count++]=(struct xz_usbf_folder){id,at,XZ_USBF_UNREAD,(uint8_t)(depth+1),0,0,0};
   w->unread++;
   folders++;
   continue;
  }
  unsigned type=xz_usbf_type_of(name);
  if(!type)continue;
  if(files>=XZ_USBF_PER_FOLDER){cut=1;continue;}
  if(w->file_count>=XZ_USBF_MAX_FILES){w->bounded=1;cut=1;continue;}
  if(grow((void **)&w->files,&w->file_cap,w->file_count+1,sizeof *w->files)){stopped=1;break;}
  uint32_t at=text_add(w,name,len);
  if(at==UINT32_MAX){stopped=1;break;}
  w->files[w->file_count++]=(struct xz_usbf_file){id,at,(uint8_t)type};
  files++;
 }
 closedir(d);
 f=&w->folders[id]; /* the array may have moved */
 if(stopped)return -1;
 f->state=XZ_USBF_READ;f->files=files;f->folders=folders;f->cut=(uint8_t)cut;
 return 0;
}
int xz_usbf_step(struct xz_usbf *w, const int *cancel) {
 if(!w)return -1;
 if(cancel&&__atomic_load_n(cancel,__ATOMIC_ACQUIRE))return -1;
 uint32_t id=xz_usbf_wanted(w);
 if(id==UINT32_MAX){
  while(w->next<w->folder_count&&w->folders[w->next].state!=XZ_USBF_UNREAD)w->next++;
  if(w->next>=w->folder_count)return 0;
  id=w->next;
 }
 if(id==w->want)w->want=UINT32_MAX;
 if(read_folder(w,id,cancel))return -1;
 w->unread--;
 return 1;
}
