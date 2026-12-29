/* SPDX-License-Identifier: GPL-2.0-only */
#define _GNU_SOURCE
#ifdef NDEBUG
#error Route status acceptance requires active assertions
#endif
#define XZ_EXTRA_SHM_DIR "shm"
#define XZ_EXTRA_PROC_DIR "proc"
#define XZ_EXTRA_AUTO_UID ((int)geteuid())
#include "../extra_decks.c"
#define main existing_connector_main
#include "../test_extra_decks.c"
#undef main
#include <utime.h>

static _Thread_local int reader_no_io;
int __real_open(const char *,int,...);
int __wrap_open(const char *p,int f,...) { assert(!reader_no_io);return __real_open(p,f); }
ssize_t __real_read(int,void *,size_t);
ssize_t __wrap_read(int fd,void *p,size_t n) { assert(!reader_no_io);return __real_read(fd,p,n); }
FILE *__real_fopen(const char *,const char *);
FILE *__wrap_fopen(const char *p,const char *m) { assert(!reader_no_io);return __real_fopen(p,m); }
int __real_stat(const char *,struct stat *);
int __wrap_stat(const char *p,struct stat *s) { assert(!reader_no_io);return __real_stat(p,s); }
int __real_pthread_mutex_lock(pthread_mutex_t *);
int __wrap_pthread_mutex_lock(pthread_mutex_t *p) { assert(!reader_no_io);return __real_pthread_mutex_lock(p); }

