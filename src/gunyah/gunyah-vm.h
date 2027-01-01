/* SPDX-License-Identifier: GPL-2.0-only AND BSD-2-Clause-Patent */
/*
 * A virtual machine on the Gunyah hypervisor of an SM8750 tablet, through the IOKit driver Sm8750Gunyah. The hypervisor has the vCPUs,
 * GICv3, timers and PSCI; the caller has the guest's memory and its MMIO devices.
 *
 * Ported from onepluspad-2pro-macos 1.2.0, userland/virt/gunyah and drivers/soc/virt/Sm8750GunyahClient.h:
 * Copyright (c) 2026 yzddMr6 and contributors, BSD-2-Clause-Patent (see LICENSE.BSD-2-Clause-Patent beside this file).
 *
 * Needs the entitlement com.apple.security.hypervisor, IOKit and pthread. Functions that return int return 0 or a negative errno.
 */
#ifndef GUNYAH_VM_H
#define GUNYAH_VM_H

#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>

/* Takes a vCPU thread out of the driver. Ignored by default, and not used by QEMU 2.12 (SIGUSR1 is its SIG_IPI, SIGUSR2 its coroutines'). */
#ifndef GUNYAH_KICK_SIGNAL
#define GUNYAH_KICK_SIGNAL SIGURG
#endif

#define GUNYAH_RAM_UNIT   0x200000ull   /* RAM is a multiple of this */
#define GUNYAH_MAX_VCPUS  8u
#define GUNYAH_MAX_BELLS  32u           /* the driver ignores any more without an error */
#define GUNYAH_IMAGE_SIZE 0x400000ull   /* what the boot parcel takes at image_base */
#define GUNYAH_GICD_SIZE  0x10000ull
#define GUNYAH_GICR_SIZE  0x20000ull    /* for each vCPU */

typedef struct GunyahVm GunyahVm;

typedef struct {
    uint64_t ram_base, ram_size;
    uint64_t image_base;            /* the boot parcel: the trampoline, and the resource manager's own device tree */
    uint64_t gicd_base, gicr_base;
    uint32_t vcpus;
    const uint32_t *bells;          /* INTIDs (32 + SPI), in any order, with gaps */
    uint32_t nr_bells;
    uint64_t entry;                 /* where the first vCPU goes with x0 = dtb, x1..x3 = 0 */
    uint64_t dtb;
} GunyahVmConfig;

enum {
    GUNYAH_EXIT_NONE,               /* run again, with resume = data */
    GUNYAH_EXIT_READ,               /* run again, with resume = what was read */
    GUNYAH_EXIT_WRITE,              /* run again, with resume = 0 */
    GUNYAH_EXIT_OFF,
    GUNYAH_EXIT_RESET,
    GUNYAH_EXIT_FAILED              /* the guest crashed, or the machine was stopped */
};

typedef struct {
    uint32_t reason;
    uint32_t size;                  /* in bytes */
    uint64_t addr;
    uint64_t data;
} GunyahExit;

/* -ENODEV: no driver. -EPERM: no entitlement. */
int gunyah_vm_open(GunyahVm **vm);

/*
 * Maps zeroed guest RAM at host_va, in place of what is there. -ENOMEM: the driver found too little contiguous memory; nothing was
 * mapped, and the call may be tried again. Once for each machine.
 */
int gunyah_vm_create_ram(GunyahVm *vm, void *host_va, uint64_t size);

/* Whether the machine can be built: -EINVAL, and why in err (which may be NULL). */
int gunyah_vm_check_config(const GunyahVmConfig *cfg, char *err, size_t errlen);

/*
 * The guest sees what was written to RAM before this. Any failure but one of the check is final: close the machine and begin again.
 */
int gunyah_vm_start(GunyahVm *vm, const GunyahVmConfig *cfg);

/*
 * Once on each vCPU thread, before its first run. Every other signal that has a handler must stay blocked on that thread, as QEMU does:
 * a kick that arrives inside another handler, which itself interrupted the entry, would be lost.
 */
int gunyah_vcpu_thread_init(void);

/*
 * Runs a vCPU until it needs the caller. With *exit_request nonzero it does not enter the guest and returns GUNYAH_EXIT_NONE with
 * data = resume. exit_request is a whole uint32_t, not a bool.
 * After a negative result the vCPU is dead and the others sleep on: call gunyah_vm_stop.
 */
int gunyah_vcpu_run(GunyahVm *vm, uint32_t idx, const uint32_t *exit_request, uint64_t resume, GunyahExit *out);

/* Set the thread's exit_request first. The thread leaves the guest, or does not enter it; its state is kept. */
int gunyah_vcpu_kick(pthread_t thread);

/*
 * One edge of an interrupt in cfg->bells. -ENOENT: it is not one of them. -EAGAIN: the machine was not started yet, and the edge is
 * dropped: the caller rings again after the start if the line is still high.
 */
int gunyah_vm_ring(GunyahVm *vm, uint32_t intid);

/*
 * Ends the machine, for good: every vCPU leaves gunyah_vcpu_run with an exit, and this waits for that. Not a pause. May be called from a
 * vCPU thread and more than once. -EIO: the hypervisor kept memory; see the kernel's log.
 */
int gunyah_vm_stop(GunyahVm *vm);

/* Stops the machine and frees vm, which no other thread may be using. host_va stays mapped: it is the caller's. NULL is fine. */
void gunyah_vm_close(GunyahVm *vm);

/* The kern_return_t behind the last negative result, or 0 if that came from this library. With NULL: of the last failed open. */
uint32_t gunyah_vm_last_error(const GunyahVm *vm);

#endif
