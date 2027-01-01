#!/usr/bin/env python3
"""qemu.py CASE... [--accel gunyah|tcg] [--emulator DIR] [--secs N]: boots guest/init.c in the emulator's QEMU and checks what it says.

Cases, in this order:
  version   the executable and its libraries load
  boot      1 vCPU: to init, a read-only disk, power off
  smp       4 and 8 vCPUs: 5 times power off each, then a restart, which must end with a clear message
  stress    a writable virtio-blk and virtio-net, both virtio-mmio, under load
  pci       two virtio-blk-pci and virtio-net-pci that share one INTx line, under load
  pause     1000 times stop and cont over QMP, under the load of stress and pci together
  errors    too many doorbells, 9 vCPUs, -mem-path, savevm, system_reset: a clear message each, and no hang
  all       all of them; ends at the first that fails

--accel tcg runs the same with the official emulator and no Gunyah: a check of this program, and the reference for its numbers.
Everything has a time limit. The full logs go to target/qemu/."""
import argparse, datetime, hashlib, json, os, pathlib, random, re, shutil, signal, socket, statistics, subprocess, sys, threading, time

from cpio import newc

HERE = pathlib.Path(__file__).resolve().parent
FILES, WORK = HERE / 'target/linux-files', HERE / 'target/qemu'
DISK_MIB = 32
NEEDED = ['virtio_mmio', 'virtio_blk', 'virtio_pci_legacy_dev', 'virtio_pci_modern_dev', 'virtio_pci', 'failover', 'net_failover', 'virtio_net']


class Failed(Exception):
    pass


def need(ok, what):
    if not ok:
        raise Failed(what)


def initrd():
    read = lambda name: (FILES / name).read_bytes()
    path = WORK / 'initrd'
    path.write_bytes(newc([('dev', 0o40755, 0, b''), ('dev/console', 0o20600, 1, b''), ('init', 0o100755, 0, read('../guest/init'))] +
                          [(f'{m}.ko', 0o100644, 0, read(f'{m}.ko')) for m in NEEDED]))
    return path


class Echo:
    """An echo server on the loopback address, which the guest sees as 10.0.2.2."""
    def __init__(self):
        self.listener = socket.create_server(('127.0.0.1', 0))
        self.port = self.listener.getsockname()[1]
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while True:
            try:
                connection = self.listener.accept()[0]
            except OSError:
                return
            threading.Thread(target=self.echo, args=(connection,), daemon=True).start()

    @staticmethod
    def echo(connection):
        try:
            while data := connection.recv(1 << 16):
                connection.sendall(data)
        except OSError:
            pass


class Qemu:
    def __init__(self, options, name, args, limit):
        self.name, self.limit, self.from_, self.first = name, limit, time.time(), None
        self.dir = WORK / name
        shutil.rmtree(self.dir, ignore_errors=True)
        (self.dir / 'home').mkdir(parents=True)
        root = options.emulator
        env = {'PATH': '/usr/bin:/bin', 'HOME': str(self.dir / 'home'), 'TMPDIR': str(self.dir),
               'ANDROID_EMULATOR_LAUNCHER_DIR': str(root),
               'DYLD_LIBRARY_PATH': ':'.join(str(root / d) for d in ('lib64', 'lib64/qt/lib', 'lib64/gles_angle', 'lib64/vulkan'))}
        self.log = open(self.dir / 'qemu.log', 'w')
        # Not through the launcher: it adds options of its own. -fuchsia passes all it doesn't know to QEMU, and needs no AVD; no -qemu then.
        self.process = subprocess.Popen([str(root / 'qemu/darwin-aarch64/qemu-system-aarch64-headless')] + args, env=env, cwd=self.dir,
                                        stdin=subprocess.DEVNULL, stdout=self.log, stderr=subprocess.STDOUT)
        self.timer = threading.Timer(limit, self.kill)
        self.timer.start()
        self.late = False

    def kill(self):
        self.late = True
        self.process.kill()

    def wait(self):
        serial = self.dir / 'serial.log'
        while self.first is None and self.process.poll() is None:   # when the guest's first line came
            if serial.exists() and serial.stat().st_size:
                self.first = time.time() - self.from_
            time.sleep(0.02)
        rc = self.process.wait()
        self.timer.cancel()
        self.log.close()
        self.time = time.time() - self.from_
        return rc

    def read(self, name):
        path = self.dir / name
        return path.read_text(errors='replace') if path.exists() else ''

    def messages(self):
        """What QEMU itself reports, without the renderer's talk."""
        return [line for line in re.sub(r'(?=qemu-system-aarch64-headless: )', '\n', self.read('qemu.log')).splitlines()
                if line.startswith(('qemu-system-aarch64-headless:', 'gunyah:', 'dyld', 'Assertion', 'Unexpected:', 'ERROR', 'FATAL'))]


