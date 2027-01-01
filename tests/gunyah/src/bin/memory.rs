// SPDX-License-Identifier: GPL-2.0-only
//! Whether the driver gets memory for a machine: one Create, closed at once, never a Start.
//!   memory MIB [PREPARE]   PREPARE: first touch and release so many MiB (at most 2400) of anonymous memory
//! Exit status 0: allocated, 1: refused, 4: memory pressure asks to stop. Nothing else is tried in one process.

use std::time::{Duration, Instant};

fn pressure() -> i32 {
    let (mut level, mut size) = (0i32, 4);
    let rc = unsafe { libc::sysctlbyname(c"kern.memorystatus_vm_pressure_level".as_ptr(), (&raw mut level).cast(), &mut size, std::ptr::null_mut(), 0) };
    assert_eq!(rc, 0);
    level
}

fn reserve(bytes: usize, protection: i32) -> *mut u8 {
    let at = unsafe { libc::mmap(std::ptr::null_mut(), bytes, protection, libc::MAP_ANON | libc::MAP_PRIVATE, -1, 0) };
    assert_ne!(at, libc::MAP_FAILED);
    at.cast()
}

/// Free memory in MiB, as vm_stat counts it.
fn free() -> u64 {
    extern "C" {
        fn mach_host_self() -> u32;
        fn host_statistics64(host: u32, flavor: i32, info: *mut i32, count: *mut u32) -> i32;
    }
    static HOST: std::sync::OnceLock<u32> = std::sync::OnceLock::new();
    let host = *HOST.get_or_init(|| unsafe { mach_host_self() });
    let (mut info, mut count) = ([0i32; 128], 128);
    let rc = unsafe { host_statistics64(host, 4, info.as_mut_ptr(), &mut count) }; // HOST_VM_INFO64; free_count comes first
    assert_eq!(rc, 0);
    u64::from(info[0] as u32) * 16384 >> 20
}

fn main() {
    gunyah_tests::begin(120);
    let args: Vec<usize> = std::env::args().skip(1).map(|a| a.parse().expect("MiB")).collect();
    let (mib, prepare) = (args[0], args.get(1).copied().unwrap_or(0));
    assert!(mib <= 4096 && prepare <= 2400);
    if prepare != 0 {
        if pressure() != 1 {
            println!("pressure {} before the preparation", pressure());
            std::process::exit(4);
        }
        let (from, bytes) = (Instant::now(), prepare << 20);
        let at = reserve(bytes, libc::PROT_READ | libc::PROT_WRITE);
        let mut random = gunyah_tests::Xor(0x9e37_79b9);
        // The kernel's own pages are 4 KiB, though it tells programs 16: a touch gives no more than 4 KiB.
        for offset in (0..bytes).step_by(4096) {
            unsafe { at.add(offset).cast::<u64>().write_volatile(random.below(u64::MAX)) };
            if offset % (16 << 20) == 0 && pressure() != 1 {
                println!("pressure {} after {} MiB of the preparation", pressure(), offset >> 20);
                std::process::exit(4);
            }
        }
        let held = free();
        unsafe { libc::munmap(at.cast(), bytes) };
        println!("prepared={prepare} free_while_held={held} prepare_s={:.2}", from.elapsed().as_secs_f64());
    }
    if pressure() >= 4 {
        std::process::exit(4);
    }
    let bytes = mib << 20;
    let at = reserve(bytes, libc::PROT_NONE);
    let machine = gunyah::Machine::new().expect("open");
    let done = std::sync::atomic::AtomicBool::new(false);
    let from = Instant::now();
    let (result, create, during, samples) = std::thread::scope(|s| {
        let sampler = s.spawn(|| {
            let mut samples = Vec::new();
            while !done.load(std::sync::atomic::Ordering::SeqCst) {
                samples.push(free());
                std::thread::sleep(Duration::from_millis(20));
            }
            samples
        });
        let result = unsafe { machine.map_ram(at, bytes as u64) };
        let (create, during) = (from.elapsed(), pressure());
        done.store(true, std::sync::atomic::Ordering::SeqCst);
        (result, create, during, sampler.join().unwrap())
    });
    unsafe { libc::munmap(at.cast(), bytes) };
    drop(machine);
    println!("ok={} create_s={:.2} close_s={:.2} pressure_during={during}", result.is_ok() as u8, create.as_secs_f64(),
             (from.elapsed() - create).as_secs_f64());
    // A refused Create frees what it had before it returns, so the lowest sample, not the last one, is near the refusal.
    println!("free_first={} free_least={} free_last={} samples={}", samples[0], samples.iter().min().unwrap(), samples.last().unwrap(), samples.len());
    if let Err(e) = result {
        println!("error={e}");
        std::thread::sleep(Duration::from_millis(1));
        std::process::exit(1);
    }
}
