// SPDX-License-Identifier: GPL-2.0-only
//! What the driver Sm8750Gunyah and its hypervisor do with a small guest. Every command has a watchdog and at most 256 MiB of RAM.
//!   stop                     open, create, start, run, and the Stop method under a vCPU that sleeps in Run
//!   diag TIMES               entry state, MMIO of every width, shared RAM; TIMES machines one after the other
//!   kick wfi|busy TRIALS     one signal to a vCPU in Run
//!   race naive|resend|atomic|self TRIALS NS WIDEN   a signal up to NS after the resume, around the entry
//!                            into Run, whose window is WIDEN turns of a loop wider; the guest sleeps
//!   pause VCPUS wfi|busy|mixed resend|atomic CYCLES

use std::cell::UnsafeCell;
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering::SeqCst};
use std::sync::OnceLock;
use std::time::{Duration, Instant};

use gunyah::{Config, Gic, Machine};

const RAM: u64 = 0x8000_0000;
const IMAGE: u64 = 0x4020_0000;
const PORT: u64 = 0x0a00_0000;
const CODE: usize = 0x1_0000;
const BYTES: u64 = 64 << 20;
const ITERATIONS: u64 = 1 << 16;
const SENTINEL: u64 = 0x0123_4567_89ab_cdef;
const LOST: Duration = Duration::from_millis(20); // no answer to one signal for so long: it was lost
const RESEND: Duration = Duration::from_micros(200);

const NONE: u64 = 0;
const READ: u64 = 1;
const WRITE: u64 = 2;
const EXIT: u64 = 3;
const NOT_ENTERED: u32 = u32::MAX;

std::arch::global_asm!(include_str!("guest.s"));

#[repr(C)]
#[derive(Default, Clone, Copy, Debug)]
struct Event {
    event: u64,
    address: u64,
    width: u64,
    value: u64,
}

extern "C" {
    static image: [u8; 12];
    static code: u8;
    static code_end: u8;
    static enter_trap: u8;
    static enter_out: u8;
    fn enter(flag: *const u32, connection: u32, vcpu: usize, event: *mut Event, widen: u64) -> u32;
}

#[link(name = "IOKit", kind = "framework")]
extern "C" {
    fn IOConnectCallScalarMethod(c: u32, selector: u32, input: *const u64, n: u32, out: *mut u64, outs: *mut u32) -> i32;
}

static SIGNALS: AtomicU64 = AtomicU64::new(0);
static WIDEN: AtomicU64 = AtomicU64::new(0);
static MOVED: AtomicU64 = AtomicU64::new(0);
static MOVES: AtomicBool = AtomicBool::new(false); // only where the command says atomic

extern "C" fn on_signal(_: i32, _: *mut libc::siginfo_t, context: *mut libc::c_void) {
    SIGNALS.fetch_add(1, SeqCst);
    // SAFETY: the kernel passes the interrupted thread's context; sigreturn restores what is written here.
    unsafe {
        let pc = &mut (*(*context.cast::<libc::ucontext_t>()).uc_mcontext).__ss.__pc;
        if (enter as *const () as u64..=&raw const enter_trap as u64).contains(pc) && MOVES.load(SeqCst) {
            *pc = &raw const enter_out as u64;
            MOVED.fetch_add(1, SeqCst);
        }
    }
}

struct Xor(u64);
impl Xor {
    fn below(&mut self, n: u64) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0 % n
    }
}

fn spin(t: Duration) {
    let from = Instant::now();
    while from.elapsed() < t {
        std::hint::spin_loop();
    }
}

fn until(what: &str, mut done: impl FnMut() -> bool) {
    let from = Instant::now();
    while !done() {
        assert!(from.elapsed() < Duration::from_secs(5), "waited 5 s for {what}");
        std::thread::yield_now();
    }
}

