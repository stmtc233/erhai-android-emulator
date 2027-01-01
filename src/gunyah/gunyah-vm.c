/* SPDX-License-Identifier: GPL-2.0-only AND BSD-2-Clause-Patent */
/*
 * See gunyah-vm.h. The calls into the driver and the resource manager's device tree are ported from onepluspad-2pro-macos 1.2.0,
 * userland/virt/gunyah/src/{lib,tree}.rs, Copyright (c) 2026 yzddMr6 and contributors, BSD-2-Clause-Patent.
 */
#include "gunyah-vm.h"

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <IOKit/IOKitLib.h>

/* drivers/soc/virt/Sm8750GunyahClient.h */
enum { METHOD_CREATE, METHOD_START, METHOD_STOP };
enum { TRAP_RUN, TRAP_RING };
enum { EVENT_NONE, EVENT_READ, EVENT_WRITE, EVENT_EXIT };
enum { HOW_FAILED, HOW_OFF, HOW_RESET };
#define RAM_LABEL 0x52414du

typedef struct {
    uint64_t event, address, width, value;
} Event;

struct GunyahVm {
    io_connect_t connection;
    uint32_t error;
    uint64_t ram_size;
    uint32_t started;
    uint32_t ended;     /* GUNYAH_EXIT_OFF or _RESET, once a vCPU saw it */
};

static uint32_t open_error;

static int result(uint32_t *error, kern_return_t rc)
{
    if (rc != KERN_SUCCESS) {
        __atomic_store_n(error, (uint32_t)rc, __ATOMIC_RELAXED);
    }
    switch (rc) {
    case KERN_SUCCESS:            return 0;
    case kIOReturnNoMemory:
    case kIOReturnNoResources:    return -ENOMEM;
    case kIOReturnNotPrivileged:
    case kIOReturnNotPermitted:   return -EPERM;
    case kIOReturnBadArgument:    return -EINVAL;
    case kIOReturnBusy:           return -EBUSY;
    case kIOReturnNotFound:       return -ENOENT;
    case kIOReturnNotReady:       return -ENXIO;
    case kIOReturnUnsupported:    return -ENOTSUP;
    default:                      return -EIO;
    }
}

/* An error of this library's own. */
static int refuse(GunyahVm *vm, int error)
{
    __atomic_store_n(&vm->error, 0, __ATOMIC_RELAXED);
    return -error;
}

static int call(GunyahVm *vm, uint32_t selector, const uint64_t *in, uint32_t ins, const void *blob, size_t blob_size,
                uint64_t *out, uint32_t outs)
{
    kern_return_t rc;
    do {    /* a signal came while the call waited */
        uint32_t n = outs;
        rc = IOConnectCallMethod(vm->connection, selector, in, ins, blob, blob_size, out, outs ? &n : NULL, NULL, NULL);
    } while (rc == kIOReturnAborted);
    return result(&vm->error, rc);
}

int gunyah_vm_open(GunyahVm **out)
{
    *out = NULL;
    /* port 0 is the default one; the call consumes the dictionary */
    io_service_t service = IOServiceGetMatchingService(0, IOServiceMatching("Sm8750Gunyah"));
    if (!service) {
        __atomic_store_n(&open_error, 0, __ATOMIC_RELAXED);
        return -ENODEV;
    }
    GunyahVm *vm = calloc(1, sizeof *vm);
    if (!vm) {
        IOObjectRelease(service);
        __atomic_store_n(&open_error, 0, __ATOMIC_RELAXED);
        return -ENOMEM;
    }
#ifdef GUNYAH_TEST_RESERVED     /* an experiment, tests/gunyah/c/reserve.c */
    vm->connection = test_reserved_connection();
    if (vm->connection) {
        IOObjectRelease(service);
        *out = vm;
        return 0;
    }
#endif
    int rc = result(&open_error, IOServiceOpen(service, mach_task_self(), 0, &vm->connection));
    IOObjectRelease(service);
    if (rc) {
        free(vm);
        return rc;
    }
    *out = vm;
    return 0;
}

