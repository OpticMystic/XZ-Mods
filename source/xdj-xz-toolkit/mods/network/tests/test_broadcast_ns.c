/* Real netlink in a throwaway network namespace: an address added through linux_os.c carries its subnet broadcast
 * (eth0 showed Bcast:0.0.0.0 after MODS DHCP followed a lease on the unit, 2026-11-25).
 * Run: unshare --net sh -c 'ip link add xzdummy0 type dummy && ip link set xzdummy0 up && ./test_broadcast_ns' */
#define _GNU_SOURCE
#include "../linux.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
static uint64_t now(void *p){(void)p;struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;}
int main(void){
    struct xz_net_linux_io io;struct xz_net_linux_os *os;struct xz_net_linux_config config={"/bin/false","/bin/false",0};
    assert(!xz_net_linux_os_create(&os,&io,&config));
    struct xz_net_control c={NULL,now(NULL)+3000,now,NULL};
    struct xz_net_snapshot s={0};struct xz_net_error e={0};assert(!io.inventory(io.context,&c,&s,&e));
    struct xz_net_identity one,*id=NULL;for(unsigned i=0;i<s.count;i++)if(!strcmp(s.adapter[i].id.name,"xzdummy0")){one=s.adapter[i].id;id=&one;}
    assert(id);one.identity_epoch=1; /* linux.c's detect numbers identities; the raw inventory leaves 0 */
    struct xz_net_address a={.prefix=24};assert(!xz_net_parse_ipv4("192.0.2.80",&a.ip));
    enum xz_net_result r=io.address(io.context,1,id,&a,&c);if(r)printf("add returned %d\n",(int)r);assert(!r);
    FILE *f=popen("ip -4 addr show dev xzdummy0","r");char line[256],all[1024]="";while(fgets(line,sizeof line,f))strncat(all,line,sizeof all-strlen(all)-1);pclose(f);
    fputs(all,stdout);
    assert(strstr(all,"inet 192.0.2.80/24 brd 192.0.2.255"));
    assert(!io.address(io.context,0,id,&a,&c));
    xz_net_linux_os_destroy(os);
    puts("PASS broadcast: an address added through linux_os.c carries its subnet broadcast");
    return 0;
}
