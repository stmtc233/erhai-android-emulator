#!/usr/bin/env python3
"""avd.py NAME [--memory MIB] [--cores N] [--secs N] [--accel gunyah|hvf] [--plain] [--check] [--settle SECS] [--use MINUTES [--pace SECS]] [-- EMULATOR OPTIONS]: starts an AVD of its own without a window
and notes when it reaches each step of the boot.

Everything is in the project's avd/ folder, beside the repository: the AVD (made here, from the system image in the SDK, which is only read),
a HOME with an adb key of its own, and NAME.log, every line of the emulator with the seconds since the start. adb has a server of its own, port
5137, so the user's server and emulators stay as they are. The guest is powered off after --secs (from the start, or from the boot's end
with --use), and the emulator is ended at once when the memory pressure is critical.
  --check   after the boot: installs target/check.apk (app/build.sh) if it is not there, runs its instrumentation, scrolls, powers off
  --settle  after that: leaves the guest alone for so long, then measures the emulator's CPU time and scrolls again
  --use     after that: opens system apps in turn, scrolls them and looks at a screenshot of each, for so many minutes
  --plain   starts it as Android Studio does: no options for graphics, memory or snapshots, and the AVD asks for 4 cores, 2048 MiB, "auto" graphics and
            quick boot, so that the log shows what the launcher chooses by itself under Gunyah
  --shots   after the boot: saves pictures of the same few screens as NAME-*.png
  --gpu     swiftshader (the default), auto: the Mac's GPU through ANGLE and KosmicKrisp, GLES 3.1, or host: the GPU through Apple's OpenGL, GLES 3.0
  --pace    with --use: seconds from one app to the next; 0, the default: at once; -1: opens nothing, the guest is idle
Every 15 s NAME.memory gets a line on the emulator's and the host's memory, and every 5 minutes vmmap's summary. The use ends, and fails, when
the emulator's footprint passes 5500 MiB.
With --accel hvf it runs on any Mac with Apple silicon, by default with the official emulator of the SDK. ANDROID_SDK_ROOT: the SDK."""
import argparse, ctypes, hashlib, os, pathlib, re, shutil, signal, subprocess, sys, threading, time

ROOT = pathlib.Path(__file__).resolve().parents[3]
AVDS, SDK = ROOT / 'avd', pathlib.Path(os.environ.get('ANDROID_SDK_ROOT', pathlib.Path.home() / 'Library/Android/sdk'))
IMAGE = 'system-images/android-37.0/google_apis_playstore/arm64-v8a/'
AVD, PORT = 'erhai-api37', 5580
ENV = {**{k: v for k, v in os.environ.items() if not k.startswith(('ANDROID_', 'DYLD_', 'ERHAI_'))}, 'HOME': str(AVDS / 'home'),
       'ANDROID_SDK_ROOT': str(SDK), 'ANDROID_AVD_HOME': str(AVDS), 'ANDROID_ADB_SERVER_PORT': '5137'}
CONFIG = f"""AvdId={AVD}
PlayStore.enabled=true
abi.type=arm64-v8a
avd.ini.encoding=UTF-8
disk.dataPartition.size=6G
fastboot.forceColdBoot=yes
hw.cpu.arch=arm64
hw.gpu.enabled=yes
hw.gpu.mode=swiftshader
hw.keyboard=yes
hw.lcd.density=420
hw.lcd.height=2400
hw.lcd.width=1080
hw.sdCard=no
hw.camera.back=emulated
hw.camera.front=none
image.sysdir.1={IMAGE}
tag.display=Google Play
tag.id=google_apis_playstore
target=android-37.0
"""
# What the kernel's log, which -show-kernel prints, says at each step, in this order.
STEPS = [('kernel', r'Linux version'), ('virtio disks', r'virtio_blk virtio\d+: \[vde\]'), ('first stage', r'init: init first stage started'),
         ('partitions', r'init: Switching root to|init: \[libfs_mgr\].*mount.*/system'), ('SELinux', r'init: init selinux|SELinux: +Loading|selinux_setup'),
         ('second stage', r'init: init second stage started'), ('zygote', r"init: starting service 'zygote'"), ('SurfaceFlinger', r"init: starting service 'surfaceflinger'"),
         ('adbd', r"init: starting service 'adbd'")]
BAD = (r"Service '.*' \(pid \d+\) (?:received signal|exited with status [1-9])|nobody cared|Kernel panic|synchronous external abort|Internal error|"
       r'lowmemorykiller|Out of memory|gunyah:|wants to map|rcu.*stall|soft lockup|qemu-system-aarch64\S*: ')