def machine(options, name, vcpus, *more, append='end=poweroff', limit=60, mib=512):
    args = ['-fuchsia', '-no-window', '-gpu', 'swiftshader', '-feature', '-Vulkan', '-machine', 'type=virt', '-accel', options.accel, '-cpu', 'cortex-a53', '-smp', str(vcpus),
            '-m', str(mib), '-nodefaults', '-kernel', str(FILES / 'Image'), '-initrd', str(WORK / 'initrd'),
            '-append', f'earlycon console=ttyAMA0 panic=-1 {append}', '-serial', f'file:{WORK / name / "serial.log"}',
            '-drive', f'file={FILES / "disk.img"},format=raw,if=none,id=d0,read-only', '-device', 'virtio-blk-device,drive=d0,serial=ro']
    return Qemu(options, name, args + list(more), limit)


def finish(q, vcpus, end='poweroff'):
    """Waits for the end of a machine that must have run well to its end."""
    rc = q.wait()
    serial, said = q.read('serial.log'), q.messages()
    tail = ' / '.join(serial.splitlines()[-3:])
    need(not q.late, f'{q.name}: killed after {q.limit} s; the guest\'s last lines: {tail}')
    need(f'init: done, {end}' in serial, f'{q.name}: the guest did not finish (rc {rc}); its last lines: {tail}; QEMU: {said}')
    need(f'init: cpus={vcpus} ' in serial, f'{q.name}: not {vcpus} CPUs')
    want = hashlib.sha256((FILES / 'disk.img').read_bytes()).hexdigest()
    need(re.search(rf'init: disk ro .*sha256={want}', serial), f'{q.name}: wrong data from the read-only disk')
    bad = re.findall(r'.*(?:BUG:|Oops|rcu_.*stall|soft lockup|hung task|nobody cared|I/O error|Kernel panic).*', serial)
    need(not bad, f'{q.name}: {bad[:3]}')
    return rc, serial, said


def images(name, count):
    result = []
    for i in range(count):
        path = WORK / f'{name}-{i}.img'
        with open(path, 'wb') as f:
            f.truncate(DISK_MIB << 20)
        result.append(path)
    return result


def check_stress(q, serial, disks):
    for line in re.findall(r'init: stress (?:vd|net|ends).*', serial):
        print('   ', line[6:].strip())
    need(re.search(r'init: stress ends .* errors=0\b', serial), f'{q.name}: the stress found errors or did not end')
    for i, path in enumerate(disks):
        seen = re.search(rf'init: disk w{i} .*sha256=(\w+)', serial)
        mine = hashlib.sha256(path.read_bytes()).hexdigest()
        need(seen and seen[1] == mine, f'{q.name}: disk w{i} is not what the host finds in the image')
        path.unlink()
    print(f'    {len(disks)} images: the guest and the host read the same')


def interrupts(serial, pattern):
    lines = [line[6:].rstrip() for line in re.findall(r'init: +\d+:.*', serial) if re.search(pattern, line)]
    for line in lines:
        print('   ', re.sub(r' +', ' ', line))
    return lines


def mmio(disks, port):
    args = []
    for i, path in enumerate(disks):
        args += ['-drive', f'file={path},format=raw,if=none,id=m{i}', '-device', f'virtio-blk-device,drive=m{i},serial=w{i}']
    return args + ['-netdev', 'user,id=n0', '-device', 'virtio-net-device,netdev=n0']


