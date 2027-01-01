/*
 * Gunyah accelerator, through macOS' Sm8750Gunyah driver
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef SYSEMU_GUNYAH_H
#define SYSEMU_GUNYAH_H

/* Only the arm64 emulator on an arm64 Mac has it; see config-target.h. Files that are built once for all targets can't use it. */
#if defined(NEED_CPU_H) && defined(CONFIG_GUNYAH)

#include "exec/memory.h"
#include "hw/irq.h"
#include "qom/cpu.h"

extern bool gunyah_allowed;
#define gunyah_enabled() (gunyah_allowed)

/* Board: main RAM, which is the only memory that the guest reaches without a trap. */
void gunyah_allocate_ram(MemoryRegion *mr, const char *name, uint64_t size);
/* Board: input lines for SPIs 0..n-1. Only the ones given to gunyah_set_board get a doorbell. */
qemu_irq *gunyah_allocate_irqs(int n);
/* Board: the layout, once all devices exist and before the first reset. Exits if Gunyah can't have it. */
void gunyah_set_board(hwaddr ram_base, hwaddr gicd_base, hwaddr gicr_base, const int *spis, int nr_spis);

/* cpus.c */
void gunyah_init_vcpu(CPUState *cpu);
void gunyah_vcpu_exec(CPUState *cpu);
void gunyah_kick_vcpu(CPUState *cpu);
/* The VM has ended; it can't start again in this process. */
bool gunyah_ended(void);

#else

#define gunyah_enabled() (0)

#endif
#endif
