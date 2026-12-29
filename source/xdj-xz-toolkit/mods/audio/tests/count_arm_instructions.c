/* SPDX-License-Identifier: MIT */
/* QEMU plugin API v1 (QEMU 7.2+): count executed guest instructions, including libc.
   Kept to this small stable API so the check needs no QEMU development package. */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
typedef uint64_t qemu_plugin_id_t;
struct qemu_plugin_tb;
extern size_t qemu_plugin_tb_n_insns(const struct qemu_plugin_tb *);
extern void qemu_plugin_register_vcpu_tb_exec_inline(struct qemu_plugin_tb *,int,void *,uint64_t);
extern void qemu_plugin_register_vcpu_tb_trans_cb(qemu_plugin_id_t,void (*)(qemu_plugin_id_t,struct qemu_plugin_tb *));
extern void qemu_plugin_register_atexit_cb(qemu_plugin_id_t,void (*)(qemu_plugin_id_t,void *),void *);
int qemu_plugin_version=1;
static uint64_t instructions;
static void translated(qemu_plugin_id_t id,struct qemu_plugin_tb *tb){
    (void)id;qemu_plugin_register_vcpu_tb_exec_inline(tb,0,&instructions,qemu_plugin_tb_n_insns(tb));
}
static void finished(qemu_plugin_id_t id,void *unused){
    (void)id;(void)unused;fprintf(stderr,"ARM_INSTRUCTIONS=%llu\n",(unsigned long long)instructions);
}
int qemu_plugin_install(qemu_plugin_id_t id,const void *info,int argc,char **argv){
    (void)info;(void)argc;(void)argv;
    qemu_plugin_register_vcpu_tb_trans_cb(id,translated);qemu_plugin_register_atexit_cb(id,finished,NULL);return 0;
}