fn report(what: &str, mut t: Vec<Duration>) {
    t.sort();
    let at = |permille: usize| t[(t.len() * permille / 1000).min(t.len() - 1)];
    println!("{what}: n={} min={:.1?} p50={:.1?} p90={:.1?} p99={:.1?} p99.9={:.1?} max={:.1?}",
             t.len(), t[0], at(500), at(900), at(990), at(999), t[t.len() - 1]);
}

#[derive(Default)]
struct Vcpu {
    flag: AtomicU32, // asks the thread to leave Run and park
    parked: AtomicBool,
    acked: AtomicU64, // ns since epoch()
    thread: AtomicU64,
    ready: AtomicBool,
    seq: AtomicU64,
    total: AtomicU64,
    mismatches: AtomicU64,
    gaps: AtomicU64,
    nones: AtomicU64,
    kept: AtomicU64,    // None with an answer the hypervisor had not taken
    changed: AtomicU64, // None with another value than that or 0
    stopped: AtomicBool,
    inject: AtomicBool,
}

fn epoch() -> Instant {
    static E: OnceLock<Instant> = OnceLock::new();
    *E.get_or_init(Instant::now)
}

struct Vm {
    machine: Option<Machine>,
    connection: u32,
    ram: *mut u8,
    vcpus: Vec<Vcpu>,
    atomic: bool,
    stop: AtomicBool,
    how: AtomicU64,
    diag: UnsafeCell<Vec<Event>>, // the first vCPU's thread writes it; read after that ended
}
unsafe impl Sync for Vm {}

impl Vm {
    fn new(vcpus: u32, mode: u64, atomic: bool) -> Self {
        MOVES.store(atomic, SeqCst);
        // SAFETY: a new mapping that nothing else knows; the guest's code is position independent.
        unsafe {
            let at = libc::mmap(std::ptr::null_mut(), BYTES as usize, libc::PROT_NONE, libc::MAP_ANON | libc::MAP_PRIVATE, -1, 0);
            assert_ne!(at, libc::MAP_FAILED);
            let ram = at.cast::<u8>();
            let machine = Machine::new().unwrap_or_else(|e| {
                println!("open refused: {e}");
                std::process::exit(2)
            });
            // The crate keeps its connection to itself; it is the only field.
            const { assert!(size_of::<Machine>() == 4) };
            let connection = *(&raw const machine).cast::<u32>();
            machine.map_ram(ram, BYTES).expect("create");
            let gic = Gic::below(PORT, vcpus);
            let boot = [RAM + CODE as u64, mode, PORT, gic.dist, gic.redists, vcpus.into(), ITERATIONS, 0];
            ram.cast::<u64>().copy_from(boot.as_ptr(), boot.len());
            ram.add(0x1000).cast::<u64>().write_volatile(SENTINEL);
            let start = &raw const code;
            ram.add(CODE).copy_from(start, (&raw const code_end).offset_from(start) as usize);
            let config = Config { gic, irqs: 32..40, ram: RAM..RAM + BYTES, image: IMAGE };
            machine.start(&config, &image).expect("start");
            Self { machine: Some(machine), connection, ram, vcpus: (0..vcpus).map(|_| Vcpu::default()).collect(), atomic,
                   stop: false.into(), how: u64::MAX.into(), diag: UnsafeCell::new(Vec::new()) }
        }
    }

