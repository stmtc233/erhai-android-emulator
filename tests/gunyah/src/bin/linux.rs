// SPDX-License-Identifier: GPL-2.0-only
//! Boots the emulator's own kernel (see prepare.py) with a small initramfs, guest/init.c.
//!   linux DIR MIB VCPUS smc|hvc poweroff|reboot full|brief|quiet [disk] [level]
//! `disk`: a read-only virtio-mmio disk, at the place and INTID of slot 30 of QEMU's virt machine. `level`: the guest's tree calls the
//! interrupts levels, as QEMU's does for the UART and PCI's INTx, though a doorbell is an edge. `brief`: of the console only init's lines; `quiet`: the most important of them.
//! The resource manager's tree and the guest's come from the same Layout.

use std::path::Path;
use std::sync::atomic::{AtomicU64, AtomicUsize, Ordering::SeqCst};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use gunyah::{Config, Gic};
use gunyah_tests::*;
use vm_fdt::FdtWriter;

const STUB: [u32; 6] = [
    0xd2b0_0013, // mov x19, #0x80000000
    0xa940_5260, // ldp x0, x20, [x19]: the tree, the kernel
    0xaa1f_03e1, // mov x1, xzr
    0xaa1f_03e2, // mov x2, xzr
    0xaa1f_03e3, // mov x3, xzr
    0xd61f_0280, // br x20
];
static INIT: &[u8] = include_bytes!("../../target/guest/init");

struct Layout {
    ram: u64,
    bytes: u64,
    image: u64,
    gic: Gic,
    uart: u64,
    uart_irq: u32, // QEMU has it at INTID 33; the crate takes one contiguous range of doorbells
    disk: u64,
    disk_irq: u32,
    tree: u64,
    kernel: u64,
    initrd: u64,
}

impl Layout {
    fn new(bytes: u64, vcpus: u32) -> Self {
        let ram = 0x8000_0000;
        Self { ram, bytes, image: 0x4020_0000, gic: Gic::below(0x0a00_0000, vcpus), uart: 0x0900_0000, uart_irq: 93,
               disk: 0x0a00_3c00, disk_irq: 94, tree: ram + 0x1_0000, kernel: ram + 0x20_0000, initrd: ram + 0x400_0000 }
    }

