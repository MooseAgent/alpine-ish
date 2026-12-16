/* iSH compatibility fixups for i386 musl.
 *
 * iSH (https://ish.app) emulates a Linux 4.20-era i386 kernel and
 * leaves out or stubs a number of syscalls and syscall modes that
 * current software uses. Every syscall made through libc enters
 * __ish_vsyscall (installed as td->sysinfo); when the real call fails,
 * __ish_fix gets the error and may emulate the call using syscalls
 * iSH does implement. A successful call is never touched, so when iSH
 * gains a feature the fixup simply stops being reached.
 *
 * Only raw int $0x80 (__ish_raw) is used in here, so nothing recurses.
 */

#include <errno.h>
#include <stdint.h>
#include <limits.h>
#include <string.h>  /* the blob provides memchr/memmove/memcpy/memset (blob_extra.c) */
#define hidden __attribute__((visibility("hidden")))

hidden long __ish_raw(long, long, long, long, long, long, long);
hidden long __ish_fix(long, long, long, long, long, long, long, long);
hidden long __ish_sigaction(long, const void *, void *, long);
hidden long __ish_views(long, long, long, long, long, long, long, long);
hidden void __ish_jit_map(long, long, unsigned long, unsigned long, long);

/* Numbers handled here before any real call: those that failed with
 * ENOSYS (or raised SIGSYS) once and have an emulation here, and from the
 * start: rt_sigaction (174, see __ish_sigaction), madvise (219: iSH
 * returns 0 for MADV_DONTNEED without discarding anything, see
 * emu_dontneed), timer_create (259: iSH accepts SIGEV_SIGNAL but never
 * fires it), open and openat (5, 295: some /proc files, see
 * ish_views.c), mmap2, mprotect and munmap (192, 125, 91: writable and
 * executable memory, see ish_traps.c), futex and futex_time64 (240, 422:
 * see futex_wait), and statx and faccessat2 (383, 439: stubs in iSH that
 * fail with ENOSYS; musl tries statx before every stat). __ish_vsyscall and __ish_cp_pre skip the real call for these
 * and pass -ENOSYS. */
static int nnp;
hidden unsigned char __ish_skip[512] = { [5] = 1, [91] = 1, [125] = 1, [174] = 1, [192] = 1, [219] = 1,
                                        [240] = 1, [259] = 1, [295] = 1, [383] = 1, [422] = 1, [439] = 1 };

/* i386 syscall numbers (fixed ABI). */
#define NR_open                 5
#define NR_read                 3
#define NR_getpid               20
#define NR_write                4
#define NR_close                6
#define NR_fcntl64              221
#define NR_madvise              219
#define NR_rt_sigaction         174
#define NR_setsockopt           366
#define NR_mmap2                192
#define NR_mprotect             125
#define NR_munmap               91
#define NR_nanosleep            162
#define NR_prctl                172
#define NR_seccomp              354
#define NR_ugetrlimit           191
#define NR_futex                240
#define NR_gettid               224
#define NR_timer_create         259
#define NR_clock_gettime        265
#define NR_clock_getres         266
#define NR_clock_nanosleep      267
#define NR_fchmodat             306
#define NR_faccessat            307
#define NR_timerfd_create       322
#define NR_clock_gettime64      403
#define NR_clock_getres_time64  406
#define NR_clock_nanosleep_time64 407
#define NR_futex_time64         422
#define NR_close_range          436
#define NR_faccessat2           439
#define NR_fchmodat2            452
#define NR_socket               359
#define NR_socketpair           360
#define NR_getsockname          367
#define NR_recvmsg              372
#define NR_openat               295
#define NR_ioctl                54
#define NR_lseek                19
#define NR_llseek               140
#define NR_bind                 361
#define NR_connect              362
#define NR_getsockopt           365
#define NR_getpeername          368
#define NR_sendto               369
#define NR_sendmsg              370
#define NR_recvfrom             371
#define NR_shutdown             373

#define R(n,a,b,c,d,e,f) __ish_raw(n,(long)(a),(long)(b),(long)(c),(long)(d),(long)(e),(long)(f))

struct ts32 { long s, ns; };
struct ts64 { long long s, ns; };

