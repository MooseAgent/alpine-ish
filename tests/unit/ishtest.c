/* Checks for the iSH syscall fixups in patched musl. Prints one line per check. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <linux/futex.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <stdint.h>
#ifndef CLOSE_RANGE_CLOEXEC
#define CLOSE_RANGE_CLOEXEC 4
#endif

static int fails;
#define CHECK(name, cond) do { int ok_ = (cond); if (!ok_) fails++; \
	printf("%-44s %s (errno %d %s)\n", name, ok_ ? "ok" : "FAIL", errno, strerror(errno)); errno = 0; } while (0)

static double now(clockid_t c) { struct timespec t; clock_gettime(c, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static volatile int fword;
static __thread volatile short tls16[4];
static volatile sig_atomic_t alrm;
static void on_alrm(int s) { alrm = s; }
static void *waker(void *p) {
	(void)p; usleep(100000); fword = 1;
	syscall(SYS_futex, &fword, FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG, 1, 0, 0, FUTEX_BITSET_MATCH_ANY);
	return 0;
}
static void *sleeper(void *p) {
	(void)p; struct timespec t = { 30, 0 };
	clock_nanosleep(CLOCK_MONOTONIC, 0, &t, 0);
	return (void *)1;
}

int main(void) {
	setvbuf(stdout, 0, _IONBF, 0);
	struct timespec t, abs;
	double a, b;
	long r;

	t = (struct timespec){ 0, 50000000 };
	a = now(CLOCK_MONOTONIC);
	r = clock_nanosleep(CLOCK_MONOTONIC, 0, &t, 0);
	b = now(CLOCK_MONOTONIC);
	errno = r;
	CHECK("clock_nanosleep MONOTONIC 50ms", r == 0 && b - a >= 0.045);

	clock_gettime(CLOCK_MONOTONIC, &abs);
	abs.tv_nsec += 50000000; if (abs.tv_nsec >= 1000000000) abs.tv_sec++, abs.tv_nsec -= 1000000000;
	r = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &abs, 0);
	errno = r;
	CHECK("clock_nanosleep MONOTONIC ABSTIME", r == 0 && now(CLOCK_MONOTONIC) >= abs.tv_sec + abs.tv_nsec / 1e9);

	t = (struct timespec){ 0, 20000000 };
	CHECK("nanosleep 20ms", nanosleep(&t, 0) == 0);

	CHECK("clock_gettime BOOTTIME", clock_gettime(CLOCK_BOOTTIME, &t) == 0 && t.tv_sec >= 0);
	CHECK("clock_gettime MONOTONIC_RAW", clock_gettime(CLOCK_MONOTONIC_RAW, &t) == 0);
	CHECK("clock_gettime MONOTONIC_COARSE", clock_gettime(CLOCK_MONOTONIC_COARSE, &t) == 0);
	CHECK("clock_gettime THREAD_CPUTIME_ID", clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0);
	CHECK("clock_getres BOOTTIME", clock_getres(CLOCK_BOOTTIME, &t) == 0);

	/* FUTEX_WAIT_BITSET with an absolute MONOTONIC timeout, as Rust std uses */
	clock_gettime(CLOCK_MONOTONIC, &abs);
	abs.tv_nsec += 100000000; if (abs.tv_nsec >= 1000000000) abs.tv_sec++, abs.tv_nsec -= 1000000000;
	{
		struct { long s, ns; } abs32 = { abs.tv_sec, abs.tv_nsec };
		a = now(CLOCK_MONOTONIC);
		r = syscall(SYS_futex, &fword, FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG, 0, &abs32, 0, FUTEX_BITSET_MATCH_ANY);
		b = now(CLOCK_MONOTONIC);
		CHECK("futex WAIT_BITSET timeout", r == -1 && errno == ETIMEDOUT && b - a >= 0.09);
	}
	{
		pthread_t th;
		fword = 0;
		pthread_create(&th, 0, waker, 0);
		while (!fword) {
			r = syscall(SYS_futex, &fword, FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG, 0, 0, 0, FUTEX_BITSET_MATCH_ANY);
			if (r == -1 && errno != EAGAIN && errno != EINTR) break;
		}
		pthread_join(th, 0);
		CHECK("futex WAIT_BITSET woken by WAKE_BITSET", fword == 1);
	}
	{
		long long rel64[2] = { 0, 50000000 };
		fword = 0;
		r = syscall(SYS_futex_time64, &fword, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 0, rel64, 0, 0);
		CHECK("futex_time64 WAIT relative timeout", r == -1 && errno == ETIMEDOUT);
	}
	{
		int w1 = 0, w2 = 5;
		r = syscall(SYS_futex, &w1, FUTEX_CMP_REQUEUE | FUTEX_PRIVATE_FLAG, 1, 1, &w2, 0);
		CHECK("futex CMP_REQUEUE (match)", r == 0);
		r = syscall(SYS_futex, &w1, FUTEX_CMP_REQUEUE | FUTEX_PRIVATE_FLAG, 1, 1, &w2, 7);
		CHECK("futex CMP_REQUEUE (mismatch -> EAGAIN)", r == -1 && errno == EAGAIN);
		r = syscall(SYS_futex, &w1, FUTEX_WAKE_OP | FUTEX_PRIVATE_FLAG, 1, 1, &w2,
		            FUTEX_OP(FUTEX_OP_ADD, 3, FUTEX_OP_CMP_EQ, 5));
		CHECK("futex WAKE_OP ADD 3 on 5 -> 8", r == 0 && w2 == 8);
	}

	{
		timer_t tm; int i;
		struct itimerspec its = { { 0, 0 }, { 0, 50000000 } };
		signal(SIGALRM, on_alrm);
		r = timer_create(CLOCK_REALTIME, 0, &tm);
		CHECK("timer_create(NULL sigevent)", r == 0);
		if (!r) {
			timer_settime(tm, 0, &its, 0);
			for (i = 0; i < 40 && !alrm; i++) usleep(50000);
			CHECK("  ... SIGALRM delivered", alrm == SIGALRM);
			timer_delete(tm);
		}
		struct sigevent sev = { .sigev_notify = SIGEV_SIGNAL, .sigev_signo = SIGALRM };
		r = timer_create(CLOCK_BOOTTIME, &sev, &tm);
		CHECK("timer_create(CLOCK_BOOTTIME, SIGEV_SIGNAL)", r == 0);
		if (!r) {
			alrm = 0;
			timer_settime(tm, 0, &its, 0);
			for (i = 0; i < 40 && !alrm; i++) usleep(50000);
			CHECK("  ... SIGALRM delivered", alrm == SIGALRM);
			timer_delete(tm);
		}
	}

	r = timerfd_create(CLOCK_BOOTTIME, TFD_CLOEXEC);
	CHECK("timerfd_create(CLOCK_BOOTTIME)", r >= 0);
	if (r >= 0) close(r);

	CHECK("prctl(PR_SET_DUMPABLE, 0)", prctl(PR_SET_DUMPABLE, 0) == 0);
	CHECK("prctl(PR_GET_DUMPABLE)", prctl(PR_GET_DUMPABLE) >= 0);

	{
		int f1 = open("/etc/passwd", O_RDONLY), f2 = dup(f1), f3 = dup(f1);
		r = syscall(SYS_close_range, f2, ~0U, CLOSE_RANGE_CLOEXEC);
		CHECK("close_range CLOEXEC", r == 0 && (fcntl(f3, F_GETFD) & FD_CLOEXEC));
		r = syscall(SYS_close_range, f2, ~0U, 0);
		CHECK("close_range close", r == 0 && fcntl(f2, F_GETFD) == -1 && fcntl(f3, F_GETFD) == -1 && fcntl(f1, F_GETFD) >= 0);
		close(f1);
	}
	CHECK("faccessat2(flags=0)", syscall(SYS_faccessat2, AT_FDCWD, "/etc/passwd", R_OK, 0) == 0);
	CHECK("faccessat(AT_EACCESS) via libc", faccessat(AT_FDCWD, "/etc/passwd", R_OK, AT_EACCESS) == 0);

	{
		pthread_t th; void *res = 0;
		pthread_create(&th, 0, sleeper, 0);
		usleep(100000);
		a = now(CLOCK_MONOTONIC);
		pthread_cancel(th);
		pthread_join(th, &res);
		b = now(CLOCK_MONOTONIC);
		CHECK("pthread_cancel in clock_nanosleep", res == PTHREAD_CANCELED && b - a < 2);
	}


	{
		int sv[2];
		CHECK("socketpair(AF_UNIX, SOCK_SEQPACKET)", socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) == 0);
		if (sv[0] >= 0) { char c = 0; write(sv[0], "x", 1); read(sv[1], &c, 1); close(sv[0]);
			CHECK("  ... data and EOF", c == 'x' && read(sv[1], &c, 1) == 0); close(sv[1]); }
	}
	{
		char *m = mmap(0, 1 << 16, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		memset(m, 0xab, 1 << 16);
		madvise(m + 4096, 8192, MADV_DONTNEED);
		CHECK("madvise(MADV_DONTNEED) zero-fills", m[4096] == 0 && m[4096 + 8191] == 0 && m[0] == (char)0xab && m[12288] == (char)0xab);
		munmap(m, 1 << 16);
	}
	{
		static float v[4] __attribute__((aligned(16))) = { 1, -2, 3, -4 }, w[4] __attribute__((aligned(16))) = { 2, 2, 2, 2 };
		int mask; float q[4];
		__asm__ volatile("movaps %2, %%xmm1\n\tmovmskps %%xmm1, %0\n\tmovaps %3, %%xmm2\n\tdivps %%xmm2, %%xmm1\n\tmovups %%xmm1, %1"
			: "=r"(mask), "=m"(q) : "m"(v), "m"(w) : "xmm1", "xmm2");
		CHECK("SSE movmskps/divps (emulated)", mask == 10 && q[0] == 0.5f && q[3] == -2.0f);
	}
	{
		/* 65 66 89 05: mov %ax, %gs:tls16 with the gs prefix first */
		for (int i = 0; i < 100; i++)
			__asm__ volatile(".byte 0x65, 0x66, 0x89, 0x05\n\t.long tls16@ntpoff" :: "a"(i) : "memory");
		CHECK("gs prefix before 0x66 (TLS store)", tls16[0] == 99);
	}
	printf("%d failure(s)\n", fails);
	return fails != 0;
}
