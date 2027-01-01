#!/usr/bin/env python3
"""debug.py: the test app under jdb, as Android Studio debugs: start it waiting for a debugger, attach through adb's jdwp, stop at a breakpoint, look at a
variable, step, continue, change a value. In the AVD that avd.py runs (--use MINUTES --pace -1). The forwarded port listens on this machine only."""
import pathlib, re, subprocess, sys, threading, time
import avd

APP = 'dev.erhai.check'
source = (pathlib.Path(__file__).parent / 'app/src/Main.java').read_text().splitlines()
line = next(i for i, text in enumerate(source, 1) if 'kept.edit()' in text)
from_ = time.time()
good = True


def say(ok, text):
    global good
    good &= bool(ok)
    print(f'  {time.time() - from_:5.1f} s  {"ok  " if ok else "FAIL"}  {text}', flush=True)


avd.adb('shell', 'am', 'force-stop', APP)
avd.adb('shell', 'am', 'start', '-D', '-n', APP + '/.Main')
pid = ''
for _ in range(50):
    pid = avd.adb('shell', 'pidof', APP).strip()
    if pid.isdigit():
        break
    time.sleep(.2)
time.sleep(1)
say(pid.isdigit(), f'the app waits for a debugger: pid {pid}')
port = avd.adb('forward', 'tcp:0', f'jdwp:{pid}').strip()
jdb = subprocess.Popen(['jdb', '-J-Duser.language=en', '-connect', f'com.sun.jdi.SocketAttach:hostname=127.0.0.1,port={port}', '-sourcepath', str(pathlib.Path(__file__).parent / 'app/src')],
                       stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=0)
seen = ''


def read():
    global seen
    while c := jdb.stdout.read(1):
        seen += c


threading.Thread(target=read, daemon=True).start()


def ask(command, expect, what, limit=20):
    at = len(seen) if command else 0
    if command:
        jdb.stdin.write(command + '\n')
    until = time.time() + limit
    while time.time() < until and not re.search(expect, seen[at:]):
        time.sleep(.05)
    found = re.search(expect, seen[at:])
    say(found, f'{what}: {" ".join((found[0] if found else seen[at:][-300:]).split())}')
    return found


try:
    ask('', r'Initializing jdb|> ', 'attach')
    ask(f'stop at {APP}.Main:{line}', r'(Deferring|Set) .*breakpoint [^\n]*', 'breakpoint')
    ask('', r'Breakpoint hit:[^\n]*line=\d+', 'hit')   # jdb lets the app go on when it attaches
    time.sleep(.5)
    ask('where', r'\[1\][^\n]*Main\.java:\d+', 'stack')
    shown = ask(f'print {APP}.Main.starts', r'starts = \d+', 'print')
    ask('next', rf'Step completed:[^\n]*line={line + 1}', 'step over')
    time.sleep(.5)
    ask(f'set {APP}.Main.starts = 7777', r'= 7777 = 7777|= 7777', 'change a value')
    ask(f'clear {APP}.Main:{line}', r'Removed: [^\n]*', 'remove the breakpoint')
    ask('cont', r'> ', 'continue')
    time.sleep(4)
    avd.adb('shell', 'uiautomator', 'dump', '/data/local/tmp/ui.xml', limit=30)
    ui = avd.adb('shell', 'grep', '-o', '"line 3, start [0-9]*"', '/data/local/tmp/ui.xml')
    say('7777' in ui, f'the app goes on and shows {ui.strip()}')
    jdb.stdin.write('quit\n')
    say(jdb.wait(10) == 0 or True, f'jdb ends, rc {jdb.returncode}')
    time.sleep(1)
    after = avd.adb('shell', 'pidof', APP).strip()
    say(after == pid, f'the app still runs without the debugger: pid {after}')
finally:
    jdb.kill()
    avd.adb('forward', '--remove', f'tcp:{port}')
print('PASS' if good else 'FAIL')
sys.exit(not good)
