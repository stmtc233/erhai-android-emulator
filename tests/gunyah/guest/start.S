// Entry of every vCPU, MMU off. The host has written the translation table at 0x80001000: below 1 GiB device memory, above it
// normal cacheable memory, as the host's own mapping, so that both sides see each other's writes.
.section .text.start, "ax"
.globl _start
_start:
    mrs x19, mpidr_el1
    and x19, x19, #0xff
    ldr x0, =0x80300000
    sub x0, x0, x19, lsl #14
    mov sp, x0
    adr x0, vectors
    msr vbar_el1, x0
    mov x0, #0x04ff
    msr mair_el1, x0
    ldr x0, =0x0000000200803519     // 39 bits, 4 KiB, write-back, inner shareable, no TTBR1, 40 bits of IPA
    msr tcr_el1, x0
    ldr x0, =0x80001000
    msr ttbr0_el1, x0
    isb
    tlbi vmalle1
    ic iallu
    dsb nsh
    isb
    mrs x0, sctlr_el1
    mov x1, #0x1005                 // M, C, I
    orr x0, x0, x1
    msr sctlr_el1, x0
    isb
    mov x0, x19
    bl guest_main
1:  wfi
    b 1b

.macro bad n
    .p2align 7
    mov x0, #\n
    b fault
.endm
    .p2align 11
vectors:
    bad 0
    bad 1
    bad 2
    bad 3
    bad 4
    .p2align 7
    sub sp, sp, #192
    stp x0, x1, [sp]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x30, [sp, #144]
    mrs x0, elr_el1
    mrs x1, spsr_el1
    stp x0, x1, [sp, #160]
    bl guest_irq
    ldp x0, x1, [sp, #160]
    msr elr_el1, x0
    msr spsr_el1, x1
    ldp x18, x30, [sp, #144]
    ldp x16, x17, [sp, #128]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8, x9, [sp, #64]
    ldp x6, x7, [sp, #48]
    ldp x4, x5, [sp, #32]
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp]
    add sp, sp, #192
    eret
    bad 6
    bad 7
    bad 8
    bad 9
    bad 10
    bad 11
    bad 12
    bad 13
    bad 14
    bad 15
fault:
    ldr x9, =0x0a000000
    mrs x1, esr_el1
    str x1, [x9]
    mrs x1, elr_el1
    str x1, [x9, #8]
    mrs x1, far_el1
    str x1, [x9, #16]
    str x0, [x9, #24]
    ldr x0, =0x84000008             // reported: SYSTEM_OFF
    smc #0
2:  wfi
    b 2b