    fn tree(&self, initrd: u64, hvc: bool, level: bool, disk: bool, bootargs: &str) -> Result<Vec<u8>, vm_fdt::Error> {
        const GIC: u32 = 1;
        const CLOCK: u32 = 2;
        const SPI: u32 = 0;
        const PPI: u32 = 1;
        const EDGE: u32 = 1;
        const LEVEL: u32 = 4;
        let mut t = FdtWriter::new()?;
        let root = t.begin_node("")?;
        t.property_u32("#address-cells", 2)?;
        t.property_u32("#size-cells", 2)?;
        t.property_u32("interrupt-parent", GIC)?;
        t.property_string("compatible", "linux,dummy-virt")?;
        t.property_string("model", "gunyah-tests")?;
        let n = t.begin_node("chosen")?;
        t.property_string("bootargs", bootargs)?;
        t.property_string("stdout-path", &format!("/pl011@{:x}", self.uart))?;
        t.property_u64("linux,initrd-start", self.initrd)?;
        t.property_u64("linux,initrd-end", self.initrd + initrd)?;
        t.end_node(n)?;
        let n = t.begin_node(&format!("memory@{:x}", self.ram))?;
        t.property_string("device_type", "memory")?;
        t.property_array_u64("reg", &[self.ram, self.bytes])?;
        t.end_node(n)?;
        let cpus = t.begin_node("cpus")?;
        t.property_u32("#address-cells", 1)?;
        t.property_u32("#size-cells", 0)?;
        for i in 0..self.gic.vcpus {
            let n = t.begin_node(&format!("cpu@{i:x}"))?;
            t.property_string("device_type", "cpu")?;
            t.property_string("compatible", "arm,armv8")?;
            t.property_string("enable-method", "psci")?;
            t.property_u32("reg", i)?;
            t.end_node(n)?;
        }
        t.end_node(cpus)?;
        let n = t.begin_node("psci")?;
        t.property_string_list("compatible", vec!["arm,psci-1.0".into(), "arm,psci-0.2".into()])?;
        t.property_string("method", if hvc { "hvc" } else { "smc" })?;
        t.end_node(n)?;
        let n = t.begin_node("timer")?;
        t.property_string("compatible", "arm,armv8-timer")?;
        t.property_null("always-on")?;
        t.property_array_u32("interrupts", &[PPI, 13, LEVEL, PPI, 14, LEVEL, PPI, 11, LEVEL, PPI, 10, LEVEL])?;
        t.end_node(n)?;
        let n = t.begin_node(&format!("intc@{:x}", self.gic.dist))?;
        t.property_string("compatible", "arm,gic-v3")?;
        t.property_null("interrupt-controller")?;
        t.property_u32("#interrupt-cells", 3)?;
        t.property_array_u64("reg", &[self.gic.dist, Gic::DIST_BYTES, self.gic.redists, u64::from(self.gic.vcpus) * Gic::REDIST_BYTES])?;
        t.property_phandle(GIC)?;
        t.end_node(n)?;
        let n = t.begin_node("apb-pclk")?;
        t.property_string("compatible", "fixed-clock")?;
        t.property_u32("#clock-cells", 0)?;
        t.property_u32("clock-frequency", 24_000_000)?;
        t.property_string("clock-output-names", "clk24mhz")?;
        t.property_phandle(CLOCK)?;
        t.end_node(n)?;
        let n = t.begin_node(&format!("pl011@{:x}", self.uart))?;
        t.property_string_list("compatible", vec!["arm,pl011".into(), "arm,primecell".into()])?;
        t.property_array_u64("reg", &[self.uart, 0x1000])?;
        t.property_array_u32("interrupts", &[SPI, self.uart_irq - 32, if level { LEVEL } else { EDGE }])?;
        t.property_array_u32("clocks", &[CLOCK, CLOCK])?;
        t.property_string_list("clock-names", vec!["uartclk".into(), "apb_pclk".into()])?;
        t.end_node(n)?;
        if disk {
            let n = t.begin_node(&format!("virtio_mmio@{:x}", self.disk))?;
            t.property_string("compatible", "virtio,mmio")?;
            t.property_array_u64("reg", &[self.disk, 0x200])?;
            t.property_array_u32("interrupts", &[SPI, self.disk_irq - 32, if level { LEVEL } else { EDGE }])?;
            t.property_null("dma-coherent")?;
            t.end_node(n)?;
        }
        t.end_node(root)?;
        t.finish()
    }
}

/// A newc archive.
fn archive(files: &[(&str, u32, u32, &[u8])]) -> Vec<u8> {
    let mut out = Vec::new();
    for (i, (name, mode, minor, data)) in files.iter().chain([&("TRAILER!!!", 0, 0, &[][..])]).enumerate() {
        let major = if *minor == 0 { 0 } else { 5 };
        let fields = [i as u32 + 1, *mode, 0, 0, 1, 0, data.len() as u32, 0, 0, major, *minor, name.len() as u32 + 1, 0];
        out.extend(b"070701");
        fields.iter().for_each(|f| out.extend(format!("{f:08x}").bytes()));
        out.extend(name.bytes());
        out.push(0);
        out.resize(out.len().next_multiple_of(4), 0);
        out.extend(*data);
        out.resize(out.len().next_multiple_of(4), 0);
    }
    out
}

/// An interrupt line over a doorbell: rings when it rises, and again when something was cleared and it is still high.
fn drive(vm: &Vm, irq: u32, was: u32, is: u32) {
    if is != 0 && (was == 0 || is & was != was) {
        vm.ring(irq).expect("ring");
    }
}

#[derive(Default)]
struct Uart {
    mask: u32,
    raw: u32,
    control: u32,
    line: Vec<u8>,
    lines: Vec<(Duration, String)>,
}

