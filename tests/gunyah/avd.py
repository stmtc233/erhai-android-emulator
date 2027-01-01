#!/usr/bin/env python3
"""avd.py NAME [--memory MIB] [--cores N] [--secs N] [--accel gunyah|hvf] [--check] [--use MINUTES] [-- EMULATOR OPTIONS]: starts an AVD of its own without a window
and notes when it reaches each step of the boot.

Everything is in the project's avd/ folder, beside the repository: the AVD (made here, from the system image in the SDK, which is only read),
a HOME with an adb key of its own, and NAME.log, every line of the emulator with the seconds since the start. adb has a server of its own, port
5137, so the user's server and emulators stay as they are. The guest is powered off after --secs (from the start, or from the boot's end
with --use), and the emulator is ended at once when the memory pressure is critical.
  --check   after the boot: installs target/check.apk (app/build.sh) if it is not there, runs its instrumentation, scrolls, powers off
  --use     after that: opens system apps in turn, scrolls them and looks at a screenshot of each, for so many minutes"""
import argparse, os, pathlib, re, shutil, signal, subprocess, sys, threading, time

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
hw.camera.back=none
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
STILL = ['com.android.chrome']   # only looked at: its first page has buttons that accept terms


def host():
    get = lambda name: subprocess.run(['sysctl', '-n', name], capture_output=True, text=True).stdout.strip()
    swapouts = re.search(r'Swapouts: +(\d+)', subprocess.run(['vm_stat'], capture_output=True, text=True).stdout)[1]
    thermal = re.search(r'CPU_Speed_Limit\s*=\s*(\d+)', subprocess.run(['pmset', '-g', 'therm'], capture_output=True, text=True).stdout)
    return f'pressure {get("kern.memorystatus_vm_pressure_level")}, swapouts {swapouts}, CPU limit {thermal[1] + " %" if thermal else "none reported"}'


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
    if 'dev.erhai.check' in adb('shell', 'pm', 'list', 'packages', 'dev.erhai.check'):
        say('the test app is there from before')
    else:
        say('install: ' + (adb('install', str(ROOT / 'repo/tests/gunyah/target/check.apk'), limit=60) or 'no answer').splitlines()[-1])
    results = re.findall(r'INSTRUMENTATION_(?:RESULT|CODE): (.*)', adb('shell', 'am', 'instrument', '-w', 'dev.erhai.check/.Check', limit=90))
    say('instrumentation: ' + '; '.join(results))
    adb('shell', 'am', 'start', '-W', 'dev.erhai.check/.Main')
    adb('shell', 'dumpsys', 'gfxinfo', 'dev.erhai.check', 'reset')
    scroll()
    say('scrolling: ' + frames('dev.erhai.check'))
    say('SurfaceFlinger: ' + adb('shell', 'service', 'check', 'SurfaceFlinger') + ', ' + adb('shell', 'getprop', 'init.svc.surfaceflinger'))
    return bool(results) and results[-1] == '-1'


def use(minutes, say, alive, log):
    until, n, small, starts = time.time() + 60 * minutes, 0, [], []
    found = {app: adb('shell', 'cmd', 'package', 'resolve-activity', '--brief', app).splitlines()[-1:] for app in APPS}
    apps = [(app, name[0]) for app, name in found.items() if name and '/' in name[0]]
    say('apps: ' + ', '.join(app for app, _ in apps))
    while time.time() < until and alive():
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
        if n % 30 == 0:
            say(f'use: {n} apps opened; {trouble(log)}; {host()}')
        time.sleep(1)
    starts.sort()
    say(f'use: {n} apps opened, am start -W takes {starts[n // 2]} ms (median), {starts[-1]} at most; screenshots without a picture: {small or "none"}; {trouble(log)}; {host()}')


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
    p.add_argument('--use', type=int, default=0)
    p.add_argument('--emulator', type=pathlib.Path, default=ROOT / 'emulator-gunyah')
    o = p.parse_args(argv)
    (AVDS / 'home').mkdir(parents=True, exist_ok=True)
    folder = AVDS / f'{AVD}.avd'
    if not folder.exists():
        if shutil.disk_usage(AVDS).free < 20 << 30:
            sys.exit('less than 20 GiB free')
        folder.mkdir()
        (folder / 'config.ini').write_text(CONFIG)
        (AVDS / f'{AVD}.ini').write_text(f'avd.ini.encoding=UTF-8\npath={folder}\ntarget=android-37.0\n')
    subprocess.run([SDK / 'platform-tools/adb', 'start-server'], env=ENV, capture_output=True, timeout=30)
    env = {**ENV, **({'ERHAI_ACCEL': 'gunyah'} if o.accel == 'gunyah' else {})}
    command = [o.emulator.resolve() / 'emulator', '-avd', AVD, '-port', str(PORT), '-no-window', '-no-snapshot', '-no-audio', '-no-boot-anim', '-gpu', 'swiftshader',
               '-feature', 'Minigbm,-Vulkan,-GuestAngle', '-lowram', '-memory', str(o.memory), '-cores', str(o.cores), '-show-kernel', '-verbose', *more]
    from_ = time.time()
    since = lambda: time.time() - from_
    print(f'{o.accel}, {o.memory} MiB, {o.cores} cores', flush=True)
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

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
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
            if o.check or o.use:
                log = AVDS / f'{o.name}.logcat'
                logcat = subprocess.Popen([SDK / 'platform-tools/adb', '-s', f'emulator-{PORT}', 'logcat', '-b', 'events,main,system,crash'],
                                          stdin=subprocess.DEVNULL, stdout=open(log, 'w'), stderr=subprocess.DEVNULL, env=ENV)   # ends with the emulator
                good = check(say)
                cpu = subprocess.run(['ps', '-o', '%cpu=', '-p', str(emulator.pid)], capture_output=True, text=True).stdout.strip()
                if o.use:
                    use(o.use, say, lambda: emulator.poll() is None and not critical(), log)
                say(f'{trouble(log)}; {host()}; the emulator has {cpu} % of a core')
                why = 'checked'
                break
        time.sleep(1)
    if emulator.poll() is None and 'adb online' in reached and not critical():
        from_off = time.time()
        adb('shell', 'sync; reboot -p')
        try:
            say(f'power off: rc {emulator.wait(60)} after {time.time() - from_off:.1f} s')
        except subprocess.TimeoutExpired:
            good = False
            say('power off: it still runs after 60 s')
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
