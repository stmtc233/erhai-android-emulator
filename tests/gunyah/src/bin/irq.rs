// SPDX-License-Identifier: GPL-2.0-only
//! Doorbells as interrupt lines, and how a machine ends. The guest is guest/irq.c; 64 MiB of RAM.
//!   storm RINGS BURST GAP VCPUS [move]   one doorbell; bursts of up to BURST rings up to GAP ns apart; `move`: its affinity changes all the time
//!   windows TRIALS                       rings around masks, and while the guest handles the interrupt
//!   level none|ack|fall|access EVENTS VCPUS WITHDRAW   four level lines with four devices each; when a line that is still high rings again
//!   bells ROUNDS                         32 doorbells, then 33
//!   answer SECONDS HOGS                  None with an answer that was not taken
//!   end                                  every way to end, with PSCI through smc and hvc
//!   crash                                an access that the hypervisor cannot emulate; the driver logs "state 7"

use std::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering::SeqCst};
use std::sync::{Barrier, Mutex};
use std::time::{Duration, Instant};

use gunyah::{Config, Gic};
use gunyah_tests::*;

const RAM: u64 = 0x8000_0000;
const PORT: u64 = 0x0a00_0000;
const BYTES: u64 = 64 << 20;
const STUB: [u32; 3] = [0xd2b0_0013, 0xf940_0274, 0xd61f_0280]; // mov x19, #0x80000000; ldr x20, [x19]; br x20
const GUEST: &[u8] = include_bytes!("../../target/guest/irq.bin");
const SECOND: Duration = Duration::from_secs(1);

/// guest/shared.h
#[repr(C)]
struct Shared {
    mode: AtomicU64,
    dist: AtomicU64,
    redist: AtomicU64,
    vcpus: AtomicU64,
    hvc: AtomicU64,
    action: AtomicU64,
    irqs: AtomicU64,
    ready: AtomicU64,
    stop: AtomicU64,
    cmd: AtomicU64,
    cmd_arg: AtomicU64,
    cmd_done: AtomicU64,
    hold: AtomicU64,
    held: AtomicU64,
    release: AtomicU64,
    posted: AtomicU64,
    seen: AtomicU64,
    taken: [AtomicU64; 128],
    on_cpu: [AtomicU64; 8],
    dev_posted: [AtomicU64; 16],
    dev_handled: [AtomicU64; 16],
    passes: AtomicU64,
    empty: AtomicU64,
    routes: AtomicU64,
    echoes: AtomicU64,
    echo_errors: AtomicU64,
    psci_version: AtomicU64,
    cpu_on: AtomicU64,
}

fn get(a: &AtomicU64) -> u64 {
    a.load(SeqCst)
}

/// What a caller can know before the start: the driver drops the doorbells beyond its 32 without a word.
fn check_irqs(irqs: &std::ops::Range<u32>) -> Result<(), String> {
    const DOORBELLS: usize = 32; // kBells, GunyahMachine.h
    if irqs.start < 32 || irqs.len() > DOORBELLS {
        return Err(format!("{} doorbells from INTID {}, the driver has {DOORBELLS}, for SPIs", irqs.len(), irqs.start));
    }
    Ok(())
}

struct Setup {
    mode: u64,
    vcpus: u32,
    irqs: std::ops::Range<u32>,
    hvc: bool,
    action: u64,
}

fn machine(s: Setup) -> Vm {
    let gic = Gic::below(PORT, s.vcpus);
    let config = Config { gic, irqs: s.irqs.clone(), ram: RAM..RAM + BYTES, image: 0x4020_0000 };
    let stub: Vec<u8> = STUB.iter().flat_map(|w| w.to_le_bytes()).collect();
    Vm::new(&config, &stub, |ram| unsafe {
        ram.cast::<u64>().write_volatile(RAM + 0x1_0000);
        let table = ram.add(0x1000).cast::<u64>();
        table.write_volatile(1 << 54 | 1 << 53 | 1 << 10 | 1 << 2 | 1); // device, never executed
        for n in 1..4 {
            table.add(n as usize).write_volatile(n << 30 | 1 << 10 | 3 << 8 | 1);
        }
        ram.add(0x1_0000).copy_from(GUEST.as_ptr(), GUEST.len());
        let shared = &*ram.add(0x20_0000).cast::<Shared>();
        for (field, value) in [(&shared.mode, s.mode), (&shared.dist, gic.dist), (&shared.redist, gic.redists), (&shared.vcpus, s.vcpus.into()),
                               (&shared.hvc, s.hvc.into()), (&shared.action, s.action), (&shared.irqs, s.irqs.len() as u64)] {
            field.store(value, SeqCst);
        }
    })
}