    fn run(&self, index: usize) {
        static NEVER: AtomicU32 = AtomicU32::new(0);
        let v = &self.vcpus[index];
        v.thread.store(unsafe { libc::pthread_self() } as u64, SeqCst);
        let mut e = Event::default();
        loop {
            if v.flag.load(SeqCst) != 0 {
                v.acked.store(epoch().elapsed().as_nanos() as u64, SeqCst);
                v.parked.store(true, SeqCst);
                while v.flag.load(SeqCst) != 0 {
                    std::thread::yield_now();
                }
                v.parked.store(false, SeqCst);
            }
            if v.inject.swap(false, SeqCst) {
                v.flag.store(1, SeqCst);
                unsafe { libc::pthread_kill(libc::pthread_self(), libc::SIGUSR1) };
            }
            let answer = e.value;
            let flag = if self.atomic { &v.flag } else { &NEVER };
            let rc = unsafe { enter(flag.as_ptr(), self.connection, index, &mut e, WIDEN.load(SeqCst)) };
            if rc == NOT_ENTERED {
                assert_eq!(e.value, answer);
                continue;
            }
            assert_eq!(rc, 0, "Run of vCPU {index}: {rc:#x}");
            match e.event {
                NONE => {
                    v.nones.fetch_add(1, SeqCst);
                    if answer != 0 && e.value == answer {
                        v.kept.fetch_add(1, SeqCst);
                    } else if e.value != 0 {
                        v.changed.fetch_add(1, SeqCst);
                    }
                }
                READ | WRITE => e.value = self.access(index, &e),
                EXIT => {
                    self.how.store(e.value, SeqCst);
                    break;
                }
                other => panic!("event {other}"),
            }
        }
    }

    fn access(&self, index: usize, e: &Event) -> u64 {
        let offset = e.address - PORT;
        let v = &self.vcpus[index];
        assert_eq!((offset >> 8) as usize, if offset == 0xe0 { 0 } else { index }, "vCPU {index} at another's port: {e:?}");
        let write = e.event == WRITE;
        match offset & 0xff {
            0x00 if write => {
                if e.value != v.seq.load(SeqCst) + 1 {
                    v.gaps.fetch_add(1, SeqCst);
                }
                v.seq.store(e.value, SeqCst);
            }
            0x08 if write => v.total.store(e.value, SeqCst),
            0x10 if write => v.mismatches.store(e.value, SeqCst),
            0x18 if !write => {
                let stop = self.stop.load(SeqCst);
                v.stopped.store(stop, SeqCst);
                return v.seq.load(SeqCst) << 1 | u64::from(stop);
            }
            0xe0 if write => assert_eq!(e.value, 0, "CPU_ON"),
            0xe8 if write => v.ready.store(true, SeqCst),
            0xf0 if !write => {
                // mode 0 has nobody to wait for
                let others = self.vcpus[1..].iter().all(|o| o.stopped.load(SeqCst));
                if others {
                    std::thread::sleep(Duration::from_millis(2)); // for the others to reach CPU_OFF
                }
                return others.into();
            }
            0x20..=0xcf => {
                unsafe { (*self.diag.get()).push(*e) };
                if !write {
                    return match offset & 0xff {
                        0x90 => 0xa1,
                        0x92 => 0xb2b1,
                        0x94 => 0xc4c3_c2c1,
                        _ => 0xd8d7_d6d5_d4d3_d2d1,
                    };
                }
            }
            _ => panic!("unexpected {e:?}"),
        }
        0
    }

    fn signal(&self, index: usize) {
        let rc = unsafe { libc::pthread_kill(self.vcpus[index].thread.load(SeqCst) as libc::pthread_t, libc::SIGUSR1) };
        assert_eq!(rc, 0);
    }

    /// Parks the vCPUs in `which`; the time until the last one had left Run, and the signals beyond the first that it took.
    fn pause(&self, which: std::ops::Range<usize>, resend: Option<Duration>) -> (Duration, u32, bool) {
        let from = Instant::now();
        let began = epoch().elapsed().as_nanos() as u64;
        for i in which.clone() {
            self.vcpus[i].flag.store(1, SeqCst);
        }
        for i in which.clone() {
            self.signal(i);
        }
        let (mut last, mut more, mut lost) = (Instant::now(), 0, false);
        while !which.clone().all(|i| self.vcpus[i].parked.load(SeqCst)) {
            assert!(from.elapsed() < Duration::from_secs(5), "a vCPU does not leave Run");
            if last.elapsed() > resend.unwrap_or(LOST) {
                lost |= resend.is_none();
                for i in which.clone().filter(|&i| !self.vcpus[i].parked.load(SeqCst)) {
                    self.signal(i);
                    more += 1;
                }
                last = Instant::now();
            }
            std::thread::yield_now();
        }
        let end = which.map(|i| self.vcpus[i].acked.load(SeqCst)).max().unwrap();
        (Duration::from_nanos(end.saturating_sub(began)), more, lost)
    }