/* iSH knows only REALTIME(_COARSE), MONOTONIC and PROCESS_CPUTIME.
 * Map the others to the nearest clock it has. BOOTTIME becomes
 * MONOTONIC, which stops counting while iOS suspends the app. */
static int map_clock(int clk)
{
	switch (clk) {
	case 3: return 2;            /* THREAD_CPUTIME -> PROCESS_CPUTIME (iSH's is per-thread anyway) */
	case 4:                      /* MONOTONIC_RAW */
	case 6:                      /* MONOTONIC_COARSE */
	case 7:                      /* BOOTTIME */
	case 9: return 1;            /* BOOTTIME_ALARM */
	case 5:                      /* REALTIME_COARSE */
	case 8: return 0;            /* REALTIME_ALARM */
	default: return -1;
	}
}

static long gettime32(int clk, struct ts32 *t)
{
	long r = R(NR_clock_gettime, clk, t, 0, 0, 0, 0);
	if (r == -EINVAL && map_clock(clk) >= 0)
		r = R(NR_clock_gettime, map_clock(clk), t, 0, 0, 0, 0);
	return r;
}

static int sleep_clock(int clk)
{
	if (clk == 0 || clk == 1) return clk;
	int m = map_clock(clk);
	return (m == 0 || m == 1) ? m : -1;
}

/* Relative sleep. rem may be 0. */
static long do_nanosleep(struct ts32 *req, struct ts32 *rem)
{
	return R(NR_nanosleep, req, rem, 0, 0, 0, 0);
}

static void ts_sub(struct ts32 *d, long long s, long ns, const struct ts32 *now)
{
	long long ds = s - now->s;
	long dns = ns - now->ns;
	if (dns < 0) { dns += 1000000000; ds--; }
	if (ds > INT_MAX) ds = INT_MAX, dns = 0;
	d->s = ds; d->ns = dns;
}

static long emu_clock_nanosleep(int clk, int flags, long long s, long ns,
                                struct ts32 *rem32, struct ts64 *rem64)
{
	struct ts32 req, now, rem = {0, 0};
	long r;
	if (ns < 0 || ns >= 1000000000 || s < 0) return -EINVAL;
	clk = sleep_clock(clk);
	if (clk < 0) return -EINVAL;
	if (flags & 1) { /* TIMER_ABSTIME: sleep until the clock passes the target */
		for (;;) {
			if ((r = gettime32(clk, &now))) return r;
			ts_sub(&req, s, ns, &now);
			if (req.s < 0 || (req.s == 0 && req.ns == 0)) return 0;
			r = do_nanosleep(&req, 0);
			if (r) return r;
		}
	}
	req.s = s > INT_MAX ? INT_MAX : s;
	req.ns = ns;
	r = do_nanosleep(&req, &rem);
	if (r == -EINTR) {
		if (rem32) *rem32 = rem;
		if (rem64) rem64->s = rem.s, rem64->ns = rem.ns;
	}
	return r;
}

/* futex: iSH implements WAIT, WAKE and REQUEUE only. */
#define FUTEX_WAIT          0
#define FUTEX_WAKE          1
#define FUTEX_REQUEUE       3
#define FUTEX_CMP_REQUEUE   4
#define FUTEX_WAKE_OP       5
#define FUTEX_WAIT_BITSET   9
#define FUTEX_WAKE_BITSET   10
#define FUTEX_PRIVATE       128
#define FUTEX_CLOCK_RT      256

static int wake_op_cmp(int old, int cmp, int arg)
{
	switch (cmp) {
	case 0: return old == arg;
	case 1: return old != arg;
	case 2: return old < arg;
	case 3: return old <= arg;
	case 4: return old > arg;
	case 5: return old >= arg;
	}
	return 0;
}

/* iSH keys futexes by process and address, so a wakeup from another
 * process never reaches a waiter on shared memory: Python's
 * multiprocessing (named semaphores) and process-shared pthread objects
 * hung. A shared wait (no FUTEX_PRIVATE) therefore lasts at most 10 ms
 * and then reports a wakeup, which every futex user must tolerate: it
 * checks the value again and waits again. */
