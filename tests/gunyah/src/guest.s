// The guest. MMU off, interrupts masked: WFI still ends when one is pending.
// RAM starts with eight words: code, mode, port, distributor, redistributors, vCPUs, busy iterations, unused.
// Modes: 0 diagnosis, 1 WFI, 2 busy, 3 even vCPUs WFI and odd ones busy.
// Each vCPU has 256 bytes of port: 0x00 sequence, 0x08 total, 0x10 mismatches (all written), 0x18 command (read),
// 0x20.. diagnosis, 0xf0 "the others are done" (read).
    .p2align 2
_image:
    mov x19, #0x80000000
    ldr x20, [x19]
    br x20

_code:
    mov x19, #0x80000000
    ldp x29, x20, [x19]         // code, mode
    ldp x21, x22, [x19, #16]    // port, distributor
    ldp x23, x24, [x19, #32]    // redistributors, vCPUs
    ldr x25, [x19, #48]         // iterations
    mrs x28, mpidr_el1
    and x28, x28, #0xff
    add x27, x21, x28, lsl #8
    mov x0, #(3 << 20)
    msr cpacr_el1, x0
    isb
    cbz x20, 50f

    // GIC: SPI n, INTID 32 + n, an edge to vCPU n
    cbnz x28, 3f
    mov w0, #0x13
    str w0, [x22]
    mov w0, #0xff
    str w0, [x22, #0x84]        // group 1
    movz w0, #0xa0a0
    movk w0, #0xa0a0, lsl #16
    str w0, [x22, #0x420]
    str w0, [x22, #0x424]
    mov w0, #0xaaaa
    str w0, [x22, #0xc08]       // edge
    add x1, x22, #0x6000
    add x1, x1, #0x100
    mov x0, #0
1:  str x0, [x1]                // no writeback: such an access to the GIC cannot be emulated, and ends the vCPU with state 7
    add x1, x1, #8
    add x0, x0, #1
    cmp x0, x24
    b.lo 1b
    mov w0, #0xff
    str w0, [x22, #0x104]
3:  add x26, x23, x28, lsl #17
    str wzr, [x26, #0x14]
4:  ldr w0, [x26, #0x14]
    tbnz w0, #2, 4b
    mov x0, #1
    msr S3_0_C12_C12_5, x0      // ICC_SRE_EL1
    isb
    mov x0, #0xf0
    msr S3_0_C4_C6_0, x0        // ICC_PMR_EL1
    mov x0, #1
    msr S3_0_C12_C12_7, x0      // ICC_IGRPEN1_EL1
    isb
    cbnz x28, 6f
    mov x26, #1
5:  cmp x26, x24
    b.hs 6f
    movz x0, #0xc400, lsl #16   // CPU_ON
    movk x0, #3
    mov x1, x26
    mov x2, x29
    mov x3, #0
    smc #0
    str x0, [x21, #0xe0]
    add x26, x26, #1
    b 5b

    // the loop: known values in the registers, work, check, report
6:  str x28, [x27, #0xe8]       // ready
    cmp x20, #3
    b.ne 7f
    and x20, x28, #1
    add x20, x20, #1
7:  mov x26, #0                 // sequence
    mov x17, #0                 // total
    mov x18, #0                 // mismatches
10: movz x1, #0x5a5a, lsl #48
    orr x1, x1, x28, lsl #32
    orr x1, x1, x26
    mvn x2, x1
    add x3, x1, #3
    add x4, x1, #4
    add x5, x1, #5
    add x6, x1, #6
    add x7, x1, #7
    add x8, x1, #8
    add x9, x1, #9
    add x10, x1, #10
    add x11, x1, #11
    add x12, x1, #12
    dup v0.2d, x1
    dup v31.2d, x2
    msr tpidr_el0, x3
    msr tpidr_el1, x4
    mov sp, x19
    cmp x20, #2
    b.eq 20f
11: wfi
    mrs x0, S3_0_C12_C12_0      // ICC_IAR1_EL1
    cmp x0, #1023
    b.eq 11b
    msr S3_0_C12_C12_1, x0      // ICC_EOIR1_EL1
    add x16, x28, #32
    cmp x0, x16
    cinc x18, x18, ne
    add x17, x17, #1
    b 30f
20: mov x16, x25
21: add x17, x17, #1
    subs x16, x16, #1
    b.ne 21b
30: movz x0, #0x5a5a, lsl #48
    orr x0, x0, x28, lsl #32
    orr x0, x0, x26
    mvn x13, x0
    add x14, x0, #3
    add x15, x0, #4
    cmp x1, x0
    cinc x18, x18, ne
    cmp x2, x13
    cinc x18, x18, ne
    cmp x3, x14
    cinc x18, x18, ne
    cmp x4, x15
    cinc x18, x18, ne
    add x13, x0, #5
    cmp x5, x13
    cinc x18, x18, ne
    add x13, x0, #6
    cmp x6, x13
    cinc x18, x18, ne
    add x13, x0, #7
    cmp x7, x13
    cinc x18, x18, ne
    add x13, x0, #8
    cmp x8, x13
    cinc x18, x18, ne
    add x13, x0, #9
    cmp x9, x13
    cinc x18, x18, ne
    add x13, x0, #10
    cmp x10, x13
    cinc x18, x18, ne
    add x13, x0, #11
    cmp x11, x13
    cinc x18, x18, ne
    add x13, x0, #12
    cmp x12, x13
    cinc x18, x18, ne
    mrs x13, tpidr_el0
    cmp x13, x14
    cinc x18, x18, ne
    mrs x13, tpidr_el1
    cmp x13, x15
    cinc x18, x18, ne
    umov x13, v0.d[1]
    cmp x13, x0
    cinc x18, x18, ne
    umov x13, v31.d[1]
    cmp x13, x2
    cinc x18, x18, ne
    mov x13, sp
    cmp x13, x19
    cinc x18, x18, ne
    add x26, x26, #1
    str x26, [x27]
    str x17, [x27, #8]
    str x18, [x27, #16]
    ldr x0, [x27, #24]          // sequence << 1 | stop
    lsr x13, x0, #1
    cmp x13, x26
    cinc x18, x18, ne
    tbz x0, #0, 10b
    str x18, [x27, #16]
    cbnz x28, 41f
40: ldr x0, [x21, #0xf0]
    cbz x0, 40b
    mov w0, #0x84000000         // SYSTEM_OFF
    add w0, w0, #8
    smc #0
41: mov w0, #0x84000000         // CPU_OFF
    add w0, w0, #2
    smc #0

    // diagnosis
50: mrs x0, CurrentEL
    str x0, [x27, #0x20]
    mrs x0, sctlr_el1
    str x0, [x27, #0x28]
    mrs x0, mpidr_el1
    str x0, [x27, #0x30]
    mrs x0, cntfrq_el0
    str x0, [x27, #0x38]
    mrs x0, cntvct_el0
    str x0, [x27, #0x40]
    mrs x0, daif
    str x0, [x27, #0x48]
    adr x0, 50b                 // where this runs: in shared RAM
    str x0, [x27, #0x50]
    mrs x0, midr_el1
    str x0, [x27, #0x58]
    mrs x0, id_aa64mmfr0_el1
    str x0, [x27, #0x60]
    mrs x0, id_aa64pfr0_el1
    str x0, [x27, #0x68]
    movz x1, #0x8877, lsl #48   // writes of every width
    movk x1, #0x6655, lsl #32
    movk x1, #0x4433, lsl #16
    movk x1, #0x2211
    strb w1, [x27, #0x80]
    strh w1, [x27, #0x82]
    str w1, [x27, #0x84]
    str x1, [x27, #0x88]
    ldrb w2, [x27, #0x90]       // reads of every width, sent back
    str x2, [x27, #0xa0]
    ldrh w2, [x27, #0x92]
    str x2, [x27, #0xa8]
    ldr w2, [x27, #0x94]
    str x2, [x27, #0xb0]
    ldr x2, [x27, #0x98]
    str x2, [x27, #0xb8]
    ldr x2, [x19, #0x1000]      // RAM the host wrote before the start; the answer is for the host to find after the end
    str x2, [x27, #0xc0]
    mvn x2, x2
    add x3, x19, #0x1000
    str x2, [x3]
    dc civac, x3
    dsb sy
    b 40b
_code_end:

// uint32_t enter(const uint32_t *flag, uint32_t connection, uintptr_t vcpu, Event *, uint64_t widen): Run, unless *flag is set (returns -1).
// A signal handler that finds the thread in [_enter, _enter_trap] moves it to _enter_out, so that no signal falls between the
// check and the trap. `widen` turns of a loop make that window wide enough to hit in a test; otherwise 0.
    .p2align 2
_enter:
    ldr w8, [x0]
    cbnz w8, 1f
    cbz x4, 3f
2:  subs x4, x4, #1
    b.ne 2b
3:
    mov w0, w1
    mov w1, #0
    mov x16, #-100              // iokit_user_client_trap
_enter_trap:
    svc #0x80
    ret
_enter_out:
1:
    mov w0, #-1
    ret
