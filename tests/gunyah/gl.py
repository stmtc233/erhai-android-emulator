#!/usr/bin/env python3
"""gl.py pictures NAME | fence SECONDS | web NAME | video NAME | camera NAME | compare A B: what the guest's graphics draw, in the AVD that avd.py runs (--use MINUTES --pace -1).
pictures: app/src/Gles.java draws one picture for each feature; they are kept in ../../../avd/gl/NAME and compared there with another renderer's. fence: does a
second thread, waiting for the fence, always see the frame that it belongs to? web, video, camera: the app's page and player and the camera's preview,
as pictures in avd/NAME-*.png and with what they say in the log."""
import re, subprocess, sys, time
import avd

KEPT = avd.AVDS / 'gl'


def raw(*args, limit=60):
    return subprocess.run([avd.SDK / 'platform-tools/adb', '-s', f'emulator-{avd.PORT}', *args], capture_output=True, timeout=limit, env=avd.ENV).stdout


def instrument(*args, limit=120):
    text = raw('shell', 'am', 'instrument', '-w', *args, 'dev.erhai.check/.Gles', limit=limit).decode(errors='replace')
    found = dict(re.findall(r'INSTRUMENTATION_RESULT: ([^=]+)=(.*)', text))
    return found or {'error': text[-600:]}


def show(app, tag, name, secs, *args):
    avd.adb('logcat', '-c')
    avd.adb('shell', 'am', 'start', '-W', *args, limit=30)
    time.sleep(secs)
    (avd.AVDS / f'{name}-{app}1.png').write_bytes(raw('exec-out', 'screencap', '-p'))
    time.sleep(.7)
    (avd.AVDS / f'{name}-{app}2.png').write_bytes(raw('exec-out', 'screencap', '-p'))
    log = raw('logcat', '-d').decode(errors='replace')
    for line in log.splitlines():
        if tag and f' {tag}' in line or re.search(r'Fatal signal|am_crash|FATAL', line):
            print('  ' + re.sub(r'^\S+ +(\S+) +\d+ +\d+ ', r'\1 ', line)[:400])
    print(f'  pictures: {name}-{app}1.png, {name}-{app}2.png')
    avd.adb('shell', 'input', 'keyevent', 'HOME')


def compare(a, b):
    names = sorted({p.name for d in (a, b) for p in (KEPT / d).glob('*.rgba')})
    same = 0
    for name in names:
        x, y = ((KEPT / d / name) for d in (a, b))
        if not x.exists() or not y.exists():
            print(f'  {name[:-5]}: only in {a if x.exists() else b}')
            continue
        d = [abs(i - j) for i, j in zip(x.read_bytes(), y.read_bytes())]
        pixels = [max(d[i:i + 4]) for i in range(0, len(d), 4)]
        if max(pixels) == 0:
            same += 1
        else:
            print(f'  {name[:-5]}: {sum(p > 0 for p in pixels) / len(pixels):.1%} of the pixels differ, by {max(pixels)} at most, {sum(p > 8 for p in pixels)} by more than 8')
    print(f'{same} of {len(names)} pictures are the same to the last bit')


what, args = sys.argv[1], sys.argv[2:]
if what == 'pictures':
    found = instrument()
    (KEPT / args[0]).mkdir(parents=True, exist_ok=True)
    for name in raw('shell', 'run-as', 'dev.erhai.check', 'ls', 'files/gl').decode().split():
        (KEPT / args[0] / name).write_bytes(raw('exec-out', 'run-as', 'dev.erhai.check', 'cat', f'files/gl/{name}'))
    for key, value in found.items():
        print(f'  {key}: {value}')
    sys.exit(found.get('bad') != '0')
elif what == 'fence':
    found = instrument('-e', 'fence', args[0], limit=int(args[0]) + 90)
    print(f'  {found.get("renderer")}: {found.get("fence", found)}')
    sys.exit(found.get('bad') != '0')
elif what == 'web':
    show('web', 'ErhaiWeb', args[0], 25, '-n', 'dev.erhai.check/.Web')
elif what == 'video':
    show('video', 'ErhaiVideo', args[0], 40, '-n', 'dev.erhai.check/.Video')
elif what == 'camera':
    show('camera', '', args[0], 8, '-a', 'android.media.action.STILL_IMAGE_CAMERA')
elif what == 'compare':
    compare(*args)