static struct xz_extra_route_status read_status(void) {
 reader_no_io=1;struct xz_extra_route_status s=xz_extra_decks_route_status();reader_no_io=0;return s;
}
static void put(const char *path,const void *s,size_t n) {
 FILE *f=fopen(path,"wb");assert(f);assert(fwrite(s,1,n,f)==n);assert(!fclose(f));
}
static void stamp(const char *path,time_t sec,long ns) {
 struct timespec t[2]={{sec,ns},{sec,ns}};assert(!utimensat(AT_FDCWD,path,t,0));
}
static const char ready_json[]="{\"schema\":\"xz-bridge-status/1\",\"state\":\"ready\",\"reason\":\"READY_CH3_CH4\",\"terminal_reason\":null,\"retryable\":false,\"attempt\":1,\"route_ready\":true}\n";
static void process_stat(char state,unsigned long long born) {
 char text[1024];size_t n=(size_t)snprintf(text,sizeof text,"42 (xz-auto-bridge) %c",state);
 for(int field=4;field<22;field++)n+=(size_t)snprintf(text+n,sizeof text-n," 0");
 snprintf(text+n,sizeof text-n," %llu 0\n",born);put("proc/42/stat",text,strlen(text));
}
static void stale_checks(void) {
 assert(!mkdir("bridge",0700));assert(!mkdir("proc",0700));assert(!mkdir("proc/42",0700));
 put("bridge/bridge.pid","42\n",3);stamp("bridge/bridge.pid",2000,100);
 put("bridge/status.json",ready_json,sizeof ready_json-1);stamp("bridge/status.json",2000,200);
 const char command[]="/dev/shm/xz-auto-4bb9db00a2ab/xz-auto-bridge\0--run\0" "123\0";
 put("proc/42/cmdline",command,sizeof command-1);
 assert(!symlink(command,"proc/42/exe"));
 put("proc/stat","cpu 0\nbtime 1000\n",17);
 process_stat('S',(unsigned long long)sysconf(_SC_CLK_TCK)*100u);
 struct route_bridge b=route_bridge_read("bridge","proc");assert(b.valid);
 assert(route_observed(&b,0,0,0,0,XZ_USB_OK).state==XZ_EXTRA_ROUTE_STARTING);
 stamp("bridge/status.json",2000,99);assert(!route_bridge_read("bridge","proc").valid);
 stamp("bridge/status.json",2000,200);
 process_stat('Z',100);assert(!route_bridge_read("bridge","proc").valid);
 process_stat('S',(unsigned long long)sysconf(_SC_CLK_TCK)*1100u);assert(!route_bridge_read("bridge","proc").valid);
 process_stat('S',100);
 put("proc/42/cmdline","/bin/other\0--run\0" "123\0",21);assert(!route_bridge_read("bridge","proc").valid);
 put("proc/42/cmdline",command,sizeof command-1);
 put("bridge/bridge.pid","43\n",3);assert(!route_bridge_read("bridge","proc").valid);
 put("bridge/bridge.pid","42\n",3);stamp("bridge/bridge.pid",2000,100);
 assert(route_bridge_read("bridge","proc").valid);
 assert(!unlink("proc/42/exe"));assert(!symlink("/bin/other","proc/42/exe"));
 assert(!route_bridge_read("bridge","proc").valid);
 assert(!unlink("bridge/bridge.pid"));assert(!route_bridge_read("bridge","proc").valid);
 puts("PASS stale PID, identity, zombie, process start, missing PID and nanosecond file age");
}
static void mapping_checks(void) {
 #include "route_reason_checks.h"
 struct xz_extra_route_status decks=route_reason_map("WAIT_NATIVE_DECKS",0);
 assert(decks.state==XZ_EXTRA_ROUTE_STARTING&&decks.fail_part==XZ_EXTRA_ROUTE_PART_NONE);
 assert(!strcmp(decks.reason,"Starting decks 3 and 4."));
 for(size_t i=0;i<sizeof route_reasons/sizeof *route_reasons;i++) {
  const struct route_reason *r=&route_reasons[i];assert(strlen(r->sentence)<=80);
  assert(!strstr(r->sentence,"TERMINATED")&&!strstr(r->sentence,"WAIT_")&&!strstr(r->sentence,"XZ"));
 }
 struct route_bridge b={0};
 assert(route_observed(&b,0,0,0,0,XZ_USB_OK).state==XZ_EXTRA_ROUTE_NOT_DETECTED);
 assert(route_observed(&b,0,0,1,0,XZ_USB_OK).state==XZ_EXTRA_ROUTE_LOST);
 assert(route_observed(&b,1,0,0,0,XZ_USB_OK).state==XZ_EXTRA_ROUTE_STARTING);
 assert(route_observed(&b,0,0,0,3,XZ_USB_OK).state==XZ_EXTRA_ROUTE_FAILED);
 assert(route_observed(&b,1,0,0,0,XZ_USB_BUSY).fail_part==XZ_EXTRA_ROUTE_PART_SOCKET);
 assert(route_observed(&b,1,0,0,0,XZ_USB_WRONG_DEVICE).fail_part==XZ_EXTRA_ROUTE_PART_CABLE);
 /* After a replug the helper's own waiting reason wins over a generic LOST; its plain cable wait does not. */
 b=(struct route_bridge){1,"WAIT_NATIVE_PAUSED",""};
 assert(route_observed(&b,0,0,1,0,XZ_USB_OK).state==XZ_EXTRA_ROUTE_WAITING_NATIVE_STOP);
 strcpy(b.reason,"LOOPBACK_MOVED");assert(route_observed(&b,0,0,1,0,XZ_USB_OK).state==XZ_EXTRA_ROUTE_STARTING);
 strcpy(b.reason,"WAIT_LOOPBACK");assert(route_observed(&b,0,0,1,0,XZ_USB_OK).state==XZ_EXTRA_ROUTE_LOST);
 strcpy(b.reason,"ROUTE_DISCONNECTED");assert(route_observed(&b,0,0,1,0,XZ_USB_OK).state==XZ_EXTRA_ROUTE_LOST);
 assert(route_bridge_parse(ready_json,&b));strcpy(b.terminal,"TERMINATED_SIGNAL");
 assert(route_observed(&b,1,0,1,0,XZ_USB_OK).state==XZ_EXTRA_ROUTE_FAILED);
 assert(route_observed(&b,1,1,1,3,XZ_USB_OK).state==XZ_EXTRA_ROUTE_READY);
 assert(route_reason_map("SOME_NEW_PRIVATE_CODE",0).state==XZ_EXTRA_ROUTE_STARTING);
 assert(route_reason_map("SOME_NEW_PRIVATE_CODE",1).state==XZ_EXTRA_ROUTE_FAILED);
 assert(!strstr(route_reason_map("SOME_NEW_PRIVATE_CODE",1).reason,"PRIVATE"));
 assert(!route_bridge_parse("{}",&b));assert(!route_bridge_parse("{\"schema\":\"xz-bridge-status/2\"}",&b));
 char truncated[sizeof ready_json];memcpy(truncated,ready_json,sizeof ready_json);truncated[sizeof ready_json-4]=0;
 assert(!route_bridge_parse(truncated,&b));
 puts("PASS complete bridge reason coverage, unknown reasons, transport truth and LOST distinction");
}
static unsigned wait_entered,wait_done;
static void *fake_connector_wait(void *unused) {
 (void)unused;__atomic_store_n(&wait_entered,1,__ATOMIC_RELEASE);rest(1000);
 __atomic_store_n(&wait_done,1,__ATOMIC_RELEASE);return NULL;
}
static void rescan_checks(void) {
 assert(read_status().state==XZ_EXTRA_ROUTE_NO_ENGINE);
 xz_extra_decks_rescan();assert(!route_scan);
 control_update(CONTROL_AVAILABLE,CONTROL_AVAILABLE);
 pthread_t thread;assert(!pthread_create(&thread,NULL,fake_connector_wait,NULL));
 while(!__atomic_load_n(&wait_entered,__ATOMIC_ACQUIRE))wait_ms(1);
 wait_ms(30);uint32_t began=now_ms();xz_extra_decks_rescan();uint32_t first=route_scan_at;
 assert(read_status().state==XZ_EXTRA_ROUTE_SCANNING);
 for(int i=0;i<50&&!__atomic_load_n(&wait_done,__ATOMIC_ACQUIRE);i++)wait_ms(2);
 assert(__atomic_load_n(&wait_done,__ATOMIC_ACQUIRE));assert((uint32_t)(now_ms()-began)<150u);
 assert(!pthread_join(thread,NULL));
 for(int i=0;i<10;i++)xz_extra_decks_rescan();assert(route_scan_at==first&&route_scan==1);
 route_scan_finish(first+599u,0);assert(route_scan==1); /* request arrived after attempt began */
 route_scan_finish(first+599u,1);assert(route_scan==2);
 xz_extra_decks_rescan();assert(route_scan_at==first&&route_scan==2);
 route_scan_finish(first+600u,2);assert(!route_scan);
 route_scan_at=UINT32_MAX-100u;route_scan=1;
 route_scan_finish(498u,1);assert(route_scan==2);route_scan_finish(499u,2);assert(!route_scan);
 puts("PASS RESCAN wakes 1000 ms wait in <150 ms; idempotent, 600 ms minimum and clock wrap");
}
static unsigned publish_done;
static void *publisher(void *unused) {
 (void)unused;
 for(unsigned i=1;i<30000;i++) {
  struct xz_extra_route_status s=route_message(XZ_EXTRA_ROUTE_STARTING,XZ_EXTRA_ROUTE_PART_NONE,"Starting.");
  snprintf(s.reason,sizeof s.reason,"Check %u.",i);s.fail_part=(enum xz_extra_route_part)(i%5u);
  route_status_publish(s,i,0);
 }
 __atomic_store_n(&publish_done,1,__ATOMIC_RELEASE);return NULL;
}
static void publication_checks(void) {
 struct xz_extra_route_status s=route_message(XZ_EXTRA_ROUTE_NOT_DETECTED,XZ_EXTRA_ROUTE_PART_CABLE,"Waiting.");
 route_status_publish(s,1,0);uint32_t before=read_status().revision;assert(!xz_extra_decks_route_up_since(before));
 s.state=XZ_EXTRA_ROUTE_READY;route_status_publish(s,2,1);
 uint32_t ready=read_status().ready_revision;assert(xz_extra_decks_route_up_since(before));
 assert(read_status().state==XZ_EXTRA_ROUTE_LOST); /* control bit already dropped, cache not updated yet */
 assert(!xz_extra_decks_route_up_since(ready));route_status_publish(s,3,1);assert(read_status().ready_revision==ready);
 s.state=XZ_EXTRA_ROUTE_LOST;route_status_publish(s,4,0);assert(xz_extra_decks_route_up_since(before));
 route_status_publish(s,5,1);assert(xz_extra_decks_route_up_since(ready));
 route_last.revision=UINT32_MAX;route_status_publish(s,6,0);route_status_publish(s,7,1);
 assert(xz_extra_decks_route_up_since(UINT32_MAX));
 route_status_publish(route_message(XZ_EXTRA_ROUTE_STARTING,XZ_EXTRA_ROUTE_PART_NONE,"Check 0."),0,0);
 pthread_t thread;assert(!pthread_create(&thread,NULL,publisher,NULL));unsigned reads=0;
 do {
  s=read_status();unsigned n;assert(sscanf(s.reason,"Check %u.",&n)==1);
  assert(n==s.checked_at_ms&&s.fail_part==(enum xz_extra_route_part)(n%5u));reads++;
 }while(!__atomic_load_n(&publish_done,__ATOMIC_ACQUIRE));
 assert(!pthread_join(thread,NULL));printf("PASS %u consistent concurrent copies; readers perform no IO or mutex calls\n",reads);
}
static void boot_recovery_checks(void) {
 route_ever_up=route_last_up=0;route_faults=0;route_boot_reset();
 control_update(CONTROL_AVAILABLE,CONTROL_AVAILABLE);
 assert(!mkdir("shm",0700));assert(!mkdir("shm/xz-four-deck",0700));
 /* Without staged orchestrator helper scripts, missing bridge.pid reports NOT_DETECTED as before. */
 route_check_status(0,XZ_USB_OK,0);
 assert(read_status().state==XZ_EXTRA_ROUTE_NOT_DETECTED);
 /* Stage orchestrator detach + run.sh scripts in XZ_EXTRA_AUTO_DIR. */
 assert(!mkdir(XZ_EXTRA_AUTO_DIR,0700));
 const char detach_sh[]="#!/bin/sh\nexec \"$1\"\n";
 const char run_sh[]="#!/bin/sh\necho spawned >> shm/spawns\n";
 put(XZ_EXTRA_AUTO_DIR "/detach",detach_sh,sizeof detach_sh-1);
 put(XZ_EXTRA_AUTO_DIR "/run.sh",run_sh,sizeof run_sh-1);
 assert(!chmod(XZ_EXTRA_AUTO_DIR "/detach",0700));
 assert(!chmod(XZ_EXTRA_AUTO_DIR "/run.sh",0700));
 /* 1. Live xz-auto-bridge in /proc before bridge.pid is written (qualify_native hashing):
  *    must report STARTING ("Starting decks 3 and 4.") and must NOT spawn a duplicate helper. */
 const char command[]="/dev/shm/xz-auto-4bb9db00a2ab/xz-auto-bridge\0--run\0" "123\0";
 put("proc/42/cmdline",command,sizeof command-1);
 (void)unlink("proc/42/exe");assert(!symlink(command,"proc/42/exe"));
 process_stat('S',(unsigned long long)sysconf(_SC_CLK_TCK)*100u);
 route_check_status(0,XZ_USB_OK,0);
 assert(read_status().state==XZ_EXTRA_ROUTE_STARTING);
 assert(!strcmp(read_status().reason,"Starting decks 3 and 4."));
 assert(access("shm/spawns",F_OK)!=0&&route_boot_retries==0&&route_boot_pending==1);
 /* 2. Helper exited early during boot before route_ever_up (zombie/absent in /proc, no bridge.pid):
  *    connector automatically re-invokes detach + run.sh and keeps status in STARTING. */
 process_stat('Z',100);
 route_check_status(0,XZ_USB_OK,0);
 assert(read_status().state==XZ_EXTRA_ROUTE_STARTING);
 assert(route_boot_retries==1&&route_boot_pending==1);
 char spawns[128]={0};struct stat st;
 assert(route_read_file("shm/spawns",spawns,sizeof spawns,&st)&&!strcmp(spawns,"spawned\n"));
 /* Rate limit: immediate follow-up check within 2000 ms does not re-spawn; after 2000 ms it retries again. */
 struct route_bridge b={0};
 uint32_t t0=route_boot_retry_at;
 route_boot_recover(&b,0,0,t0+500u,1);
 assert(route_boot_retries==1);
 b=(struct route_bridge){0};
 route_boot_recover(&b,0,0,t0+ROUTE_BOOT_RETRY_INTERVAL_MS,1);
 assert(route_boot_retries==2);
 assert(route_read_file("shm/spawns",spawns,sizeof spawns,&st)&&!strcmp(spawns,"spawned\nspawned\n"));
 /* 3. Permanent terminal refusal in status.json (after bridge.pid unlink) surfaces FAILED without retrying. */
 const char foreign_json[]="{\"schema\":\"xz-bridge-status/1\",\"state\":\"stopped\",\"reason\":\"STOPPED_WITH_ERROR\",\"terminal_reason\":\"TERMINATED_FOREIGN_MODULE\",\"retryable\":false,\"attempt\":0,\"route_ready\":false}\n";
 put("shm/xz-four-deck/status.json",foreign_json,sizeof foreign_json-1);
 route_check_status(0,XZ_USB_OK,0);
 assert(read_status().state==XZ_EXTRA_ROUTE_FAILED);
 assert(route_boot_retries==2&&route_boot_pending==0);
 puts("PASS boot helper qualification grace, automatic helper recovery and permanent refusal surfacing");
}
int main(void) {
 mapping_checks();stale_checks();rescan_checks();publication_checks();boot_recovery_checks();
 puts("PASS route status");return 0;
}