/// Runs `test` beside the vCPUs, then lets the guest end.
fn with<T>(vm: &Vm, access: impl Fn(usize, &Event) -> u64 + Sync, test: impl FnOnce(&Shared) -> T) -> (T, Vec<End>) {
    let shared = unsafe { &*vm.ram.add(0x20_0000).cast::<Shared>() };
    let ended = AtomicUsize::new(0);
    std::thread::scope(|s| {
        let threads: Vec<_> = (0..vm.vcpus).map(|i| {
            let (access, ended) = (&access, &ended);
            s.spawn(move || {
                let end = vm.run(i, |e| match e.address - PORT {
                    fault @ (0 | 8 | 16 | 24) if e.event == WRITE => {
                        println!("guest exception on vCPU {i}: {}={:#x}", ["ESR", "ELR", "FAR", "vector"][fault as usize / 8], e.value);
                        0
                    }
                    _ => access(i, e),
                }, || {});
                ended.fetch_add(1, SeqCst);
                if let End::Error(_) = end {
                    std::thread::sleep(Duration::from_millis(50));
                    println!("vCPU {i}: {end:x?}; {} of {} vCPUs ended by themselves", ended.load(SeqCst), vm.vcpus);
                    vm.stop();
                }
                end
            })
        }).collect();
        assert!(within(5 * SECOND, || get(&shared.ready) == vm.vcpus as u64 || ended.load(SeqCst) != 0), "the guest does not start: {} ready", get(&shared.ready));
        let result = test(shared);
        shared.stop.store(1, SeqCst);
        for irq in 32..39 {
            let _ = vm.ring(irq); // whoever sleeps
        }
        std::thread::sleep(Duration::from_millis(5));
        shared.stop.store(2, SeqCst);
        assert!(within(5 * SECOND, || ended.load(SeqCst) == vm.vcpus), "{} of {} vCPUs ended", ended.load(SeqCst), vm.vcpus);
        (result, threads.into_iter().map(|t| t.join().unwrap()).collect())
    })
}

fn no_device(_: usize, e: &Event) -> u64 {
    panic!("unexpected {e:?}")
}

fn off(ends: &[End]) {
    assert!(ends.iter().all(|&e| e == End::Off), "{ends:?}");
}

fn storm(rings: u64, burst: u64, gap: u64, vcpus: u32, moves: bool) {
    let vm = machine(Setup { mode: if moves { 4 } else { 0 }, vcpus, irqs: 32..40, hvc: false, action: 0 });
    let ((), ends) = with(&vm, no_device, |g| {
        let (mut r, mut waits, mut sent, from) = (Xor(0x9e37_79b9), Vec::new(), 0, Instant::now());
        while sent < rings {
            let n = (1 + r.below(burst)).min(rings - sent);
            for _ in 0..n {
                sent += 1;
                g.posted.store(sent, SeqCst);
                vm.ring(32).expect("ring");
                if gap != 0 {
                    spin(Duration::from_nanos(r.below(gap)));
                }
            }
            let last = Instant::now();
            assert!(within(SECOND, || get(&g.seen) == sent), "the last ring never arrived: sent {sent}, seen {}", get(&g.seen));
            waits.push(last.elapsed());
        }
        let (spent, taken) = (from.elapsed(), get(&g.taken[32]));
        std::thread::sleep(Duration::from_millis(20));
        let late = get(&g.taken[32]) - taken;
        println!("rings={sent} bursts={} in {spent:.1?} ({:.2} us each) | interrupts taken={} late={late} | merged {:.2} %", waits.len(),
                 spent.as_secs_f64() * 1e6 / sent as f64, taken + late, 100.0 - 100.0 * (taken + late) as f64 / sent as f64);
        assert!(taken + late <= sent, "more interrupts than rings");
        if moves {
            let on: Vec<_> = g.on_cpu[..vcpus as usize].iter().map(get).collect();
            println!("affinity changed {} times; taken on each vCPU: {on:?}", get(&g.routes));
            assert!(on.iter().all(|&n| n != 0), "a vCPU took none");
        }
        report("last ring of a burst until the guest's answer", waits);
    });
    off(&ends);
}

