/* SPDX-License-Identifier: GPL-2.0-only */
/* Included into gunyah-vm.c by -include with -DGUNYAH_TEST_RESERVED: take the machine and its RAM from reserve.c, the parent. */
#include <mach/mach.h>
#include <stdlib.h>
static mach_port_t test_reserved_ram;
static inline io_connect_t test_reserved_connection(void)
{
    mach_port_array_t ports = NULL;
    mach_msg_type_number_t n = 0;
    if (!getenv("GUNYAH_RESERVED") || mach_ports_lookup(mach_task_self(), &ports, &n) != KERN_SUCCESS || n < 2) {
        return MACH_PORT_NULL;
    }
    test_reserved_ram = ports[1];
    return ports[0];
}
