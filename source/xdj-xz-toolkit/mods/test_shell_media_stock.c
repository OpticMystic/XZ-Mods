/* SPDX-License-Identifier: MIT */
/* Sticks the stock player mounts and browses, each in a disposable fake /media, /sys/block and mount table:
   MODERN must find every one on the slot stock uses. Stock's slot is the mount directory its udev rule chose
   (/media/usb1 or /media/usb2, written to /proc/udev_usbN with the mount); stock's library check
   (UsbMountManager::hasDbFile, firmware 1.26) takes PIONEER/rekordbox/export.pdb or .PIONEER/rekordbox/export.pdb,
   and its PathDecider takes the first mounted partition of the slot that holds one.
   Prints one PASS or FAIL line per case and the count; exits 1 on any FAIL. */
#define _GNU_SOURCE
#include "shell_media.h"
#include <assert.h>
#include <errno.h>
#include <unistd.h>
#ifdef XZ_SHMEDIA_BEFORE_MOUNTED /* measuring release 0.6.0's header, which had no folders-only notion */
#define xz_shmedia_mounted(paths,slot) 0
#endif

static char base[1024],media[1200],sysblock[1200],mountinfo[1200],mountsfile[1200];
static int passed,failed;
static void directory(const char *path) {
 char copy[4096];snprintf(copy,sizeof copy,"%s",path);
 for(char *p=copy+1;*p;p++)if(*p=='/'){*p=0;assert(!mkdir(copy,0700)||errno==EEXIST);*p='/';}
 assert(!mkdir(copy,0700)||errno==EEXIST);
}
static void file(const char *path,const char *data) {
 FILE *f=fopen(path,"w");assert(f);assert(fputs(data,f)>=0);assert(!fclose(f));
}
/* A block device in sysfs: /sys/block/<disk>/<disk><part> -> devices/<topology>/block/<disk>/<disk><part>. */
static void device(const char *disk,int part,const char *topology,int removable) {
 char path[4096],target[4096],node[4096],name[64];
 snprintf(name,sizeof name,part?"%s%d":"%s",disk,part);
 snprintf(path,sizeof path,"%s/%s",sysblock,disk);directory(path);
 snprintf(path,sizeof path,"%s/%s/removable",sysblock,disk);file(path,removable?"1\n":"0\n");
 snprintf(target,sizeof target,"%s/devices/%s/block/%s%s%s",base,topology,disk,part?"/":"",part?name:"");directory(target);
 if(part){snprintf(node,sizeof node,"%s/%s/%s",sysblock,disk,name);if(symlink(target,node))assert(errno==EEXIST);}
}
/* The mounted root of a partition: /media/usbN/<name>, with an export under folder (NULL = folders only). */
static void root(char *out,size_t cap,int usb,const char *name,const char *folder) {
 snprintf(out,cap,"%s/usb%d/%s",media,usb,name);directory(out);
 char path[4096];snprintf(path,sizeof path,"%s/music",out);directory(path);
 if(folder){
  snprintf(path,sizeof path,"%s/%s/rekordbox",out,folder);directory(path);
  snprintf(path,sizeof path,"%s/%s/rekordbox/export.pdb",out,folder);file(path,"export\n");
 }
}
/* /proc/mounts lines, in mount order; mountinfo stays empty as on the qualified kernels. */
static void table(const char *const *lines) {
 file(mountinfo,"");
 FILE *f=fopen(mountsfile,"w");assert(f);fputs("rootfs / rootfs rw 0 0\n",f);
 for(;*lines;lines++)fprintf(f,"%s\n",*lines);
 assert(!fclose(f));
}
static void check(int ok,const char *name) {
 printf("%s %s\n",ok?"PASS":"FAIL",name);if(ok)passed++;else failed++;
}
static int ends(const char *s,const char *tail) { size_t a=strlen(s),b=strlen(tail);return a>=b&&!strcmp(s+a-b,tail); }
int main(void) {
 char temp[]="/tmp/xz-shell-media-stock-XXXXXX";char *created=mkdtemp(temp);assert(created);
 snprintf(base,sizeof base,"%s",created);snprintf(media,sizeof media,"%s/media",base);
 snprintf(sysblock,sizeof sysblock,"%s/sys/block",base);snprintf(mountinfo,sizeof mountinfo,"%s/mountinfo",base);
 snprintf(mountsfile,sizeof mountsfile,"%s/mounts",base);
 struct xz_shmedia_paths paths={mountinfo,media,sysblock,mountsfile};
 struct xz_shmedia m;char line[3][4400],r[3][2048];

 /* 1. A drive that reports itself fixed (removable 0): portable SSDs and HDDs, many large USB 3 sticks. */
 device("sda",1,"platform/ehci/usb2/2-1/2-1.2/2-1.2:1.0/host0/target0:0:0/0:0:0:0",0);
 root(r[0],sizeof r[0],1,"sda1","PIONEER");
 snprintf(line[0],sizeof line[0],"/dev/sda1 %s fuseblk rw 0 0",r[0]);
 table((const char *[]){line[0],NULL});
 check(xz_shmedia_discover(&paths,0,&m)&&!strcmp(m.root,r[0])&&!xz_shmedia_discover(&paths,1,&m),
       "1 a fixed (removable=0) drive in USB 1 is USB 1");

 /* 2. A stick behind a hub inside the device (card readers, some multi-function drives): port 2-1.2.1. */
 device("sdb",1,"platform/ehci/usb2/2-1/2-1.2/2-1.2.1/2-1.2.1:1.0/host1/target1:0:0/1:0:0:0",1);
 root(r[0],sizeof r[0],1,"sdb1","PIONEER");
 snprintf(line[0],sizeof line[0],"/dev/sdb1 %s vfat rw 0 0",r[0]);
 table((const char *[]){line[0],NULL});
 check(xz_shmedia_discover(&paths,0,&m)&&!strcmp(m.root,r[0]),"2 a stick behind a hub in USB 1 (2-1.2.1) is USB 1");

 /* 3. Mass storage on the device's second interface (composite drives): 2-1.1:1.1. */
 device("sdc",1,"platform/ehci/usb2/2-1/2-1.1/2-1.1:1.1/host2/target2:0:0/2:0:0:0",1);
 root(r[0],sizeof r[0],2,"sdc1","PIONEER");
 snprintf(line[0],sizeof line[0],"/dev/sdc1 %s vfat rw 0 0",r[0]);
 table((const char *[]){line[0],NULL});
 check(xz_shmedia_discover(&paths,1,&m)&&!strcmp(m.root,r[0])&&!xz_shmedia_discover(&paths,0,&m),
       "3 mass storage on interface 1 in USB 2 is USB 2");

 /* 4. The other controller (stock's rule maps 1-1* to usb1). */
 device("sdd",1,"platform/otg/usb1/1-1/1-1:1.0/host3/target3:0:0/3:0:0:0",1);
 root(r[0],sizeof r[0],1,"sdd1","PIONEER");
 snprintf(line[0],sizeof line[0],"/dev/sdd1 %s vfat rw 0 0",r[0]);
 table((const char *[]){line[0],NULL});
 check(xz_shmedia_discover(&paths,0,&m)&&!strcmp(m.root,r[0]),"4 a stick on controller 1 (1-1) mounted as usb1 is USB 1");

 /* 5. The mods' own stick layout: FAT loader partition, exFAT library partition. */
 device("sde",1,"platform/ehci/usb2/2-1/2-1.1/2-1.1:1.0/host4/target4:0:0/4:0:0:0",1);
 device("sde",2,"platform/ehci/usb2/2-1/2-1.1/2-1.1:1.0/host4/target4:0:0/4:0:0:0",1);
 root(r[0],sizeof r[0],2,"sde1",NULL);root(r[1],sizeof r[1],2,"sde2","PIONEER");
 snprintf(line[0],sizeof line[0],"/dev/sde1 %s vfat rw 0 0",r[0]);
 snprintf(line[1],sizeof line[1],"/dev/sde2 %s fuseblk rw 0 0",r[1]);
 table((const char *[]){line[0],line[1],NULL});
 check(xz_shmedia_discover(&paths,1,&m)&&!strcmp(m.root,r[1]),"5 loader partition + library partition: the library partition");

 /* 6. The same layout without a rekordbox export (folders only): mounted, for stock's browser. */
 root(r[2],sizeof r[2],2,"sdf2",NULL);
 device("sdf",1,"platform/ehci/usb2/2-1/2-1.1/2-1.1:1.0/host5/target5:0:0/5:0:0:0",1);
 device("sdf",2,"platform/ehci/usb2/2-1/2-1.1/2-1.1:1.0/host5/target5:0:0/5:0:0:0",1);
 root(r[0],sizeof r[0],2,"sdf1",NULL);
 snprintf(line[0],sizeof line[0],"/dev/sdf1 %s vfat rw 0 0",r[0]);
 snprintf(line[1],sizeof line[1],"/dev/sdf2 %s fuseblk rw 0 0",r[2]);
 table((const char *[]){line[0],line[1],NULL});
 check(!xz_shmedia_discover(&paths,1,&m)&&!m.probe_error&&xz_shmedia_mounted(&paths,1)&&!xz_shmedia_mounted(&paths,0),
       "6 two partitions, folders only: mounted, no export");

 /* 7. Two partitions that both hold an export: the first mounted, as stock's PathDecider picks. */
 device("sdg",1,"platform/ehci/usb2/2-1/2-1.2/2-1.2:1.0/host6/target6:0:0/6:0:0:0",1);
 device("sdg",2,"platform/ehci/usb2/2-1/2-1.2/2-1.2:1.0/host6/target6:0:0/6:0:0:0",1);
 root(r[0],sizeof r[0],1,"sdg1","PIONEER");root(r[1],sizeof r[1],1,"sdg2","PIONEER");
 snprintf(line[0],sizeof line[0],"/dev/sdg1 %s vfat rw 0 0",r[0]);
 snprintf(line[1],sizeof line[1],"/dev/sdg2 %s fuseblk rw 0 0",r[1]);
 table((const char *[]){line[0],line[1],NULL});
 check(xz_shmedia_discover(&paths,0,&m)&&!strcmp(m.root,r[0]),"7 two partitions with exports: the first mounted");

 /* 8. A card reader with two slots (two disks on one port), the library on the second card. */
 device("sdh",1,"platform/ehci/usb2/2-1/2-1.1/2-1.1:1.0/host7/target7:0:0/7:0:0:0",1);
 device("sdi",1,"platform/ehci/usb2/2-1/2-1.1/2-1.1:1.0/host7/target7:0:0/7:0:0:1",1);
 root(r[0],sizeof r[0],2,"sdh1",NULL);root(r[1],sizeof r[1],2,"sdi1","PIONEER");
 snprintf(line[0],sizeof line[0],"/dev/sdh1 %s vfat rw 0 0",r[0]);
 snprintf(line[1],sizeof line[1],"/dev/sdi1 %s vfat rw 0 0",r[1]);
 table((const char *[]){line[0],line[1],NULL});
 check(xz_shmedia_discover(&paths,1,&m)&&!strcmp(m.root,r[1]),"8 card reader, library on the second card");

 /* 9. A library in the hidden folder stock also reads: .PIONEER/rekordbox/export.pdb. */
 device("sdj",1,"platform/ehci/usb2/2-1/2-1.2/2-1.2:1.0/host8/target8:0:0/8:0:0:0",1);
 root(r[0],sizeof r[0],1,"sdj1",".PIONEER");
 snprintf(line[0],sizeof line[0],"/dev/sdj1 %s hfsplus ro 0 0",r[0]);
 table((const char *[]){line[0],NULL});
 check(xz_shmedia_discover(&paths,0,&m)&&!strcmp(m.root,r[0])&&ends(m.database,"/.PIONEER/rekordbox/export.pdb"),
       "9 .PIONEER/rekordbox/export.pdb is a library");

 /* 10. Both folders: PIONEER first, as stock checks it first. */
 {char path[4096];snprintf(path,sizeof path,"%s/PIONEER/rekordbox",r[0]);directory(path);
  snprintf(path,sizeof path,"%s/PIONEER/rekordbox/export.pdb",r[0]);file(path,"export\n");}
 check(xz_shmedia_discover(&paths,0,&m)&&ends(m.database,"/sdj1/PIONEER/rekordbox/export.pdb"),"10 PIONEER before .PIONEER");

 /* Kept: what stock cannot use either is not a stick. */
 /* 11. A mount still listed after its disk left sysfs (a pulled stick's stale FUSE mount). */
 snprintf(line[0],sizeof line[0],"/dev/sdz1 %s/usb1/sdz1 fuseblk rw 0 0",media);
 {char z[2048];root(z,sizeof z,1,"sdz1","PIONEER");}
 table((const char *[]){line[0],NULL});
 check(!xz_shmedia_discover(&paths,0,&m)&&!xz_shmedia_mounted(&paths,0),"11 a stale mount with no device is no stick");
 /* 12. A mount outside /media/usb1 and /media/usb2. */
 snprintf(line[0],sizeof line[0],"/dev/sda1 %s/other/sda1 vfat rw 0 0",base);
 {char z[2048];snprintf(z,sizeof z,"%s/other/sda1/PIONEER/rekordbox",base);directory(z);
  snprintf(z,sizeof z,"%s/other/sda1/PIONEER/rekordbox/export.pdb",base);file(z,"export\n");}
 table((const char *[]){line[0],NULL});
 check(!xz_shmedia_discover(&paths,0,&m)&&!xz_shmedia_discover(&paths,1,&m),"12 a mount outside /media/usb1-2 is no slot");

 (void)&xz_shmedia_system; /* never the host's own mount table */
 (void)&xz_shmedia_refresh;(void)&xz_shmedia_same;
 printf("RESULT %d passed, %d failed\n",passed,failed);
 return failed?1:0;
}