int gunyah_vm_create_ram(GunyahVm *vm, void *host_va, uint64_t size)
{
    if (!host_va || (uintptr_t)host_va % 0x4000 || !size || size % GUNYAH_RAM_UNIT) {
        return refuse(vm, EINVAL);
    }
#ifdef GUNYAH_TEST_RESERVED
    if (test_reserved_ram) {
        mach_vm_address_t at = (uintptr_t)host_va;
        int mapped = result(&vm->error, mach_vm_map(mach_task_self(), &at, size, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, test_reserved_ram, 0, FALSE,
                                                    VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_NONE));
        if (!mapped) {
            vm->ram_size = size;
        }
        return mapped;
    }
#endif
    const uint64_t in[] = { size, (uintptr_t)host_va };
    int rc = call(vm, METHOD_CREATE, in, 2, NULL, 0, NULL, 0);
    if (!rc) {
        vm->ram_size = size;
    }
    return rc;
}

/* ---------------------------------------------------------------------------------------------------------- configuration */

static int bad(char *err, size_t errlen, const char *format, ...)
{
    if (err && errlen) {
        va_list ap;
        va_start(ap, format);
        vsnprintf(err, errlen, format, ap);
        va_end(ap);
    }
    return -EINVAL;
}

int gunyah_vm_check_config(const GunyahVmConfig *c, char *err, size_t errlen)
{
    const uint64_t GiB = 1ull << 30;
    if (err && errlen) {
        err[0] = 0;
    }
    if (c->vcpus < 1 || c->vcpus > GUNYAH_MAX_VCPUS) {
        return bad(err, errlen, "%u vCPUs: 1 to %u are possible", c->vcpus, GUNYAH_MAX_VCPUS);
    }

    const struct {
        const char *name;
        uint64_t base, size, align, low, high;
    } part[] = {
        /* The resource manager has the page at 1 GiB. */
        { "RAM", c->ram_base, c->ram_size, GUNYAH_RAM_UNIT, GiB + GUNYAH_RAM_UNIT, 64 * GiB },
        { "the boot image", c->image_base, GUNYAH_IMAGE_SIZE, GUNYAH_RAM_UNIT, GiB + GUNYAH_RAM_UNIT, 64 * GiB },
        { "the GIC distributor", c->gicd_base, GUNYAH_GICD_SIZE, 0x10000, 0, GiB },
        { "the GIC redistributors", c->gicr_base, c->vcpus * GUNYAH_GICR_SIZE, 0x10000, 0, GiB },
    };
    const size_t parts = sizeof part / sizeof part[0];
    if (!c->ram_size || c->ram_size % GUNYAH_RAM_UNIT) {
        return bad(err, errlen, "RAM of 0x%llx bytes is not a multiple of 2 MiB", (unsigned long long)c->ram_size);
    }
    for (size_t i = 0; i < parts; i++) {
        if (part[i].base % part[i].align) {
            return bad(err, errlen, "%s at 0x%llx is not aligned to 0x%llx", part[i].name, (unsigned long long)part[i].base,
                       (unsigned long long)part[i].align);
        }
        if (part[i].base < part[i].low || part[i].base >= part[i].high || part[i].size > part[i].high - part[i].base) {
            return bad(err, errlen, "%s at 0x%llx, 0x%llx bytes, is not within 0x%llx..0x%llx", part[i].name,
                       (unsigned long long)part[i].base, (unsigned long long)part[i].size, (unsigned long long)part[i].low,
                       (unsigned long long)part[i].high);
        }
        for (size_t j = 0; j < i; j++) {
            if (part[i].base < part[j].base + part[j].size && part[j].base < part[i].base + part[i].size) {
                return bad(err, errlen, "%s overlaps %s", part[i].name, part[j].name);
            }
        }
    }

    if (c->entry % 4 || c->entry < c->ram_base || c->entry - c->ram_base >= c->ram_size) {
        return bad(err, errlen, "the entry 0x%llx is not an instruction in RAM", (unsigned long long)c->entry);
    }
    if (c->dtb % 8 || c->dtb < c->ram_base || c->dtb - c->ram_base >= c->ram_size) {
        return bad(err, errlen, "the device tree at 0x%llx is not in RAM, aligned to 8", (unsigned long long)c->dtb);
    }

    if (c->nr_bells > GUNYAH_MAX_BELLS) {
        return bad(err, errlen, "%u doorbells: at most %u are possible", c->nr_bells, GUNYAH_MAX_BELLS);
    }
    if (c->nr_bells && !c->bells) {
        return bad(err, errlen, "no list of doorbells");
    }
    for (uint32_t i = 0; i < c->nr_bells; i++) {
        if (c->bells[i] < 32 || c->bells[i] > 1019) {
            return bad(err, errlen, "doorbell INTID %u is not an SPI, 32..1019", c->bells[i]);
        }
        for (uint32_t j = 0; j < i; j++) {
            if (c->bells[i] == c->bells[j]) {
                return bad(err, errlen, "doorbell INTID %u is there twice", c->bells[i]);
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------------------------------ flattened device tree */

typedef struct {
    uint8_t *at;            /* the whole blob; the structure block grows in place */
    size_t used, room;
    char names[512];
    size_t names_used;
    bool full;
} Fdt;

enum { FDT_HEADER = 40, FDT_RESERVE = 16 };

static void fdt_bytes(Fdt *t, const void *data, size_t size)
{
    const size_t padded = (size + 3) & ~(size_t)3;
    if (t->full || padded > t->room - t->used) {
        t->full = true;
        return;
    }
    memcpy(t->at + t->used, data, size);    /* the blob is zeroed */
    t->used += padded;
}

static void fdt_word(Fdt *t, uint32_t v)
{
    const uint8_t b[] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    fdt_bytes(t, b, 4);
}

static void fdt_begin(Fdt *t, const char *name)
{
    fdt_word(t, 1);
    fdt_bytes(t, name, strlen(name) + 1);
}

static void fdt_end(Fdt *t)
{
    fdt_word(t, 2);
}

static void fdt_property(Fdt *t, const char *name, size_t size)
{
    size_t at = 0;
    while (at < t->names_used && strcmp(t->names + at, name)) {
        at += strlen(t->names + at) + 1;
    }
    if (at == t->names_used) {
        const size_t length = strlen(name) + 1;
        if (length > sizeof t->names - at) {
            t->full = true;
            return;
        }
        memcpy(t->names + at, name, length);
        t->names_used += length;
    }
    fdt_word(t, 3);
    fdt_word(t, (uint32_t)size);
    fdt_word(t, (uint32_t)at);
}

static void fdt_null(Fdt *t, const char *name)
{
    fdt_property(t, name, 0);
}

static void fdt_string(Fdt *t, const char *name, const char *value)
{
    fdt_property(t, name, strlen(value) + 1);
    fdt_bytes(t, value, strlen(value) + 1);
}

static void fdt_u32s(Fdt *t, const char *name, const uint32_t *v, size_t n)
{
    fdt_property(t, name, 4 * n);
    for (size_t i = 0; i < n; i++) {
        fdt_word(t, v[i]);
    }
}

static void fdt_u32(Fdt *t, const char *name, uint32_t v)
{
    fdt_u32s(t, name, &v, 1);
}

static void fdt_u64s(Fdt *t, const char *name, const uint64_t *v, size_t n)
{
    fdt_property(t, name, 8 * n);
    for (size_t i = 0; i < n; i++) {
        fdt_word(t, v[i] >> 32);
        fdt_word(t, (uint32_t)v[i]);
    }
}

static void fdt_u64(Fdt *t, const char *name, uint64_t v)
{
    fdt_u64s(t, name, &v, 1);
}

/* Returns the size of the blob, 0 if there was no room. */
static size_t fdt_finish(Fdt *t)
{
    fdt_word(t, 9);
    const uint32_t start = FDT_HEADER + FDT_RESERVE, names = (uint32_t)t->used, names_size = (uint32_t)t->names_used;
    fdt_bytes(t, t->names, t->names_used);
    if (t->full) {
        return 0;
    }
    const uint32_t total = names + names_size;
    const uint32_t header[] = { 0xd00dfeed, total, start, names, FDT_HEADER, 17, 16, 0, names_size, names - start };
    t->used = 0;
    for (size_t i = 0; i < sizeof header / sizeof header[0]; i++) {
        fdt_word(t, header[i]);
    }
    return total;
}

/*
 * The tree from which the resource manager builds the machine; the guest has its own, from the caller. The nodes, their order and their
 * values are those of tree.rs. `blob` is zeroed.
 */
static size_t rm_tree(const GunyahVmConfig *c, uint8_t *blob, size_t room)
{
    enum { GIC = 1, SPI = 0, EDGE_RISING = 1 };
    Fdt fdt = { .at = blob, .used = FDT_HEADER + FDT_RESERVE, .room = room }, *t = &fdt;
    char name[32], path[64];

    fdt_begin(t, "");
    fdt_u32(t, "#address-cells", 2);
    fdt_u32(t, "#size-cells", 2);
    fdt_u32(t, "interrupt-parent", GIC);

    /* The resource manager describes the image here, by this name. */
    fdt_begin(t, "memory");
    fdt_string(t, "device_type", "memory");
    fdt_u64s(t, "reg", (const uint64_t[]){ c->image_base, GUNYAH_IMAGE_SIZE }, 2);
    fdt_end(t);

    snprintf(name, sizeof name, "interrupt-controller@%llx", (unsigned long long)c->gicd_base);
    fdt_begin(t, name);
    fdt_string(t, "compatible", "arm,gic-v3");
    fdt_null(t, "interrupt-controller");
    fdt_u32(t, "#interrupt-cells", 3);
    fdt_u32(t, "#address-cells", 0);
    fdt_u64s(t, "reg", (const uint64_t[]){ c->gicd_base, GUNYAH_GICD_SIZE, c->gicr_base, c->vcpus * GUNYAH_GICR_SIZE }, 4);
    fdt_u32(t, "phandle", GIC);
    fdt_end(t);

    fdt_begin(t, "cpus");
    fdt_u32(t, "#address-cells", 1);
    fdt_u32(t, "#size-cells", 0);
    for (uint32_t i = 0; i < c->vcpus; i++) {
        snprintf(name, sizeof name, "cpu@%x", i);
        fdt_begin(t, name);
        fdt_string(t, "device_type", "cpu");
        fdt_string(t, "compatible", "arm,armv8");
        fdt_string(t, "enable-method", "psci");
        fdt_u32(t, "reg", i);
        fdt_end(t);
    }
    fdt_end(t);

    /* Without this node the vCPUs have no PSCI. */
    fdt_begin(t, "psci");
    fdt_string(t, "compatible", "arm,psci-1.0");
    fdt_end(t);

    fdt_begin(t, "gunyah-vm-config");
    fdt_string(t, "image-name", "krun");
    fdt_string(t, "vm-type", "aarch64-guest");
    fdt_string(t, "os-type", "linux");
    fdt_u32s(t, "kernel-entry-offset", (const uint32_t[]){ 0, 0 }, 2);

    fdt_begin(t, "memory");
    fdt_u32(t, "#address-cells", 2);
    fdt_u32(t, "#size-cells", 2);
    fdt_u64(t, "base-address", c->image_base);
    fdt_u64(t, "size-min", GUNYAH_IMAGE_SIZE);
    fdt_u64(t, "size-max", GUNYAH_IMAGE_SIZE);
    fdt_end(t);

    fdt_begin(t, "interrupts");
    fdt_u32(t, "config", GIC);
    fdt_end(t);

    fdt_begin(t, "vcpus");
    fdt_string(t, "affinity", "proxy");
    fdt_string(t, "config", "/cpus");
    fdt_u32(t, "sched-timeslice", 5000);
    fdt_u32(t, "sched-priority", UINT32_MAX);
    fdt_end(t);

    fdt_begin(t, "vdevices");
    fdt_string(t, "generate", "/hypervisor");
    fdt_begin(t, "shm-ram");                /* all of RAM */
    fdt_string(t, "vdevice-type", "shm");
    fdt_string(t, "generate", "/hypervisor/shm-ram");
    fdt_null(t, "peer-default");
    fdt_u64(t, "dma_base", 0);
    fdt_begin(t, "memory");
    fdt_u32(t, "label", RAM_LABEL);
    fdt_u32(t, "#address-cells", 2);
    fdt_u64(t, "base", c->ram_base);
    fdt_end(t);
    fdt_end(t);
    for (uint32_t i = 0; i < c->nr_bells; i++) {
        snprintf(name, sizeof name, "bell-%u", c->bells[i]);
        snprintf(path, sizeof path, "/hypervisor/%s", name);
        fdt_begin(t, name);
        fdt_string(t, "vdevice-type", "doorbell");
        fdt_string(t, "generate", path);
        fdt_u32(t, "label", c->bells[i]);   /* what METHOD_RING takes */
        fdt_null(t, "peer-default");
        fdt_null(t, "source-can-clear");
        fdt_u32s(t, "interrupts", (const uint32_t[]){ SPI, c->bells[i] - 32, EDGE_RISING }, 3);
        fdt_end(t);
    }
    fdt_end(t);
    fdt_end(t);
    fdt_end(t);
    return fdt_finish(t);
}

int gunyah_vm_start(GunyahVm *vm, const GunyahVmConfig *cfg)
{
    /* x0 = dtb, x1..x3 = 0, to entry; both are literals behind the code */
    const uint32_t code[] = {
        0x580000c0,     /* ldr x0, .+0x18 */
        0xaa1f03e1,     /* mov x1, xzr */
        0xaa1f03e2,     /* mov x2, xzr */
        0xaa1f03e3,     /* mov x3, xzr */
        0x58000084,     /* ldr x4, .+0x10 */
        0xd61f0080,     /* br x4 */
    };
    const uint64_t to[] = { cfg->dtb, cfg->entry };
    const size_t tree = GUNYAH_RAM_UNIT;    /* where the tree is, and how much the resource manager may add to it in place */

    if (gunyah_vm_check_config(cfg, NULL, 0) || cfg->ram_size != vm->ram_size) {
        return refuse(vm, EINVAL);
    }
    uint8_t *parcel = calloc(1, GUNYAH_IMAGE_SIZE);
    if (!parcel) {
        return refuse(vm, ENOMEM);
    }
    memcpy(parcel, code, sizeof code);
    memcpy(parcel + sizeof code, to, sizeof to);
    if (!rm_tree(cfg, parcel + tree, 0x10000)) {
        free(parcel);
        return refuse(vm, E2BIG);
    }
    const uint64_t in[] = { tree, GUNYAH_IMAGE_SIZE - tree };
    uint64_t vcpus = 0;
    int rc = call(vm, METHOD_START, in, 2, parcel, GUNYAH_IMAGE_SIZE, &vcpus, 1);
    free(parcel);
    if (!rc && vcpus != cfg->vcpus) {
        gunyah_vm_stop(vm);
        return refuse(vm, EIO);
    }
    if (!rc) {
        __atomic_store_n(&vm->started, 1, __ATOMIC_RELEASE);
    }
    return rc;
}

/* ------------------------------------------------------------------------------------------------------------------ vCPUs */

/*
 * IOConnectTrap2(connection, TRAP_RUN, vcpu, event), unless *exit_request is set: then NOT_ENTERED.
 *
 * A signal between the check and the trap would be lost: the thread would go on to sleep in the driver. So the handler moves a thread
 * that it finds in [gunyah_enter, gunyah_enter_trap] to gunyah_enter_out. Once the trap has begun, the signal ends it.
 */
extern uint32_t gunyah_enter(const uint32_t *exit_request, uint32_t connection, uintptr_t vcpu, void *event);
extern const char gunyah_enter_trap[], gunyah_enter_out[];
#define NOT_ENTERED UINT32_MAX

#ifdef GUNYAH_TEST_WIDEN    /* tests only: turns of a loop that make the window wide enough to hit */
uint64_t gunyah_test_widen;
uint64_t gunyah_test_moved;  /* threads that the handler moved */
#define WIDEN \
    "adrp   x8, _gunyah_test_widen@PAGE\n" \
    "ldr    x8, [x8, _gunyah_test_widen@PAGEOFF]\n" \
    "cbz    x8, 2f\n" \
    "1: subs x8, x8, #1\n" \
    "b.ne   1b\n" \
    "2:\n"
#else
#define WIDEN
#endif

__asm__(
    ".text\n"
    ".globl _gunyah_enter, _gunyah_enter_trap, _gunyah_enter_out\n"
    ".private_extern _gunyah_enter, _gunyah_enter_trap, _gunyah_enter_out\n"
    ".p2align 2\n"
    "_gunyah_enter:\n"
    "ldr    w8, [x0]\n"
    "cbnz   w8, 3f\n"
    WIDEN
    "mov    w0, w1\n"
    "mov    w1, #0\n"          /* TRAP_RUN */
    "mov    x16, #-100\n"      /* iokit_user_client_trap */
    "_gunyah_enter_trap:\n"
    "svc    #0x80\n"
    "ret\n"
    "_gunyah_enter_out:\n"
    "3:\n"
    "mov    w0, #-1\n"
    "ret\n"
);

static int handler_error;

static void on_kick(int signal, siginfo_t *info, void *context)
{
    (void)signal;
    (void)info;
    /* sigreturn restores what is written here */
    struct __darwin_arm_thread_state64 *state = &((ucontext_t *)context)->uc_mcontext->__ss;
    const uintptr_t pc = (uintptr_t)__darwin_arm_thread_state64_get_pc(*state);
    if (pc >= (uintptr_t)gunyah_enter && pc <= (uintptr_t)gunyah_enter_trap) {
        __darwin_arm_thread_state64_set_pc_fptr(*state, (void *)(uintptr_t)gunyah_enter_out);
#ifdef GUNYAH_TEST_WIDEN
        __atomic_fetch_add(&gunyah_test_moved, 1, __ATOMIC_RELAXED);
#endif
    }
}

static void install_handler(void)
{
    struct sigaction action, old;
    if (sigaction(GUNYAH_KICK_SIGNAL, NULL, &old)) {
        handler_error = errno;
        return;
    }
    if ((old.sa_flags & SA_SIGINFO) || (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN)) {
        handler_error = EBUSY;  /* somebody else uses the signal */
        return;
    }
    memset(&action, 0, sizeof action);
    action.sa_sigaction = on_kick;
    action.sa_flags = SA_SIGINFO;   /* no SA_RESTART */
    sigfillset(&action.sa_mask);
    if (sigaction(GUNYAH_KICK_SIGNAL, &action, NULL)) {
        handler_error = errno;
    }
}

int gunyah_vcpu_thread_init(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    int rc = pthread_once(&once, install_handler);
    if (rc || handler_error) {
        return -(rc ? rc : handler_error);
    }
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, GUNYAH_KICK_SIGNAL);
    return -pthread_sigmask(SIG_UNBLOCK, &set, NULL);
}

int gunyah_vcpu_kick(pthread_t thread)
{
    return -pthread_kill(thread, GUNYAH_KICK_SIGNAL);
}

int gunyah_vcpu_run(GunyahVm *vm, uint32_t idx, const uint32_t *exit_request, uint64_t resume, GunyahExit *out)
{
    Event e = { .value = resume };
    const uint32_t rc = gunyah_enter(exit_request, vm->connection, idx, &e);

    memset(out, 0, sizeof *out);
    out->data = resume;
    if (rc == NOT_ENTERED) {
        return 0;
    }
    if (rc) {
        return result(&vm->error, (kern_return_t)rc);
    }
    out->data = e.value;
    switch (e.event) {
    case EVENT_NONE:
        return 0;       /* data: an answer that the hypervisor has not taken yet, or 0 */
    case EVENT_READ:
    case EVENT_WRITE:
        out->reason = e.event == EVENT_READ ? GUNYAH_EXIT_READ : GUNYAH_EXIT_WRITE;
        out->addr = e.address;
        out->size = (uint32_t)e.width;
        return 0;
    case EVENT_EXIT:
        out->data = 0;
        if (e.value == HOW_OFF || e.value == HOW_RESET) {
            out->reason = e.value == HOW_OFF ? GUNYAH_EXIT_OFF : GUNYAH_EXIT_RESET;
            __atomic_store_n(&vm->ended, out->reason, __ATOMIC_RELAXED);
        } else {
            /* After Stop the driver no longer knows that the guest had ended by itself before. */
            out->reason = __atomic_load_n(&vm->ended, __ATOMIC_RELAXED);
            if (!out->reason) {
                out->reason = GUNYAH_EXIT_FAILED;
            }
        }
        return 0;
    default:
        return refuse(vm, EPROTO);
    }
}

/* --------------------------------------------------------------------------------------------------------- the machine */

int gunyah_vm_ring(GunyahVm *vm, uint32_t intid)
{
    if (!__atomic_load_n(&vm->started, __ATOMIC_ACQUIRE)) {
        return refuse(vm, EAGAIN);
    }
    return result(&vm->error, IOConnectTrap2(vm->connection, TRAP_RING, intid, 0));
}

int gunyah_vm_stop(GunyahVm *vm)
{
    return call(vm, METHOD_STOP, NULL, 0, NULL, 0, NULL, 0);
}

void gunyah_vm_close(GunyahVm *vm)
{
    if (vm) {
        IOServiceClose(vm->connection);
        free(vm);
    }
}

uint32_t gunyah_vm_last_error(const GunyahVm *vm)
{
    return __atomic_load_n(vm ? &vm->error : &open_error, __ATOMIC_RELAXED);
}