def pci(options, disks, net, first=0):
    # Slots 4, 8 and 12: the board gives line (slot + pin) % 4, so all have the same. TCG's machine has an MSI controller, hence vectors=0.
    lines = '' if options.accel == 'gunyah' else ',vectors=0'
    args = []
    for i, path in enumerate(disks):
        args += ['-drive', f'file={path},format=raw,if=none,id=p{i}', '-device', f'virtio-blk-pci,drive=p{i},serial=w{first + i},addr={4 * (i + 1):#x}{lines}']
    return args + (['-netdev', 'user,id=n1', '-device', f'virtio-net-pci,netdev=n1,addr=0xc{lines}'] if net else [])


# Cases


def version(options):
    q = Qemu(options, 'version', ['-version'], 30)
    rc = q.wait()
    first = (q.read('qemu.log').splitlines() or [''])[0]
    need(rc == 0 and 'Android emulator version' in first, f'rc {rc}: {first}')
    print('   ', first)


def boot(options):
    q = machine(options, 'boot', 1)
    rc, serial, said = finish(q, 1)
    print(f'    1 vCPU: power off after {q.time:.1f} s, disk right; rc {rc} (the official emulator has -30 here: its main thread ends by SIGUSR1)')
    began = datetime.datetime.fromtimestamp(q.from_)
    print(f'    QEMU began at {began:%H:%M:%S.%f}'[:-3] + f', the guest\'s first line came after {q.first or 0:.2f} s')
    interrupts(serial, 'virtio|uart|arch_timer')
    need(not said, said)


def smp(options):
    for vcpus in (4, 8):
        times = []
        for i in range(5):
            q = machine(options, f'smp-{vcpus}-{i}', vcpus)
            _, _, said = finish(q, vcpus)
            need(not said, said)
            times.append(q.time)
        print(f'    {vcpus} vCPUs: 5 of 5 power off, {min(times):.1f} to {max(times):.1f} s')
    if options.accel == 'gunyah':
        for vcpus in (4, 8):
            q = machine(options, f'restart-{vcpus}', vcpus, append='end=reboot')
            _, serial, said = finish(q, vcpus, 'reboot')
            need(any('restarts, which is not supported' in line for line in said), f'no message about the restart: {said}')
            need(serial.count('init: start') == 1, 'the guest started again')
            print(f'    {vcpus} vCPUs: restart ends after {q.time:.1f} s: {said[0].split(": ", 1)[1]}')


def stress(options):
    server, disks = Echo(), images('stress', 1)
    q = machine(options, 'stress', 4, *mmio(disks, server.port), append=f'end=poweroff stress={options.secs} disks=1 net={server.port}',
                limit=options.secs + 90)
    _, serial, said = finish(q, 4)
    check_stress(q, serial, disks)
    interrupts(serial, 'virtio')
    need(not said, said)


def shared(serial, count):
    lines = interrupts(serial, 'virtio')
    need(any(line.count('virtio') == count and 'MSI' not in line for line in lines), f'no line that {count} devices share')


def pci_case(options):
    server, disks = Echo(), images('pci', 2)
    q = machine(options, 'pci', 4, *pci(options, disks, True), append=f'end=poweroff stress={options.secs} disks=2 net={server.port}',
                limit=options.secs + 90)
    _, serial, said = finish(q, 4)
    check_stress(q, serial, disks)
    shared(serial, 3)
    need(not said, said)


class Qmp:
    def __init__(self, q, path):
        for _ in range(200):
            try:
                self.socket = socket.socket(socket.AF_UNIX)
                self.socket.settimeout(20)
                self.socket.connect(str(path))
                break
            except OSError:
                need(q.process.poll() is None, f'{q.name}: QEMU ended before QMP answered: {q.messages()}')
                time.sleep(0.1)
        self.file = self.socket.makefile('rw')
        self.file.readline()
        self('qmp_capabilities')

    def __call__(self, command, **arguments):
        self.file.write(json.dumps({'execute': command, 'arguments': arguments}) + '\n')
        self.file.flush()
        while line := self.file.readline():
            answer = json.loads(line)
            if 'return' in answer or 'error' in answer:
                return answer
        raise Failed(f'{command}: the connection closed')


def serial_until(q, text, limit):
    until = time.time() + limit
    while text not in q.read('serial.log'):
        need(time.time() < until and q.process.poll() is None, f'{q.name}: "{text}" did not come; QEMU: {q.messages()}')
        time.sleep(0.1)


