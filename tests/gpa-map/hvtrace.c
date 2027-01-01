// Logs every Hypervisor.framework stage-2 map/unmap/protect call of the process it is injected into.
// Observation only: each call is forwarded unchanged.
#include <Hypervisor/Hypervisor.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

static int fd = -1;

__attribute__((constructor)) static void start(void) {
    const char *dir = getenv("HVTRACE_DIR");
    char path[PATH_MAX];
    if (!dir) return;
    snprintf(path, sizeof path, "%s/hvtrace.%s.%d.log", dir, getprogname(), getpid());
    fd = open(path, O_CREAT | O_WRONLY | O_APPEND, 0644);
}

static void record(const char *op, void *hva, uint64_t gpa, size_t size, uint64_t flags, int ret) {
    if (fd < 0) return;
    char line[2048];
    struct timeval now;
    gettimeofday(&now, NULL);
    int n = snprintf(line, sizeof line, "%ld.%06d %s gpa=0x%llx size=0x%zx flags=%llu hva=%p ret=0x%x from=",
                     (long)now.tv_sec, (int)now.tv_usec, op, gpa, size, flags, hva, ret);
    void *stack[14];
    int depth = backtrace(stack, 14);
    for (int i = 2; i < depth && n < (int)sizeof line - 200; i++) {
        Dl_info info;
        if (!dladdr(stack[i], &info) || !info.dli_fname) continue;
        const char *base = strrchr(info.dli_fname, '/');
        n += snprintf(line + n, 200, "%s+0x%lx,", base ? base + 1 : info.dli_fname,
                      (unsigned long)((char *)stack[i] - (char *)info.dli_fbase));
        if (n > (int)sizeof line - 2) n = sizeof line - 2;
    }
    line[n++] = '\n';
    write(fd, line, n);
}

static hv_return_t map(void *hva, hv_ipa_t gpa, size_t size, hv_memory_flags_t flags) {
    hv_return_t ret = hv_vm_map(hva, gpa, size, flags);
    record("map", hva, gpa, size, flags, ret);
    return ret;
}
static hv_return_t unmap(hv_ipa_t gpa, size_t size) {
    hv_return_t ret = hv_vm_unmap(gpa, size);
    record("unmap", NULL, gpa, size, 0, ret);
    return ret;
}
static hv_return_t protect(hv_ipa_t gpa, size_t size, hv_memory_flags_t flags) {
    hv_return_t ret = hv_vm_protect(gpa, size, flags);
    record("protect", NULL, gpa, size, flags, ret);
    return ret;
}

#define INTERPOSE(n, o) \
    __attribute__((used, section("__DATA,__interpose"))) static const void *i_##n[2] = {(void *)n, (void *)o}
INTERPOSE(map, hv_vm_map);
INTERPOSE(unmap, hv_vm_unmap);
INTERPOSE(protect, hv_vm_protect);
