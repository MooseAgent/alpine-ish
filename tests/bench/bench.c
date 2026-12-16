/* Micro-benchmarks for the compat layer: ns per operation for the paths
 * the layer adds to every program. Run in iSH with and without the layer
 * (ISH_COMPAT has no effect once libc is patched; compare a patched and a
 * stock rootfs instead). Usage: bench [name...] */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e9 + t.tv_nsec;
}

#define RUN(name, n, ...) do { \
	if (want(name)) { double t0 = now(); for (long i = 0; i < (n); i++) { __VA_ARGS__; } \
	printf("%-22s %10.0f ns/op\n", name, (now() - t0) / (n)); fflush(stdout); } } while (0)

static int argc_; static char **argv_;
static int want(const char *n)
{
	if (argc_ < 2) return 1;
	for (int i = 1; i < argc_; i++) if (!strcmp(argv_[i], n)) return 1;
	return 0;
}

int main(int argc, char **argv)
{
	argc_ = argc; argv_ = argv;
	pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
	pthread_cond_t c = PTHREAD_COND_INITIALIZER;
	char buf[64];
	int fd[2];
	pipe(fd);
	RUN("getppid", 20000, getppid());
	RUN("clock_gettime", 20000, { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); });
	RUN("clock_boottime", 5000, { struct timespec t; clock_gettime(CLOCK_BOOTTIME, &t); });
	RUN("write+read pipe", 10000, { write(fd[1], "x", 1); read(fd[0], buf, 1); });
	RUN("nanosleep 0", 2000, { struct timespec z = { 0, 0 }; nanosleep(&z, 0); });
	RUN("cond_timedwait 0", 2000, { struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
		pthread_mutex_lock(&m); pthread_cond_timedwait(&c, &m, &t); pthread_mutex_unlock(&m); });
	RUN("pshufb (emulated)", 2000, { __asm__ volatile(".byte 0x66,0x0f,0x38,0x00,0xc1" ::: "xmm0"); });
	RUN("palignr (emulated)", 2000, { __asm__ volatile(".byte 0x66,0x0f,0x3a,0x0f,0xc1,0x04" ::: "xmm0"); });
	RUN("divps (emulated)", 2000, { __asm__ volatile(".byte 0x0f,0x5e,0xc1" ::: "xmm0"); });
	return 0;
}