    fn resume(&self, which: std::ops::Range<usize>) {
        for i in which.clone() {
            self.vcpus[i].flag.store(0, SeqCst);
        }
        until("resume", || which.clone().all(|i| !self.vcpus[i].parked.load(SeqCst)));
    }

    fn ring(&self, index: usize) {
        self.machine.as_ref().unwrap().ring(32 + index as u32).expect("ring");
    }

    /// Runs `test` beside the vCPUs' threads, then has the guest turn itself off.
    fn with(mut self, sleeps: impl Fn(usize) -> bool, test: impl FnOnce(&Vm)) {
        let n = self.vcpus.len();
        std::thread::scope(|s| {
            for i in 0..n {
                let vm = &self;
                s.spawn(move || vm.run(i));
            }
            until("the vCPUs", || self.vcpus.iter().all(|v| v.ready.load(SeqCst)));
            test(&self);
            self.stop.store(true, SeqCst);
            for i in (0..n).filter(|&i| sleeps(i)) {
                self.ring(i);
            }
            until("the guest's end", || self.how.load(SeqCst) != u64::MAX);
        });
        assert_eq!(self.how.load(SeqCst), 1, "the guest did not turn itself off");
        let sum = |f: fn(&Vcpu) -> &AtomicU64| self.vcpus.iter().map(|v| f(v).load(SeqCst)).sum::<u64>();
        let (bad, gaps, changed) = (sum(|v| &v.mismatches), sum(|v| &v.gaps), sum(|v| &v.changed));
        for (i, v) in self.vcpus.iter().enumerate() {
            let (seq, total) = (v.seq.load(SeqCst), v.total.load(SeqCst));
            assert_eq!(total, seq * if sleeps(i) { 1 } else { ITERATIONS }, "vCPU {i}: the guest's count is wrong");
        }
        println!("guest: rounds={} register_mismatches={bad} sequence_gaps={gaps} | None={} with_pending_answer={} answer_changed={changed} | \
                  handler_ran={} moved_out_of_entry={} | exit=Off",
                 sum(|v| &v.seq), sum(|v| &v.nones), sum(|v| &v.kept), SIGNALS.load(SeqCst), MOVED.load(SeqCst));
        assert_eq!((bad, gaps, changed), (0, 0, 0), "the guest's state was lost");
        self.close();
    }

    fn close(&mut self) {
        drop(self.machine.take());
        unsafe { libc::munmap(self.ram.cast(), BYTES as usize) };
    }
}

fn diag(times: u64) {
    let mut spent = Vec::new();
    for n in 0..times {
        let from = Instant::now();
        let mut vm = Vm::new(1, 0, false);
        vm.run(0);
        assert_eq!(vm.how.load(SeqCst), 1, "the guest did not turn itself off");
        let seen = std::mem::take(vm.diag.get_mut());
        let at = |offset: u64| seen.iter().find(|e| e.address == PORT + offset).unwrap_or_else(|| panic!("no access at {offset:#x}"));
        if n == 0 {
            for (name, offset) in [("CurrentEL", 0x20), ("SCTLR_EL1", 0x28), ("MPIDR_EL1", 0x30), ("CNTFRQ_EL0", 0x38), ("CNTVCT_EL0", 0x40),
                                   ("DAIF", 0x48), ("PC", 0x50), ("MIDR_EL1", 0x58), ("ID_AA64MMFR0_EL1", 0x60), ("ID_AA64PFR0_EL1", 0x68)] {
                println!("{name} = {:#x}", at(offset).value);
            }
            for e in seen.iter().filter(|e| (0x80..0xd0).contains(&(e.address - PORT))) {
                println!("{} +{:#x} width={} value={:#x}", if e.event == READ { "read " } else { "write" }, e.address - PORT, e.width, e.value);
            }
        }
        for (offset, width, value) in [(0x80, 1, 0x11), (0x82, 2, 0x2211), (0x84, 4, 0x4433_2211), (0x88, 8, 0x8877_6655_4433_2211)] {
            assert_eq!((at(offset).width, at(offset).value), (width, value), "a write at {offset:#x}");
        }
        for (offset, value) in [(0xa0, 0xa1), (0xa8, 0xb2b1), (0xb0, 0xc4c3_c2c1), (0xb8, 0xd8d7_d6d5_d4d3_d2d1), (0xc0, SENTINEL)] {
            assert_eq!(at(offset).value, value, "what the guest read, sent back at {offset:#x}");
        }
        let back = unsafe { vm.ram.add(0x1000).cast::<u64>().read_volatile() };
        assert_eq!(back, !SENTINEL, "the guest's write to shared RAM");
        vm.close();
        spent.push(from.elapsed());
    }
    report("create..close, all checks good", spent);
}

