/* SPDX-License-Identifier: GPL-2.0-only */
/* The guest of vcpu.c: src/guest.s, and _high, which tries device accesses at high addresses with the MMU off. */
    .text
    .globl _code, _code_end, _high, _high_end
#include "../src/guest.s"

    .p2align 11
_high:                                  /* the vectors are at the start; they are also the way in */
    b       1f
    .p2align 9
    b       9f                          /* +0x200: synchronous, from this level with its own stack */
1:  adr     x0, _high
    msr     vbar_el1, x0
    isb
    mov     x19, #0x0a000000            /* port: 0 PARange, 8 ESR, 16 FAR, 24 value read, 32 step */
    mov     x20, #0x80000000
    ldr     x21, [x20, #8]              /* the address to try */
    mrs     x0, id_aa64mmfr0_el1
    str     x0, [x19]
    ldr     w1, [x21]
    str     x1, [x19, #24]
    mov     w2, #0x1234
    movk    w2, #0x8765, lsl #16
    str     w2, [x21]
    mov     x0, #1
    str     x0, [x19, #32]
    ldr     x1, [x21]
    str     x1, [x19, #24]
2:  mov     w0, #0x84000000             /* SYSTEM_OFF */
    add     w0, w0, #8
    smc     #0
9:  mrs     x0, esr_el1
    str     x0, [x19, #8]
    mrs     x0, far_el1
    str     x0, [x19, #16]
    b       2b
_high_end:
