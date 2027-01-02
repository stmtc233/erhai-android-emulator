/*
 * Gunyah accelerator, through macOS' Sm8750Gunyah driver
 *
 * The hypervisor owns the GICv3, the timers and PSCI, and shows neither registers nor a way to change the memory map after the start.
 * So, unlike HVF: the VM starts at the first run, after the reset has filled RAM; secondary vCPUs run from the start and wait in the
 * hypervisor; there is no snapshot, no register access, no restart and no memory that is mapped later.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "qemu/osdep.h"
#include "qemu-common.h"
#include "cpu.h"

#include <sys/mman.h>

#include "exec/address-spaces.h"
#include "exec/memory-remap.h"
#include "exec/ram_addr.h"
#include "hw/boards.h"
#include "migration/blocker.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/bitmap.h"
#include "qemu/error-report.h"
#include "qemu/main-loop.h"
#include "sysemu/accel.h"
#include "sysemu/gunyah.h"
#include "sysemu/numa.h"
#include "sysemu/reset.h"
#include "sysemu/sysemu.h"

#include "accel/gunyah/gunyah-vm.h"

/* The driver's own parcel for the first instructions, GUNYAH_IMAGE_SIZE: between QEMU's devices, which end at 1 GiB, and RAM. */
#define IMAGE_BASE 0x40200000ULL
#define MAX_SPIS 256

typedef struct {
    uint32_t exit_request;
    uint64_t resume; /* what the next run passes: the value of a read, or what a run without an event returned */
} GunyahVcpu;

typedef enum { VM_NEW, VM_RUNNING, VM_ENDED } GunyahState;

bool gunyah_allowed;

/* All but vcpus[] is protected by the BQL. */
static GunyahVm *vm;
static GunyahState state;
static GunyahVmConfig config;
static uint32_t bells[MAX_SPIS];
static GunyahVcpu vcpus[GUNYAH_MAX_VCPUS];
static bool irq_level[MAX_SPIS];
static DECLARE_BITMAP(has_bell, MAX_SPIS);
static DECLARE_BITMAP(reported, MAX_SPIS);

/*
 * For errors after the renderer's start. exit() would hang: it destroys the renderer on this thread, when EGL is already gone. The official
 * emulator hangs so too, for example without its kernel. The end of the process closes the driver, which frees the VM.
 */
static void QEMU_NORETURN gunyah_die(void)
{
    fflush(stdout);
    fflush(stderr);
    _exit(1);
}

static void gunyah_stop(void)
{
    int err;

    if (state != VM_RUNNING) {
        state = VM_ENDED;
        return;
    }
    /* First the state: the vCPUs' runs end from here on, which is no failure. */
    state = VM_ENDED;
    err = gunyah_vm_stop(vm);
    if (err) {
        error_report("gunyah: the VM didn't stop cleanly: %s (driver 0x%x)", strerror(-err), gunyah_vm_last_error(vm));
    }
}

static void gunyah_end(ShutdownCause cause)
{
    gunyah_stop();
    qemu_system_shutdown_request(cause);
}

static void gunyah_fail(const char *what, int err)
{
    if (state == VM_ENDED) {
        return;
    }
    error_report("gunyah: %s: %s (driver 0x%x)", what, strerror(-err), gunyah_vm_last_error(vm));
    gunyah_end(SHUTDOWN_CAUSE_HOST_ERROR);
}

/* Interrupts */

static void gunyah_ring(int n)
{
    int err = gunyah_vm_ring(vm, n + 32);

    if (err) {
        gunyah_fail("can't ring a doorbell", err);
    }
}

/*
 * A doorbell is an edge, the devices' lines are levels. Ring at each call with a high level, not only when the line rises: a shared line
 * (PCI's INTx, or the sources within the PL011) that stays high when one source is cleared would otherwise never interrupt again.
 * It costs some interrupts that find nothing to do.
 */
static void gunyah_set_irq(void *opaque, int n, int level)
{
    irq_level[n] = level;
    if (!level || state == VM_ENDED) {
        return;
    }
    if (!test_bit(n, has_bell)) {
        /* Before the board is complete it is unknown which lines have a doorbell; gunyah_start looks again. */
        if (config.ram_base && !test_and_set_bit(n, reported)) {
            error_report("gunyah: SPI %d has no doorbell, its interrupts are lost", n);
        }
        return;
    }
    if (state == VM_RUNNING) {
        gunyah_ring(n);
    }
}

qemu_irq *gunyah_allocate_irqs(int n)
{
    assert(n <= MAX_SPIS);
    return qemu_allocate_irqs(gunyah_set_irq, NULL, n);
}

