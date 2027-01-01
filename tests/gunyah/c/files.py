#!/usr/bin/env python3
"""files.py DIR MIB: what boot.c needs beside prepare.py's files: DIR/initrd and the guest's trees DIR/MIB-VCPUS-END.dtb."""
import pathlib, struct, sys

RAM, GICD, GICR, UART, DISK, INITRD = 0x80000000, 0x08000000, 0x080a0000, 0x09000000, 0x0a003c00, 0x84000000   # boot.c has the same
UART_IRQ, DISK_IRQ = 33, 94
out, mib = pathlib.Path(sys.argv[1]), int(sys.argv[2])


def newc(files):
    r = bytearray()
    for i, (name, mode, minor, data) in enumerate(files + [('TRAILER!!!', 0, 0, b'')]):
        r += b'070701' + b''.join(b'%08x' % f for f in (i + 1, mode, 0, 0, 1, 0, len(data), 0, 0, 5 if minor else 0, minor, len(name) + 1, 0))
        r += name.encode() + b'\0'
        r += bytes(-len(r) % 4) + data
        r += bytes(-len(r) % 4)
    return bytes(r)


def fdt(root):
    body, names = bytearray(), bytearray()

    def node(name, items):
        nonlocal body
        body += struct.pack('>I', 1) + name.encode() + b'\0'
        body += bytes(-len(body) % 4)
        for key, value in items:
            if isinstance(value, list) and (not value or isinstance(value[0], tuple)):
                node(key, value)
                continue
            if isinstance(value, str):
                value = value.encode() + b'\0'
            elif isinstance(value, list):
                value = struct.pack('>%dI' % len(value), *value)
            at = (b'\0' + names).find(b'\0' + key.encode() + b'\0')
            if at < 0:
                at = len(names)
                names.extend(key.encode() + b'\0')
            body += struct.pack('>III', 3, len(value), at) + value
            body += bytes(-len(body) % 4)
        body += struct.pack('>I', 2)

    node('', root)
    body += struct.pack('>I', 9)
    at = 56 + len(body)
    return struct.pack('>10I', 0xd00dfeed, at + len(names), 56, at, 40, 17, 16, 0, len(names), len(body)) + bytes(16) + body + names


def tree(vcpus, end, size):
    wide = lambda *v: [w for x in v for w in (x >> 32, x & 0xffffffff)]
    return fdt([
        ('#address-cells', [2]), ('#size-cells', [2]), ('interrupt-parent', [1]), ('compatible', 'linux,dummy-virt'), ('model', 'gunyah-vm.c'),
        ('chosen', [('bootargs', f'earlycon console=ttyAMA0 panic=-1 end={end}'), ('stdout-path', f'/pl011@{UART:x}'),
                    ('linux,initrd-start', wide(INITRD)), ('linux,initrd-end', wide(INITRD + size))]),
        (f'memory@{RAM:x}', [('device_type', 'memory'), ('reg', wide(RAM, mib << 20))]),
        ('cpus', [('#address-cells', [1]), ('#size-cells', [0])] + [
            (f'cpu@{i:x}', [('device_type', 'cpu'), ('compatible', 'arm,armv8'), ('enable-method', 'psci'), ('reg', [i])]) for i in range(vcpus)]),
        ('psci', [('compatible', 'arm,psci-1.0\0arm,psci-0.2'), ('method', 'hvc' if end == 'reboot' else 'smc')]),
        ('timer', [('compatible', 'arm,armv8-timer'), ('always-on', b''), ('interrupts', [1, 13, 4, 1, 14, 4, 1, 11, 4, 1, 10, 4])]),
        (f'intc@{GICD:x}', [('compatible', 'arm,gic-v3'), ('interrupt-controller', b''), ('#interrupt-cells', [3]),
                            ('reg', wide(GICD, 0x10000, GICR, vcpus * 0x20000)), ('phandle', [1])]),
        ('apb-pclk', [('compatible', 'fixed-clock'), ('#clock-cells', [0]), ('clock-frequency', [24000000]), ('phandle', [2])]),
        (f'pl011@{UART:x}', [('compatible', 'arm,pl011\0arm,primecell'), ('reg', wide(UART, 0x1000)), ('interrupts', [0, UART_IRQ - 32, 1]),
                             ('clocks', [2, 2]), ('clock-names', 'uartclk\0apb_pclk')]),
        (f'virtio_mmio@{DISK:x}', [('compatible', 'virtio,mmio'), ('reg', wide(DISK, 0x200)), ('interrupts', [0, DISK_IRQ - 32, 1]),
                                   ('dma-coherent', b'')]),
    ])


read = lambda name: (out / name).read_bytes()
archive = newc([('dev', 0o40755, 0, b''), ('dev/console', 0o20600, 1, b''), ('init', 0o100755, 0, read('../guest/init')),
                ('virtio_mmio.ko', 0o100644, 0, read('virtio_mmio.ko')), ('virtio_blk.ko', 0o100644, 0, read('virtio_blk.ko'))])
(out / 'initrd').write_bytes(archive)
for vcpus in range(1, 9):
    for end in ('poweroff', 'reboot'):
        (out / f'{mib}-{vcpus}-{end}.dtb').write_bytes(tree(vcpus, end, len(archive)))