def control(name):
    """A short path: a socket's name has at most 104 bytes."""
    path = pathlib.Path('/tmp') / f'erhai-{os.getpid()}-{name}'
    path.unlink(missing_ok=True)
    return path


def pause(options, times=1000):
    server, disks, path = Echo(), images('pause', 3), control('pause')
    secs = max(options.secs, 60)
    q = machine(options, 'pause', 8, '-qmp', f'unix:{path},server,nowait', *mmio(disks[:1], server.port), *pci(options, disks[1:], False, 1),
                append=f'end=poweroff stress={secs} disks=3 net={server.port}', limit=secs + 150)
    try:
        qmp = Qmp(q, path)
        serial_until(q, 'init: stress begins', 60)
        r, stops, conts = random.Random(1), [], []
        from_ = time.time()
        for i in range(times):
            t = time.perf_counter()
            a = qmp('stop')
            stops.append((time.perf_counter() - t) * 1e3)
            if i % 50 == 0:
                need(qmp('query-status')['return']['status'] == 'paused', 'not paused')
                time.sleep(0.02)
            t = time.perf_counter()
            b = qmp('cont')
            conts.append((time.perf_counter() - t) * 1e3)
            need('return' in a and 'return' in b, f'{i}: {a} {b}')
            time.sleep(r.random() * 0.02)
        spent = time.time() - from_
        under_load = 'init: stress ends' not in q.read('serial.log')
        _, serial, said = finish(q, 8)
    finally:
        q.kill() if q.process.poll() is None else None
        q.timer.cancel()
        path.unlink(missing_ok=True)
    stops.sort()
    print(f'    {times} times stop and cont in {spent:.1f} s, under load to the end: {"yes" if under_load else "NO"}')
    print(f'    stop answers after (ms): p50 {stops[times // 2]:.2f}, p99 {stops[times * 99 // 100]:.2f}, most {stops[-1]:.2f}; cont: p50 '
          f'{statistics.median(conts):.2f}, most {max(conts):.2f}')
    need(under_load, 'the load ended before the last stop')
    check_stress(q, serial, disks)
    interrupts(serial, 'virtio')
    need(not said, said)


def refused(options, name, want, vcpus, *more, limit=40):
    q = machine(options, name, vcpus, *more, limit=limit)
    rc = q.wait()
    said = q.messages()
    need(not q.late, f'{name}: hangs; QEMU: {said}')
    need('init: start' not in q.read('serial.log'), f'{name}: the guest runs')
    need(any(re.search(want, line) for line in said), f'{name}: no clear message (rc {rc}): {said}')
    print(f'    {name}: ends after {q.time:.1f} s, rc {rc}: {[l for l in said if re.search(want, l)][0].split(": ", 1)[1]}')


def errors(options):
    if options.accel != 'gunyah':
        print('    only with Gunyah')
        return
    many = [a for i in range(20) for a in ('-device', 'virtio-rng-device')]
    refused(options, 'doorbells', "can't run", 1, *many)
    refused(options, '9-vcpus', 'at most 8 vCPUs', 9)
    refused(options, 'mem-path', "can't be backed by a file", 1, '-mem-path', str(WORK))
    path, snapshots = control('errors'), WORK / 'savevm.qcow2'   # a disk that could take a snapshot, so that only the accelerator refuses
    subprocess.run([options.emulator / 'qemu-img', 'create', '-q', '-f', 'qcow2', snapshots, '16M'], check=True, timeout=20)
    q = machine(options, 'savevm', 4, '-qmp', f'unix:{path},server,nowait', '-drive', f'file={snapshots},format=qcow2,if=none,id=s0',
                '-device', 'virtio-blk-device,drive=s0,serial=s0', append='end=poweroff stress=15 disks=0', limit=90)
    try:
        qmp = Qmp(q, path)
        serial_until(q, 'init: stress begins', 60)
        answer = qmp('human-monitor-command', **{'command-line': 'savevm x'})
        need("so there are no snapshots" in str(answer), f'savevm is not refused by the accelerator: {answer}')
        print('    savevm:', str(answer.get('return') or answer['error']['desc']).strip())
        need(qmp('query-status')['return']['status'] == 'running', 'the guest does not run after savevm')
        finish(q, 4)
        print('    savevm: the guest runs on to its power off')
        q = machine(options, 'reset', 4, '-qmp', f'unix:{path},server,nowait', append='end=poweroff stress=15 disks=0', limit=90)
        qmp = Qmp(q, path)
        serial_until(q, 'init: stress begins', 60)
        qmp('system_reset')
        q.wait()
        said = q.messages()
        need(not q.late and any('reset is not supported' in line for line in said), f'system_reset: late {q.late}, {said}')
        print(f'    system_reset: {said[0].split(": ", 1)[1]}')
    finally:
        q.kill() if q.process.poll() is None else None
        q.timer.cancel()
        path.unlink(missing_ok=True)


