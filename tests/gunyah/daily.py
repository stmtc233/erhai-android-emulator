#!/usr/bin/env python3
"""daily.py EMULATOR [--rounds 12] [--every 30] [--use 10] [--pace 15] [--before N]: how long after a start of the tablet does the driver still find 2 GiB?
Every round boots the AVD without a window, uses it, powers it off and leaves the machine alone until the next. Before and after: the host's memory, and what the
kernel holds wired by owner (zprint), to tell memory that is not given back from memory that is only in pieces. A refusal is tried again at once with --less, then 10 minutes later; three rounds in
a row without any, memory pressure or a new panic end it. Writes docs/evidence/m3-daily.log; every run's own entry is in m2b-avd.log. caffeinate lasts as long as this."""
import argparse, os, pathlib, re, subprocess, sys, time

HERE = pathlib.Path(__file__).resolve().parent
LOG = HERE.parents[1] / 'docs/evidence/m3-daily.log'


def run(*command, limit=60):
    try:
        return subprocess.run(command, capture_output=True, text=True, timeout=limit, errors='replace').stdout
    except subprocess.TimeoutExpired:
        return ''


def say(text):
    print(text, flush=True)
    with open(LOG, 'a') as out:
        out.write(text + '\n')


def uptime():
    return int(time.time() - int(re.search(r'sec = (\d+)', run('sysctl', '-n', 'kern.boottime'))[1]))


def pressure():
    return run('sysctl', '-n', 'kern.memorystatus_vm_pressure_level').strip()


def host():
    vm = dict(re.findall(r'"?([^:"\n]+)"?:\s+(\d+)\.', run('vm_stat')))
    mib = lambda key: int(vm.get(key, 0)) * 16384 >> 20
    return {'free': mib('Pages free'), 'wired': mib('Pages wired down'), 'compressor': mib('Pages occupied by compressor'), 'file': mib('File-backed pages'),
            'anonymous': mib('Anonymous pages'), 'free_count': int(run('sysctl', '-n', 'vm.page_free_count') or 0) >> 6}


def largest():
    """The five programs with the largest footprint, MiB."""
    lines = run('top', '-l', '1', '-o', 'mem', '-n', '5', '-stats', 'mem,command').splitlines()
    return ', '.join(' '.join(reversed(line.split(None, 1))).strip() for line in lines[-5:])


def owners():
    """MiB of wired kernel memory by owner: zprint's tags, whose next to last columns are the peak and the current size."""
    names = dict(re.findall(r'^ *(\d+) +\d+ +\S+ +\S+ +\S+ +(\S+)', run('kextstat', '-l'), re.M))
    found = {}
    for line in run('zprint').splitlines():
        m = re.match(r'(\S.*?) {2,}.*?(\d+)K$', line)
        if m and not line.startswith('VM_KERN_COUNT_MAP'):
            name = re.sub(r'unloaded kmod (\d+)', lambda k: names.get(k[1], k[0]), m[1]).replace('com.apple.', '')
            found[name] = found.get(name, 0) + int(m[2]) / 1024
    return found


