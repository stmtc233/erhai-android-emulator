// The guest of src/bin/irq.rs. Device accesses are single loads and stores without writeback: the hypervisor emulates no others.
#include "shared.h"
#define S ((volatile struct shared *)0x80200000)
#define PORT 0x0a000000ul

static inline void w32(u64 a, u32 v) { asm volatile("str %w0, [%1]" : : "r"(v), "r"(a) : "memory"); }
static inline u32 r32(u64 a) { u32 v; asm volatile("ldr %w0, [%1]" : "=r"(v) : "r"(a) : "memory"); return v; }
static inline void w64(u64 a, u64 v) { asm volatile("str %0, [%1]" : : "r"(v), "r"(a) : "memory"); }
static inline u64 r64(u64 a) { u64 v; asm volatile("ldr %0, [%1]" : "=r"(v) : "r"(a) : "memory"); return v; }
#define sysw(reg, v) asm volatile("msr " reg ", %0\n isb" : : "r"((u64)(v)) : "memory")
#define barrier() asm volatile("dsb sy\n isb" : : : "memory")
#define add(p, n) __atomic_fetch_add((u64 *)(p), (n), __ATOMIC_SEQ_CST)
#define get(p) __atomic_load_n((u64 *)(p), __ATOMIC_SEQ_CST)
#define set(p, v) __atomic_store_n((u64 *)(p), (v), __ATOMIC_SEQ_CST)
static inline void irq_on(void) { asm volatile("msr daifclr, #2\n isb" : : : "memory"); }
static inline void irq_off(void) { asm volatile("msr daifset, #2\n isb" : : : "memory"); }

static u64 psci(u64 f, u64 a, u64 b, u64 c)
{
  register u64 x0 asm("x0") = f, x1 asm("x1") = a, x2 asm("x2") = b, x3 asm("x3") = c;
#define CLOBBERS "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory"
  if (S->hvc) asm volatile("hvc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : : CLOBBERS);
  else asm volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : : CLOBBERS);
  return x0;
}

static void seen(u64 v)   // the highest, from any CPU
{
  u64 old = get(&S->seen);
  while (old < v && !__atomic_compare_exchange_n((u64 *)&S->seen, &old, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {}
}

// Four level lines at INTIDs 35..38 with four devices each. Even devices clear their status when it is read (virtio's ISR), odd ones
// with a write (goldfish and others).
static void intx(u64 line)
{
  u64 found = 0;
  for (u64 d = line * 4; d < line * 4 + 4; d++) {
    if (!r32(PORT + 0x1000 + d * 16)) continue;
    if (d & 1) w32(PORT + 0x1008 + d * 16, 1);
    set(&S->dev_handled[d], get(&S->dev_posted[d]));
    found++;
  }
  add(&S->passes, 1);
  if (!found) add(&S->empty, 1);
}

void guest_irq(void)
{
  u64 iar, id;
  asm volatile("mrs %0, S3_0_C12_C12_0" : "=r"(iar));
  barrier();
  if (iar >= 1020) return;
  asm volatile("mrs %0, mpidr_el1" : "=r"(id));
  if (S->mode == 2 && iar >= 35 && iar < 39) intx(iar - 35);   // the others only wake the guest at the end
  else if (iar == 32) seen(get(&S->posted));
  add(&S->taken[iar], 1);
  add(&S->on_cpu[id & 7], 1);
  if (get(&S->hold)) {
    set(&S->hold, 0);
    add(&S->held, 1);
    while (!get(&S->release)) {}
    set(&S->release, 0);
  }
  asm volatile("dsb sy\n msr S3_0_C12_C12_1, %0\n isb" : : "r"(iar) : "memory");
}

static void gic(u64 id)
{
  u64 d = S->dist, r = S->redist + (id << 17);
  if (!id) {
    w32(d, 0x13);   // group 1, affinity routing
    for (u64 i = 32; i < 128; i += 32) w32(d + 0x80 + i / 8, ~0u);
    for (u64 i = 32; i < 128; i += 4) w32(d + 0x400 + i, 0xa0a0a0a0);
    for (u64 i = 32; i < 128; i += 16) w32(d + 0xc00 + i / 4, 0xaaaaaaaa);   // edges
    for (u64 i = 32; i < 128; i++) w64(d + 0x6000 + i * 8, S->mode == 2 ? (i - 35) % 4 % S->vcpus : 0);
    for (u64 i = 32; i < 32 + S->irqs; i++) w32(d + 0x100 + i / 32 * 4, 1u << i % 32);
  }
  w32(r + 0x14, 0);
  while (r32(r + 0x14) & 4) {}
  sysw("S3_0_C12_C12_5", 1);
  sysw("S3_0_C4_C6_0", 0xf0);
  sysw("S3_0_C12_C12_7", 1);
}

static void end(void)
{
  switch (S->action) {
  case 0: psci(0x84000008, 0, 0, 0); break;                            // SYSTEM_OFF
  case 1: psci(0x84000009, 0, 0, 0); break;                            // SYSTEM_RESET
  case 2: *(volatile u32 *)0x70000000ul; break;                        // above the MMIO, nothing there
  case 3: asm volatile("ldr w1, [%0], #4" : : "r"(PORT) : "x1"); break; // an access nobody can emulate
  case 4: psci(0xc4000012, 0, 0, 0); break;                            // SYSTEM_RESET2, architectural warm reset
  case 5: ((void (*)(void))0x70000000ul)(); break;                     // runs away
  }
  for (;;) asm volatile("wfi");
}

void guest_main(u64 id)
{
  gic(id);
  if (!id) {
    S->psci_version = psci(0x84000000, 0, 0, 0);
    for (u64 i = 1; i < S->vcpus; i++) S->cpu_on |= psci(0xc4000003, i, 0x80010000, 0);
  }
  add(&S->ready, 1);

  if (S->mode == 1) {   // commands, interrupts on unless one says otherwise
    irq_on();
    for (u64 last = 0; !get(&S->stop);) {
      u64 c = get(&S->cmd);
      if (c == last) continue;
      last = c;
      switch (S->cmd_arg) {
      case 0: irq_off(); break;
      case 1: irq_on(); break;
      case 2: w32(S->dist + 0x184, 1); while (r32(S->dist) >> 31) {} break;   // ICENABLER, until GICD_CTLR.RWP falls
      case 3: w32(S->dist + 0x104, 1); break;
      }
      barrier();
      set(&S->cmd_done, c);
    }
  } else if (S->mode == 3) {   // reads, each with its own answer, from every vCPU
    for (u64 n = 1; !get(&S->stop); n++) {
      if (r64(PORT + 0x100 + id * 8) != (n << 3 | id) * 0x9e3779b97f4a7c15ul) add(&S->echo_errors, 1);
      add(&S->echoes, 1);
    }
  } else if (S->mode == 4 && !id) {   // moves the doorbell around while it rings
    irq_on();
    for (u64 n = 0; !get(&S->stop); n++) {
      w64(S->dist + 0x6100, n % S->vcpus);
      S->routes = n;
      for (volatile u32 i = 0; i < (n * 37) % 200; i++) {}
    }
  } else {
    while (!get(&S->stop)) {
      irq_off();
      if (!get(&S->stop)) asm volatile("dsb sy\n wfi");
      irq_on();
    }
  }
  irq_off();
  if (!id) {
    while (get(&S->stop) < 2) {}
    end();
  }
  psci(0x84000002, 0, 0, 0);   // CPU_OFF
}