static long futex_wait(volatile int *uaddr, int priv, int val, const struct ts32 *rel)
{
	if (priv) return R(NR_futex, uaddr, FUTEX_WAIT|priv, val, rel, 0, 0);
	struct ts32 cap = { 0, 10000000 };
	int capped = !rel || rel->s > 0 || rel->ns > cap.ns;
	long r = R(NR_futex, uaddr, FUTEX_WAIT, val, capped ? &cap : rel, 0, 0);
	return r == -ETIMEDOUT && capped ? 0 : r;
}

static long emu_futex(int is64, volatile int *uaddr, int op, int val, long t,
                      volatile int *uaddr2, int val3)
{
	int cmd = op & 127, priv = op & FUTEX_PRIVATE;
	struct ts32 rel, now;
	long long s; long ns;
	long r;

	switch (cmd) {
	case FUTEX_WAIT:
	case FUTEX_WAIT_BITSET:
		if (cmd == FUTEX_WAIT_BITSET && !val3) return -EINVAL;
		if (!t) return futex_wait(uaddr, priv, val, 0);
		if (is64) { s = ((struct ts64 *)t)->s; ns = ((struct ts64 *)t)->ns; }
		else { s = ((struct ts32 *)t)->s; ns = ((struct ts32 *)t)->ns; }
		if (ns < 0 || ns >= 1000000000 || s < 0) return -EINVAL;
		if (cmd == FUTEX_WAIT) {
			/* only reached for futex_time64 or a stray CLOCK_REALTIME flag */
			rel.s = s > INT_MAX ? INT_MAX : s; rel.ns = ns;
		} else {
			/* BITSET timeouts are absolute */
			if ((r = gettime32((op & FUTEX_CLOCK_RT) ? 0 : 1, &now))) return r;
			ts_sub(&rel, s, ns, &now);
			if (rel.s < 0 || (rel.s == 0 && rel.ns == 0)) return -ETIMEDOUT;
		}
		return futex_wait(uaddr, priv, val, &rel);
	case FUTEX_WAKE:
	case FUTEX_WAKE_BITSET:
		if (cmd == FUTEX_WAKE_BITSET && !val3) return -EINVAL;
		/* A partial bitset could match any waiter: wake them all,
		 * spurious wakeups are allowed for futex users. */
		if (cmd == FUTEX_WAKE_BITSET && val3 != -1) val = INT_MAX;
		return R(NR_futex, uaddr, FUTEX_WAKE|priv, val, 0, 0, 0);
	case FUTEX_REQUEUE:
		return R(NR_futex, uaddr, FUTEX_REQUEUE|priv, val, t, uaddr2, 0);
	case FUTEX_CMP_REQUEUE:
		if (*uaddr != val3) return -EAGAIN;
		return R(NR_futex, uaddr, FUTEX_REQUEUE|priv, val, t, uaddr2, 0);
	case FUTEX_WAKE_OP: {
		int wop = (val3 >> 28) & 7, wcmp = (val3 >> 24) & 15;
		int oparg = (val3 << 8) >> 20, cmparg = (val3 << 20) >> 20;
		int old, new, n, n2 = 0;
		if ((val3 >> 28) & 8) { /* FUTEX_OP_OPARG_SHIFT */
			if (oparg < 0 || oparg > 31) return -EINVAL;
			oparg = 1 << oparg;
		}
		old = *uaddr2;
		do {
			switch (wop) {
			case 0: new = oparg; break;          /* SET */
			case 1: new = old + oparg; break;    /* ADD */
			case 2: new = old | oparg; break;    /* OR */
			case 3: new = old & ~oparg; break;   /* ANDN */
			case 4: new = old ^ oparg; break;    /* XOR */
			default: return -ENOSYS;
			}
		} while (!__atomic_compare_exchange_n((int *)uaddr2, &old, new, 0,
		                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
		n = R(NR_futex, uaddr, FUTEX_WAKE|priv, val, 0, 0, 0);
		if (n < 0) return n;
		if (wake_op_cmp(old, wcmp, cmparg)) {
			n2 = R(NR_futex, uaddr2, FUTEX_WAKE|priv, (int)t, 0, 0, 0);
			if (n2 < 0) n2 = 0;
		}
		return n + n2;
	}
	}
	return -ENOSYS;
}

static long emu_close_range(unsigned first, unsigned last, unsigned flags)
{
	unsigned long lim[2];
	unsigned fd, top;
	if (flags & ~4u) return -EINVAL;     /* only CLOSE_RANGE_CLOEXEC */
	if (first > last) return -EINVAL;
	top = 65535;
	if (!R(NR_ugetrlimit, 7 /* RLIMIT_NOFILE */, lim, 0, 0, 0, 0) && lim[0] - 1 < top)
		top = lim[0] - 1;
	if (last > top) last = top;
	for (fd = first; fd <= last && fd >= first; fd++) {
		if (flags & 4) R(NR_fcntl64, fd, 2 /* F_SETFD */, 1 /* FD_CLOEXEC */, 0, 0, 0);
		else R(NR_close, fd, 0, 0, 0, 0, 0);
	}
	return 0;
}


/* MADV_DONTNEED on a private anonymous mapping must leave zero-filled
 * pages; programs rely on it (GCC's page allocator, jemalloc, V8). iSH
 * treats it as a no-op, so stale data comes back. Emulate it by mapping
 * fresh anonymous pages over the private anonymous parts of the range,
 * keeping their protection. File-backed and shared parts are left alone
 * (iSH's no-op), as are ranges we cannot inspect. */
struct dn_range { unsigned long s, e; int prot; };

static unsigned long hexval(const char **pp)
{
	const char *p = *pp;
	unsigned long v = 0;
	for (;; p++) {
		int c = *p;
		if (c >= '0' && c <= '9') v = v*16 + c - '0';
		else if (c >= 'a' && c <= 'f') v = v*16 + c - 'a' + 10;
		else break;
	}
	*pp = p;
	return v;
}

/* Parse one /proc/self/maps line; returns 1 for a private anonymous
 * mapping, filling *r. */
static int dn_parse(const char *l, const char *end, struct dn_range *r)
{
	const char *p = l;
	int field;
	r->s = hexval(&p);
	if (*p++ != '-') return 0;
	r->e = hexval(&p);
	if (*p++ != ' ' || end - p < 4) return 0;
	r->prot = (p[0] == 'r' ? 1 : 0) | (p[1] == 'w' ? 2 : 0) | (p[2] == 'x' ? 4 : 0);
	if (p[3] != 'p') return 0;
	/* skip perms, offset, dev, inode; what is left is the path */
	for (field = 0; field < 4; field++) {
		while (p < end && *p != ' ') p++;
		while (p < end && *p == ' ') p++;
	}
	return p == end || *p == '[';
}

static long emu_dontneed(unsigned long a, unsigned long len)
{
	char buf[4096];
	struct dn_range r, todo[64];
	int n = 0, i, fd, more = 1;
	long got, keep = 0;
	unsigned long b;

	if (a & 4095) return -EINVAL;
	len = (len + 4095) & ~4095UL;
	if (!len) return 0;
	b = a + len;
	if (b < a) return -EINVAL;

	fd = R(NR_open, "/proc/self/maps", 02000000 /* O_CLOEXEC */, 0, 0, 0, 0);
	if (fd < 0) return 0;
	while (more) {
		got = R(NR_read, fd, buf + keep, sizeof buf - keep, 0, 0, 0);
		if (got <= 0) { more = 0; got = 0; }
		char *p = buf, *end = buf + keep + got, *nl;
		while ((nl = memchr(p, '\n', end - p))) {
			if (dn_parse(p, nl, &r) && r.s < b && r.e > a && n < 64) {
				todo[n] = r;
				if (todo[n].s < a) todo[n].s = a;
				if (todo[n].e > b) todo[n].e = b;
				n++;
			}
			p = nl + 1;
		}
		keep = end - p;
		if (keep == sizeof buf) keep = 0; /* overlong line: drop it */
		if (keep) memmove(buf, p, keep);
	}
	R(NR_close, fd, 0, 0, 0, 0, 0);

	for (i = 0; i < n; i++)
		R(NR_mmap2, todo[i].s, todo[i].e - todo[i].s, todo[i].prot,
		  0x32 /* MAP_PRIVATE|MAP_FIXED|MAP_ANONYMOUS */, -1, 0);
	return 0;
}

/* ISH_STRACE=FILE: append a line per syscall made through the layer,
 * "pid nr a b c d = result", for ish-strace (iSH has no ptrace). Every
 * number is then marked 2 in __ish_skip, so it comes through __ish_fix,
 * which still makes the real call. Each process opens FILE itself. */
static int trace_fd = -1;

static char *hex(char *p, unsigned long v)
{
	char t[8];
	int n = 0;
	do t[n++] = "0123456789abcdef"[v & 15]; while (v >>= 4);
	*p++ = '0', *p++ = 'x';
	while (n) *p++ = t[--n];
	return p;
}

static void trace(long nr, long a, long b, long c, long d, long r, int done)
{
	char line[96], *p = line, t[12];
	unsigned long v = R(NR_getpid, 0, 0, 0, 0, 0, 0);
	int n = 0;
	do t[n++] = '0' + v % 10; while (v /= 10);
	while (n) *p++ = t[--n];
	*p++ = ' ';
	v = nr;
	do t[n++] = '0' + v % 10; while (v /= 10);
	while (n) *p++ = t[--n];
	long args[4] = { a, b, c, d };
	for (int i = 0; i < 4; i++) *p++ = ' ', p = hex(p, args[i]);
	*p++ = ' ', *p++ = '=', *p++ = ' ';
	if (!done) *p++ = '?';
	else if ((unsigned long)r < 0x10000 || (unsigned long)r > -4096UL) {   /* a number or -errno */
		v = r < 0 ? -r : r;
		if (r < 0) *p++ = '-';
		do t[n++] = '0' + v % 10; while (v /= 10);
		while (n) *p++ = t[--n];
	} else {
		p = hex(p, r);   /* an address */
	}
	*p++ = '\n';
	R(NR_write, trace_fd, line, p - line, 0, 0, 0);
}

hidden void __ish_trace_init(long *sp)
{
	char **env = (char **)(sp + sp[0] + 2);
	for (; *env; env++) {
		const char *s = *env, *k = "ISH_STRACE=";
		while (*k && *s == *k) s++, k++;
		if (*k || !*s) continue;
		long fd = R(NR_open, s, 01 | 02000 | 0100 | 02000000 /* O_WRONLY|O_APPEND|O_CREAT|O_CLOEXEC */, 0644, 0, 0, 0);
		if (fd < 0) return;
		/* out of the way of the program's own fds */
		trace_fd = R(NR_fcntl64, fd, 1030 /* F_DUPFD_CLOEXEC */, 900, 0, 0, 0);
		R(NR_close, fd, 0, 0, 0, 0, 0);
		if (trace_fd < 0) return;
		for (int i = 0; i < 512; i++)
			if (!__ish_skip[i]) __ish_skip[i] = 2;
		return;
	}
}

static long fix(long r, long nr, long a, long b, long c, long d, long e, long f);

__attribute__((force_align_arg_pointer))
long __ish_fix(long r, long nr, long a, long b, long c, long d, long e, long f)
{
	if (trace_fd < 0) return fix(r, nr, a, b, c, d, e, f);
	/* exit and execve do not come back: log them first */
	if (nr == 1 || nr == 252 || nr == 11) trace(nr, a, b, c, d, 0, 0);
	if (r == -ENOSYS && nr < 512 && __ish_skip[nr] == 2) r = R(nr, a, b, c, d, e, f);
	r = fix(r, nr, a, b, c, d, e, f);
	trace(nr, a, b, c, d, r, 1);
	return r;
}

static long fix(long r, long nr, long a, long b, long c, long d, long e, long f)
{
	long x;
	struct ts32 t32;

	switch (nr) {
	case NR_clock_gettime:
	case NR_clock_getres:
		if (r == -EINVAL && map_clock(a) >= 0)
			return R(nr, map_clock(a), b, 0, 0, 0, 0);
		return r;

	case NR_clock_gettime64:
	case NR_clock_getres_time64:
		if (r != -ENOSYS) return r;
		__ish_skip[nr] = 1;
		x = nr == NR_clock_gettime64 ? NR_clock_gettime : NR_clock_getres;
		t32.s = t32.ns = 0;
		r = R(x, a, &t32, 0, 0, 0, 0);
		if (r == -EINVAL && map_clock(a) >= 0)
			r = R(x, map_clock(a), &t32, 0, 0, 0, 0);
		if (!r && b) {
			((struct ts64 *)b)->s = t32.s;
			((struct ts64 *)b)->ns = t32.ns;
		}
		return r;

	case NR_clock_nanosleep:
		if (r != -ENOSYS && r != -EINVAL) return r;
		if (r == -ENOSYS) __ish_skip[nr] = 1;
		return emu_clock_nanosleep(a, b, ((struct ts32 *)c)->s, ((struct ts32 *)c)->ns,
		                           (struct ts32 *)d, 0);
	case NR_clock_nanosleep_time64:
		if (r != -ENOSYS) return r;
		__ish_skip[nr] = 1;
		return emu_clock_nanosleep(a, b, ((struct ts64 *)c)->s, ((struct ts64 *)c)->ns,
		                           0, (struct ts64 *)d);

	case NR_futex:
	case NR_futex_time64:
		/* futex_time64 is missing in iSH; plain futex fails with
		 * ENOSYS for every op beyond WAIT/WAKE/REQUEUE. Both are in
		 * __ish_skip: every call comes here first (see futex_wait);
		 * the ops iSH has go straight through. */
		if (r != -ENOSYS) return r;
		x = b & 127;
		if (nr == NR_futex && x == FUTEX_WAIT && !(b & FUTEX_CLOCK_RT))
			return futex_wait((volatile int *)a, b & FUTEX_PRIVATE, c, (struct ts32 *)d);
		if (nr == NR_futex && (x == FUTEX_WAKE || x == FUTEX_REQUEUE))
			return R(nr, a, b, c, d, e, f);
		return emu_futex(nr == NR_futex_time64, (volatile int *)a, b, c, d,
		                 (volatile int *)e, f);

	case NR_timer_create: {
		/* iSH quirks: a NULL sigevent faults, and SIGEV_SIGNAL timers
		 * look armed but never send their signal (iSH looks up pid 0).
		 * SIGEV_THREAD_ID works, and iSH delivers it to the thread
		 * group leader whatever tid is given, so use that for both. */
		int sev[16] = { 0, 14 /* SIGALRM */, 0 /* SIGEV_SIGNAL */ };
		const int *u = (const int *)b;
		void *arg = (void *)b;
		if (u) for (x = 0; x < 16; x++) sev[x] = u[x];
		if (sev[2] == 0 /* SIGEV_SIGNAL */) {
			sev[2] = 4; /* SIGEV_THREAD_ID */
			sev[3] = R(NR_gettid, 0, 0, 0, 0, 0, 0);
			arg = sev;
		}
		r = R(nr, a, arg, c, 0, 0, 0);
		if (r == -EINVAL && map_clock(a) >= 0 && map_clock(a) != 2)
			r = R(nr, map_clock(a), arg, c, 0, 0, 0);
		return r;
	}

	case NR_timerfd_create:
		if (r == -EINVAL && map_clock(a) >= 0 && map_clock(a) != 2)
			return R(nr, map_clock(a), b, 0, 0, 0, 0);
		return r;

	case NR_prctl:
		/* There are no core dumps in iSH, so the dumpable flag has
		 * nothing to control. Report the defaults instead of EINVAL. */
		if (r == -EINVAL && a == 4 /* PR_SET_DUMPABLE */ && (b == 0 || b == 1)) return 0;
		if (r == -EINVAL && a == 3 /* PR_GET_DUMPABLE */) return 1;
		/* Sandboxes (OpenSSH's sshd-auth) refuse to run without
		 * no_new_privs and a seccomp filter. iSH is one user's tool with
		 * nothing to isolate, so both are accepted and not enforced. */
		if (r == -EINVAL && a == 38 /* PR_SET_NO_NEW_PRIVS */ && b == 1) return nnp = 1, 0;
		if (r == -EINVAL && a == 39 /* PR_GET_NO_NEW_PRIVS */) return nnp;
		if (r == -EINVAL && a == 22 /* PR_SET_SECCOMP */ && (b == 1 || b == 2)) return 0;
		if (r == -EINVAL && a == 21 /* PR_GET_SECCOMP */) return 0;
		return r;

	case NR_mmap2:
	case NR_mprotect:
	case NR_munmap:
		/* routed here first: the real call, then note RWX memory */
		if (r == -ENOSYS) r = R(nr, a, b, c, d, e, f);
		if ((unsigned long)r < -4095UL)
			__ish_jit_map(nr, r, a, b, c);
		return r;
	case NR_open:
	case NR_openat:
		if (r == -ENOSYS) r = R(nr, a, b, c, d, 0, 0);
		return __ish_views(r, nr, a, b, c, d, e, f);
	case NR_write:
		return r == -EBADF ? __ish_views(r, nr, a, b, c, d, e, f) : r;
	case NR_ioctl:
	case NR_lseek:
	case NR_llseek:
	case NR_bind:
	case NR_connect:
	case NR_getsockopt:
	case NR_getsockname:
	case NR_getpeername:
	case NR_sendto:
	case NR_sendmsg:
	case NR_recvfrom:
	case NR_shutdown:
		return __ish_views(r, nr, a, b, c, d, e, f);

	case NR_recvmsg: {
		if (r == -EBADF) return __ish_views(r, nr, a, b, c, d, e, f);
		/* iSH fails recvmsg with EINVAL when it cannot convert the
		 * sender address of an unnamed AF_UNIX peer, after the data
		 * (and any passed fds) are already taken. For AF_UNIX sockets,
		 * ask for no address and report an empty one, as Linux does
		 * for unnamed peers. */
		struct { void *name; unsigned namelen; } *m = (void *)b;
		if (r == -ENOSYS && m && m->name) {
			struct { unsigned short family; char rest[126]; } ss;
			unsigned sl = sizeof ss;
			if (!R(NR_getsockname, a, &ss, &sl, 0, 0, 0) && sl >= 2 && ss.family == 1) {
				void *name = m->name;
				m->name = 0;
				r = R(nr, a, b, c, 0, 0, 0);
				m->name = name;
				if (r >= 0) m->namelen = 0;
				return r;
			}
		}
		if (r == -ENOSYS) r = R(nr, a, b, c, 0, 0, 0);
		return r;
	}

	case NR_socket:
	case NR_socketpair:
		/* iSH has no AF_UNIX SOCK_SEQPACKET (Rust's std::process uses a
		 * seqpacket socketpair). SOCK_STREAM keeps the end-of-file and
		 * fd-passing behaviour; message boundaries are not kept. */
		if (r == -EINVAL && a == 1 /* AF_UNIX */ && (b & 0xf) == 5 /* SOCK_SEQPACKET */)
			return R(nr, a, (b & ~0xf) | 1 /* SOCK_STREAM */, c, d, 0, 0);
		return nr == NR_socket ? __ish_views(r, nr, a, b, c, d, e, f) : r;

	case NR_rt_sigaction:
		return __ish_sigaction(a, (void *)b, (void *)c, d);
	case NR_setsockopt:
		if (r == -EBADF) return __ish_views(r, nr, a, b, c, d, e, f);
		/* iSH rejects the TCP keepalive timing options (TCP_KEEPIDLE,
		 * TCP_KEEPINTVL, TCP_KEEPCNT), which libuv sets with every
		 * keepalive socket, so Node's fetch failed to connect. Keepalive
		 * itself (SO_KEEPALIVE) works; accept the timing and keep the
		 * defaults. */
		if (r == -EINVAL && b == 6 /* IPPROTO_TCP */ && c >= 4 && c <= 6) return 0;
		return r;
	case NR_madvise:
		/* routed here first; do the real call, then fix DONTNEED */
		if (r == -ENOSYS) r = R(nr, a, b, c, 0, 0, 0);
		if (r == 0 && c == 4 /* MADV_DONTNEED */)
			return emu_dontneed(a, b);
		return r;

	case NR_close_range:
		if (r != -ENOSYS) return r;
		__ish_skip[nr] = 1;
		return emu_close_range(a, b, c);

	case NR_faccessat2:
		if (r == -ENOSYS && !d) return R(NR_faccessat, a, b, c, 0, 0, 0);
		return r;

	case NR_seccomp:   /* accepted, not enforced (see NR_prctl) */
		if (r != -ENOSYS) return r;
		__ish_skip[nr] = 1;
		return a <= 2 ? 0 : -EINVAL;   /* SET_MODE_STRICT, SET_MODE_FILTER, GET_ACTION_AVAIL */

	case NR_fchmodat2:
		if (r == -ENOSYS && !d) return R(NR_fchmodat, a, b, c, 0, 0, 0);
		return r;
	}
	return r;
}