fn stop() {
    let mut vm = Vm::new(1, 1, false);
    println!("open, create, start: good");
    std::thread::scope(|s| {
        s.spawn(|| vm.run(0));
        until("the vCPU", || vm.vcpus[0].ready.load(SeqCst));
        std::thread::sleep(Duration::from_millis(50));
        let from = Instant::now();
        let rc = unsafe { IOConnectCallScalarMethod(vm.connection, 2, std::ptr::null(), 0, std::ptr::null_mut(), std::ptr::null_mut()) };
        println!("Stop under a sleeping vCPU: rc={rc:#x} in {:.1?}", from.elapsed());
        assert_eq!(rc, 0);
        until("Run's exit", || vm.how.load(SeqCst) != u64::MAX);
    });
    println!("Run returned Exit, value={} (0: crashed or stopped)", vm.how.load(SeqCst));
    vm.close();
    println!("closed");
}

fn kick(busy: bool, trials: u64) {
    Vm::new(1, if busy { 2 } else { 1 }, false).with(|_| !busy, |vm| {
        let (mut r, mut took, mut lost, mut rung) = (Xor(0x9e37_79b9), Vec::new(), 0, 0);
        for n in 0..trials {
            std::thread::sleep(Duration::from_micros(300 + r.below(700))); // past the driver's 200 us of polling
            let (t, _, l) = vm.pause(0..1, None);
            took.push(t);
            lost += u64::from(l);
            if !busy {
                assert_eq!(vm.vcpus[0].seq.load(SeqCst), rung, "the guest went on without its interrupt");
            }
            vm.resume(0..1);
            if !busy && n % 10 == 9 {
                vm.ring(0);
                rung += 1;
                until("the interrupt's report", || vm.vcpus[0].seq.load(SeqCst) == rung);
            }
        }
        report("signal until out of Run", took);
        println!("no answer to one signal within {LOST:?}: {lost} of {trials}; interrupts sent and seen: {rung}");
    });
}

fn race(how: &str, trials: u64, within: u64, widen: u64) {
    WIDEN.store(widen, SeqCst);
    Vm::new(1, 1, how == "atomic").with(|_| true, |vm| {
        let (mut r, mut took, mut lost, mut more) = (Xor(0x1234_5678), Vec::new(), 0, 0);
        let v = &vm.vcpus[0];
        if how == "self" {
            // The signal certainly falls between the check and the trap.
            for _ in 0..trials {
                vm.pause(0..1, Some(RESEND));
                v.inject.store(true, SeqCst);
                v.flag.store(0, SeqCst);
                until("the injection", || !v.inject.load(SeqCst) && v.flag.load(SeqCst) != 0);
                let from = Instant::now();
                while !v.parked.load(SeqCst) && from.elapsed() < LOST {
                    std::thread::yield_now();
                }
                lost += u64::from(!v.parked.load(SeqCst));
                vm.pause(0..1, Some(RESEND));
                vm.resume(0..1);
            }
            println!("signal between check and trap: Run still blocked after {LOST:?} in {lost} of {trials}");
            return;
        }
        for _ in 0..trials {
            vm.resume(0..1);
            spin(Duration::from_nanos(r.below(within)));
            let (t, m, l) = vm.pause(0..1, (how == "resend").then_some(RESEND));
            took.push(t);
            more += u64::from(m);
            lost += u64::from(l);
        }
        report(&format!("signal 0..{within} ns after the resume, until out of Run"), took);
        println!("{how}: lost (none within {LOST:?}) {lost} of {trials}; further signals {more}");
        vm.resume(0..1);
    });
}

