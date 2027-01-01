// /init of src/bin/linux.rs: says what the kernel found, and ends the machine the way the command line asks (end=poweroff|reboot).
#define _GNU_SOURCE
#include <fcntl.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

static double now(void)
{
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static void show(const char *path, const char *only)
{
  char line[512];
  FILE *f = fopen(path, "r");
  if (!f) { printf("init: no %s\n", path); return; }
  while (fgets(line, sizeof line, f))
    if (!only || strstr(line, only)) printf("init: %s%s", strstr(path, "/ro") ? "read-only: " : "", line);
  fclose(f);
}

static uint32_t ror(uint32_t v, int n) { return v >> n | v << (32 - n); }

static void sha256(const uint8_t *data, size_t size, char *hex)   // size: a multiple of 64
{
  static uint32_t k[64], h[8];
  for (uint32_t n = 2, i = 0; i < 64; n++) {   // the fractions of the roots of the first primes
    int prime = 1;
    for (uint32_t q = 2; q * q <= n; q++) if (n % q == 0) prime = 0;
    if (!prime) continue;
    for (int cube = 0; cube < 2; cube++) {
      if (!cube && i >= 8) continue;
      // the largest x with x^2 or x^3 <= n * 2^64 or n * 2^96, by bits
      unsigned __int128 x = 0;
      for (int b = 35; b >= 0; b--) {
        unsigned __int128 y = x | (unsigned __int128)1 << b;
        if (cube ? y * y * y <= (unsigned __int128)n << 96 : y * y <= (unsigned __int128)n << 64) x = y;
      }
      if (cube) k[i] = (uint32_t)x; else h[i] = (uint32_t)x;
    }
    i++;
  }
  uint8_t last[64] = {0x80};
  for (int i = 0; i < 8; i++) last[56 + i] = (uint8_t)((uint64_t)size * 8 >> (56 - 8 * i));
  for (size_t at = 0; at <= size; at += 64) {
    const uint8_t *b = at < size ? data + at : last;
    uint32_t w[64], s[8];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)b[4 * i] << 24 | b[4 * i + 1] << 16 | b[4 * i + 2] << 8 | b[4 * i + 3];
    for (int i = 16; i < 64; i++)
      w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(s, h, sizeof s);
    for (int i = 0; i < 64; i++) {
      uint32_t a = s[7] + (ror(s[4], 6) ^ ror(s[4], 11) ^ ror(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
      uint32_t c = (ror(s[0], 2) ^ ror(s[0], 13) ^ ror(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
      memmove(s + 1, s, 28);
      s[4] += a;
      s[0] = a + c;
    }
    for (int i = 0; i < 8; i++) h[i] += s[i];
  }
  for (int i = 0; i < 8; i++) sprintf(hex + 8 * i, "%08x", h[i]);
}

static void load(const char *path)
{
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  long rc = syscall(SYS_finit_module, fd, "", 0);
  if (rc) printf("init: %s: %m\n", path); else printf("init: loaded %s\n", path);
  close(fd);
}

static void disk(void)
{
  int fd = -1;
  for (int i = 0; fd < 0 && i < 200; i++) {
    unsigned major, minor;
    FILE *f = fopen("/sys/class/block/vda/dev", "r");   // this kernel has no devtmpfs
    if (f && fscanf(f, "%u:%u", &major, &minor) == 2) mknod("/dev/vda", S_IFBLK | 0600, makedev(major, minor));
    if (f) fclose(f);
    fd = open("/dev/vda", O_RDONLY | O_CLOEXEC);
    if (fd < 0) usleep(10000);
  }
  if (fd < 0) { printf("init: no /dev/vda\n"); return; }
  off_t size = lseek(fd, 0, SEEK_END);
  uint8_t *data = malloc(size);
  double from = now();
  off_t at = 0;
  for (ssize_t n; at < size && (n = pread(fd, data + at, size - at, at)) > 0; at += n) {}
  double spent = now() - from;
  char hex[65];
  sha256(data, at, hex);
  printf("init: disk %lld of %lld bytes in %.1f ms, sha256=%s\n", (long long)at, (long long)size, spent, hex);
  show("/sys/class/block/vda/ro", 0);
}

int main(void)
{
  mkdir("/proc", 0755); mkdir("/sys", 0755);
  mount("proc", "/proc", "proc", 0, 0);
  mount("sysfs", "/sys", "sysfs", 0, 0);
  int console = open("/dev/console", O_RDWR);
  if (console >= 0) { dup2(console, 0); dup2(console, 1); dup2(console, 2); }
  setvbuf(stdout, 0, _IOLBF, 0);

  struct utsname u;
  uname(&u);
  printf("init: start %s %s %s %s\n", u.sysname, u.release, u.version, u.machine);
  long cpus = sysconf(_SC_NPROCESSORS_ONLN);
  printf("init: cpus=%ld pagesize=%ld\n", cpus, sysconf(_SC_PAGESIZE));
  for (long i = 0; i < cpus; i++) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(i, &set);
    if (sched_setaffinity(0, sizeof set, &set)) printf("init: cpu %ld: %m\n", i);
    double from = now();
    while (now() - from < 20) {}
    usleep(1000);
    if (sched_getcpu() != i) printf("init: on cpu %d, not %ld\n", sched_getcpu(), i);
  }
  cpu_set_t all;
  memset(&all, 0xff, sizeof all);
  sched_setaffinity(0, sizeof all, &all);
  show("/proc/meminfo", "MemTotal");
  double least = 1e9, most = 0;
  for (int i = 0; i < 20; i++) {
    double from = now();
    usleep(20000);
    double t = now() - from;
    if (t < least) least = t;
    if (t > most) most = t;
  }
  printf("init: 20 sleeps of 20 ms: min %.2f max %.2f ms\n", least, most);
  load("/virtio_mmio.ko");
  load("/virtio_blk.ko");
  if (!access("/virtio_blk.ko", F_OK)) disk();
  show("/proc/interrupts", 0);

  char line[2048] = "";
  int fd = open("/proc/cmdline", O_RDONLY);
  if (fd >= 0 && read(fd, line, sizeof line - 1) < 0) line[0] = 0;
  int again = strstr(line, "end=reboot") != 0;
  printf("init: done, %s\n", again ? "reboot" : "poweroff");
  fflush(stdout);
  usleep(50000);
  reboot(again ? RB_AUTOBOOT : RB_POWER_OFF);
  printf("init: reboot: %m\n");
  for (;;) pause();
}