def adb(*args, limit=10):
    try:
        r = subprocess.run([SDK / 'platform-tools/adb', '-s', f'emulator-{PORT}', *args], capture_output=True, text=True, timeout=limit, env=ENV)
        return r.stdout.strip()
    except subprocess.TimeoutExpired:
        return ''


APPS = ['com.android.settings', 'com.android.chrome', 'com.google.android.deskclock', 'com.google.android.calendar', 'com.google.android.contacts',
        'com.google.android.apps.photos', 'dev.erhai.check']
LIMIT = 5500   # MiB: the emulator's footprint at which the test ends
STILL = ['com.android.chrome']   # only looked at: its first page has buttons that accept terms


def host():
    get = lambda name: subprocess.run(['sysctl', '-n', name], capture_output=True, text=True).stdout.strip()
    swapouts = re.search(r'Swapouts: +(\d+)', subprocess.run(['vm_stat'], capture_output=True, text=True).stdout)[1]
    thermal = re.search(r'CPU_Speed_Limit\s*=\s*(\d+)', subprocess.run(['pmset', '-g', 'therm'], capture_output=True, text=True).stdout)
    return f'pressure {get("kern.memorystatus_vm_pressure_level")}, swapouts {swapouts}, CPU limit {thermal[1] + " %" if thermal else "none reported"}'


def run(*command):
    try:
        return subprocess.run(command, capture_output=True, text=True, timeout=60).stdout
    except (OSError, subprocess.TimeoutExpired):
        return ''


def memory(pid):
    """MiB. The footprint holds the guest's RAM under HVF; under Gunyah the driver's pages may not count, so compare the growth, not the size."""
    vm = dict(re.findall(r'"?([^:"\n]+)"?:\s+(\d+)\.', run('vm_stat')))
    mib = lambda key: int(vm.get(key, 0)) * os.sysconf('SC_PAGE_SIZE') >> 20
    top = (run('top', '-l', '1', '-pid', str(pid), '-stats', 'mem,cmprs,th,ports').strip().splitlines() or ['?'])[-1].split()
    found = re.search(r'phys_footprint: +([\d.]+) (\w+)', run('footprint', '-p', str(pid)))
    swap = re.search(r'used = (\S+)', run('sysctl', '-n', 'vm.swapusage'))
    return (f'footprint {" ".join(found.groups()) if found else "?"}, rss {int(run("ps", "-o", "rss=", "-p", str(pid)).strip() or 0) >> 10}, '
            f'mem/compressed/threads/ports {" ".join(top)}, fds {len(run("lsof", "-nP", "-p", str(pid)).splitlines())} | '
            f'free {mib("Pages free")}, compressor {mib("Pages occupied by compressor")}, wired {mib("Pages wired down")}, swap {swap[1] if swap else "?"}, '
            f'pressure {run("sysctl", "-n", "kern.memorystatus_vm_pressure_level").strip()}')


def footprint(pid, lib=ctypes.CDLL(None)):
    """MiB, from proc_pid_rusage: fast enough to ask every second."""
    usage = (ctypes.c_uint64 * 64)()
    return usage[9] >> 20 if lib.proc_pid_rusage(pid, 0, usage) == 0 else 0


def guard(process, path, since, large):
    """A renderer can take gigabytes within seconds, and then the GPU has none for the desktop either."""
    with open(path, 'w', buffering=1) as out:
        while process.poll() is None:
            size = footprint(process.pid)
            out.write(f'{since():.1f} {size}\n')
            if size > LIMIT and not large.is_set():
                large.set()
                process.terminate()
            time.sleep(1)


def watch(process, path, since, large):
    n = 0
    with open(path, 'w', buffering=1) as out:
        while process.poll() is None:
            line = memory(process.pid)
            size = re.search(r'footprint ([\d.]+) (\w+)', line)
            if size and float(size[1]) * {'GB': 1024, 'MB': 1}.get(size[2], 0) > LIMIT:
                large.set()
            out.write(f'{since():7.1f} {line}\n')
            if n % 20 == 0:
                out.write(run('vmmap', '-summary', str(process.pid)) + '\n')
            n += 1
            time.sleep(15)
        out.write(f'{since():7.1f} the emulator ended, rc {process.returncode}\n')