fn pause_all(n: usize, mode: &str, how: &str, cycles: u64) {
    let sleeps = |i: usize| mode == "wfi" || mode == "mixed" && i % 2 == 0;
    let number = match mode { "wfi" => 1, "busy" => 2, "mixed" => 3, _ => panic!("mode") };
    let resend = (how == "resend").then_some(RESEND);
    Vm::new(n as u32, number, how == "atomic").with(sleeps, |vm| {
        let (mut r, mut took, mut lost, mut more) = (Xor(0xfeed_beef), Vec::new(), 0, 0);
        let mut rung = vec![0; n];
        let seqs = || vm.vcpus.iter().map(|v| v.seq.load(SeqCst)).collect::<Vec<_>>();
        let mut ring = |vm: &Vm| {
            for i in (0..n).filter(|&i| sleeps(i)) {
                if vm.vcpus[i].seq.load(SeqCst) == rung[i] {
                    vm.ring(i);
                    rung[i] += 1;
                }
            }
        };
        for cycle in 0..cycles {
            if cycle % 2 == 0 {
                ring(vm);
            }
            std::thread::sleep(Duration::from_micros(r.below(600)));
            let (t, m, l) = vm.pause(0..n, resend);
            took.push(t);
            more += u64::from(m);
            lost += u64::from(l);
            let before = seqs();
            if cycle % 2 == 1 {
                ring(vm); // stays pending until the resume
            }
            spin(Duration::from_micros(50));
            assert_eq!(seqs(), before, "a paused vCPU ran");
            vm.resume(0..n);
        }
        report("pause_all", took);
        println!("{n} vCPUs, {mode}, {how}: cycles={cycles} lost={lost} further_signals={more}");
        until("every interrupt's report", || (0..n).filter(|&i| sleeps(i)).all(|i| vm.vcpus[i].seq.load(SeqCst) == rung[i]));
        println!("interrupts sent and seen: {}", rung.iter().sum::<u64>());
    });
}

fn main() {
    let default = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        default(info);
        std::process::exit(1); // which also takes the machine down
    }));
    epoch();
    std::thread::spawn(|| {
        std::thread::sleep(Duration::from_secs(100));
        eprintln!("WATCHDOG");
        unsafe { libc::_exit(99) };
    });
    unsafe {
        let mut action: libc::sigaction = std::mem::zeroed();
        action.sa_sigaction = on_signal as *const () as usize;
        action.sa_flags = libc::SA_SIGINFO; // no SA_RESTART
        assert_eq!(libc::sigaction(libc::SIGUSR1, &action, std::ptr::null_mut()), 0);
    }
    let args: Vec<String> = std::env::args().skip(1).collect();
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    let n = |s: &str| s.parse().expect("a number");
    println!("$ gunyah-tests {}", args.join(" "));
    match args[..] {
        ["stop"] => stop(),
        ["diag", times] => diag(n(times)),
        ["kick", mode, trials] => kick(mode == "busy", n(trials)),
        ["race", how @ ("naive" | "resend" | "atomic" | "self"), trials, within, widen] => race(how, n(trials), n(within), n(widen)),
        ["pause", vcpus, mode, how @ ("resend" | "atomic"), cycles] => pause_all(n(vcpus) as usize, mode, how, n(cycles)),
        _ => panic!("see the top of main.rs"),
    }
    println!("PASS");
}