impl Uart {
    fn access(&mut self, vm: &Vm, layout: &Layout, e: &Event, since: Instant, show: &str) -> u64 {
        const TX: u32 = 1 << 5;
        let was = self.raw & self.mask;
        let (offset, value) = (e.address - layout.uart, e.value as u32);
        let mut answer = 0;
        if e.event == WRITE {
            match offset {
                0x00 => {
                    self.raw |= TX; // sent at once: the FIFO is empty again
                    if value as u8 == b'\n' {
                        let text = String::from_utf8_lossy(&self.line).trim_end().to_string();
                        if show == "full" || text.starts_with("init: ") && (show == "brief" || ["cpus", "20 sleeps", "disk"].iter().any(|w| text[6..].starts_with(w))) {
                            println!("{text}");
                        }
                        self.lines.push((since.elapsed(), text));
                        self.line.clear();
                    } else {
                        self.line.push(value as u8);
                    }
                }
                0x30 => self.control = value,
                0x38 => self.mask = value,
                0x44 => self.raw &= !value,
                _ => {}
            }
        } else {
            answer = match offset {
                0x18 => 0x90, // TXFE, RXFE
                0x30 => self.control,
                0x38 => self.mask,
                0x3c => self.raw,
                0x40 => self.raw & self.mask,
                0xfe0..=0xffc => [0x11, 0x10, 0x14, 0, 0x0d, 0xf0, 0x05, 0xb1][(offset as usize - 0xfe0) / 4],
                _ => 0,
            };
        }
        drive(vm, layout.uart_irq, was, self.raw & self.mask);
        answer.into()
    }
}

/// virtio-mmio version 2 with one queue, read only.
#[derive(Default)]
struct Disk {
    data: Vec<u8>,
    status: u32,
    select: u32,
    size: u32,
    ready: u32,
    rings: [u64; 3],
    interrupt: u32,
    seen: u16,
    requests: u64,
}

impl Disk {
    fn access(&mut self, vm: &Vm, layout: &Layout, e: &Event) -> u64 {
        let was = self.interrupt;
        let (offset, value) = (e.address - layout.disk, e.value as u32);
        let mut answer = 0;
        if e.event == WRITE {
            match offset {
                0x14 => self.select = value,
                0x38 => self.size = value,
                0x44 => self.ready = value,
                0x50 => self.serve(vm, layout),
                0x64 => self.interrupt &= !value,
                0x70 if value == 0 => *self = Disk { data: std::mem::take(&mut self.data), requests: self.requests, ..Default::default() },
                0x70 => self.status = value,
                0x80 | 0x90 | 0xa0 => self.rings[(offset as usize - 0x80) / 16] |= u64::from(value),
                0x84 | 0x94 | 0xa4 => self.rings[(offset as usize - 0x84) / 16] |= u64::from(value) << 32,
                _ => {}
            }
        } else {
            answer = match offset {
                0x00 => 0x7472_6976,
                0x04 => 2,
                0x08 => 2,
                0x0c => 0x554d_4551,
                0x10 => if self.select == 0 { 1 << 5 } else { 1 }, // VIRTIO_BLK_F_RO, VIRTIO_F_VERSION_1
                0x34 => 256,
                0x44 => self.ready,
                0x60 => self.interrupt,
                0x70 => self.status,
                0x100 => (self.data.len() / 512) as u32,
                _ => 0,
            };
        }
        drive(vm, layout.disk_irq, was, self.interrupt);
        answer.into()
    }

