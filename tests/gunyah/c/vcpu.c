/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What src/main.rs checks of a vCPU, on src/gunyah (built with GUNYAH_TEST_WIDEN):
 *   vcpu race TRIALS NS WIDEN    a kick up to NS after the resume, around the entry, whose window is WIDEN turns of a loop wider
 *   vcpu pause VCPUS CYCLES      pause_all: even vCPUs in WFI, odd ones busy
 *   vcpu high ADDRESS            32-bit device accesses there: exits for the host, or an abort in the guest; either is a PASS
 */
#include "../../../src/gunyah/gunyah-vm.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define RAM   0x80000000ull
#define PORT  0x0a000000ull
#define CODE  0x10000
#define BYTES (64ull << 20)
#define TURNS (1ull << 16)
#define LOST  20000000ull   /* ns without an answer to one kick: it was lost */

#define CHECK(x) do { if (!(x)) { printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); fflush(stdout); _exit(1); } } while (0)
#define GET(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define SET(x, v) __atomic_store_n(&(x), (v), __ATOMIC_SEQ_CST)

extern const uint8_t code[], code_end[], high[], high_end[];
extern uint64_t gunyah_test_widen, gunyah_test_moved;

static GunyahVm *vm;
static uint8_t *ram;
static uint32_t n;
static uint32_t stop, how;
static struct {
    pthread_t thread;
    uint32_t flag, parked, ready, stopped;
    uint64_t acked, seq, total, mismatches, gaps, nones, kept, changed, rung;
} v[8];

static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static uint64_t below(uint64_t limit)
{
    static uint64_t x = 0x9e3779b97f4a7c15ull;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    return x % limit;
}
static void spin(uint64_t ns) { for (const uint64_t from = now(); now() - from < ns;) {} }

#define UNTIL(x) do { for (const uint64_t from = now(); !(x);) { CHECK(now() - from < 5000000000ull); sched_yield(); } } while (0)

static uint64_t access_port(uint32_t i, const GunyahExit *e)
{
    const bool write = e->reason == GUNYAH_EXIT_WRITE;
    const uint64_t at = e->addr - PORT;
    CHECK(at < 0x800 && (at == 0xe0 || at >> 8 == i));
    switch (at & 0xff) {
    case 0x00: if (e->data != v[i].seq + 1) v[i].gaps++; SET(v[i].seq, e->data); return 0;
    case 0x08: v[i].total = e->data; return 0;
    case 0x10: v[i].mismatches = e->data; return 0;
    case 0x18: { CHECK(!write); const uint32_t s = GET(stop); SET(v[i].stopped, s); return v[i].seq << 1 | s; }
    case 0xe0: CHECK(!e->data); return 0;   /* CPU_ON */
    case 0xe8: SET(v[i].ready, 1); return 0;
    case 0xf0:
        for (uint32_t j = 1; j < n; j++) if (!GET(v[j].stopped)) return 0;
        usleep(2000);   /* for the others to reach CPU_OFF */
        return 1;
    }
    CHECK(!"a known register");
    return 0;
}

static void *run(void *index)
{
    const uint32_t i = (uint32_t)(uintptr_t)index;
    GunyahExit e;
    uint64_t resume = 0;
    CHECK(!gunyah_vcpu_thread_init());
    for (;;) {
        if (GET(v[i].flag)) {
            v[i].acked = now();
            SET(v[i].parked, 1);
            while (GET(v[i].flag)) sched_yield();
            SET(v[i].parked, 0);
        }
        const int rc = gunyah_vcpu_run(vm, i, &v[i].flag, resume, &e);
        if (rc) printf("vCPU %u: %d, 0x%x\n", i, rc, gunyah_vm_last_error(vm));
        CHECK(!rc);
        switch (e.reason) {
        case GUNYAH_EXIT_NONE:
            v[i].nones++;
            if (resume && e.data == resume) v[i].kept++;
            else if (e.data) v[i].changed++;
            resume = e.data;
            break;
        case GUNYAH_EXIT_READ: resume = access_port(i, &e); break;
        case GUNYAH_EXIT_WRITE: resume = 0; access_port(i, &e); break;
        default: SET(how, e.reason); return NULL;
        }
    }
}

