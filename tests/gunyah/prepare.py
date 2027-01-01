#!/usr/bin/env python3
"""prepare.py SYSTEM_IMAGE_DIR OUT: what src/bin/linux.rs boots, read from an Android system image, which is only read.
OUT gets Image (the decompressed kernel-ranchu), the virtio modules (from ramdisk.img, which needs lz4, and vendor.img) and disk.img (made here)."""
import gzip, hashlib, pathlib, random, subprocess, sys

import image

RAMDISK = ('virtio_mmio.ko', 'virtio_blk.ko', 'virtio_pci.ko', 'virtio_pci_modern_dev.ko', 'virtio_pci_legacy_dev.ko')
VENDOR = ('failover.ko', 'net_failover.ko', 'virtio_net.ko')
source, out = map(pathlib.Path, sys.argv[1:])
out.mkdir(parents=True, exist_ok=True)
packed = (source / 'kernel-ranchu').read_bytes()
files = {'Image': gzip.decompress(packed), 'disk.img': random.Random(1).randbytes(16 << 20)}
d = subprocess.run(['lz4', '-dc', str(source / 'ramdisk.img')], check=True, capture_output=True).stdout
p = 0
while (p := d.find(b'070701', p)) >= 0:   # newc; more than one archive
    h = [int(d[p + 6 + 8 * i:p + 14 + 8 * i], 16) for i in range(13)]
    name = d[p + 110:p + 109 + h[11]].decode()
    data = (p + 110 + h[11] + 3) & ~3
    if name.rsplit('/', 1)[-1] in RAMDISK:
        files[name.rsplit('/', 1)[-1]] = d[data:data + h[6]]
    p = data + h[6]
vendor = dict(image.images(str(source)))['vendor']
for path, kind, size, link, node in vendor.walk():
    if path.startswith('/lib/modules/') and path.rsplit('/', 1)[-1] in VENDOR:
        files[path.rsplit('/', 1)[-1]] = image.content(vendor, node)
assert all(name in files for name in RAMDISK + VENDOR), files.keys()
print('kernel-ranchu', hashlib.sha256(packed).hexdigest())
for name, data in files.items():
    (out / name).write_bytes(data)
    print(name, len(data), hashlib.sha256(data).hexdigest())