    fn serve(&mut self, vm: &Vm, layout: &Layout) {
        // The guest's addresses are checked: it must not read or write this process' other memory.
        let at = |gpa: u64, bytes: u64| {
            let offset = gpa.checked_sub(layout.ram).filter(|o| o.checked_add(bytes).is_some_and(|end| end <= vm.bytes)).expect("an address outside RAM");
            unsafe { vm.ram.add(offset as usize) }
        };
        let [table, avail, used] = self.rings;
        let size = self.size as u16;
        loop {
            let head = unsafe { at(avail + 2, 2).cast::<u16>().read_volatile() };
            std::sync::atomic::fence(SeqCst);
            if head == self.seen {
                break;
            }
            let first = unsafe { at(avail + 4 + u64::from(self.seen % size) * 2, 2).cast::<u16>().read_volatile() };
            let (mut index, mut parts) = (first, Vec::new());
            loop {
                let d = unsafe { at(table + u64::from(index) * 16, 16).cast::<[u64; 2]>().read_volatile() };
                let (bytes, flags, next) = (d[1] as u32, (d[1] >> 32) as u16, (d[1] >> 48) as u16);
                parts.push((at(d[0], bytes.into()), bytes as usize, flags & 2 != 0));
                assert!(parts.len() <= size.into(), "a loop of descriptors");
                if flags & 1 == 0 {
                    break;
                }
                index = next;
            }
            let header = unsafe { parts[0].0.cast::<[u64; 2]>().read_unaligned() };
            let (kind, mut from, mut written) = (header[0] as u32, header[1] as usize * 512, 0);
            let mut state = if kind == 0 { 0 } else { 2 }; // only reads; 2: unsupported
            let last = parts.len() - 1;
            for &(to, bytes, writable) in &parts[1..last] {
                if state == 0 && writable && from + bytes <= self.data.len() {
                    unsafe { to.copy_from(self.data.as_ptr().add(from), bytes) };
                    from += bytes;
                    written += bytes as u32;
                } else {
                    state = state.max(1);
                }
            }
            unsafe { parts[last].0.write_volatile(state) };
            let entry = used + 4 + u64::from(self.seen % size) * 8;
            unsafe { at(entry, 8).cast::<[u32; 2]>().write_volatile([first.into(), written + 1]) };
            std::sync::atomic::fence(SeqCst);
            self.seen = self.seen.wrapping_add(1);
            unsafe { at(used + 2, 2).cast::<u16>().write_volatile(self.seen) };
            std::sync::atomic::fence(SeqCst);
            self.requests += 1;
            self.interrupt |= 1;
        }
    }
}

/// 1 normal, 2 warning, 4 critical
fn pressure() -> i32 {
    let (mut level, mut size) = (0i32, 4);
    let rc = unsafe { libc::sysctlbyname(c"kern.memorystatus_vm_pressure_level".as_ptr(), (&raw mut level).cast(), &mut size, std::ptr::null_mut(), 0) };
    assert_eq!(rc, 0);
    level
}