def trouble(log):
    """From the guest's log, which is read all the time: processes that lmkd killed, crashes and ANRs, each since the boot."""
    events = log.read_text(errors='replace')
    return (f'lmkd kills {len(re.findall(r"lowmemorykiller: Kill ", events))}, crashes {len(re.findall(r" am_crash ?: ", events))}, '
            f'native crashes {len(re.findall(r"Fatal signal", events))}, ANRs {len(re.findall(r" am_anr ?: ", events))}')


def scroll(times=8):
    for i in range(times):
        adb('shell', 'input', 'swipe', '500', *(('1800', '500', '600') if i % 4 < 3 else ('700', '500', '1900')), '150')


def frames(package):
    text = adb('shell', 'dumpsys', 'gfxinfo', package)
    get = lambda p: (re.search(p, text) or ['', '?'])[1]
    return f'{get(r"Total frames rendered: (.+)")} frames, janky {get(r"Janky frames: (.+)")}, p50 {get(r"50th percentile: (.+)")}, p90 {get(r"90th percentile: (.+)")}'


def check(say):
    apk = hashlib.md5((pathlib.Path(__file__).resolve().parent / 'target/check.apk').read_bytes()).hexdigest()
    if apk in adb('shell', 'md5sum $(pm path dev.erhai.check | cut -d: -f2)'):
        say('the test app is there from before')
    else:   # as an update, which keeps its data
        say('install: ' + (adb('install', '-r', str(pathlib.Path(__file__).resolve().parent / 'target/check.apk'), limit=60) or 'no answer').splitlines()[-1])
    results = re.findall(r'INSTRUMENTATION_(?:RESULT|CODE): (.*)', adb('shell', 'am', 'instrument', '-w', 'dev.erhai.check/.Check', limit=90))
    say('instrumentation: ' + '; '.join(results))
    adb('shell', 'am', 'start', '-W', 'dev.erhai.check/.Main')
    adb('shell', 'dumpsys', 'gfxinfo', 'dev.erhai.check', 'reset')
    scroll()
    say('scrolling: ' + frames('dev.erhai.check'))
    say('SurfaceFlinger: ' + adb('shell', 'service', 'check', 'SurfaceFlinger') + ', ' + adb('shell', 'getprop', 'init.svc.surfaceflinger'))
    return bool(results) and results[-1] == '-1'


def cpu(pid, secs=10):
    """Of one core, over so many seconds."""
    def spent():
        minutes, seconds = subprocess.run(['ps', '-o', 'time=', '-p', str(pid)], capture_output=True, text=True).stdout.strip().rsplit(':', 1)
        return sum(int(part) * 60 ** i for i, part in enumerate(reversed(minutes.split(':')))) * 60 + float(seconds)
    before, from_ = spent(), time.time()
    time.sleep(secs)
    return f'{(spent() - before) / (time.time() - from_) * 100:.0f} % of a core'


def spent(pid):
    """CPU seconds so far."""
    total = 0
    for part in run('ps', '-o', 'time=', '-p', str(pid)).strip().split(':'):
        total = total * 60 + float(part or 0)
    return total


def shots(name, say):
    """The same screens in every run, to compare the renderers."""
    adb('shell', 'pm', 'grant', 'com.android.camera2', 'android.permission.CAMERA')
    entry = lambda app: (adb('shell', 'cmd', 'package', 'resolve-activity', '--brief', app).splitlines() or ['?'])[-1]
    adb('shell', 'input', 'keyevent', 'HOME')
    time.sleep(2)
    for what, *start in (('home',), ('settings', '-a', 'android.settings.SETTINGS'), ('calendar', '-n', entry('com.google.android.calendar')),
                         ('chrome', '-n', entry('com.android.chrome')), ('camera', '-a', 'android.media.action.STILL_IMAGE_CAMERA'), ('check', '-n', 'dev.erhai.check/.Main')):
        if start:
            adb('shell', 'am', 'start', '-W', *start, limit=30)
            time.sleep(6)
        if what == 'camera' and 'NEXT' in adb('shell', 'uiautomator dump /data/local/tmp/ui.xml >/dev/null; cat /data/local/tmp/ui.xml', limit=30):
            adb('shell', 'input', 'tap', '540', '2325')   # its question about locations, the first time
            time.sleep(5)
        shot = subprocess.run([SDK / 'platform-tools/adb', '-s', f'emulator-{PORT}', 'exec-out', 'screencap', '-p'], capture_output=True, timeout=30, env=ENV).stdout
        (AVDS / f'{name}-{what}.png').write_bytes(shot)
        adb('shell', 'input', 'keyevent', 'HOME')
        time.sleep(1)
    say(f'pictures: {name}-*.png; GLES in the guest: ' + next((line.strip() for line in adb('shell', 'dumpsys', 'SurfaceFlinger').splitlines() if 'GLES:' in line), '?'))


