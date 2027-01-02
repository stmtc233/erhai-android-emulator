#!/usr/bin/env python3
"""memory.py LOG sweep TIMES | retry TIMES | prepare TIMES | only TIMES MIB | control TIMES PREPARE: how much memory the driver can get while the tablet is in use.
Runs target/memory, which creates and closes and never starts a machine. Stops at critical memory pressure (sweep, retry) or at a
warning (prepare), and when the driver or the kernel reports more than an allocation that was refused."""
import datetime, random, re, subprocess, sys, time

out = open(sys.argv[1], 'a', buffering=1)
mode, times = sys.argv[2], int(sys.argv[3])

def say(text):
    print(text, flush=True)
    out.write(text + '\n')

def run(*args):
    return subprocess.run(args, capture_output=True, text=True)

def boot():
    return re.search(r'sec = (\d+)', run('sysctl', '-n', 'kern.boottime').stdout)[1]

booted = boot()

def state():
    v = {k: int(n) for k, n in re.findall(r'"?([^:"\n]+)"?:\s+(\d+)\.', run('vm_stat').stdout)}
    mib = lambda k: v[k] // 64
    return dict(free=mib('Pages free') + mib('Pages speculative'), file=mib('File-backed pages'), anon=mib('Anonymous pages'), wired=mib('Pages wired down'),
                comp=mib('Pages occupied by compressor'), swapouts=v['Swapouts'],
                level=int(run('sysctl', '-n', 'kern.memorystatus_vm_pressure_level').stdout))

def show(s):
    return ' '.join(f'{k}={v}' for k, v in s.items())

def stop(why):
    say(f'STOP: {why}')
    sys.exit(3)

def attempt(mib, prepare=0, note=''):
    """One allocation in a new process; whether it came, and the seconds it took."""
    before = state()
    if before['level'] >= 4 or prepare and before['level'] != 1: stop(f'memory pressure {before["level"]}')
    since = datetime.datetime.now().strftime('%Y-%m-%d %H:%M:%S')
    r = run('./target/memory', str(mib), *([str(prepare)] if prepare else []))
    after = state()
    time.sleep(1.5)
    want = f'({mib} MiB in|memory: |reclaim|kept|panic)'
    kernel = []
    for _ in range(4):   # the log takes a moment
        text = run('/usr/bin/log', 'show', '--start', since, '--style', 'compact', '--predicate',
                   'process == "kernel" AND eventMessage CONTAINS "Sm8750Gunyah"').stdout
        kernel = re.findall(r'\(Sm8750Gunyah\) Sm8750Gunyah: (.*)', text)
        if kernel or r.returncode == 4: break
        time.sleep(2)
    say(f'{since} mib={mib} {note}rc={r.returncode} | {" ".join(l for l in r.stdout.split(chr(10)) if l and not l.startswith("error"))} | '
        f'before {show(before)} | after {show(after)} | kernel: {"; ".join(kernel) or "nothing yet"}')
    odd = [k for k in kernel if not re.fullmatch(r'\d+ MiB in \d+ runs|memory: 3 after \d+ of \d+ MiB', k)]
    if odd or boot() != booted: stop(f'kernel: {odd}')
    if r.returncode not in (0, 1): stop(f'status {r.returncode}: {r.stdout} {r.stderr}')
    if after['level'] >= 4: stop('memory pressure critical')
    return r.returncode == 0

say(f'=== {datetime.datetime.now():%Y-%m-%d %H:%M:%S} {mode} {times}; sizes in MiB')
r = random.Random(20270101)
if mode == 'sweep':
    todo = [m for m in (1024, 1536, 2048, 2560, 3072, 4096) for _ in range(times)]
    r.shuffle(todo)
    for n, mib in enumerate(todo):
        attempt(mib, note=f'n={n + 1}/{len(todo)} ')
        time.sleep(10)
elif mode == 'retry':
    for n in range(times):
        for mib in r.sample((2048, 2560), 2):
            began = time.monotonic()
            for i, pause in enumerate((0, 1, 3, 10, 30)):
                time.sleep(pause)
                ok = attempt(mib, note=f'series={n + 1} try={i + 1} pause={pause} since_first_s={time.monotonic() - began:.0f} ')
                if ok: break
            time.sleep(15)
elif mode == 'prepare':
    for n in range(times):
        for prepare in r.sample((0, 2048), 2):
            attempt(2048, prepare, f'pair={n + 1} prepare={prepare} ')
            time.sleep(15)
elif mode == 'only':
    for n in range(times):
        attempt(int(sys.argv[4]), note=f'uptime_s={time.time() - int(booted):.0f} ')
        time.sleep(10)
elif mode == 'control':   # after a refusal: once more as it is, then after PREPARE MiB of anonymous memory were written and given back, then as it is
    for n in range(times):
        for prepare in (0, int(sys.argv[4]), 0):
            attempt(2048, prepare, f'control prepare={prepare} ')
            time.sleep(5)
say('=== end')
