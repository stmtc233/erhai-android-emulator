/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * boot DIR MIB VCPUS poweroff|reboot [full]: the emulator's own kernel (prepare.py, files.py) on src/gunyah, with a PL011 and a read-only
 * virtio-mmio disk. The GIC, the devices and the sparse set of doorbells are where QEMU's virt machine has them.
 */
#include "../../../src/gunyah/gunyah-vm.h"

#include <CommonCrypto/CommonDigest.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

enum { UART_IRQ = 33, DISK_IRQ = 94 };
#define RAM    0x80000000ull
#define DTB    (RAM + 0x10000)
#define KERNEL (RAM + 0x200000)
#define INITRD (RAM + 0x4000000)
#define UART   0x09000000ull
#define DISK   0x0a003c00ull

#define CHECK(x) do { if (!(x)) { printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); fflush(stdout); _exit(1); } } while (0)

static GunyahVm *vm;
static uint8_t *ram;
static uint64_t ram_size;
static bool full;
static pthread_mutex_t devices = PTHREAD_MUTEX_INITIALIZER;
static struct timespec began;
static uint64_t others, rings[2];

static double since(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (t.tv_sec - began.tv_sec) * 1e3 + (t.tv_nsec - began.tv_nsec) / 1e6;
}

static int pressure(void)
{
    int level = 0;
    size_t size = sizeof level;
    CHECK(!sysctlbyname("kern.memorystatus_vm_pressure_level", &level, &size, NULL, 0));
    return level;
}

/* An interrupt line over a doorbell: rings when it rises, and again when something was cleared and it is still high. */
static void drive(uint32_t irq, uint32_t was, uint32_t is)
{
    if (is && (!was || (is & was) != was)) {
        CHECK(!gunyah_vm_ring(vm, irq));
        rings[irq == DISK_IRQ]++;
    }
}

/* ------------------------------------------------------------------------------------------------------------ PL011 */

static struct {
    uint32_t mask, raw, control;
    char line[1024];
    size_t used;
    char said[65536];       /* init's lines */
    double first, done;
} uart;

static uint64_t uart_access(bool write, uint64_t offset, uint32_t value)
{
    static const uint8_t id[] = { 0x11, 0x10, 0x14, 0, 0x0d, 0xf0, 0x05, 0xb1 };
    const uint32_t was = uart.raw & uart.mask;
    uint32_t answer = 0;
    if (write) {
        switch (offset) {
        case 0x00:
            uart.raw |= 1 << 5;     /* sent at once: the FIFO is empty again */
            if ((char)value != '\n') {
                if (uart.used < sizeof uart.line - 1 && (char)value != '\r') uart.line[uart.used++] = (char)value;
                break;
            }
            uart.line[uart.used] = 0;
            uart.used = 0;
            if (!uart.first) uart.first = since();
            if (strstr(uart.line, "init: done")) uart.done = since();
            if (!strncmp(uart.line, "init: ", 6)) {
                strlcat(uart.said, uart.line, sizeof uart.said);
                strlcat(uart.said, "\n", sizeof uart.said);
            }
            if (full || !strncmp(uart.line, "init: cpus", 10) || !strncmp(uart.line, "init: disk", 10)) puts(uart.line);
            break;
        case 0x30: uart.control = value; break;
        case 0x38: uart.mask = value; break;
        case 0x44: uart.raw &= ~value; break;
        }
    } else {
        switch (offset) {
        case 0x18: answer = 0x90; break;    /* TXFE, RXFE */
        case 0x30: answer = uart.control; break;
        case 0x38: answer = uart.mask; break;
        case 0x3c: answer = uart.raw; break;
        case 0x40: answer = was; break;
        default: if (offset >= 0xfe0) answer = id[(offset - 0xfe0) / 4];
        }
    }
    drive(UART_IRQ, was, uart.raw & uart.mask);
    return answer;
}

/* ----------------------------------------------------------------------------------- virtio-mmio 2, one queue, read only */

static struct {
    uint8_t *data;
    size_t size;
    uint32_t status, select, length, ready, interrupt;
    uint64_t ring[3];       /* descriptors, available, used */
    uint16_t seen;
    uint64_t requests;
} disk;

static void *guest(uint64_t gpa, uint64_t size)
{
    CHECK(gpa >= RAM && size <= ram_size && gpa - RAM <= ram_size - size);
    return ram + (gpa - RAM);
}