def settle(secs, pid, say):
    adb('shell', 'input', 'keyevent', 'HOME')
    time.sleep(secs)
    say(f'after {secs} s alone: the emulator has {cpu(pid)}, load {adb("shell", "cat", "/proc/loadavg")}')
    adb('shell', 'am', 'start', '-W', 'dev.erhai.check/.Main')
    for i in range(3):
        adb('shell', 'dumpsys', 'gfxinfo', 'dev.erhai.check', 'reset')
        before, from_ = spent(pid), time.time()
        scroll(16)
        say(f'scrolling when settled: {frames("dev.erhai.check")}; the emulator takes {100 * (spent(pid) - before) / (time.time() - from_):.0f} % of a core')
    results = re.findall(r'sha256_mib_s=(.*)', adb('shell', 'am', 'instrument', '-w', 'dev.erhai.check/.Check', limit=90))
    say(f'SHA-256 when settled, MiB/s: {"".join(results)}; {host()}')


def use(minutes, pace, say, alive, log, pid):
    until, n, small, starts = time.time() + 60 * minutes, 0, [], []
    found = {app: adb('shell', 'cmd', 'package', 'resolve-activity', '--brief', app).splitlines()[-1:] for app in APPS}
    apps = [(app, name[0]) for app, name in found.items() if name and '/' in name[0]]
    say('apps: ' + ', '.join(app for app, _ in apps))
    while pace < 0 and time.time() < until and alive():
        time.sleep(5)
    while time.time() < until and alive():
        next_ = time.time() + pace
        app, name = apps[n % len(apps)]
        started = re.search(r'TotalTime: (\d+)', adb('shell', 'am', 'start', '-W', '-n', name, limit=30))
        starts.append(int(started[1]) if started else 0)
        if app not in STILL:
            scroll(6)
        shot = subprocess.run([SDK / 'platform-tools/adb', '-s', f'emulator-{PORT}', 'exec-out', 'screencap', '-p'], capture_output=True, timeout=30, env=ENV).stdout
        (AVDS / f'use-{app}.png').write_bytes(shot)
        if len(shot) < 20000:   # one colour: a black screen
            small.append(f'{app} {len(shot)}')
        adb('shell', 'input', 'keyevent', 'HOME')
        n += 1
        if n % 10 == 0:
            say(f'memory, {n} apps: {memory(pid)}')
        if n % 30 == 0:
            say(f'use: {n} apps opened; {trouble(log)}; {host()}')
        time.sleep(max(1, min(next_, until) - time.time()))
    starts = sorted(starts) or [0]
    say(f'use: {n} apps opened, am start -W takes {starts[len(starts) // 2]} ms (median), {starts[-1]} at most; screenshots without a picture: {small or "none"}; {trouble(log)}; {host()}')


