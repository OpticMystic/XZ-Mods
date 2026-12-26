/* SPDX-License-Identifier: MIT */
/* What xz_attach.c copies into the player: position-independent ARM code, about 300 bytes, no libc of its own.
 *
 * xz_boot_enter runs on the borrowed thread, which was sleeping in a system call. It starts one ordinary thread and
 * puts everything back: r0-r12, sp, lr, pc, the flags and the floating-point registers a function may change.
 * xz_boot_worker is that ordinary thread: it opens the two libraries and calls the runtime's attach function.
 *
 * Offsets into struct xz_boot (bootstrap.h), which checks them. */
#define B_STATE 4
#define B_ANSWER 8
#define B_PTHREAD_CREATE 16
#define B_ATTR_INIT 20
#define B_ATTR_STACK 24
#define B_ATTR_DETACH 28
#define B_ATTR_INHERIT 32
#define B_DLOPEN 36
#define B_DLSYM 40
#define B_DLERROR 44
#define B_WORKER 48
#define B_RECEIVER 52
#define B_MODS 56
#define B_SYMBOL 60
#define B_CONFIG 64
#define B_THREAD 68
#define B_CORES 72
#define B_ATTR 80
#define B_SAID 144
#define SAID_MOST 175

    .syntax unified
    .arch armv7-a
    .fpu neon
    .arm
    .text
    .align 4
    .global xz_boot_code
    .global xz_boot_enter
    .global xz_boot_worker
    .global xz_boot_code_end
xz_boot_code:

/* r0: struct xz_boot. sp: 16 words written by xz_attach.c: cpsr, then r0-r12, lr, pc, ending at the thread's own
 * sp, so the last load leaves sp where the thread had it. */
xz_boot_enter:
    mov     r4, r0
    mov     r5, sp
    bic     sp, sp, #7
    vmrs    r6, fpscr
    vpush   {d0-d7}
    vpush   {d16-d31}
    mov     r7, #1
    str     r7, [r4, #B_STATE]
    add     r0, r4, #B_ATTR
    ldr     ip, [r4, #B_ATTR_INIT]
    blx     ip
    add     r0, r4, #B_ATTR
    mov     r1, #0x100000
    ldr     ip, [r4, #B_ATTR_STACK]
    blx     ip
    add     r0, r4, #B_ATTR
    mov     r1, #1                      /* PTHREAD_CREATE_DETACHED */
    ldr     ip, [r4, #B_ATTR_DETACH]
    blx     ip
    add     r0, r4, #B_ATTR
    mov     r1, #1                      /* PTHREAD_EXPLICIT_SCHED: SCHED_OTHER whatever this thread is */
    ldr     ip, [r4, #B_ATTR_INHERIT]
    blx     ip
    add     r0, r4, #B_THREAD
    add     r1, r4, #B_ATTR
    ldr     r2, [r4, #B_WORKER]
    mov     r3, r4
    ldr     ip, [r4, #B_PTHREAD_CREATE]
    blx     ip
    cmp     r0, #0
    beq     1f
    str     r0, [r4, #B_ANSWER]
    mov     r7, #100                    /* XZ_BOOT_NO_THREAD */
    dmb
    str     r7, [r4, #B_STATE]
1:  vpop    {d16-d31}
    vpop    {d0-d7}
    vmsr    fpscr, r6
    mov     sp, r5
    ldr     r0, [sp], #4
    msr     cpsr_fs, r0
    ldmia   sp!, {r0-r12, lr}
    ldr     pc, [sp], #4

xz_boot_worker:
    push    {r4-r7, lr}
    sub     sp, sp, #4
    mov     r4, r0
    mov     r0, #0                      /* cores 0 to 2: core 3 is the audio's */
    mov     r1, #4
    add     r2, r4, #B_CORES
    mov     r7, #241                    /* sched_setaffinity */
    svc     #0
    mov     r7, #2
    str     r7, [r4, #B_STATE]
    ldr     r0, [r4, #B_RECEIVER]
    bl      open_library
    mov     r7, #3
    str     r7, [r4, #B_STATE]
    ldr     r0, [r4, #B_MODS]
    bl      open_library
    mov     r7, #4
    str     r7, [r4, #B_STATE]
    ldr     r1, [r4, #B_SYMBOL]
    ldr     ip, [r4, #B_DLSYM]
    blx     ip
    cmp     r0, #0
    beq     refused
    mov     r5, r0
    mov     r7, #5
    str     r7, [r4, #B_STATE]
    ldr     r0, [r4, #B_CONFIG]
    blx     r5
    str     r0, [r4, #B_ANSWER]
    mov     r7, #6                      /* XZ_BOOT_ANSWERED */
    b       finished

/* r0: path. Returns the handle, or does not return. */
open_library:
    push    {r4, lr}
    movw    r1, #0x102                  /* RTLD_NOW | RTLD_GLOBAL */
    ldr     ip, [r4, #B_DLOPEN]
    blx     ip
    cmp     r0, #0
    popne   {r4, pc}
    add     sp, sp, #8
refused:
    ldr     ip, [r4, #B_DLERROR]
    blx     ip
    cmp     r0, #0
    beq     2f
    add     r1, r4, #B_SAID
    mov     r2, #SAID_MOST
1:  ldrb    r3, [r0], #1
    strb    r3, [r1], #1
    cmp     r3, #0
    beq     2f
    subs    r2, r2, #1
    bne     1b
2:
    mov     r7, #101                    /* XZ_BOOT_NO_LIBRARY */
finished:
    dmb
    str     r7, [r4, #B_STATE]
    mov     r0, #0
    add     sp, sp, #4
    pop     {r4-r7, pc}
    .align 2
xz_boot_code_end:
    .section .note.GNU-stack,"",%progbits
