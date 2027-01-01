// SPDX-License-Identifier: GPL-2.0-only
//! What the programs in src/bin share: a machine whose vCPUs are run with the driver's raw trap, so that the caller sees every None, and
//! an entry into that trap that no signal can slip past (measured in docs/evidence/m1b-race.log).

use std::sync::atomic::{AtomicU32, AtomicU64, Ordering::SeqCst};
use std::time::{Duration, Instant};

use gunyah::{Config, Machine};

pub const NONE: u64 = 0;
pub const READ: u64 = 1;
pub const WRITE: u64 = 2;
pub const EXIT: u64 = 3;
pub const NOT_ENTERED: u32 = u32::MAX;

#[repr(C)]
#[derive(Default, Clone, Copy, Debug)]
pub struct Event {
    pub event: u64,
    pub address: u64,
    pub width: u64,
    pub value: u64,
}

std::arch::global_asm!("
    .globl _gt_enter, _gt_enter_trap, _gt_enter_out
    .p2align 2
_gt_enter:                      // (const uint32_t *flag, uint32_t connection, uintptr_t vcpu, Event *)
    ldr w8, [x0]
    cbnz w8, 1f
    mov w0, w1
    mov w1, #0
    mov x16, #-100              // iokit_user_client_trap
_gt_enter_trap:
    svc #0x80
    ret
_gt_enter_out:
1:  mov w0, #-1
    ret
");

extern "C" {
    fn gt_enter(flag: *const u32, connection: u32, vcpu: usize, event: *mut Event) -> u32;
    static gt_enter_trap: u8;
    static gt_enter_out: u8;
}

extern "C" fn on_signal(_: i32, _: *mut libc::siginfo_t, context: *mut libc::c_void) {
    // SAFETY: the kernel passes the interrupted thread's context; sigreturn restores what is written here.
    unsafe {
        let pc = &mut (*(*context.cast::<libc::ucontext_t>()).uc_mcontext).__ss.__pc;
        if (gt_enter as *const () as u64..=&raw const gt_enter_trap as u64).contains(pc) {
            *pc = &raw const gt_enter_out as u64;
        }
    }
}

#[link(name = "IOKit", kind = "framework")]
extern "C" {
    fn IOConnectCallScalarMethod(c: u32, selector: u32, input: *const u64, n: u32, out: *mut u64, outs: *mut u32) -> i32;
}

/// SIGUSR1's handler, the end of the process with any panic, and a watchdog.
pub fn begin(seconds: u64) {
    let default = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        default(info);
        std::process::exit(1); // which also takes the machine down
    }));
    std::thread::spawn(move || {
        std::thread::sleep(Duration::from_secs(seconds));
        eprintln!("WATCHDOG after {seconds} s");
        unsafe { libc::_exit(99) };
    });
    unsafe {
        let mut action: libc::sigaction = std::mem::zeroed();
        action.sa_sigaction = on_signal as *const () as usize;
        action.sa_flags = libc::SA_SIGINFO;
        assert_eq!(libc::sigaction(libc::SIGUSR1, &action, std::ptr::null_mut()), 0);
    }
}

/// How a machine ended.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum End {
    Off,
    Reset,
    Failed,
    /// Run's own error.
    Error(u32),
}

pub struct Vm {
    machine: Option<Machine>,
    connection: u32,
    pub ram: *mut u8,
    pub bytes: u64,
    pub vcpus: usize,
    pub nones: AtomicU64,
    pub kept: AtomicU64, // None while an answer was not taken yet
}
unsafe impl Sync for Vm {}
unsafe impl Send for Vm {}

impl Vm {
    /// `fill` writes what RAM holds at the start.
    pub fn new(config: &Config, stub: &[u8], fill: impl FnOnce(*mut u8)) -> Self {
        let bytes = config.ram.end - config.ram.start;
        // SAFETY: a new mapping that nothing else knows.
        unsafe {
            let at = libc::mmap(std::ptr::null_mut(), bytes as usize, libc::PROT_NONE, libc::MAP_ANON | libc::MAP_PRIVATE, -1, 0);
            assert_ne!(at, libc::MAP_FAILED);
            let machine = Machine::new().expect("open");
            // The crate keeps its connection to itself; it is the only field.
            const { assert!(size_of::<Machine>() == 4) };
            let connection = *(&raw const machine).cast::<u32>();
            machine.map_ram(at.cast(), bytes).expect("create");
            fill(at.cast());
            machine.start(config, stub).expect("start");
            Self { machine: Some(machine), connection, ram: at.cast(), bytes, vcpus: config.gic.vcpus as usize,
                   nones: 0.into(), kept: 0.into() }
        }
    }

    /// Runs a vCPU until the machine ends. `access` answers reads; `left` is called after every return from Run.
    pub fn run(&self, index: usize, mut access: impl FnMut(&Event) -> u64, mut left: impl FnMut()) -> End {
        static NEVER: AtomicU32 = AtomicU32::new(0);
        let mut e = Event::default();
        loop {
            let answer = e.value;
            let rc = unsafe { gt_enter(NEVER.as_ptr(), self.connection, index, &mut e) };
            left();
            if rc == NOT_ENTERED {
                continue;
            }
            if rc != 0 {
                return End::Error(rc);
            }
            match e.event {
                NONE => {
                    self.nones.fetch_add(1, SeqCst);
                    if answer != 0 && e.value != 0 {
                        assert_eq!(e.value, answer, "another answer than the caller's");
                        self.kept.fetch_add(1, SeqCst);
                    }
                }
                READ => e.value = access(&e),
                WRITE => {
                    access(&e);
                    e.value = 0;
                }
                EXIT => return match e.value { 1 => End::Off, 2 => End::Reset, _ => End::Failed },
                other => panic!("event {other}"),
            }
        }
    }

    /// The driver's Stop: every vCPU leaves Run with Exit.
    pub fn stop(&self) {
        let rc = unsafe { IOConnectCallScalarMethod(self.connection, 2, std::ptr::null(), 0, std::ptr::null_mut(), std::ptr::null_mut()) };
        assert_eq!(rc, 0, "stop");
    }

    pub fn ring(&self, irq: u32) -> std::io::Result<()> {
        self.machine.as_ref().unwrap().ring(irq)
    }
}

impl Drop for Vm {
    fn drop(&mut self) {
        drop(self.machine.take());
        unsafe { libc::munmap(self.ram.cast(), self.bytes as usize) };
    }
}

pub struct Xor(pub u64);
impl Xor {
    pub fn below(&mut self, n: u64) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0 % n
    }
}

pub fn spin(t: Duration) {
    let from = Instant::now();
    while from.elapsed() < t {
        std::hint::spin_loop();
    }
}

/// Whether `done` came true in time.
pub fn within(t: Duration, mut done: impl FnMut() -> bool) -> bool {
    let from = Instant::now();
    while !done() {
        if from.elapsed() > t {
            return false;
        }
        std::hint::spin_loop();
    }
    true
}

pub fn report(what: &str, mut t: Vec<Duration>) {
    t.sort();
    let at = |permille: usize| t[(t.len() * permille / 1000).min(t.len() - 1)];
    println!("{what}: n={} min={:.1?} p50={:.1?} p99={:.1?} p99.9={:.1?} max={:.1?}", t.len(), t[0], at(500), at(990), at(999), t[t.len() - 1]);
}
