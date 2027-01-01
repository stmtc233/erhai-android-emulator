"""An initrd: newc([(name, mode, minor of a character device 5:minor or 0, bytes), ...])."""


def newc(files):
    r = bytearray()
    for i, (name, mode, minor, data) in enumerate(files + [('TRAILER!!!', 0, 0, b'')]):
        r += b'070701' + b''.join(b'%08x' % f for f in (i + 1, mode, 0, 0, 1, 0, len(data), 0, 0, 5 if minor else 0, minor, len(name) + 1, 0))
        r += name.encode() + b'\0'
        r += bytes(-len(r) % 4) + data
        r += bytes(-len(r) % 4)
    return bytes(r)