static void disk_serve(void)
{
    struct { uint64_t at; uint32_t size; uint16_t flags, next; } d[64];
    const uint16_t n = (uint16_t)disk.length;
    CHECK(n && disk.ready);
    while (__atomic_load_n((uint16_t *)guest(disk.ring[1] + 2, 2), __ATOMIC_ACQUIRE) != disk.seen) {
        const uint16_t head = *(uint16_t *)guest(disk.ring[1] + 4 + disk.seen % n * 2, 2);
        int parts = 0;
        for (uint16_t i = head;; i = d[parts++].next) {
            CHECK(parts < 64);
            memcpy(&d[parts], guest(disk.ring[0] + i * 16ull, 16), 16);
            if (!(d[parts].flags & 1)) break;
        }
        uint64_t header[2];
        memcpy(header, guest(d[0].at, 16), 16);
        uint64_t from = header[1] * 512;
        uint32_t written = 0;
        uint8_t state = (uint32_t)header[0] ? 2 : 0;
        for (int i = 1; i < parts; i++) {
            if (!state && (d[i].flags & 2) && from <= disk.size && d[i].size <= disk.size - from) {
                memcpy(guest(d[i].at, d[i].size), disk.data + from, d[i].size);
                from += d[i].size;
                written += d[i].size;
            } else if (!state) {
                state = 1;
            }
        }
        *(uint8_t *)guest(d[parts].at, 1) = state;
        const uint32_t used[] = { head, written + 1 };
        memcpy(guest(disk.ring[2] + 4 + disk.seen % n * 8, 8), used, 8);
        __atomic_store_n((uint16_t *)guest(disk.ring[2] + 2, 2), ++disk.seen, __ATOMIC_SEQ_CST);
        disk.requests++;
        disk.interrupt |= 1;
    }
}

static uint64_t disk_access(bool write, uint64_t offset, uint32_t value)
{
    const uint32_t was = disk.interrupt;
    uint32_t answer = 0;
    if (write) {
        switch (offset) {
        case 0x14: disk.select = value; break;
        case 0x38: disk.length = value; break;
        case 0x44: disk.ready = value; break;
        case 0x50: disk_serve(); break;
        case 0x64: disk.interrupt &= ~value; break;
        case 0x70:
            disk.status = value;
            if (!value) {
                disk.ready = disk.interrupt = disk.seen = 0;
                memset(disk.ring, 0, sizeof disk.ring);
            }
            break;
        case 0x80: case 0x90: case 0xa0: disk.ring[(offset - 0x80) / 16] |= value; break;
        case 0x84: case 0x94: case 0xa4: disk.ring[(offset - 0x84) / 16] |= (uint64_t)value << 32; break;
        }
    } else {
        switch (offset) {
        case 0x00: answer = 0x74726976; break;
        case 0x04: answer = 2; break;
        case 0x08: answer = 2; break;
        case 0x0c: answer = 0x554d4551; break;
        case 0x10: answer = disk.select ? 1 : 1 << 5; break;    /* VIRTIO_F_VERSION_1, VIRTIO_BLK_F_RO */
        case 0x34: answer = 256; break;
        case 0x44: answer = disk.ready; break;
        case 0x60: answer = disk.interrupt; break;
        case 0x70: answer = disk.status; break;
        case 0x100: answer = (uint32_t)(disk.size / 512); break;
        }
    }
    drive(DISK_IRQ, was, disk.interrupt);
    return answer;
}

/* -------------------------------------------------------------------------------------------------------------- host */

static void *vcpu(void *index)
{
    static const uint32_t never;
    GunyahExit e;
    uint64_t resume = 0;
    CHECK(!gunyah_vcpu_thread_init());
    for (;;) {
        const int rc = gunyah_vcpu_run(vm, (uint32_t)(uintptr_t)index, &never, resume, &e);
        if (rc) {
            printf("vCPU %lu: %d, 0x%x\n", (unsigned long)(uintptr_t)index, rc, gunyah_vm_last_error(vm));
            gunyah_vm_stop(vm);
            return (void *)(uintptr_t)GUNYAH_EXIT_FAILED;
        }
        if (e.reason == GUNYAH_EXIT_NONE) {
            resume = e.data;
            continue;
        }
        if (e.reason != GUNYAH_EXIT_READ && e.reason != GUNYAH_EXIT_WRITE) return (void *)(uintptr_t)e.reason;
        const bool write = e.reason == GUNYAH_EXIT_WRITE;
        pthread_mutex_lock(&devices);
        resume = 0;
        if (e.addr >= UART && e.addr < UART + 0x1000) resume = uart_access(write, e.addr - UART, (uint32_t)e.data);
        else if (e.addr >= DISK && e.addr < DISK + 0x200) resume = disk_access(write, e.addr - DISK, (uint32_t)e.data);
        else others++;
        pthread_mutex_unlock(&devices);
        if (write) resume = 0;
    }
}

