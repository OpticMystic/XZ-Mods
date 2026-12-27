/* SPDX-License-Identifier: MIT */
/* The real usb_release.c over the gig's mount table, sysfs, notices and umount (kernel.c). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "gig.h"
#include "../../clock_compat.h" /* has a syscall of its own */
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#define open gig_open
#define stat(path, out) gig_stat(path, out)
#define syscall gig_syscall
#include "../../usb_release.c"