def main():
    argv, more = sys.argv[1:], []
    if '--' in argv:
        argv, more = argv[:argv.index('--')], argv[argv.index('--') + 1:]
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('name')
    p.add_argument('--memory', type=int, default=2048)
    p.add_argument('--cores', type=int, default=4)
    p.add_argument('--secs', type=int, default=600)
    p.add_argument('--accel', default='gunyah', choices=['gunyah', 'hvf'])
    p.add_argument('--check', action='store_true')
    p.add_argument('--settle', type=int, default=0)
    p.add_argument('--use', type=int, default=0)
    p.add_argument('--pace', type=int, default=0)
    p.add_argument('--shots', action='store_true')
    p.add_argument('--env', action='append', default=[], metavar='NAME=VALUE', help='for the emulator, after the others are cleared')
    p.add_argument('--cold', action='store_true', help='with --plain: no quick boot')
    p.add_argument('--window', action='store_true', help='with its window, which appears on the desktop')
    p.add_argument('--gpu', default='swiftshader', choices=['swiftshader', 'host', 'angle', 'swangle', 'auto'])
    p.add_argument('--plain', action='store_true')
    p.add_argument('--emulator', type=pathlib.Path)
    p.add_argument('--launcher', type=pathlib.Path, help="with --plain: the preview's erhai-emulator, with no options but the AVD and the port, and the quick boot that a new AVD has")
    o = p.parse_args(argv)
    extra = AVDS / f'{o.name}.args'   # more options for one run of a test that is running already, such as daily.py
    if extra.exists():
        o = p.parse_args(argv + extra.read_text().split())
    if o.launcher:
        o.cold, o.emulator = False, o.launcher.parent / '37.3.10-16970787'
    o.emulator = o.emulator or (ROOT / 'emulator-gunyah' if o.accel == 'gunyah' else SDK / 'emulator')
    (AVDS / 'home').mkdir(parents=True, exist_ok=True)
    folder = AVDS / f'{AVD}.avd'
    if not folder.exists():
        if shutil.disk_usage(AVDS).free < 20 << 30:
            sys.exit('less than 20 GiB free')
        folder.mkdir()
        (folder / 'config.ini').write_text(CONFIG)
        (AVDS / f'{AVD}.ini').write_text(f'avd.ini.encoding=UTF-8\npath={folder}\ntarget=android-37.0\n')
    config = [line for line in (folder / 'config.ini').read_text().splitlines() if not re.match(r'(hw\.ramSize|hw\.gpu\.mode|hw\.cpu\.ncore|fastboot\.\w+) *=', line)]
    config += ['hw.ramSize=2048', 'hw.cpu.ncore=4', 'hw.gpu.mode=auto', 'fastboot.forceColdBoot=' + ('yes' if o.cold else 'no'), 'fastboot.forceFastBoot=' + ('no' if o.cold else 'yes')] if o.plain else ['hw.gpu.mode=swiftshader', 'fastboot.forceColdBoot=yes']
    config = [line for line in config if not line.startswith('hw.camera.back')] + ['hw.camera.back=emulated']
    (folder / 'config.ini').write_text('\n'.join(config) + '\n')
    subprocess.run([SDK / 'platform-tools/adb', 'start-server'], env=ENV, capture_output=True, timeout=30)
    env = {**ENV, **({'ERHAI_ACCEL': 'gunyah'} if o.accel == 'gunyah' else {}), **({'VK_ICD_FILENAMES': str(o.emulator.resolve() / 'lib64/vulkan/libkosmickrisp_icd.json')} if o.gpu == 'auto' and 'c3dc1bd' not in str(o.emulator) else {}),
           **dict(e.split('=', 1) for e in o.env)}   # auto chooses ANGLE on Vulkan, and without this ANGLE finds no driver (cda879e)
    # -RefCountPipe: with it on, gfxstream leaves it to the guest's goldfish gralloc to release a color buffer. Minigbm's gralloc never does, and every
    # buffer stays (10 MB for a full screen). Without it the buffer goes when the guest releases the virtio-gpu resource.
    command = [o.emulator.resolve() / 'emulator', '-avd', AVD, '-port', str(PORT), '-no-window', '-no-snapshot', '-no-audio', '-no-boot-anim', '-gpu', o.gpu,
               '-feature', 'Minigbm,-Vulkan,-GuestAngle,-RefCountPipe', '-lowram', '-memory', str(o.memory), '-cores', str(o.cores), '-show-kernel', '-verbose', *more]
    if o.plain:
        command = [command[0], '-avd', AVD, '-port', str(PORT), '-no-window', '-netdelay', 'none', '-netspeed', 'full', '-show-kernel', '-verbose', *more]
    if o.launcher:   # it sets ERHAI_ACCEL itself
        command = [o.launcher.resolve(), '-avd', AVD, '-port', str(PORT), '-no-window', *more]
        env.pop('ERHAI_ACCEL')
    if not o.plain:
        command += ['-crash-report-mode', 'never', '-no-metrics']   # a window's start uploads the crash of the run before to Google
    if o.window:
        command.remove('-no-window')
    from_ = time.time()
    since = lambda: time.time() - from_
    print(f'{o.accel}, ' + ('the preview\'s launcher, quick boot allowed' if o.launcher else 'as Android Studio starts it' if o.plain else f'{o.memory} MiB, {o.cores} cores, {o.gpu}') + (f', options {" ".join(more)}' if more else '') + (f', {" ".join(o.env)}'.replace(str(ROOT) + '/', '') if o.env else ''), flush=True)
    emulator = subprocess.Popen(command, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace', start_new_session=True)
    reached, bad, good, logcat = set(), {}, True, None
    say = lambda text: print(f'  {since():6.1f} s  {text}'.replace(str(pathlib.Path.home()), '~'), flush=True)
    critical = lambda: 'pressure 4' in host()

    def step(name):
        if name not in reached:
            reached.add(name)
            print(f'  {since():6.1f} s  {name}', flush=True)

    def read():
        with open(AVDS / f'{o.name}.log', 'w', buffering=1) as log:
            for line in emulator.stdout:
                log.write(f'{since():7.2f} {line.rstrip()}\n')
                for name, pattern in STEPS:
                    if name not in reached and re.search(pattern, line):
                        step(name)
                if re.search(BAD, line):
                    key = re.sub(r'\d+', 'N', re.sub(r'^\[.*?\]\S*', '', line.strip()))
                    bad[key] = bad.get(key, 0) + 1
                    if bad[key] == 1 and len(bad) < 40:
                        print(f'  {since():6.1f} s  ! {line.strip()[:220]}'.replace(str(pathlib.Path.home()), '~'), flush=True)

    large = threading.Event()
    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    threading.Thread(target=guard, args=(emulator, AVDS / f'{o.name}.footprint', since, large), daemon=True).start()
    threading.Thread(target=watch, args=(emulator, AVDS / f'{o.name}.memory', since, large), daemon=True).start()
    why = f'{o.secs} s are over'
    while since() < o.secs:
        if emulator.poll() is not None:
            why = f'the emulator ended, rc {emulator.returncode}'
            break
        if critical():
            why = 'STOP: memory pressure critical'
            break
        if 'adb online' not in reached:
            if adb('get-state') == 'device':
                step('adb online')
        elif 'boot completed' not in reached and adb('shell', 'getprop', 'sys.boot_completed') == '1':
            step('boot completed')
            if o.check or o.shots or o.settle or o.use:
                log = AVDS / f'{o.name}.logcat'
                logcat = subprocess.Popen([SDK / 'platform-tools/adb', '-s', f'emulator-{PORT}', 'logcat', '-b', 'events,main,system,crash'],
                                          stdin=subprocess.DEVNULL, stdout=open(log, 'w'), stderr=subprocess.DEVNULL, env=ENV)   # ends with the emulator
                good = check(say)
                if o.shots:
                    shots(o.name, say)
                if o.settle:
                    settle(o.settle, emulator.pid, say)
                if o.use:
                    use(o.use, o.pace, say, lambda: emulator.poll() is None and not critical() and not large.is_set(), log, emulator.pid)
                say(f'{trouble(log)}; {host()}')
                why = 'checked'
                if emulator.poll() is not None or critical():
                    good, why = False, f'FAIL: the emulator ended too early, rc {emulator.returncode}' if emulator.poll() is not None else 'STOP: memory pressure critical'
                elif large.is_set():
                    good, why = False, f'FAIL: the footprint passed {LIMIT} MiB'
                break
        time.sleep(1)
    if emulator.poll() is None and 'adb online' in reached and not critical():
        from_off = time.time()
        adb('shell', 'sync; reboot -p')
        try:
            say(f'power off: rc {emulator.wait(40)} after {time.time() - from_off:.1f} s')
        except subprocess.TimeoutExpired:
            good = False
            why = 'FAIL: the emulator still runs 40 s after the power off'
            run('sample', str(emulator.pid), '3', '-file', str(AVDS / f'{o.name}.sample'))
            say(f'{why}; its threads: {o.name}.sample')
            # Does a kick of the vCPUs bring the end? Stop and start through the emulator's console interrupt them.
            say('avd stop, avd start: ' + ' '.join(adb('emu', 'avd', what).replace('\n', ' ') or 'no answer' for what in ('stop', 'start')))
            try:
                say(f'then it ends, rc {emulator.wait(10)}')
            except subprocess.TimeoutExpired:
                say('it still runs 10 s later')
    if emulator.poll() is None:
        emulator.send_signal(signal.SIGTERM)
        try:
            emulator.wait(30)
        except subprocess.TimeoutExpired:
            emulator.kill()
            why += '; it did not end by SIGTERM'
    reader.join(5)
    if logcat:
        logcat.kill()
    left = subprocess.run(['pgrep', '-fl', f'netsimd|{AVD} '], capture_output=True, text=True).stdout.splitlines()
    left = [line for line in left if 'avd.py' not in line and 'pgrep' not in line]
    say(f'processes left: {[pathlib.Path(line.split()[1]).name for line in left] or "none"}; {host()}')
    print(f'  {since():6.1f} s  end: {why}')
    for key, n in sorted(bad.items(), key=lambda i: -i[1])[:15]:
        if n > 1:
            print(f'  {n:5} x {key[:180]}'.replace(str(pathlib.Path.home()), '~'))
    return 0 if good and 'boot completed' in reached else 1


if __name__ == '__main__':
    sys.exit(main())