/* Board */

void gunyah_allocate_ram(MemoryRegion *mr, const char *name, uint64_t size)
{
    Error *blocker = NULL, *local_err = NULL;
    uint8_t *reserved;
    void *ram;
    int err, tries;

    if (mem_path || nb_numa_nodes) {
        error_report("gunyah: RAM can't be backed by a file or split into NUMA nodes");
        gunyah_die();
    }
    if (!size || size % GUNYAH_RAM_UNIT) {
        error_report("gunyah: RAM must be a multiple of 2 MiB");
        gunyah_die();
    }
    reserved = mmap(NULL, size + GUNYAH_RAM_UNIT, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (reserved == MAP_FAILED) {
        error_report("gunyah: can't reserve addresses for RAM: %s", strerror(errno));
        gunyah_die();
    }
    ram = (void *)QEMU_ALIGN_UP((uintptr_t)reserved, GUNYAH_RAM_UNIT);
    /* Not in gunyah_init_machine: vl.c creates the migration state only after the accelerator. */
    error_setg(&blocker, "Gunyah doesn't show the vCPUs' registers, so there are no snapshots");
    if (migrate_add_blocker(blocker, &local_err) < 0) {
        error_report_err(local_err);
        gunyah_die();
    }
    /* The driver allocates the pages and maps them over the reservation. */
    err = gunyah_vm_create_ram(vm, ram, size);
    /* Memory that another program just gave back may be enough a moment later. Waits 1, 2 and 4 seconds. */
    for (tries = 0; err == -ENOMEM && tries < 3; tries++) {
        warn_report("gunyah: no contiguous memory for the RAM yet, trying again");
        g_usleep((gulong)G_USEC_PER_SEC << tries);
        err = gunyah_vm_create_ram(vm, ram, size);
    }
    if (err) {
        error_report("gunyah: can't allocate %" PRIu64 " MiB of RAM: %s (driver 0x%x). The driver needs large contiguous blocks; "
                     "try again later, with -memory 1536, or after a restart of the tablet",
                     size >> 20, strerror(-err), gunyah_vm_last_error(vm));
        gunyah_die();
    }
    memory_region_init_ram_ptr(mr, NULL, name, size, ram);
    vmstate_register_ram_global(mr);
    config.ram_size = size;
}

void gunyah_set_board(hwaddr ram_base, hwaddr gicd_base, hwaddr gicr_base, const int *spis, int nr_spis)
{
    char why[256] = "";
    int i;

    assert(nr_spis <= MAX_SPIS);
    for (i = 0; i < nr_spis; i++) {
        bells[i] = spis[i] + 32;
        set_bit(spis[i], has_bell);
    }
    config.ram_base = ram_base;
    config.image_base = IMAGE_BASE;
    config.gicd_base = gicd_base;
    config.gicr_base = gicr_base;
    config.vcpus = smp_cpus;
    config.bells = bells;
    config.nr_bells = nr_spis;
    config.entry = ram_base;
    config.dtb = ram_base;
    /* The driver ignores doorbells past its limit without an error, so this must be known before the start. */
    if (gunyah_vm_check_config(&config, why, sizeof(why))) {
        error_report("gunyah: this machine can't run: %s", why);
        gunyah_die();
    }
}

/* vCPUs */

static bool gunyah_start(void)
{
    CPUARMState *env = &ARM_CPU(first_cpu)->env;
    int err, i;

    /*
     * The reset has put the kernel and hw/arm/boot.c's first instructions in RAM, and their address in the first CPU's PC. They load the
     * device tree's address themselves: x0 is 0 here, which the check refuses, so config.dtb stays as gunyah_set_board left it.
     */
    config.entry = env->pc;
    err = gunyah_vm_start(vm, &config);
    if (err) {
        gunyah_fail("can't start the VM", err);
        return false;
    }
    state = VM_RUNNING;
    for (i = 0; i < MAX_SPIS && state == VM_RUNNING; i++) {
        if (irq_level[i] && test_bit(i, has_bell)) {
            gunyah_ring(i);
        }
    }
    return state == VM_RUNNING;
}

bool gunyah_ended(void)
{
    return state == VM_ENDED;
}

void gunyah_init_vcpu(CPUState *cpu)
{
    int err = cpu->cpu_index < GUNYAH_MAX_VCPUS ? gunyah_vcpu_thread_init() : -EINVAL;

    if (err) {
        error_report("gunyah: can't set up vCPU %d: %s", cpu->cpu_index, strerror(-err));
        gunyah_die();
    }
}

/* May be called without the BQL. */
void gunyah_kick_vcpu(CPUState *cpu)
{
    /* First the flag: the signal ends a run, the flag prevents one that is about to begin. */
    atomic_mb_set(&vcpus[cpu->cpu_index].exit_request, 1);
    gunyah_vcpu_kick(cpu->thread->thread);
}

/* Called and returns with the BQL; returns after a kick or at the end of the VM. */
void gunyah_vcpu_exec(CPUState *cpu)
{
    GunyahVcpu *v = &vcpus[cpu->cpu_index];
    GunyahExit event;
    MemTxResult result;
    int err;

    if (state == VM_ENDED || (state == VM_NEW && !gunyah_start())) {
        return;
    }
    qemu_mutex_unlock_iothread();
    for (;;) {
        err = gunyah_vcpu_run(vm, cpu->cpu_index, &v->exit_request, v->resume, &event);
        if (err) {
            break;
        }
        if (event.reason == GUNYAH_EXIT_READ) {
            uint64_t data = 0;

            /* Takes the BQL if the device needs it. What nothing answers reads as zero, as under HVF. */
            result = address_space_rw(&address_space_memory, event.addr, MEMTXATTRS_UNSPECIFIED, (uint8_t *)&data, event.size, false);
            v->resume = result == MEMTX_OK ? data : 0;
        } else if (event.reason == GUNYAH_EXIT_WRITE) {
            address_space_rw(&address_space_memory, event.addr, MEMTXATTRS_UNSPECIFIED, (uint8_t *)&event.data, event.size, true);
            v->resume = 0;
        } else {
            break;
        }
    }
    qemu_mutex_lock_iothread();
    /* Before the caller looks for work: a kick after this ends the next run at once. */
    atomic_mb_set(&v->exit_request, 0);

    if (err) {
        gunyah_fail("a vCPU can't run", err);
        return;
    }
    switch (event.reason) {
    case GUNYAH_EXIT_NONE:
        v->resume = event.data;
        break;
    case GUNYAH_EXIT_OFF:
        if (state == VM_RUNNING) {
            gunyah_end(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        }
        break;
    case GUNYAH_EXIT_RESET:
        if (state == VM_RUNNING) {
            error_report("gunyah: the guest restarts, which is not supported yet; start the emulator again");
            gunyah_end(SHUTDOWN_CAUSE_GUEST_RESET);
        }
        break;
    default:
        gunyah_fail("the VM crashed", -EIO);
        break;
    }
}

/* Accelerator */

static void gunyah_reset(void *opaque)
{
    if (state == VM_RUNNING) {
        error_report("gunyah: a reset is not supported yet; start the emulator again");
        gunyah_end(SHUTDOWN_CAUSE_HOST_ERROR);
    }
}

static void gunyah_exit(Notifier *n, void *data)
{
    gunyah_stop();
}

static void gunyah_user_backed_map(uint64_t gpa, void *hva, uint64_t size, int flags)
{
    /* Called with or without the BQL, and the guest would use an address where nothing is: don't go on. */
    error_report("gunyah: a device wants to map %" PRIu64 " KiB at 0x%" PRIx64 " while the guest runs, which Gunyah can't do. "
                 "Start with -gpu swiftshader -feature Minigbm,-Vulkan,-GuestAngle", size >> 10, gpa);
    gunyah_die();
}

static void gunyah_user_backed_unmap(uint64_t gpa, uint64_t size)
{
}

static int gunyah_init_machine(MachineState *ms)
{
    static Notifier exit_notifier = { .notify = gunyah_exit };
    int err;

    if (smp_cpus > GUNYAH_MAX_VCPUS) {
        error_report("gunyah: at most %d vCPUs", GUNYAH_MAX_VCPUS);
        return -EINVAL;
    }
    err = gunyah_vm_open(&vm);
    if (err) {
        return err;
    }
    qemu_set_user_backed_mapping_funcs(gunyah_user_backed_map, gunyah_user_backed_unmap);
    qemu_register_reset(gunyah_reset, NULL);
    qemu_add_exit_notifier(&exit_notifier);
    return 0;
}

static void gunyah_accel_class_init(ObjectClass *oc, void *data)
{
    AccelClass *ac = ACCEL_CLASS(oc);

    ac->name = "Gunyah";
    ac->init_machine = gunyah_init_machine;
    ac->allowed = &gunyah_allowed;
}

static const TypeInfo gunyah_accel_type = {
    .name = ACCEL_CLASS_NAME("gunyah"),
    .parent = TYPE_ACCEL,
    .class_init = gunyah_accel_class_init,
};

static void gunyah_register_types(void)
{
    type_register_static(&gunyah_accel_type);
}

type_init(gunyah_register_types);