static uint8_t *load(const char *dir, const char *name, size_t *size)
{
    char path[1024];
    struct stat st;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    const int fd = open(path, O_RDONLY);
    CHECK(fd >= 0 && !fstat(fd, &st));
    *size = (size_t)st.st_size;
    uint8_t *data = mmap(NULL, *size, PROT_READ, MAP_PRIVATE, fd, 0);
    CHECK(data != MAP_FAILED);
    close(fd);
    return data;
}

int main(int argc, char **argv)
{
    static const uint32_t bells[] = { 94, 33, 35, 36, 37, 38, 52, 69, 86, 91 };
    setvbuf(stdout, NULL, _IOLBF, 0);
    CHECK(argc >= 5);
    alarm(90);      /* ends the process, and with it the machine */
    ram_size = strtoull(argv[2], NULL, 0) << 20;
    const uint32_t n = (uint32_t)atoi(argv[3]);
    const bool reboot = !strcmp(argv[4], "reboot");
    full = argc > 5;
    printf("$ boot %s MiB, %u vCPUs, %s\n", argv[2], n, argv[4]);
    CHECK(n >= 1 && n <= 8 && ram_size <= 1ull << 30 && pressure() < 4);

    char name[64];
    size_t kernel_size, initrd_size, dtb_size;
    snprintf(name, sizeof name, "%s-%u-%s.dtb", argv[2], n, argv[4]);
    const uint8_t *kernel = load(argv[1], "Image", &kernel_size), *initrd = load(argv[1], "initrd", &initrd_size);
    const uint8_t *dtb = load(argv[1], name, &dtb_size);
    disk.data = load(argv[1], "disk.img", &disk.size);
    CHECK(KERNEL + kernel_size <= INITRD && INITRD + initrd_size <= RAM + ram_size && DTB + dtb_size <= KERNEL);

    clock_gettime(CLOCK_MONOTONIC, &began);
    ram = mmap(NULL, ram_size, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
    CHECK(ram != MAP_FAILED);
    CHECK(!gunyah_vm_open(&vm));
    int rc = gunyah_vm_create_ram(vm, ram, ram_size);
    if (rc) {
        printf("create_ram: %d, 0x%x\n", rc, gunyah_vm_last_error(vm));
        return 2;
    }
    memcpy(ram + (DTB - RAM), dtb, dtb_size);
    memcpy(ram + (KERNEL - RAM), kernel, kernel_size);
    memcpy(ram + (INITRD - RAM), initrd, initrd_size);
    const GunyahVmConfig config = { .ram_base = RAM, .ram_size = ram_size, .image_base = 0x40200000, .gicd_base = 0x08000000,
        .gicr_base = 0x080a0000, .vcpus = n, .bells = bells, .nr_bells = sizeof bells / sizeof bells[0], .entry = KERNEL, .dtb = DTB };
    CHECK(gunyah_vm_ring(vm, 33) == -EAGAIN);
    rc = gunyah_vm_start(vm, &config);
    if (rc) printf("start: %d, 0x%x\n", rc, gunyah_vm_last_error(vm));
    CHECK(!rc);
    CHECK(gunyah_vm_ring(vm, 34) == -ENOENT);
    const double started = since();

    pthread_t thread[8];
    for (uint32_t i = 0; i < n; i++) CHECK(!pthread_create(&thread[i], NULL, vcpu, (void *)(uintptr_t)i));
    bool good = true;
    for (uint32_t i = 0; i < n; i++) {
        void *end;
        pthread_join(thread[i], &end);
        good &= (uintptr_t)end == (reboot ? GUNYAH_EXIT_RESET : GUNYAH_EXIT_OFF);
    }
    CHECK(!gunyah_vm_stop(vm));
    printf("started %.0f ms, first line %.0f, init done %.0f, end %.0f | disk requests=%llu rings: uart=%llu disk=%llu | other accesses=%llu | pressure %d\n",
           started, uart.first, uart.done, since(), disk.requests, rings[0], rings[1], others, pressure());
    gunyah_vm_close(vm);

    uint8_t hash[CC_SHA256_DIGEST_LENGTH];
    char want[80] = "sha256=";
    CC_SHA256(disk.data, (CC_LONG)disk.size, hash);
    for (size_t i = 0; i < sizeof hash; i++) snprintf(want + 7 + 2 * i, 3, "%02x", hash[i]);
    CHECK(good);
    CHECK(uart.done > 0);
    CHECK(strstr(uart.said, want));
    snprintf(name, sizeof name, "cpus=%u ", n);
    CHECK(strstr(uart.said, name));
    puts("PASS");
    return 0;
}
