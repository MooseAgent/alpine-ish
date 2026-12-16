/* seccomp filters, enforced in the layer.
 *
 * iSH has no seccomp, and sandboxes refuse to run without it: OpenSSH's
 * sshd-auth exits when prctl(PR_SET_SECCOMP) fails. Reporting success
 * without enforcing anything would be a false security claim, so the
 * layer runs the classic BPF filter itself.
 *
 * Once a filter is installed, every number in __ish_skip is set, so each
 * syscall through libc (%gs:16 and the cancellable path) comes to
 * __ish_fix before any real call, and __ish_fix asks __ish_seccomp_check.
 * Limits, compared with the kernel: syscalls that do not go through
 * libc (inline int $0x80, static binaries) are not filtered; filters are
 * not kept across execve; with a filter, cancellable syscalls run outside
 * musl's cancellation range; SECCOMP_RET_TRAP kills the process unless
 * it has a SIGSYS handler, in which case the call fails with ENOSYS;
 * user notification is not offered.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>
#define hidden __attribute__((visibility("hidden")))

hidden long __ish_raw(long, long, long, long, long, long, long);
hidden int __ish_app_has_handler(int);
extern int __ish_nnp;
#define R __ish_raw

#define NR_exit           1
#define NR_read           3
#define NR_write          4
#define NR_sigreturn      119
#define NR_rt_sigreturn   173
#define NR_rt_sigaction   174
#define NR_rt_sigprocmask 175
#define NR_mmap2          192
#define NR_geteuid32      201
#define NR_gettid         224
#define NR_getpid         20
#define NR_tgkill         270
#define NR_exit_group     252

#define RET_KILL_PROCESS 0x80000000u
#define RET_KILL_THREAD  0x00000000u
#define RET_TRAP         0x00030000u
#define RET_ERRNO        0x00050000u
#define RET_USER_NOTIF   0x7fc00000u
#define RET_TRACE        0x7ff00000u
#define RET_LOG          0x7ffc0000u
#define RET_ALLOW        0x7fff0000u
#define ACTION(x)        ((int32_t)((x) & 0xffff0000u))

struct sock_filter { uint16_t code; uint8_t jt, jf; uint32_t k; };
struct sock_fprog { unsigned short len; struct sock_filter *filter; };
struct filter { struct filter *prev; unsigned len; struct sock_filter insn[]; };

/* the newest filter; each points at the one installed before it */
static struct filter *volatile filters;
static unsigned total_insns;
static int strict;
hidden unsigned char __ish_known[512];   /* __ish_skip before filtering */
extern unsigned char __ish_skip[512];

hidden int __ish_seccomp_on(void) { return strict || filters; }
hidden int __ish_seccomp_mode(void) { return strict ? 1 : filters ? 2 : 0; }

static void route_all(void)
{
	if (__ish_seccomp_on()) return;
	memcpy(__ish_known, __ish_skip, sizeof __ish_known);
	memset(__ish_skip, 1, sizeof __ish_skip);
}

/* seccomp_data: nr, arch, instruction_pointer (u64), args[6] (u64) */
#define DATA_SIZE 64

static uint32_t data_word(uint32_t k, long nr, const long *args)
{
	if (k == 0) return (uint32_t)nr;
	if (k == 4) return 0x40000003u;     /* AUDIT_ARCH_I386 */
	if (k >= 16 && !(k & 4)) return (uint32_t)args[(k - 16) / 8];
	return 0;                           /* ip, and the high halves */
}

static uint32_t run(const struct filter *f, long nr, const long *args)
{
	uint32_t A = 0, X = 0, M[16] = {0};
	for (unsigned pc = 0; pc < f->len; pc++) {
		const struct sock_filter *i = &f->insn[pc];
		uint32_t k = i->k, s = (i->code & 8) ? X : k;
		switch (i->code) {
		case 0x20: A = data_word(k, nr, args); break;   /* ld [k] */
		case 0x80: A = DATA_SIZE; break;                /* ld len */
		case 0x81: X = DATA_SIZE; break;                /* ldx len */
		case 0x00: A = k; break;
		case 0x01: X = k; break;
		case 0x60: A = M[k]; break;
		case 0x61: X = M[k]; break;
		case 0x02: M[k] = A; break;
		case 0x03: M[k] = X; break;
		case 0x04: case 0x0c: A += s; break;
		case 0x14: case 0x1c: A -= s; break;
		case 0x24: case 0x2c: A *= s; break;
		case 0x34: case 0x3c: if (!s) return 0; A /= s; break;
		case 0x94: case 0x9c: if (!s) return 0; A %= s; break;
		case 0x44: case 0x4c: A |= s; break;
		case 0x54: case 0x5c: A &= s; break;
		case 0xa4: case 0xac: A ^= s; break;
		case 0x64: case 0x6c: A = s < 32 ? A << s : 0; break;
		case 0x74: case 0x7c: A = s < 32 ? A >> s : 0; break;
		case 0x84: A = -A; break;
		case 0x05: pc += k; break;
		case 0x15: case 0x1d: pc += A == s ? i->jt : i->jf; break;
		case 0x25: case 0x2d: pc += A > s ? i->jt : i->jf; break;
		case 0x35: case 0x3d: pc += A >= s ? i->jt : i->jf; break;
		case 0x45: case 0x4d: pc += A & s ? i->jt : i->jf; break;
		case 0x06: return k;
		case 0x16: return A;
		case 0x07: X = A; break;
		case 0x87: A = X; break;
		default: return RET_KILL_PROCESS;   /* rejected at install */
		}
	}
	return RET_KILL_PROCESS;
}