def again(said):
    return sum('trying again' in line for line in said)


def ram(options):
    """Short machines with 2 GiB, one after the other: does the driver have the memory, at once or when asked again?"""
    outcomes, row = [], 0
    for i in range(options.times):
        q = machine(options, 'ram', 4, mib=2048, limit=90)
        rc = q.wait()
        said, serial = q.messages(), q.read('serial.log')
        well = 'init: done, poweroff' in serial
        outcomes.append('no memory' if any("can't allocate" in line for line in said) else ('at once' if not again(said) else f'after {again(said)} more') if well else f'FAIL rc {rc} {said}')
        print(f'    {i + 1}: {outcomes[-1]}, {q.time:.1f} s, {free()} MiB free', flush=True)
        row = row + 1 if outcomes[-1] == 'no memory' else 0
        need('FAIL' not in outcomes[-1], outcomes[-1])
        if row == 3:
            print('    three in a row without memory: enough')
            break
    print('    ' + ', '.join(f'{outcomes.count(o)} {o}' for o in dict.fromkeys(outcomes)))


def free():
    text = subprocess.run(['vm_stat'], capture_output=True, text=True).stdout
    return int(re.search(r'Pages free: +(\d+)', text)[1]) * int(re.search(r'page size of (\d+)', text)[1]) >> 20


def too_much(options):
    """More RAM than the system lets programs wire: the driver refuses before it takes a page. QEMU asks three times more, and ends."""
    limit = int(subprocess.run(['sysctl', '-n', 'vm.global_user_wire_limit'], capture_output=True, text=True).stdout) >> 20
    mib = (limit + 2048) & ~1
    before, least, done = free(), [1 << 30], threading.Event()

    def look():
        while not done.wait(.1):
            least[0] = min(least[0], free())
    threading.Thread(target=look, daemon=True).start()
    q = machine(options, 'too-much', 1, mib=mib)
    rc = q.wait()
    done.set()
    said = q.messages()
    need(not q.late and rc == 1 and again(said) == 3 and any("can't allocate" in line for line in said), f'rc {rc}, killed {q.late}: {said}')
    need(7 <= q.time < 15, f'ended after {q.time:.1f} s')
    print(f'    {mib} MiB with a limit of {limit}: asked 4 times, rc {rc} after {q.time:.1f} s; free {before} MiB before, {least[0]} at least\n    ' + [l for l in said if "can't allocate" in l][0].split(': ', 1)[1])


CASES = {'version': version, 'boot': boot, 'smp': smp, 'stress': stress, 'pci': pci_case, 'pause': pause, 'errors': errors}
ALONE = {'ram': ram, 'too-much': too_much}   # not part of all


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('case', nargs='+', choices=[*CASES, *ALONE, 'all'])
    p.add_argument('--accel', default='gunyah', choices=['gunyah', 'tcg'])
    p.add_argument('--emulator', type=pathlib.Path, default=HERE.parents[2] / 'emulator-gunyah')
    p.add_argument('--secs', type=int, default=40, help='of load')
    p.add_argument('--times', type=int, default=20, help='of ram')
    options = p.parse_args()
    options.emulator = options.emulator.resolve()
    WORK.mkdir(parents=True, exist_ok=True)
    initrd()
    for name in CASES if 'all' in options.case else options.case:
        print(f'{name} ({options.accel})', flush=True)
        try:
            {**CASES, **ALONE}[name](options)
        except Failed as e:
            print(f'FAIL {name}: {e}'.replace(str(pathlib.Path.home()), '~'))
            return 1
        print(f'PASS {name}', flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
