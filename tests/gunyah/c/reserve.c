/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * reserve MIB ROUNDS IDLE PROGRAM ARGS...: an experiment. This process gets a machine's RAM from the driver ahead of time, and each PROGRAM
 * (built with GUNYAH_TEST_RESERVED) runs its guest in it. When the guest is gone, the next RAM is taken at once. IDLE: seconds to hold the
 * RAM before each start. Does one process's reservation work in another, and is the RAM there again after each guest?
 */
#include "../../../src/gunyah/gunyah-vm.h"

#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;
enum { CREATE = 0, STOP = 2 };    /* Sm8750GunyahClient.h */

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "reserve MIB ROUNDS IDLE PROGRAM ARGS...\n");
        return 2;
    }
    const uint64_t size = strtoull(argv[1], NULL, 0) << 20;
    const int rounds = atoi(argv[2]), idle = atoi(argv[3]);
    setenv("GUNYAH_RESERVED", "1", 1);
    for (int i = 1; i <= rounds; i++) {
        io_service_t service = IOServiceGetMatchingService(0, IOServiceMatching("Sm8750Gunyah"));
        io_connect_t connection = 0;
        kern_return_t rc = IOServiceOpen(service, mach_task_self(), 0, &connection);
        IOObjectRelease(service);
        void *ram = mmap(NULL, size, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
        const double start = now();
        const uint64_t in[] = { size, (uintptr_t)ram };
        if (!rc) {
            rc = IOConnectCallMethod(connection, CREATE, in, 2, NULL, 0, NULL, NULL, NULL, NULL);
        }
        printf("round %d: reserved %s MiB in %.2f s: 0x%x\n", i, argv[1], now() - start, rc);
        fflush(stdout);
        if (rc) {
            return 1;
        }
        memory_object_size_t length = size;
        mach_port_t entry = MACH_PORT_NULL;
        rc = mach_make_memory_entry_64(mach_task_self(), &length, (mach_vm_offset_t)ram, VM_PROT_READ | VM_PROT_WRITE, &entry, MACH_PORT_NULL);
        if (rc || length != size) {
            printf("memory entry: 0x%x, %llu bytes\n", rc, (unsigned long long)length);
            return 1;
        }
        mach_port_t ports[] = { connection, entry };
        rc = mach_ports_register(mach_task_self(), ports, 2);    /* a child inherits them */
        if (rc) {
            printf("mach_ports_register: 0x%x\n", rc);
            return 1;
        }
        sleep(idle);
        pid_t child;
        int status = 0, error = posix_spawn(&child, argv[4], NULL, NULL, argv + 4, environ);
        if (error) {
            printf("spawn: %s\n", strerror(error));
            return 1;
        }
        waitpid(child, &status, 0);
        /* The child may have died without closing. Stopping twice is fine; an error says that the child closed it, or that memory is lost. */
        kern_return_t stopped = IOConnectCallMethod(connection, STOP, NULL, 0, NULL, 0, NULL, NULL, NULL, NULL);
        mach_ports_register(mach_task_self(), NULL, 0);
        mach_port_deallocate(mach_task_self(), entry);
        munmap(ram, size);
        kern_return_t closed = IOServiceClose(connection);
        printf("round %d: the child's status is 0x%x; stop 0x%x, close 0x%x\n", i, status, stopped, closed);
        fflush(stdout);
        if (status) {
            return 1;
        }
    }
    return 0;
}
