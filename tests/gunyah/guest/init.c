// /init of src/bin/linux.rs, c/boot.c and qemu.py: says what the kernel found, and ends the machine the way the command line asks
// (end=poweroff|reboot). Before that, with stress=SECONDS: writes, reads and compares on disks=N writable disks at once, and, with
// net=PORT, sends data to an echo server at 10.0.2.2:PORT and compares what comes back.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/time.h>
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

// The name of the disk with this serial number. The order of the names says nothing about the order on QEMU's command line.
static int find_disk(const char *serial, char *name)
{
  for (int i = 0; i < 500; i++, usleep(10000)) {
    for (char c = 'a'; c < 'i'; c++) {
      char path[64], is[32] = "";
      snprintf(path, sizeof path, "/sys/class/block/vd%c/serial", c);
      FILE *f = fopen(path, "r");
      if (!f) continue;
      if (!fgets(is, sizeof is, f)) is[0] = 0;
      fclose(f);
      is[strcspn(is, "\n")] = 0;
      if (!strcmp(is, serial)) { sprintf(name, "vd%c", c); return 0; }
    }
  }
  printf("init: no disk %s\n", serial);
  return -1;
}

static int open_disk(const char *name, int flags)
{
  char path[64];
  int fd = -1;
  for (int i = 0; fd < 0 && i < 500; i++) {
    unsigned major, minor;
    snprintf(path, sizeof path, "/sys/class/block/%s/dev", name);
    FILE *f = fopen(path, "r");   // this kernel has no devtmpfs
    snprintf(path, sizeof path, "/dev/%s", name);
    if (f && fscanf(f, "%u:%u", &major, &minor) == 2) mknod(path, S_IFBLK | 0600, makedev(major, minor));
    if (f) fclose(f);
    fd = open(path, flags | O_CLOEXEC);
    if (fd < 0) usleep(10000);
  }
  if (fd < 0) printf("init: no /dev/%s: %m\n", name);
  return fd;
}

static void hash_disk(const char *name, const char *label)
{
  char path[64], hex[65];
  int fd = open_disk(name, O_RDONLY);
  if (fd < 0) return;
  off_t size = lseek(fd, 0, SEEK_END);
  uint8_t *data = malloc(size);
  double from = now();
  off_t at = 0;
  for (ssize_t n; at < size && (n = pread(fd, data + at, size - at, at)) > 0; at += n) {}
  double spent = now() - from;
  sha256(data, at, hex);
  free(data);
  close(fd);
  printf("init: disk %s %lld of %lld bytes in %.1f ms, sha256=%s\n", label, (long long)at, (long long)size, spent, hex);
  snprintf(path, sizeof path, "/sys/class/block/%s/ro", name);
  show(path, 0);
}

// Stress. Each writer has its part of a disk and knows what every block must hold.

enum { WRITERS = 4, BLOCK = 4096, MOST = 16, CHUNK = 65536 };
static double until;

typedef struct {
  const char *name;   // of the disk; or 0: a connection
  int id, port;
  pthread_t thread;
  uint64_t ops, bytes, errors;
  double slowest;
} Job;

static uint64_t next(uint64_t *s)
{
  *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17;
  return *s;
}

static void fill(uint8_t *data, size_t size, uint64_t seed)
{
  uint64_t s = seed * 0x9e3779b97f4a7c15 | 1, *w = (uint64_t *)data;
  for (size_t i = 0; i < size / 8; i++) w[i] = next(&s);
}

static void done(Job *j, double from, size_t bytes)
{
  double t = now() - from;
  if (t > j->slowest) j->slowest = t;
  j->ops++;
  j->bytes += bytes;
}

static void *disk_job(void *arg)
{
  Job *j = arg;
  uint8_t *data, *want = malloc(MOST * BLOCK);
  int fd = open_disk(j->name, O_RDWR | O_DIRECT);
  if (fd < 0 || posix_memalign((void **)&data, BLOCK, MOST * BLOCK)) { j->errors++; return 0; }
  const uint64_t blocks = lseek(fd, 0, SEEK_END) / BLOCK / WRITERS, first = blocks * j->id;
  uint32_t *version = calloc(blocks, sizeof *version);
  uint64_t s = (j->id + 1) * 0x123456789abcdefull + j->name[2];
#define SEED(b) ((uint64_t)j->name[2] << 56 | (first + (b)) << 24 | version[b])
  // first write everything, then random writes and reads, last read everything
  for (uint64_t pass = 0, at = 0; pass < 3;) {
    uint64_t b, n;
    int write;
    if (pass == 1) {
      if (now() >= until) { pass = 2; at = 0; fsync(fd); continue; }
      n = 1 + next(&s) % MOST;
      b = next(&s) % (blocks - n);
      write = next(&s) % 10 < 6;
    } else {
      if (at >= blocks) { pass++; at = 0; continue; }
      b = at;
      n = blocks - b < MOST ? blocks - b : MOST;
      at += n;
      write = pass == 0;
    }
    for (uint64_t i = 0; i < n; i++) {
      if (write) version[b + i]++;
      fill((write ? data : want) + i * BLOCK, BLOCK, SEED(b + i));
    }
    double from = now();
    const size_t size = n * BLOCK;
    ssize_t rc = write ? pwrite(fd, data, size, (first + b) * BLOCK) : pread(fd, data, size, (first + b) * BLOCK);
    done(j, from, size);
    if (rc != (ssize_t)size || (!write && memcmp(data, want, size))) {
      if (!j->errors++) printf("init: %s: %s of %llu blocks at %llu: %s\n", j->name, write ? "write" : "read", (unsigned long long)n,
                               (unsigned long long)(first + b), rc == (ssize_t)size ? "wrong data" : strerror(errno));
      if (rc != (ssize_t)size) break;
    }
  }
  fsync(fd);
  close(fd);
  return 0;
}