static void begin(uint64_t mode, const uint8_t *from, const uint8_t *to, uint64_t second)
{
    uint32_t bells[8];
    for (uint32_t i = 0; i < 8; i++) bells[i] = 32 + i;
    ram = mmap(NULL, BYTES, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
    CHECK(ram != MAP_FAILED);
    CHECK(!gunyah_vm_open(&vm));
    CHECK(!gunyah_vm_create_ram(vm, ram, BYTES));
    const GunyahVmConfig c = { .ram_base = RAM, .ram_size = BYTES, .image_base = 0x40200000, .gicd_base = 0x08000000, .gicr_base = 0x080a0000,
                               .vcpus = n, .bells = bells, .nr_bells = 8, .entry = RAM + CODE, .dtb = RAM };
    const uint64_t boot[] = { RAM + CODE, second ? second : mode, PORT, c.gicd_base, c.gicr_base, n, TURNS, 0 };
    memcpy(ram, boot, sizeof boot);
    memcpy(ram + CODE, from, (size_t)(to - from));
    CHECK(!gunyah_vm_start(vm, &c));
}

static void threads(void)
{
    for (uint32_t i = 0; i < n; i++) CHECK(!pthread_create(&v[i].thread, NULL, run, (void *)(uintptr_t)i));
    for (uint32_t i = 0; i < n; i++) UNTIL(GET(v[i].ready));
}

static uint64_t lost, *took;

static void pause_all(uint64_t trial)
{
    const uint64_t from = now();
    uint64_t last = from, end = from;
    for (uint32_t i = 0; i < n; i++) SET(v[i].flag, 1);
    for (uint32_t i = 0; i < n; i++) CHECK(!gunyah_vcpu_kick(v[i].thread));
    for (uint32_t i = 0; i < n; i++) {
        while (!GET(v[i].parked)) {
            CHECK(now() - from < 5000000000ull);
            if (now() - last > LOST) {
                lost++;
                CHECK(!gunyah_vcpu_kick(v[i].thread));
                last = now();
            }
            sched_yield();
        }
        if (v[i].acked > end) end = v[i].acked;
    }
    took[trial] = end - from;
}

static void resume_all(void)
{
    for (uint32_t i = 0; i < n; i++) SET(v[i].flag, 0);
    for (uint32_t i = 0; i < n; i++) UNTIL(!GET(v[i].parked));
}

static bool sleeps(uint32_t i, bool mixed) { return !mixed || i % 2 == 0; }

static void ring(uint32_t i)
{
    CHECK(!gunyah_vm_ring(vm, 32 + i));
}

static void finish(bool mixed)
{
    SET(stop, 1);
    for (uint32_t i = 0; i < n; i++) if (sleeps(i, mixed)) ring(i);
    uint64_t bad = 0, gaps = 0, changed = 0, rounds = 0, nones = 0, kept = 0;
    for (uint32_t i = 0; i < n; i++) {
        pthread_join(v[i].thread, NULL);
        CHECK(v[i].total == v[i].seq * (sleeps(i, mixed) ? 1 : TURNS));
        bad += v[i].mismatches; gaps += v[i].gaps; changed += v[i].changed; rounds += v[i].seq; nones += v[i].nones; kept += v[i].kept;
    }
    printf("guest: rounds=%llu register_mismatches=%llu sequence_gaps=%llu | None=%llu with_pending_answer=%llu answer_changed=%llu | exit=%u\n",
           rounds, bad, gaps, nones, kept, changed, how);
    CHECK(how == GUNYAH_EXIT_OFF && !bad && !gaps && !changed);
}

static int order(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void report(const char *what, uint64_t count)
{
    qsort(took, count, sizeof *took, order);
    printf("%s: n=%llu min=%.1f p50=%.1f p99=%.1f p99.9=%.1f max=%.1f us | lost=%llu | moved out of the entry=%llu\n", what, count,
           took[0] / 1e3, took[count / 2] / 1e3, took[count * 99 / 100] / 1e3, took[count * 999 / 1000] / 1e3, took[count - 1] / 1e3, lost,
           gunyah_test_moved);
    CHECK(!lost);
}

static void race(uint64_t trials, uint64_t within, uint64_t widen)
{
    n = 1;
    begin(1, code, code_end, 0);
    threads();
    gunyah_test_widen = widen;
    pause_all(0);
    for (uint64_t i = 0; i < trials; i++) {
        resume_all();
        spin(below(within));
        pause_all(i);
    }
    resume_all();
    finish(false);
    report("kick until out of the guest", trials);
}

static void pause_test(uint64_t cycles)
{
    uint64_t before[8], rings = 0;
    begin(3, code, code_end, 0);
    threads();
    for (uint64_t c = 0; c < cycles; c++) {
        for (int half = 0; half < 2; half++) {
            /* before the pause in one cycle, in the pause, where it stays pending, in the other */
            if (half == (int)(c % 2))
                for (uint32_t i = 0; i < n; i += 2)
                    if (GET(v[i].seq) == v[i].rung) { ring(i); v[i].rung++; rings++; }
            if (half) break;
            usleep((useconds_t)below(600));
            pause_all(c);
            for (uint32_t i = 0; i < n; i++) before[i] = GET(v[i].seq);
        }
        spin(50000);
        for (uint32_t i = 0; i < n; i++) CHECK(GET(v[i].seq) == before[i]);     /* a paused vCPU stands still */
        resume_all();
    }
    for (uint32_t i = 0; i < n; i += 2) UNTIL(GET(v[i].seq) == v[i].rung);
    printf("interrupts sent and seen: %llu\n", rings);
    finish(true);
    report("pause_all", cycles);
}

static void high_test(uint64_t address)
{
    static const uint32_t never;
    static const char *const reg[] = { "ID_AA64MMFR0_EL1", "ESR_EL1", "FAR_EL1", "read back", "32-bit accesses done" };
    GunyahExit e;
    uint64_t resume = 0, esr = 0;
    int reads = 0, writes = 0;
    n = 1;
    begin(0, high, high_end, address);
    CHECK(!gunyah_vcpu_thread_init());
    for (;;) {
        const int rc = gunyah_vcpu_run(vm, 0, &never, resume, &e);
        if (rc) {
            printf("the vCPU failed: %d, 0x%x\n", rc, gunyah_vm_last_error(vm));
            CHECK(!gunyah_vm_stop(vm));
            break;
        }
        resume = e.reason == GUNYAH_EXIT_NONE ? e.data : 0;
        if (e.reason == GUNYAH_EXIT_NONE) continue;
        if (e.reason != GUNYAH_EXIT_READ && e.reason != GUNYAH_EXIT_WRITE) {
            printf("exit %u\n", e.reason);
            break;
        }
        const bool write = e.reason == GUNYAH_EXIT_WRITE;
        if (e.addr >= PORT && e.addr < PORT + 40) {
            printf("guest: %s = 0x%llx\n", reg[(e.addr - PORT) / 8], e.data);
            if (e.addr == PORT + 8) esr = e.data;
            continue;
        }
        printf("%s 0x%llx, %u bytes, 0x%llx\n", write ? "WRITE" : "READ", e.addr, e.size, write ? e.data : 0);
        CHECK(e.addr == address);
        if (write) { CHECK(e.size == 4 && e.data == 0x87651234); writes++; }
        else { resume = e.size == 4 ? 0xcafef00d : 0x1122334455667788; reads++; }
    }
    CHECK(e.reason == GUNYAH_EXIT_OFF && (esr ? !reads && !writes : reads == 2 && writes == 1));
    printf("0x%llx: %s\n", address, esr ? "ABORT in the guest, nothing for the host" : "MMIO, all exits as they should be");
}

int main(int argc, char **argv)
{
    uint64_t a[3] = { 0 };
    setvbuf(stdout, NULL, _IOLBF, 0);
    CHECK(argc > 2);
    alarm(100);     /* ends the process, and with it the machine */
    printf("$ vcpu");
    for (int i = 1; i < argc; i++) printf(" %s", argv[i]);
    puts("");
    for (int i = 2; i < argc && i < 5; i++) a[i - 2] = strtoull(argv[i], NULL, 0);
    took = calloc(a[0] + a[1] + 1 < 1000000 ? a[0] + a[1] + 1 : 1, sizeof *took);
    if (!strcmp(argv[1], "race")) race(a[0], a[1], a[2]);
    else if (!strcmp(argv[1], "pause")) { n = (uint32_t)a[0]; CHECK(n >= 1 && n <= 8); pause_test(a[1]); }
    else if (!strcmp(argv[1], "high")) high_test(a[0]);
    else CHECK(!"race, pause or high");
    gunyah_vm_close(vm);
    puts("PASS");
    return 0;
}