fn windows(trials: u64) {
    let vm = machine(Setup { mode: 1, vcpus: 1, irqs: 32..40, hvc: false, action: 0 });
    let ((), ends) = with(&vm, no_device, |g| {
        let mut r = Xor(0x1234_5678);
        let begin = |arg: u64| {
            g.cmd_arg.store(arg, SeqCst);
            g.cmd.fetch_add(1, SeqCst);
        };
        let finish = || assert!(within(SECOND, || get(&g.cmd_done) == get(&g.cmd)), "the guest does not obey");
        let ring = || {
            g.posted.fetch_add(1, SeqCst);
            vm.ring(32).expect("ring");
        };
        let taken = || get(&g.taken[32]);
        let arrives = |what: &str| assert!(within(SECOND, || get(&g.seen) == get(&g.posted)), "{what}: the last ring never arrived");
        // How many interrupts `rings` rings became, once no more come: at least one, never more than the rings. The hypervisor may keep
        // one pending at the vCPU and another at the distributor, so that it is not always exactly one.
        let settle = |what: &str, before: u64, rings: u64| {
            assert!(within(SECOND, || taken() > before), "{what}: nothing taken");
            let mut n = taken();
            while within(Duration::from_micros(300), || taken() != n) {
                n = taken();
            }
            assert!(n - before <= rings, "{what}: {} interrupts for {rings} rings", n - before);
            (n - before) as usize
        };
        for (what, close, open) in [("PSTATE.I", 0, 1), ("GICD_ICENABLER", 2, 3)] {
            let (mut rings, mut counts) = (0, [0; 6]);
            for _ in 0..trials {
                let before = taken();
                begin(close);
                finish();
                let n = 1 + r.below(5);
                (0..n).for_each(|_| ring());
                rings += n;
                spin(Duration::from_micros(20));
                assert_eq!(taken(), before, "{what}: taken while masked");
                begin(open);
                finish();
                arrives(what);
                counts[settle(what, before, n)] += 1;
            }
            println!("masked by {what}: trials={trials} rings={rings}; trials by interrupts taken, 1..5: {:?}", &counts[1..]);
            // the ring beside the change
            let from = taken();
            for _ in 0..trials {
                begin(close);
                spin(Duration::from_nanos(r.below(3000)));
                ring();
                finish();
                begin(open);
                spin(Duration::from_nanos(r.below(3000)));
                ring();
                finish();
                arrives(what);
            }
            println!("rings beside {what}'s changes: trials={trials} rings={} interrupts={} (the last one always arrived)", 2 * trials, taken() - from);
        }
        for more in [1, 2] {
            let mut counts = [0; 3];
            for _ in 0..trials {
                let before = taken();
                g.hold.store(1, SeqCst);
                let held = get(&g.held);
                ring();
                assert!(within(SECOND, || get(&g.held) == held + 1), "the handler does not start");
                for _ in 0..more {
                    ring();
                }
                g.release.store(1, SeqCst);
                arrives("during the ISR");
                counts[settle("during the ISR", before + 1, more)] += 1;
            }
            println!("{more} more during the ISR: trials={trials}; further interrupts: one={} two={}", counts[1], counts[2]);
        }
        // the second ring around the acknowledgement: the first takes some microseconds to get there
        let mut counts = [0; 3];
        for _ in 0..10 * trials {
            let before = taken();
            ring();
            spin(Duration::from_nanos(r.below(12_000)));
            ring();
            arrives("beside the ACK"); // perhaps already with the first interrupt: the second may still come
            counts[settle("beside the ACK", before, 2)] += 1;
        }
        println!("a second ring up to 12 us after the first, around its ACK: trials={} one interrupt={} two={} (the last ring always arrived)",
                 10 * trials, counts[1], counts[2]);
        println!("in all: rings={} interrupts={}", get(&g.posted), taken());
        assert!(taken() <= get(&g.posted));
    });
    off(&ends);
}

#[derive(Default)]
struct Line {
    status: [bool; 4],
    withdrawn: [bool; 4], // the device took its last event back
}
impl Line {
    fn high(&self) -> bool {
        self.status.iter().any(|&s| s)
    }
}