static int network(void)
{
  struct ifreq r = {0};
  struct sockaddr_in *a = (struct sockaddr_in *)&r.ifr_addr;
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), rc = -1;
  strcpy(r.ifr_name, "eth0");
  for (int i = 0; rc && i < 500; i++) if ((rc = ioctl(fd, SIOCGIFFLAGS, &r))) usleep(10000);
  short flags = r.ifr_flags;
  a->sin_family = AF_INET;
  a->sin_addr.s_addr = inet_addr("10.0.2.15");
  rc = rc || ioctl(fd, SIOCSIFADDR, &r);
  a->sin_addr.s_addr = inet_addr("255.255.255.0");
  rc = rc || ioctl(fd, SIOCSIFNETMASK, &r);
  r.ifr_flags = flags | IFF_UP | IFF_RUNNING;
  rc = rc || ioctl(fd, SIOCSIFFLAGS, &r);
  if (rc) printf("init: eth0: %m\n");
  close(fd);
  return rc;
}

static void *net_job(void *arg)
{
  Job *j = arg;
  uint8_t *out = malloc(CHUNK), *in = malloc(CHUNK);
  struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(j->port), .sin_addr.s_addr = inet_addr("10.0.2.2")};
  struct timeval limit = {30, 0};
  int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
  if (connect(fd, (struct sockaddr *)&to, sizeof to)) { printf("init: connect: %m\n"); j->errors++; return 0; }
  uint64_t s = j->id + 77;
  while (now() < until) {
    const size_t size = (1 + next(&s) % (CHUNK / 8)) * 8;
    fill(out, size, next(&s));
    double from = now();
    size_t at = 0;
    ssize_t n = 0;
    for (; at < size && (n = send(fd, out + at, size - at, MSG_NOSIGNAL)) > 0; at += n) {}
    for (at = n > 0 ? 0 : size + 1; at < size && (n = recv(fd, in + at, size - at, 0)) > 0; at += n) {}
    done(j, from, size);
    if (at != size || memcmp(in, out, size)) {
      printf("init: connection %d: %s\n", j->id, at == size ? "wrong data" : n ? strerror(errno) : "closed");
      j->errors++;
      break;
    }
  }
  close(fd);
  return 0;
}

static void stress(int seconds, int disks, int port)
{
  static Job jobs[64];
  static char names[8][8];
  int n = 0;
  for (int d = 0; d < disks && d < 8; d++) {
    char serial[8];
    snprintf(serial, sizeof serial, "w%d", d);
    if (find_disk(serial, names[d])) strcpy(names[d], "none");
    for (int i = 0; i < WRITERS; i++) jobs[n++] = (Job){.name = names[d], .id = i};
  }
  if (port && !network()) for (int i = 0; i < 2; i++) jobs[n++] = (Job){.id = i, .port = port};
  printf("init: stress begins, %d threads\n", n);
  const double from = now();
  until = from + seconds * 1e3;
  for (int i = 0; i < n; i++) pthread_create(&jobs[i].thread, 0, jobs[i].name ? disk_job : net_job, &jobs[i]);
  for (int i = 0; i < n; i++) pthread_join(jobs[i].thread, 0);
  uint64_t errors = port && n == disks * WRITERS;
  for (int i = 0; i < n;) {
    Job t = jobs[i];
    int k = i + 1;
    for (; k < n && jobs[k].name == t.name; k++) {
      t.ops += jobs[k].ops; t.bytes += jobs[k].bytes; t.errors += jobs[k].errors;
      if (jobs[k].slowest > t.slowest) t.slowest = jobs[k].slowest;
    }
    printf("init: stress %s: %llu requests, %llu MiB, slowest %.1f ms, errors=%llu\n", t.name ? t.name : "net", (unsigned long long)t.ops,
           (unsigned long long)(t.bytes >> 20), t.slowest, (unsigned long long)t.errors);
    errors += t.errors;
    i = k;
  }
  printf("init: stress ends after %.1f s, errors=%llu\n", (now() - from) / 1e3, (unsigned long long)errors);
  for (int d = 0; d < disks && d < 8; d++) {
    char label[8];
    snprintf(label, sizeof label, "w%d", d);
    hash_disk(names[d], label);
  }
}

static int number(const char *line, const char *key)
{
  const char *at = strstr(line, key);
  return at ? atoi(at + strlen(key)) : 0;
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
  char line[2048] = "";
  int fd = open("/proc/cmdline", O_RDONLY);
  if (fd >= 0 && read(fd, line, sizeof line - 1) < 0) line[0] = 0;
  static const char *const modules[] = {"virtio_mmio", "virtio_blk", "virtio_pci_legacy_dev", "virtio_pci_modern_dev", "virtio_pci",
                                        "failover", "net_failover", "virtio_net"};
  for (unsigned i = 0; i < sizeof modules / sizeof *modules; i++) {
    char path[64];
    snprintf(path, sizeof path, "/%s.ko", modules[i]);
    load(path);
  }
  if (!access("/virtio_blk.ko", F_OK)) {
    char name[8] = "vda";
    if (!strstr(line, "disks=") || !find_disk("ro", name)) hash_disk(name, "ro");   // without disks= there is only this one
  }
  const int seconds = number(line, "stress=");
  if (seconds) stress(seconds, number(line, "disks="), number(line, "net="));
  show("/proc/interrupts", 0);

  int again = strstr(line, "end=reboot") != 0;
  printf("init: done, %s\n", again ? "reboot" : "poweroff");
  fflush(stdout);
  usleep(50000);
  reboot(again ? RB_AUTOBOOT : RB_POWER_OFF);
  printf("init: reboot: %m\n");
  for (;;) pause();
}
