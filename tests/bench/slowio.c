// LD_PRELOAD shim: pwrite() to files whose name contains "slow" is throttled to SLOWIO_BPS
// bytes/s (default 10 MB/s), to mimic a slow disk (USB stick, NAS) in benchmarks.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

static ssize_t (*real_pwrite)(int, const void*, size_t, off_t);

static int is_slow(int fd) {
    char link[64], path[4096];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, path, sizeof path - 1);
    if (n <= 0) return 0;
    path[n] = 0;
    const char* base = strrchr(path, '/');  /* the file name only, not its folders */
    return strstr(base ? base + 1 : path, "slow") != NULL;
}

ssize_t pwrite(int fd, const void* buf, size_t len, off_t off) {
    if (!real_pwrite) real_pwrite = dlsym(RTLD_NEXT, "pwrite");
    if (is_slow(fd)) {
        const char* bps = getenv("SLOWIO_BPS");
        double rate = bps ? atof(bps) : 10e6;
        double s = (double)len / rate;
        struct timespec ts = {(time_t)s, (long)((s - (time_t)s) * 1e9)};
        nanosleep(&ts, NULL);
    }
    return real_pwrite(fd, buf, len, off);
}
ssize_t pwrite64(int fd, const void* buf, size_t len, off_t off) __attribute__((alias("pwrite")));
