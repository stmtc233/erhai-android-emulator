/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * uint32_t gunyah_enter(const uint32_t *exit_request, uint32_t connection, uintptr_t vcpu, void *event)
 * IOConnectTrap2(connection, 0, vcpu, event), unless *exit_request is set: then 0xffffffff.
 *
 * A signal between the check and the trap would be lost: the thread would go on to sleep in the driver. So the handler (gunyah-vm.c)
 * moves a thread that it finds in [gunyah_enter, gunyah_enter_trap] to gunyah_enter_out. Once the trap has begun, the signal ends it.
 */
    .text
    .globl _gunyah_enter, _gunyah_enter_trap, _gunyah_enter_out
    .private_extern _gunyah_enter, _gunyah_enter_trap, _gunyah_enter_out
    .p2align 2
_gunyah_enter:
    ldr     w8, [x0]
    cbnz    w8, _gunyah_enter_out
#ifdef GUNYAH_TEST_WIDEN            /* tests only: turns of a loop that make the window wide enough to hit */
    adrp    x8, _gunyah_test_widen@PAGE
    ldr     x8, [x8, _gunyah_test_widen@PAGEOFF]
    cbz     x8, 2f
1:  subs    x8, x8, #1
    b.ne    1b
2:
#endif
    mov     w0, w1
    mov     w1, #0                  /* kSm8750GunyahRun */
    mov     x16, #-100              /* iokit_user_client_trap */
_gunyah_enter_trap:
    svc     #0x80
    ret
_gunyah_enter_out:
    mov     w0, #-1
    ret
