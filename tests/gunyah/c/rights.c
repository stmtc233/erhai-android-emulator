/* SPDX-License-Identifier: GPL-2.0-only */
/* rights: can a process hand the driver's connection, or a memory entry of the machine's RAM, to another one? 64 MiB, no guest. */
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static kern_return_t give(const char *what, mach_port_t port)
{
    mach_port_t ports[] = { port };
    kern_return_t rc = mach_ports_register(mach_task_self(), ports, 1);
    printf("mach_ports_register, %s: 0x%x %s\n", what, rc, mach_error_string(rc));
    /* The other way: in a message, here to this process itself. */
    mach_port_t to;
    mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &to);
    struct { mach_msg_header_t header; mach_msg_body_t body; mach_msg_port_descriptor_t port; } m = {
        { MACH_MSGH_BITS_COMPLEX | MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0), sizeof m, to, 0, 0, 1 }, { 1 },
        { .name = port, .disposition = MACH_MSG_TYPE_COPY_SEND, .type = MACH_MSG_PORT_DESCRIPTOR } };
    fflush(stdout);
    kern_return_t sent = mach_msg(&m.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof m, 0, 0, 1000, 0);
    printf("mach_msg, %s: 0x%x %s\n", what, sent, mach_error_string(sent));
    fflush(stdout);
    return rc;
}

int main(int argc, char **argv)
{
    const uint64_t size = 64 << 20;
    if (argc > 1) {     /* the child: only the memory entry */
        mach_port_array_t ports = NULL;
        mach_msg_type_number_t n = 0;
        mach_vm_address_t at = 0;
        kern_return_t rc = mach_ports_lookup(mach_task_self(), &ports, &n);
        if (!rc && n) rc = mach_vm_map(mach_task_self(), &at, size, 0, VM_FLAGS_ANYWHERE, ports[0], 0, FALSE, 3, 3, VM_INHERIT_NONE);
        printf("child: %u ports, the first 0x%x, map 0x%x", n, n ? ports[0] : 0, rc);
        if (!rc && at) { printf(", reads \"%s\"", (char *)at); strcpy((char *)at + size - 64, "from the child"); }
        puts("");
        return rc;
    }
    io_connect_t connection = 0;
    io_service_t service = IOServiceGetMatchingService(0, IOServiceMatching("Sm8750Gunyah"));
    kern_return_t rc = IOServiceOpen(service, mach_task_self(), 0, &connection);
    void *ram = mmap(NULL, size, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
    const uint64_t in[] = { size, (uintptr_t)ram };
    if (!rc) rc = IOConnectCallMethod(connection, 0, in, 2, NULL, 0, NULL, NULL, NULL, NULL);
    printf("open and create: 0x%x\n", rc);
    if (rc) return 1;
    strcpy(ram, "from the parent");
    memory_object_size_t length = size;
    mach_port_t entry = 0;
    rc = mach_make_memory_entry_64(mach_task_self(), &length, (mach_vm_offset_t)ram, VM_PROT_READ | VM_PROT_WRITE, &entry, 0);
    printf("memory entry: 0x%x, %llu MiB\n", rc, length >> 20);
    if (!rc && !give("the memory entry", entry)) {
        mach_vm_address_t again = 0;
        rc = mach_vm_map(mach_task_self(), &again, size, 0, VM_FLAGS_ANYWHERE, entry, 0, FALSE, 3, 3, VM_INHERIT_NONE);
        printf("the parent maps its own entry: 0x%x%s%s\n", rc, rc ? "" : ", reads ", rc ? "" : (char *)again);
        fflush(stdout);
        pid_t child;
        char *args[] = { argv[0], "child", NULL };
        if (posix_spawn(&child, argv[0], NULL, NULL, args, environ)) return 1;     /* no fork: that would copy the RAM's mapping */
        int status;
        waitpid(child, &status, 0);
        printf("parent: child 0x%x, reads \"%s\"\n", status, (char *)ram + size - 64);
    }
    fflush(stdout);
    give("the connection", connection);     /* last: the kernel kills a process that sends a right which may not move */
    return 0;
}