fn main() {
    begin(90);
    let args: Vec<String> = std::env::args().skip(1).collect();
    println!("$ linux DIR {}", args[1..].join(" "));
    let dir = Path::new(&args[0]);
    let (mib, vcpus) = (args[1].parse::<u64>().unwrap(), args[2].parse::<u32>().unwrap());
    let (hvc, end, show) = (args[3] == "hvc", args[4].as_str(), args[5].as_str());
    let (with_disk, level) = (args[6..].contains(&"disk".into()), args[6..].contains(&"level".into()));
    assert!(mib <= 4096 && pressure() < 4);

    let layout = Layout::new(mib << 20, vcpus);
    let read = |name: &str| std::fs::read(dir.join(name)).unwrap_or_else(|e| panic!("{name}: {e}"));
    let kernel = read("Image");
    let modules = if with_disk { [read("virtio_mmio.ko"), read("virtio_blk.ko")] } else { Default::default() };
    let mut files: Vec<(&str, u32, u32, &[u8])> = vec![("dev", 0o040755, 0, &[]), ("dev/console", 0o020600, 1, &[]), ("init", 0o100755, 0, INIT)];
    if with_disk {
        files.extend([("virtio_mmio.ko", 0o100644, 0, &modules[0][..]), ("virtio_blk.ko", 0o100644, 0, &modules[1][..])]);
    }
    let initrd = archive(&files);
    let bootargs = format!("earlycon console=ttyAMA0 panic=-1 end={end}");
    let tree = layout.tree(initrd.len() as u64, hvc, level, with_disk, &bootargs).expect("tree");
    assert!(layout.kernel + kernel.len() as u64 <= layout.initrd && (layout.initrd + initrd.len() as u64) < layout.ram + layout.bytes);

    let before = pressure();
    let since = Instant::now();
    let config = Config { gic: layout.gic, irqs: layout.uart_irq..layout.disk_irq + 1, ram: layout.ram..layout.ram + layout.bytes, image: layout.image };
    let stub: Vec<u8> = STUB.iter().flat_map(|w| w.to_le_bytes()).collect();
    let vm = Vm::new(&config, &stub, |ram| unsafe {
        assert!(pressure() < 4, "memory pressure is critical");
        ram.cast::<[u64; 2]>().write_volatile([layout.tree, layout.kernel]);
        for (at, data) in [(layout.tree, &tree), (layout.kernel, &kernel), (layout.initrd, &initrd)] {
            ram.add((at - layout.ram) as usize).copy_from(data.as_ptr(), data.len());
        }
    });
    let created = since.elapsed();
    println!("created and started in {created:.1?}; memory pressure {before} before, {} after", pressure());

    let uart = Mutex::new(Uart::default());
    let disk = Mutex::new(Disk { data: if with_disk { read("disk.img") } else { Vec::new() }, ..Default::default() });
    let (exits, others, ended) = (AtomicU64::new(0), Mutex::new(Vec::new()), AtomicUsize::new(0));
    let ends: Vec<End> = std::thread::scope(|s| {
        let threads: Vec<_> = (0..vcpus as usize).map(|i| {
            let (vm, layout, uart, disk, exits, others, ended) = (&vm, &layout, &uart, &disk, &exits, &others, &ended);
            s.spawn(move || {
                let end = vm.run(i, |e| {
                    exits.fetch_add(1, SeqCst);
                    if (layout.uart..layout.uart + 0x1000).contains(&e.address) {
                        uart.lock().unwrap().access(vm, layout, e, since, show)
                    } else if with_disk && (layout.disk..layout.disk + 0x200).contains(&e.address) {
                        disk.lock().unwrap().access(vm, layout, e)
                    } else {
                        others.lock().unwrap().push(*e);
                        0
                    }
                }, || {});
                ended.fetch_add(1, SeqCst);
                if let End::Error(rc) = end {
                    println!("vCPU {i}: Run failed with {rc:#x} after {:.1?}", since.elapsed());
                    vm.stop();
                }
                end
            })
        }).collect();
        threads.into_iter().map(|t| t.join().unwrap()).collect()
    });
    let uart = uart.into_inner().unwrap();
    let when = |what: &str| uart.lines.iter().find(|l| l.1.contains(what)).map(|l| l.0);
    let (start, done) = (when("init: start"), when("init: done"));
    println!("host: first line {:.1?}, init {start:.1?}, done {done:.1?}, end {:.1?} | {ends:?} | console lines={} MMIO exits={} None={} disk requests={} | \
              other accesses={:x?} | memory pressure {}",
             uart.lines.first().map(|l| l.0), since.elapsed(), uart.lines.len(), exits.load(SeqCst), vm.nones.load(SeqCst),
             disk.lock().unwrap().requests, others.lock().unwrap(), pressure());
    if !uart.line.is_empty() {
        println!("unfinished line: {}", String::from_utf8_lossy(&uart.line));
    }
    assert!(done.is_some(), "init did not get to its end");
    let want = if end == "reboot" { End::Reset } else { End::Off };
    assert!(ends.iter().all(|&e| e == want), "not {want:?}");
    let said = |what: &str| uart.lines.iter().any(|l| l.1.starts_with("init: ") && l.1.contains(what));
    assert!(said(&format!("cpus={vcpus} ")), "not all vCPUs are online");
    if with_disk {
        use std::process::{Command, Stdio};
        let out = Command::new("shasum").args(["-a", "256"]).stdin(std::fs::File::open(dir.join("disk.img")).unwrap()).stdout(Stdio::piped()).output().unwrap();
        let hash = String::from_utf8_lossy(&out.stdout)[..64].to_string();
        println!("host: disk.img has sha256={hash}");
        assert!(said(&format!("sha256={hash}")), "the guest read something else");
    }
    println!("PASS");
}