fn level(policy: &str, events: u64, vcpus: u32, withdraw: bool) {
    let (on_ack, on_fall, on_access) = (policy != "none", policy == "fall", policy == "access");
    let vm = machine(Setup { mode: 2, vcpus, irqs: 32..40, hvc: false, action: 0 });
    let lines: [Mutex<Line>; 4] = Default::default();
    let (rings, again, accesses) = (AtomicU64::new(0), AtomicU64::new(0), AtomicU64::new(0));
    let ring = |line: usize, more: bool| {
        rings.fetch_add(1, SeqCst);
        again.fetch_add(more.into(), SeqCst);
        vm.ring(35 + line as u32).expect("ring");
    };
    let device = |_: usize, e: &Event| {
        accesses.fetch_add(1, SeqCst);
        let d = ((e.address - PORT - 0x1000) / 16) as usize;
        let (line, at) = (d / 4, d % 4);
        let mut l = lines[line].lock().unwrap();
        let was = l.status[at];
        let acks = e.event == WRITE || d % 2 == 0 && was; // even devices: reading clears
        if acks {
            l.status[at] = false;
        }
        if l.high() && (acks && on_ack || on_access) {
            ring(line, true);
        }
        was.into()
    };
    let (_, ends) = with(&vm, device, |g| {
        const SETTERS: u64 = 2;
        const ROUND: u64 = 5000;
        let (start, stop, from) = (Barrier::new(SETTERS as usize + 1), AtomicBool::new(false), Instant::now());
        let (mut stalls, mut set, mut storms) = (0, 0, 0);
        let taken_back = AtomicU64::new(0);
        std::thread::scope(|s| {
            for t in 0..SETTERS {
                let (start, stop, ring, lines, taken_back) = (&start, &stop, &ring, &lines, &taken_back);
                s.spawn(move || {
                    let mut r = Xor(0xfeed_beef + t);
                    loop {
                        start.wait();
                        if stop.load(SeqCst) {
                            break;
                        }
                        for _ in 0..ROUND / SETTERS {
                            let d = r.below(16) as usize;
                            {
                                let mut l = lines[d / 4].lock().unwrap();
                                let was = l.high();
                                g.dev_posted[d].fetch_add(1, SeqCst);
                                l.status[d % 4] = true;
                                l.withdrawn[d % 4] = false;
                                if !was {
                                    ring(d / 4, false);
                                }
                            }
                            let most = if r.below(64) == 0 { 60_000 } else { 6_000 };
                            spin(Duration::from_nanos(r.below(most)));
                            if withdraw && r.below(8) == 0 {
                                let mut l = lines[d / 4].lock().unwrap();
                                if std::mem::take(&mut l.status[d % 4]) {
                                    l.withdrawn[d % 4] = true;
                                    taken_back.fetch_add(1, SeqCst);
                                    if on_fall && l.high() {
                                        ring(d / 4, true);
                                    }
                                }
                            }
                        }
                        start.wait();
                    }
                });
            }
            while set < events {
                start.wait();
                start.wait();
                set += ROUND;
                let settled = || (0..16).all(|d| {
                    let l = lines[d / 4].lock().unwrap();
                    !l.status[d % 4] && (l.withdrawn[d % 4] || get(&g.dev_handled[d]) == get(&g.dev_posted[d]))
                });
                // a stalled line would stay so until somebody rings; only then does the test go on by itself
                while !within(Duration::from_millis(50), settled) {
                    for (i, line) in lines.iter().enumerate() {
                        if line.lock().unwrap().high() {
                            stalls += 1;
                            vm.ring(35 + i as u32).expect("ring");
                        }
                    }
                }
                let quiet = || (get(&g.passes), rings.load(SeqCst));
                spin(Duration::from_micros(300));
                let before = quiet();
                spin(Duration::from_micros(300));
                storms += u64::from(quiet() != before);
            }
            stop.store(true, SeqCst);
            start.wait();
        });
        let (passes, empty) = (get(&g.passes), get(&g.empty));
        println!("re-ring {policy}, {vcpus} vCPUs: events={set} withdrawn={} in {:.1?} | rings={} of them again={} | handler passes={passes} empty={empty} \
                  ({:.2} %) | MMIO exits={} | stalled lines={stalls} | rounds of {ROUND} that did not fall silent={storms}",
                 taken_back.load(SeqCst), from.elapsed(), rings.load(SeqCst), again.load(SeqCst), 100.0 * empty as f64 / passes as f64, accesses.load(SeqCst));
        assert_eq!(storms, 0, "a storm");
        if policy == "none" {
            assert_ne!(stalls, 0, "the control group shows no stall");
        } else if !(policy == "ack" && withdraw) { // that one is measured, not demanded
            assert_eq!(stalls, 0, "a line stayed pending");
        }
    });
    off(&ends);
}