def panics():
    return sum('panic' in name.lower() for name in os.listdir('/Library/Logs/DiagnosticReports'))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('emulator')
    p.add_argument('--rounds', type=int, default=12)
    p.add_argument('--every', type=float, default=30)
    p.add_argument('--use', type=float, default=10)
    p.add_argument('--pace', type=float, default=15)
    p.add_argument('--first', type=int, default=1, help='the first round, to go on after a stop')
    p.add_argument('--row', type=int, default=0, help='refusals in a row before it')
    p.add_argument('--less', type=int, nargs='*', default=[], help='MiB to try at once after a refusal')
    p.add_argument('--until', help='HH:MM in the morning: no round begins later')
    p.add_argument('--name', default='daily', help="of the runs' logs")
    p.add_argument('--at', help='HH:MM of the first round')
    p.add_argument('--before', type=int, default=0, help='machines since the start of the tablet')
    o = p.parse_args()
    subprocess.Popen(['caffeinate', '-i', '-w', str(os.getpid())])
    first, machines, row, had, tried = owners(), o.before, o.row, panics(), False
    if o.first > 1:   # what the first round found, as far as the log has it
        for line in re.findall(r'wired by owner.*: (.*)', LOG.read_text()):
            first.update({k.strip(): float(v) for k, v in re.findall(r'([^,]+?) (\d+) to \d+', line)})
    say(f'=== {time.strftime("%Y-%m-%d %H:%M:%S")} every {o.every:g} min, use {o.use:g} min, an app every {o.pace:g} s; {machines} machines since the start of the tablet; MiB')
    if o.at:
        time.sleep(max(0, time.mktime(time.strptime(time.strftime('%Y-%m-%d ') + o.at, '%Y-%m-%d %H:%M')) - time.time()))
    for n in range(o.first, o.rounds + 1):
        began = time.time()
        if pressure() != '1':
            say(f'STOP: memory pressure {pressure()}')
            break
        if o.until and time.strftime('%H:%M') >= o.until and time.strftime('%H') < '12':
            say(f'{o.until} is here')
            break
        came = ''
        for mib in [2048, *o.less]:
            before, up, top, studio = host(), uptime(), largest(), subprocess.run(['pgrep', '-x', 'studio'], capture_output=True).returncode == 0
            name = f'{o.name}{n}' + (f'-{mib}' if mib != 2048 else '')
            out = run('./run.sh', 'm2b-avd.log', './avd.py', name, '--plain', '--cold', '--check', '--use', f'{o.use:g}', '--pace', f'{o.pace:g}', '--secs', '200',
                      '--emulator', o.emulator, *(['--shots', '--', '-memory', str(mib)] if mib != 2048 else []), limit=60 * o.use + 500)
            runs = re.search(r'(\d{3,}) MiB in (\d+) runs', out)
            again = sum(int(k or 1) for k in re.findall(r'^ +(\d+) x qemu[^\n]*trying again', out, re.M)) or out.count('trying again')
            refused = re.findall(r'memory: 3 after (\d+ of \d+)', out.split('STOP:')[0])
            machines += bool(runs)
            apps = re.search(r'use: (\d+) apps opened, am start -W takes (.*?);.*?(lmkd kills \d+, crashes \d+, native crashes \d+, ANRs \d+)', out)
            boot = re.search(r'([\d.]+ s)  boot completed', out)
            off = re.search(r'power off: (rc \S+ after \S+ s)', out)
            end = re.search(r'  end: (.*)', out)
            say(f'{time.strftime("%H:%M:%S")} round {n}, {mib} MiB: uptime {up // 60} min, Android Studio {"open" if studio else "closed"}, machine {machines}: '
                + (f'{runs[1]} MiB in {runs[2]} runs' if runs else f'NO MEMORY, got {", ".join(refused) or "?"}') + f', asked again {again} times; '
                + (f'boot {boot[1]}; ' if boot else '') + (f'{apps[1]} apps, start {apps[2]}, {apps[3]}; ' if apps else '') + (f'power off {off[1]}; ' if off else '')
                + f'end: {end[1] if end else "?"}')
            say(f'  before {before}\n  after  {host()}, pressure {pressure()}\n  largest before: {top}\n  largest after: {largest()}')
            now = owners()
            change = sorted(now, key=lambda k: -abs(now[k] - first.get(k, 0)))[:8]
            say('  wired by owner, since the first round: ' + ', '.join(f'{k} {first.get(k, 0):.0f} to {now[k]:.0f}' for k in change))
            came = 'well' if runs and end and end[1].startswith('checked') else 'badly' if runs or not refused else ''
            if came or panics() > had or pressure() != '1' or mib == 1536 and tried:
                break
        tried = tried or came == 'well' and mib == 1536     # once 1536 came, nothing smaller is asked for
        row = 0 if came else row + 1
        if panics() > had or came == 'badly':
            say('STOP: a panic' if panics() > had else 'STOP: the run failed otherwise')
            break
        if row == 3:
            say('STOP: three rounds in a row without memory')
            break
        if n < o.rounds:
            time.sleep(max(0, began + 60 * (o.every if came else 10) - time.time()))
    say('=== end')


main()