/* the checks the kernel makes (bpf_check_classic, seccomp_check_filter) */
static int valid(const struct sock_filter *p, unsigned len)
{
	if (!len || len > 4096) return 0;
	for (unsigned pc = 0; pc < len; pc++) {
		uint32_t k = p[pc].k;
		switch (p[pc].code) {
		case 0x20: if (k >= DATA_SIZE || (k & 3)) return 0; break;
		case 0x60: case 0x61: case 0x02: case 0x03: if (k >= 16) return 0; break;
		case 0x34: case 0x94: if (!k) return 0; break;
		case 0x64: case 0x74: if (k >= 32) return 0; break;
		case 0x05: if (k >= len - pc - 1) return 0; break;
		case 0x15: case 0x1d: case 0x25: case 0x2d:
		case 0x35: case 0x3d: case 0x45: case 0x4d:
			if (p[pc].jt >= len - pc - 1 || p[pc].jf >= len - pc - 1) return 0;
			break;
		case 0x80: case 0x81: case 0x00: case 0x01: case 0x04: case 0x0c:
		case 0x14: case 0x1c: case 0x24: case 0x2c: case 0x3c: case 0x9c:
		case 0x44: case 0x4c: case 0x54: case 0x5c: case 0xa4: case 0xac:
		case 0x6c: case 0x7c: case 0x84: case 0x06: case 0x16: case 0x07: case 0x87:
			break;
		default: return 0;
		}
	}
	return p[len - 1].code == 0x06 || p[len - 1].code == 0x16;
}

/* the action for a syscall: the most restrictive of all filters */
static uint32_t decide(long nr, const long *args)
{
	if (strict)
		return nr == NR_read || nr == NR_write || nr == NR_exit || nr == NR_sigreturn
		    || nr == NR_rt_sigreturn ? RET_ALLOW : RET_KILL_PROCESS;
	uint32_t ret = RET_ALLOW;
	for (const struct filter *f = filters; f; f = f->prev) {
		uint32_t r = run(f, nr, args);
		if (ACTION(r) < ACTION(ret)) ret = r;
	}
	return ret;
}

static void die(void)
{
	static const unsigned long dfl[5];   /* SIG_DFL, no flags, empty mask */
	unsigned long mask[2] = { 1ul << (31 - 1), 0 };  /* SIGSYS */
	R(NR_rt_sigaction, 31, (long)dfl, 0, 8, 0, 0);
	R(NR_rt_sigprocmask, 1 /* SIG_UNBLOCK */, (long)mask, 0, 8, 0, 0);
	R(NR_tgkill, R(NR_getpid, 0, 0, 0, 0, 0, 0), R(NR_gettid, 0, 0, 0, 0, 0, 0), 31, 0, 0, 0);
	R(NR_exit_group, 128 + 31, 0, 0, 0, 0, 0);
}

/* 1: run the call; otherwise the value the call returns */
hidden long __ish_seccomp_check(long nr, long a, long b, long c, long d, long e, long f)
{
	long args[6] = { a, b, c, d, e, f };
	uint32_t r = decide(nr, args);
	switch (ACTION(r)) {
	case (int32_t)RET_ALLOW:
	case (int32_t)RET_LOG:
		return 1;
	case (int32_t)RET_ERRNO:
		return -(long)((r & 0xffff) > 4095 ? 4095 : (r & 0xffff));
	case (int32_t)RET_TRACE:
		return -ENOSYS;                  /* no tracer attached */
	case (int32_t)RET_TRAP:
		if (__ish_app_has_handler(31)) return -ENOSYS;
		/* fall through */
	default:
		die();
		return -ENOSYS;
	}
}

static long add_filter(const struct sock_fprog *u)
{
	if (!(R(NR_geteuid32, 0, 0, 0, 0, 0, 0) == 0 || __ish_nnp)) return -EACCES;
	if (!u || !valid(u->filter, u->len)) return -EINVAL;
	if (total_insns + u->len + 4 > 32768) return -ENOMEM;
	unsigned size = sizeof(struct filter) + u->len * sizeof(struct sock_filter);
	long p = R(NR_mmap2, 0, size, 3 /* PROT_READ|PROT_WRITE */, 0x22 /* MAP_PRIVATE|MAP_ANONYMOUS */, -1, 0);
	if ((unsigned long)p >= -4095ul) return p;
	struct filter *f = (struct filter *)p;
	f->len = u->len;
	memcpy(f->insn, u->filter, u->len * sizeof(struct sock_filter));
	f->prev = filters;
	total_insns += u->len + 4;
	route_all();
	filters = f;
	return 0;
}

/* seccomp(2): operation, flags, args */
hidden long __ish_seccomp(long op, long flags, long uargs)
{
	switch (op) {
	case 0: /* SECCOMP_SET_MODE_STRICT */
		if (flags || uargs) return -EINVAL;
		if (filters) return -EINVAL;
		route_all();
		strict = 1;
		return 0;
	case 1: /* SECCOMP_SET_MODE_FILTER */
		/* TSYNC (1), LOG (2), SPEC_ALLOW (4), TSYNC_ESRCH (16): the
		 * filter is process-wide here, so every thread has it */
		if (flags & ~(1 | 2 | 4 | 16)) return -EINVAL;
		if (strict) return -EINVAL;
		return add_filter((const struct sock_fprog *)uargs);
	case 2: { /* SECCOMP_GET_ACTION_AVAIL */
		if (flags) return -EINVAL;
		uint32_t a = *(const uint32_t *)uargs;
		return a == RET_KILL_PROCESS || a == RET_KILL_THREAD || a == RET_TRAP
		    || a == RET_ERRNO || a == RET_TRACE || a == RET_LOG || a == RET_ALLOW
		    ? 0 : -EOPNOTSUPP;
	}
	default:
		return -EINVAL;
	}
}