fn bells(rounds: u64) {
    for count in [32, 33] {
        let irqs = 32..32 + count;
        println!("{count} doorbells: the caller's check says {:?}", check_irqs(&irqs));
        assert_eq!(check_irqs(&irqs).is_ok(), count == 32);
        let vm = machine(Setup { mode: 0, vcpus: 1, irqs, hvc: false, action: 0 });
        let ((), ends) = with(&vm, no_device, |g| {
            for round in 1..=rounds {
                for irq in 32..64 {
                    vm.ring(irq).expect("ring");
                }
                assert!(within(SECOND, || (32..64).all(|i| get(&g.taken[i]) >= round)), "round {round}: not all 32 arrived");
            }
            spin(Duration::from_millis(1));
            assert!((32..64).all(|i| get(&g.taken[i]) == rounds), "an interrupt too many");
            println!("{count} doorbells: the start succeeds; rounds={rounds}, all of INTID 32..63 taken exactly once in each");
            if count == 33 {
                let rc = vm.ring(64);
                println!("the 33rd, INTID 64: ring says {rc:?}; taken {}", get(&g.taken[64]));
                assert!(rc.is_err() && get(&g.taken[64]) == 0);
            }
        });
        off(&ends);
    }
}

fn answer(seconds: u64, hogs: usize) {
    let vcpus = 8;
    let vm = machine(Setup { mode: 3, vcpus, irqs: 32..40, hvc: false, action: 0 });
    let count: [AtomicU64; 8] = Default::default();
    let threads: [AtomicU64; 8] = Default::default();
    let signals = AtomicU64::new(0);
    let echo = |i: usize, e: &Event| {
        assert_eq!(e.address, PORT + 0x100 + i as u64 * 8);
        threads[i].store(unsafe { libc::pthread_self() } as u64, SeqCst);
        ((count[i].fetch_add(1, SeqCst) + 1) << 3 | i as u64).wrapping_mul(0x9e37_79b9_7f4a_7c15)
    };
    let ((), ends) = with(&vm, echo, |g| {
        let (stop, end) = (AtomicBool::new(false), Instant::now() + Duration::from_secs(seconds));
        std::thread::scope(|s| {
            for _ in 0..hogs {
                s.spawn(|| while !stop.load(SeqCst) { std::hint::spin_loop() });
            }
            let mut r = Xor(0x0bad_cafe);
            while Instant::now() < end {
                let t = threads[r.below(8) as usize].load(SeqCst);
                if t != 0 {
                    assert_eq!(unsafe { libc::pthread_kill(t as libc::pthread_t, libc::SIGUSR1) }, 0);
                    signals.fetch_add(1, SeqCst);
                }
                spin(Duration::from_nanos(r.below(20_000)));
            }
            stop.store(true, SeqCst);
        });
        println!("{vcpus} vCPUs, {hogs} busy threads beside them, {seconds} s: answers={} signals={} | None={} with the answer not taken={} | \
                  wrong answers in the guest={}", get(&g.echoes), signals.load(SeqCst), vm.nones.load(SeqCst), vm.kept.load(SeqCst), get(&g.echo_errors));
        assert_eq!(get(&g.echo_errors), 0);
    });
    off(&ends);
}

fn end(hvc: bool, action: u64, what: &str) {
    let vm = machine(Setup { mode: 0, vcpus: 2, irqs: 32..40, hvc, action });
    let ((version, on), ends) = with(&vm, no_device, |g| (get(&g.psci_version), get(&g.cpu_on)));
    println!("{}: PSCI_VERSION={version:#x} CPU_ON={on:#x} | {what}: {ends:x?}", if hvc { "hvc" } else { "smc" });
}

fn ends() {
    for hvc in [false, true] {
        for (action, what) in [(0, "SYSTEM_OFF"), (1, "SYSTEM_RESET"), (4, "SYSTEM_RESET2")] {
            end(hvc, action, what);
        }
    }
    end(false, 2, "read where nothing is, then SYSTEM_OFF");
    end(false, 5, "jump where nothing is, then SYSTEM_OFF");
}

fn main() {
    begin(170);
    let args: Vec<String> = std::env::args().skip(1).collect();
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    let n = |s: &str| s.parse::<u64>().expect("a number");
    println!("$ irq {}", args.join(" "));
    match args[..] {
        ["storm", rings, burst, gap, vcpus] => storm(n(rings), n(burst), n(gap), n(vcpus) as u32, false),
        ["storm", rings, burst, gap, vcpus, "move"] => storm(n(rings), n(burst), n(gap), n(vcpus) as u32, true),
        ["windows", trials] => windows(n(trials)),
        ["level", policy @ ("none" | "ack" | "fall" | "access"), events, vcpus, withdraw] => level(policy, n(events), n(vcpus) as u32, n(withdraw) != 0),
        ["bells", rounds] => bells(n(rounds)),
        ["answer", seconds, hogs] => answer(n(seconds), n(hogs) as usize),
        ["end"] => ends(),
        ["crash"] => end(false, 3, "MMIO load with writeback, which nobody emulates"),
        _ => panic!("see the top of irq.rs"),
    }
    println!("PASS");
}
