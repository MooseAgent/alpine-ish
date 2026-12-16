/* iSH compatibility: repair faults caused by gaps in iSH's x86 emulator.
 *
 * 1. SIGILL for SSE/SSE2 instructions iSH does not implement (movmskps,
 *    sqrtps, divps, minps/maxps, the packed conversions, ...): decode the
 *    instruction, compute it here, and continue after it.
 * 2. SIGSEGV from iSH dropping a gs segment prefix that comes before an
 *    operand-size prefix (65 66 ...), which turns TLS accesses into wild
 *    accesses near the top of the address space: reorder the prefixes in
 *    the code (66 65 ..., same meaning, same length) and retry.
 *
 * 3. SIGSEGV from writes to memory a program mapped writable and
 *    executable (JITs: V8), which the layer maps read-only: see "code
 *    written in place" below.
 *
 * The handlers are installed at startup only while the signal is at its
 * default action, and a program that installs its own handler replaces
 * them. Anything they do not recognise resets the signal to SIG_DFL and
 * re-executes the instruction, so the normal crash still happens.
 *
 * iSH does not save SSE or x87 state across signal delivery, so the
 * SIGILL entry (ish_traps_s.s) saves xmm0-7 before any C code runs and
 * reloads them afterwards; the C code here must not touch x87.
 */

#define _GNU_SOURCE
#include <stdint.h>
#include <errno.h>
#include <signal.h>
#include <sys/mman.h>
#include <stddef.h>
#define hidden __attribute__((visibility("hidden")))

/* argument of the rt_sigaction syscall on i386 */
struct k_sigaction {
	void (*handler)(int);
	unsigned long flags;
	void (*restorer)(void);
	unsigned mask[2];
};
#ifndef SA_RESTORER
#define SA_RESTORER 0x04000000
#endif

/* musl keeps the thread pointer at %gs:0 */
static unsigned long tp(void)
{
	unsigned long p;
	__asm__("movl %%gs:0,%0" : "=r"(p));
	return p;
}

/* The handlers must never use the packed SSE instructions they emulate:
 * at -O2 GCC would vectorize the per-lane loops below into divps etc. */
#pragma GCC optimize("no-tree-vectorize", "no-tree-slp-vectorize")

hidden long __ish_raw(long, long, long, long, long, long, long);
hidden void __ish_sigill(int, siginfo_t *, void *);
hidden void __ish_install_traps(void);
hidden void __ish_emu_sse(void *, unsigned char (*)[16], siginfo_t *);

/* Code that runs in the SIGSEGV handler, or before xmm state is saved,
 * must not touch SSE registers. */
#pragma GCC push_options
#pragma GCC target("general-regs-only")

#define R(n,a,b,c,d,e,f) __ish_raw(n,(long)(a),(long)(b),(long)(c),(long)(d),(long)(e),(long)(f))
#define NR_open 5
#define NR_read 3
#define NR_close 6
#define NR_mprotect 125
#define NR_mmap2 192
#define NR_munmap 91

/* Note: iSH's sigreturn restores ZF, SF and PF from the signal frame but
 * keeps the old CF and OF, so ptest/popcnt below get CF/OF wrong (ZF is
 * right). Fixing that needs iSH itself (docs/ish-bugs.md). */
#define NR_rt_sigaction 174

/* register slots in the i386 ucontext gregs, which start 20 bytes in */
enum { G_EDI = 4, G_ESI, G_EBP, G_ESP, G_EBX, G_EDX, G_ECX, G_EAX, G_EIP = 14, G_EFL = 16 };
static unsigned long *gregs(void *ctx) { return (unsigned long *)((char *)ctx + 20); }
static const int modrm_reg[8] = { G_EAX, G_ECX, G_EDX, G_EBX, G_ESP, G_EBP, G_ESI, G_EDI };

static void set_default(int sig)
{
	struct k_sigaction ka = { .handler = SIG_DFL };
	R(NR_rt_sigaction, sig, &ka, 0, _NSIG/8, 0, 0);
}

/* The layer owns SIGILL, SIGSEGV and SIGSYS. A program that sets its own
 * handler for one of them (procps, vim, Python's faulthandler, Rust's
 * stack overflow check) would otherwise switch the emulation off.
 * rt_sigaction for these goes to __ish_sigaction instead (rt_sigaction
 * is in __ish_skip, so it reaches __ish_fix without a real call), which
 * records the program's handler and leaves ours in place. Faults the
 * layer cannot handle are passed on to the program's handler.
 * SIGSYS is never passed on: iSH raises it where Linux returns ENOSYS. */
static struct k_sigaction app_act[3];
static unsigned char owned[3];
static int slot(long sig) { return sig == SIGILL ? 0 : sig == SIGSEGV ? 1 : sig == SIGSYS ? 2 : -1; }

hidden long __ish_sigaction(long sig, const struct k_sigaction *act, struct k_sigaction *old, long size)
{
	int i = slot(sig);
	if (i < 0 || !owned[i]) return R(NR_rt_sigaction, sig, act, old, size, 0, 0);
	if (size != _NSIG/8) return -EINVAL;
	struct k_sigaction prev = app_act[i];
	if (act) app_act[i] = *act;
	if (old) *old = prev;
	return 0;
}

/* a fault the layer does not handle: do what the program asked for */
static void forward(int sig, siginfo_t *si, void *ctx)
{
	int i = slot(sig);
	struct k_sigaction a = app_act[i];
	void (*h)(int) = a.handler;
	if (h == SIG_DFL || h == SIG_IGN) {
		/* default action (a synchronous fault is never ignored):
		 * give the signal back to the kernel and fault again */
		owned[i] = 0;
		set_default(sig);
		return;
	}
	if (a.flags & SA_RESETHAND) app_act[i].handler = SIG_DFL;
	if (a.flags & SA_SIGINFO)
		((void (*)(int, siginfo_t *, void *))(void (*)(void))h)(sig, si, ctx);
	else
		h(sig);
}

#pragma GCC pop_options

/* ---------- SIGILL: missing SSE/SSE2 instructions ---------- */

#define FP __attribute__((target("sse2,fpmath=sse")))

static FP float f_sqrt(float a) { __asm__("sqrtss %1, %0" : "=x"(a) : "x"(a)); return a; }
static FP double d_sqrt(double a) { __asm__("sqrtsd %1, %0" : "=x"(a) : "x"(a)); return a; }

/* round to nearest even, as cvtps2dq/cvtpd2dq do with the default MXCSR;
 * out of range and NaN give the "integer indefinite" 0x80000000 */
static FP int32_t f_cvt(float f)
{
	if (!(f > -2147483648.5f && f < 2147483647.5f)) return INT32_MIN;
	if (f > -8388608.0f && f < 8388608.0f) {
		volatile float t = f >= 0 ? f + 8388608.0f : f - 8388608.0f;
		f = f >= 0 ? t - 8388608.0f : t + 8388608.0f;
	}
	return (int32_t)f;
}
static FP int32_t d_cvt(double d)
{
	if (!(d > -2147483648.5 && d < 2147483647.5)) return INT32_MIN;
	volatile double t = d >= 0 ? d + 4503599627370496.0 : d - 4503599627370496.0;
	d = d >= 0 ? t - 4503599627370496.0 : t + 4503599627370496.0;
	return (int32_t)d;
}

static FP int emulate(unsigned long *g, unsigned char (*x)[16])
{
	unsigned char *p = (unsigned char *)g[G_EIP];
	int opsz = 0, rep = 0, gs = 0, n = 0;
	for (;; p++, n++) {
		if (n > 4) return -1;
		switch (*p) {
		case 0x66: opsz = 1; continue;
		case 0xf2: case 0xf3: rep = *p; continue;
		case 0x65: gs = 1; continue;
		case 0x26: case 0x2e: case 0x36: case 0x3e: case 0x64: continue;
		}
		break;
	}
	if (*p++ != 0x0f) return -1;
	unsigned op = *p++, op3 = 0;
	if (op == 0x38 || op == 0x3a) op3 = *p++;
	unsigned m = *p++;
	unsigned mod = m >> 6, reg = (m >> 3) & 7, rm = m & 7;
	unsigned char src[16];
	const unsigned char *s;
	unsigned char *mem = 0;

	if (mod != 3) {
		unsigned long a = 0;
		if (rm == 4) {
			unsigned sib = *p++, base = sib & 7, idx = (sib >> 3) & 7;
			if (idx != 4) a += g[modrm_reg[idx]] << (sib >> 6);
			if (base == 5 && mod == 0) { a += *(uint32_t *)p; p += 4; }
			else a += g[modrm_reg[base]];
		} else if (rm == 5 && mod == 0) {
			a = *(uint32_t *)p; p += 4;
		} else {
			a = g[modrm_reg[rm]];
		}
		if (mod == 1) { a += (int8_t)*p; p += 1; }
		else if (mod == 2) { a += *(uint32_t *)p; p += 4; }
		if (gs) a += tp();
		mem = (unsigned char *)a;
	}
	/* size of a memory source; reading a full 16 bytes could fault */
	int len = 16;
	if ((op == 0x5a && !opsz) || (op == 0xe6 && rep == 0xf3) || (op == 0x12 && rep == 0xf2)) len = 8;
	if (op == 0x38 && (op3 & 0xe8) == 0x20 && (op3 & 7) <= 5) /* pmovsx/zx */
		len = (op3 & 7) == 2 ? 2 : (op3 & 7) == 1 || (op3 & 7) == 4 ? 4 : 8;
	if (op == 0x3a && (op3 == 0x20 || op3 == 0x22 || op3 == 0x21 || op3 == 0x0a || op3 == 0x0b))
		len = op3 == 0x20 ? 1 : op3 == 0x0b ? 8 : 4; /* pinsrb/d, insertps, roundss/sd */
	if ((op == 0x3a && op3 >= 0x14 && op3 <= 0x17) || op == 0xb8)
		len = 0; /* pextr*, extractps: destination; popcnt: below */
	if (mod == 3) {
		s = x[rm];
	} else {
		for (int i = 0; i < 16; i++) src[i] = i < len ? mem[i] : 0;
		s = src;
	}
	union v { unsigned char b[16]; float f[4]; double d[2]; int32_t i[4]; uint32_t u[4]; };
	union v A, B, D;
	for (int i = 0; i < 16; i++) { A.b[i] = x[reg][i]; B.b[i] = s[i]; D.b[i] = A.b[i]; }

	if (!rep && !opsz) switch (op) {
	case 0x50: /* movmskps */
		if (mod != 3) return -1;
		g[modrm_reg[reg]] = (B.u[0] >> 31) | (B.u[1] >> 31) << 1 | (B.u[2] >> 31) << 2 | (B.u[3] >> 31) << 3;
		goto done_gpr;
	case 0x51: for (int i = 0; i < 4; i++) D.f[i] = f_sqrt(B.f[i]); goto done;
	case 0x52: for (int i = 0; i < 4; i++) D.f[i] = 1.0f / f_sqrt(B.f[i]); goto done;
	case 0x53: for (int i = 0; i < 4; i++) D.f[i] = 1.0f / B.f[i]; goto done;
	case 0x5a: D.d[0] = B.f[0]; D.d[1] = B.f[1]; goto done;
	case 0x5b: for (int i = 0; i < 4; i++) D.f[i] = (float)B.i[i]; goto done;
	case 0x5d: for (int i = 0; i < 4; i++) D.f[i] = A.f[i] < B.f[i] ? A.f[i] : B.f[i]; goto done;
	case 0x5e: for (int i = 0; i < 4; i++) D.f[i] = A.f[i] / B.f[i]; goto done;
	case 0x5f: for (int i = 0; i < 4; i++) D.f[i] = A.f[i] > B.f[i] ? A.f[i] : B.f[i]; goto done;
	}
	if (!rep && opsz) switch (op) {
	case 0x51: for (int i = 0; i < 2; i++) D.d[i] = d_sqrt(B.d[i]); goto done;
	case 0x5a: D.f[0] = (float)B.d[0]; D.f[1] = (float)B.d[1]; D.u[2] = D.u[3] = 0; goto done;
	case 0x5b: for (int i = 0; i < 4; i++) D.i[i] = f_cvt(B.f[i]); goto done;
	case 0x5d: for (int i = 0; i < 2; i++) D.d[i] = A.d[i] < B.d[i] ? A.d[i] : B.d[i]; goto done;
	case 0x5e: for (int i = 0; i < 2; i++) D.d[i] = A.d[i] / B.d[i]; goto done;
	case 0x5f: for (int i = 0; i < 2; i++) D.d[i] = A.d[i] > B.d[i] ? A.d[i] : B.d[i]; goto done;
	}
	/* SSSE3 and SSE4.1, which iSH does not advertise, but which some
	 * Alpine packages use anyway (rhash-libs is built with -msse4) */
	if (!rep && opsz && op == 0x38 && op3 == 0x00) { /* pshufb */
		for (int i = 0; i < 16; i++) D.b[i] = B.b[i] & 0x80 ? 0 : A.b[B.b[i] & 15];
		goto done;
	}
	if (!rep && opsz && op == 0x3a && op3 == 0x0f) { /* palignr: (dst:src) >> imm bytes */
		unsigned sh = *p++;
		unsigned char cat[32];
		for (int i = 0; i < 16; i++) { cat[i] = B.b[i]; cat[16 + i] = A.b[i]; }
		for (int i = 0; i < 16; i++) D.b[i] = sh + i < 32 ? cat[sh + i] : 0;
		goto done;
	}
	/* SSE3 */
	if (rep == 0xf2 && !opsz) switch (op) {
	case 0x12: D.d[0] = D.d[1] = B.d[0]; goto done;            /* movddup */
	case 0xf0: if (mod == 3) return -1; D = B; goto done;      /* lddqu */
	case 0x7c: case 0x7d: { /* haddps, hsubps */
		float r[4];
		for (int i = 0; i < 2; i++) {
			r[i] = op == 0x7c ? A.f[2*i] + A.f[2*i+1] : A.f[2*i] - A.f[2*i+1];
			r[2+i] = op == 0x7c ? B.f[2*i] + B.f[2*i+1] : B.f[2*i] - B.f[2*i+1];
		}
		for (int i = 0; i < 4; i++) D.f[i] = r[i];
		goto done;
	}
	case 0xd0: /* addsubps */
		for (int i = 0; i < 4; i++) D.f[i] = i & 1 ? A.f[i] + B.f[i] : A.f[i] - B.f[i];
		goto done;
	}
	if (rep == 0xf3 && !opsz && (op == 0x12 || op == 0x16)) { /* movsldup, movshdup */
		int o = op == 0x16;
		D.u[0] = D.u[1] = B.u[o]; D.u[2] = D.u[3] = B.u[2 + o];
		goto done;
	}
	if (!rep && opsz) switch (op) {
	case 0x7c: case 0x7d: { /* haddpd, hsubpd */
		double a = op == 0x7c ? A.d[0] + A.d[1] : A.d[0] - A.d[1];
		double b = op == 0x7c ? B.d[0] + B.d[1] : B.d[0] - B.d[1];
		D.d[0] = a; D.d[1] = b;
		goto done;
	}
	case 0xd0: /* addsubpd */
		D.d[0] = A.d[0] - B.d[0]; D.d[1] = A.d[1] + B.d[1];
		goto done;
	}
	/* more SSSE3 (xmm forms) */
	if (!rep && opsz && op == 0x38) switch (op3) {
	case 0x1c: for (int i = 0; i < 16; i++) { int8_t v = B.b[i]; D.b[i] = v < 0 ? -v : v; } goto done;
	case 0x1d: for (int i = 0; i < 8; i++) {
			int16_t v = (int16_t)(B.b[2*i] | B.b[2*i+1] << 8); uint16_t r = v < 0 ? -v : v;
			D.b[2*i] = r; D.b[2*i+1] = r >> 8;
		}
		goto done;
	case 0x1e: for (int i = 0; i < 4; i++) D.u[i] = B.i[i] < 0 ? -(uint32_t)B.i[i] : (uint32_t)B.i[i]; goto done;
	case 0x01: case 0x05: case 0x02: case 0x06: { /* phaddw, phsubw, phaddd, phsubd */
		int sub = op3 >= 0x05, w = op3 == 0x01 || op3 == 0x05;
		if (w) {
			int16_t a[8], b[8], r[8];
			for (int i = 0; i < 8; i++) { a[i] = A.b[2*i] | A.b[2*i+1] << 8; b[i] = B.b[2*i] | B.b[2*i+1] << 8; }
			for (int i = 0; i < 4; i++) {
				r[i] = sub ? a[2*i] - a[2*i+1] : a[2*i] + a[2*i+1];
				r[4+i] = sub ? b[2*i] - b[2*i+1] : b[2*i] + b[2*i+1];
			}
			for (int i = 0; i < 8; i++) { D.b[2*i] = r[i]; D.b[2*i+1] = (uint16_t)r[i] >> 8; }
		} else {
			uint32_t r[4];
			for (int i = 0; i < 2; i++) {
				r[i] = sub ? A.u[2*i] - A.u[2*i+1] : A.u[2*i] + A.u[2*i+1];
				r[2+i] = sub ? B.u[2*i] - B.u[2*i+1] : B.u[2*i] + B.u[2*i+1];
			}
			for (int i = 0; i < 4; i++) D.u[i] = r[i];
		}
		goto done;
	}
	case 0x08: for (int i = 0; i < 16; i++) { int8_t b = B.b[i]; D.b[i] = b < 0 ? -A.b[i] : b ? A.b[i] : 0; } goto done; /* psignb */
	case 0x09: for (int i = 0; i < 8; i++) { /* psignw */
			int16_t a = A.b[2*i] | A.b[2*i+1] << 8, b = B.b[2*i] | B.b[2*i+1] << 8;
			int16_t r = b < 0 ? -a : b ? a : 0;
			D.b[2*i] = r; D.b[2*i+1] = (uint16_t)r >> 8;
		}
		goto done;
	case 0x0a: for (int i = 0; i < 4; i++) D.u[i] = B.i[i] < 0 ? -A.u[i] : B.i[i] ? A.u[i] : 0; goto done; /* psignd */
	case 0x04: for (int i = 0; i < 8; i++) { /* pmaddubsw */
			int s = A.b[2*i] * (int8_t)B.b[2*i] + A.b[2*i+1] * (int8_t)B.b[2*i+1];
			int16_t r = s > 32767 ? 32767 : s < -32768 ? -32768 : s;
			D.b[2*i] = r; D.b[2*i+1] = (uint16_t)r >> 8;
		}
		goto done;
	case 0x0b: for (int i = 0; i < 8; i++) { /* pmulhrsw */
			int16_t a = A.b[2*i] | A.b[2*i+1] << 8, b = B.b[2*i] | B.b[2*i+1] << 8;
			int16_t r = (int16_t)((((int32_t)a * b >> 14) + 1) >> 1);
			D.b[2*i] = r; D.b[2*i+1] = (uint16_t)r >> 8;
		}
		goto done;
	}
	if (rep == 0xf3 && !opsz && op == 0xe6) { /* cvtdq2pd */
		D.d[0] = B.i[0]; D.d[1] = B.i[1]; goto done;
	}
	if (rep == 0xf2 && !opsz && op == 0xe6) { /* cvtpd2dq */
		D.i[0] = d_cvt(B.d[0]); D.i[1] = d_cvt(B.d[1]); D.u[2] = D.u[3] = 0; goto done;
	}
	if (rep == 0xf3 && !opsz && op == 0xb8) { /* popcnt r32, r/m32 */
		uint32_t v = mod == 3 ? g[modrm_reg[rm]] : *(uint32_t *)mem, c = 0;
		for (; v; v &= v - 1) c++;
		g[modrm_reg[reg]] = c;
		/* ZF = source was zero; OF SF AF CF PF cleared */
		g[G_EFL] = (g[G_EFL] & ~0x8d5UL) | (c ? 0 : 0x40);
		goto done_gpr;
	}
	if (!rep && opsz && op == 0x3a) { /* SSE4.1 with an imm8 */
		unsigned imm = *p++;
		uint32_t r32 = mod == 3 ? g[modrm_reg[rm]] : 0;
		switch (op3) {
		case 0x0e: /* pblendw */
			for (int i = 0; i < 8; i++) if (imm >> i & 1) { D.b[2*i] = B.b[2*i]; D.b[2*i+1] = B.b[2*i+1]; }
			goto done;
		case 0x0c: /* blendps */
			for (int i = 0; i < 4; i++) if (imm >> i & 1) D.u[i] = B.u[i];
			goto done;
		case 0x0d: /* blendpd */
			for (int i = 0; i < 2; i++) if (imm >> i & 1) { D.u[2*i] = B.u[2*i]; D.u[2*i+1] = B.u[2*i+1]; }
			goto done;
		case 0x14: case 0x15: case 0x16: case 0x17: { /* pextrb/w/d, extractps */
			int w = op3 == 0x14 ? 1 : op3 == 0x15 ? 2 : 4;
			unsigned i = imm & (16 / w - 1);
			uint32_t v = 0;
			for (int k = 0; k < w; k++) v |= (uint32_t)A.b[i * w + k] << (8 * k);
			if (mod == 3) g[modrm_reg[rm]] = v;
			else for (int k = 0; k < w; k++) mem[k] = v >> (8 * k);
			goto done_gpr;
		}
		case 0x20: /* pinsrb */
			D.b[imm & 15] = mod == 3 ? (unsigned char)r32 : B.b[0];
			goto done;
		case 0x22: /* pinsrd */
			D.u[imm & 3] = mod == 3 ? r32 : B.u[0];
			goto done;
		case 0x21: { /* insertps */
			uint32_t v = mod == 3 ? B.u[imm >> 6] : B.u[0];
			D.u[(imm >> 4) & 3] = v;
			for (int i = 0; i < 4; i++) if (imm >> i & 1) D.u[i] = 0;
			goto done;
		}
		}
		return -1;
	}
	if (!rep && opsz && op == 0x38) { /* SSE4.1 without an imm8 */
		switch (op3) {
		case 0x10: /* pblendvb, mask in xmm0 */
			for (int i = 0; i < 16; i++) if (x[0][i] & 0x80) D.b[i] = B.b[i];
			goto done;
		case 0x17: { /* ptest: ZF = !(A & B), CF = !(~A & B) */
			int z = 1, c = 1;
			for (int i = 0; i < 16; i++) { if (A.b[i] & B.b[i]) z = 0; if (~A.b[i] & B.b[i]) c = 0; }
			g[G_EFL] = (g[G_EFL] & ~0x8d5UL) | (z ? 0x40 : 0) | (c ? 1 : 0);
			goto done_gpr;
		}
		case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25:
		case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: {
			/* pmovsx/zx: bw bd bq wd wq dq */
			static const unsigned char from[6] = { 1, 1, 1, 2, 2, 4 }, to[6] = { 2, 4, 8, 4, 8, 8 };
			int k = op3 & 7, sx = op3 < 0x30, fw = from[k], tw = to[k];
			for (int i = 0; i < 16 / tw; i++) {
				uint64_t v = 0;
				for (int b = 0; b < fw; b++) v |= (uint64_t)B.b[i * fw + b] << (8 * b);
				if (sx && (v >> (8 * fw - 1) & 1)) v |= ~0ULL << (8 * fw);
				for (int b = 0; b < tw; b++) D.b[i * tw + b] = v >> (8 * b);
			}
			goto done;
		}
		case 0x29: /* pcmpeqq */
			for (int i = 0; i < 2; i++) {
				uint32_t e = A.u[2*i] == B.u[2*i] && A.u[2*i+1] == B.u[2*i+1] ? ~0u : 0;
				D.u[2*i] = D.u[2*i+1] = e;
			}
			goto done;
		case 0x2b: /* packusdw */
			for (int i = 0; i < 8; i++) {
				int32_t v = i < 4 ? A.i[i] : B.i[i - 4];
				uint16_t r = v < 0 ? 0 : v > 65535 ? 65535 : v;
				D.b[2*i] = r; D.b[2*i+1] = r >> 8;
			}
			goto done;
		case 0x38: case 0x3c: /* pminsb, pmaxsb */
			for (int i = 0; i < 16; i++) {
				int8_t a = A.b[i], b = B.b[i];
				D.b[i] = (op3 == 0x38) == (a < b) ? a : b;
			}
			goto done;
		case 0x39: case 0x3d: /* pminsd, pmaxsd */
			for (int i = 0; i < 4; i++) D.i[i] = (op3 == 0x39) == (A.i[i] < B.i[i]) ? A.i[i] : B.i[i];
			goto done;
		case 0x3a: case 0x3e: /* pminuw, pmaxuw */
			for (int i = 0; i < 8; i++) {
				unsigned a = A.b[2*i] | A.b[2*i+1] << 8, b = B.b[2*i] | B.b[2*i+1] << 8;
				unsigned r = (op3 == 0x3a) == (a < b) ? a : b;
				D.b[2*i] = r; D.b[2*i+1] = r >> 8;
			}
			goto done;
		case 0x3b: case 0x3f: /* pminud, pmaxud */
			for (int i = 0; i < 4; i++) D.u[i] = (op3 == 0x3b) == (A.u[i] < B.u[i]) ? A.u[i] : B.u[i];
			goto done;
		case 0x40: /* pmulld */
			for (int i = 0; i < 4; i++) D.u[i] = A.u[i] * B.u[i];
			goto done;
		}
	}
	return -1;
done:
	for (int i = 0; i < 16; i++) x[reg][i] = D.b[i];
done_gpr:
	g[G_EIP] = (unsigned long)p;
	return 0;
}


/* x87 instructions iSH lacks: fyl2xp1, fprem1, fptan, fsincos (GCC inlines
 * fprem1 for remainder(), for example). The interrupted code's register
 * stack is live here (iSH keeps no FPU state in signal frames). iSH does
 * not track empty registers either, so pop all eight, compute with long
 * double C code on a free stack, and push the result back so that every
 * register and TOP end as the instruction would leave them. */

/* x87 helpers for the emulation below. They must not use libc's
 * log1pl/remquol: on i386 musl those are the very fyl2xp1/fprem1
 * instructions being emulated. */
static long double x_log1p(long double x)
{
	volatile long double u = 1.0L + x;
	long double l;
	if (u == 1.0L || __builtin_isnan(x)) return x;
	if (__builtin_isinf(x) && x > 0) return x;
	if (__builtin_fabsl(x) < 0.25L) {
		/* log1p(x) = 2 atanh(s), s = x / (2 + x), |s| < 1/7: the odd
		 * series reaches 64-bit precision in 12 terms. iSH's fyl2x
		 * works in double precision, too coarse near 1. */
		long double t = x / (2.0L + x), t2 = t * t, sum = 0;
		for (int k = 23; k >= 1; k -= 2) sum = sum * t2 + 1.0L / k;
		return 2 * t * sum;
	}
	__asm__("fldln2; fxch; fyl2x" : "=t"(l) : "0"((long double)u));
	return l;
}

static long double x_fmod(long double x, long double y)
{
	/* iSH's fprem gives the exact remainder in one step */
	long double r;
	__asm__("fprem" : "=t"(r) : "0"(x), "u"(y));
	return r;
}

/* IEEE remainder of x / y with the low 3 bits of the quotient, like
 * fprem1. iSH's fprem reports no quotient bits, so recover them from a
 * second remainder modulo 8|y|. */
static long double x_remquo(long double x, long double y, int *quo)
{
	long double ax = __builtin_fabsl(x), ay = __builtin_fabsl(y), r, r8, y8;
	unsigned k;
	*quo = 0;
	if (__builtin_isnan(x) || __builtin_isnan(y) || __builtin_isinf(x) || y == 0) return (x * y) / (x * y);
	if (__builtin_isinf(y)) return x;
	r = x_fmod(ax, ay);
	y8 = ay * 8;
	r8 = __builtin_isinf(y8) ? ax : x_fmod(ax, y8);
	k = (unsigned)(long long)((r8 - r) / ay + 0.5L) & 7;
	if (2 * r > ay || (2 * r == ay && (k & 1))) {
		r -= ay;
		k = (k + 1) & 7;
	}
	if (__builtin_signbit(x)) r = -r;
	*quo = (__builtin_signbit(x) != __builtin_signbit(y)) ? -(int)k : (int)k;
	return r;
}

static int x87_emulate(unsigned long *g)
{
	unsigned char *p = (unsigned char *)g[G_EIP];
	if (p[0] != 0xd9) return -1;
	int op = p[1];
	if (op != 0xf9 && op != 0xf5 && op != 0xf2 && op != 0xfb) return -1;

	long double st[8], f[8];
	volatile long double a, b;
	int q = 0, d = 0, i;
	for (i = 0; i < 8; i++) __asm__ volatile("fstpt %0" : "=m"(st[i]));
	for (i = 0; i < 8; i++) f[i] = st[i];

	switch (op) {
	case 0xf9: /* fyl2xp1: st1 = st1 * log2(st0 + 1), pop */
		for (i = 0; i < 7; i++) f[i] = st[i + 1];
		f[0] = st[1] * (x_log1p(st[0]) / 0.693147180559945309417232121458176568L);
		d = 1;
		break;
	case 0xf5: /* fprem1: st0 = IEEE remainder of st0 / st1 */
		f[0] = x_remquo(st[0], st[1], &q);
		break;
	case 0xf2: /* fptan: st0 = tan(st0), then push 1.0 */
	case 0xfb: /* fsincos: st0 = sin(st0), then push cos(st0) */
		__asm__("fsin" : "=t"(a) : "0"(st[0]));
		__asm__("fcos" : "=t"(b) : "0"(st[0]));
		for (i = 7; i > 1; i--) f[i] = st[i - 1];
		f[1] = op == 0xf2 ? a / b : a;
		f[0] = op == 0xf2 ? 1.0L : b;
		d = -1;
		break;
	}
	/* after 8 pops TOP is back where it started; 8 - d pushes leave it
	 * moved by d, with f[0] in st0 (the first of 9 pushes is overwritten) */
	if (d < 0) __asm__ volatile("fldt %0" :: "m"(f[7]));
	for (i = (d > 0 ? 6 : 7); i >= 0; i--) __asm__ volatile("fldt %0" :: "m"(f[i]));
	{
		/* C2 = 0 (complete); fprem1 puts quotient bits in C0, C3, C1 */
		unsigned short env[14];
		__asm__ volatile("fnstenv %0" : "=m"(env));
		env[2] &= ~0x4700;
		if (op == 0xf5) {
			unsigned uq = q < 0 ? -q : q;
			env[2] |= (uq & 1 ? 0x0200 : 0) | (uq & 2 ? 0x4000 : 0) | (uq & 4 ? 0x0100 : 0);
		}
		__asm__ volatile("fldenv %0" :: "m"(env));
	}
	g[G_EIP] += 2;
	return 0;
}

static int fix_rep_prefix(unsigned long *g);
static void translate_site(unsigned char *ip, unsigned n);

void __ish_emu_sse(void *ctx, unsigned char (*x)[16], siginfo_t *si)
{
	unsigned long *g = gregs(ctx);
	unsigned char *ip = (unsigned char *)g[G_EIP];
	if (fix_rep_prefix(g) == 0) return;
	if (x87_emulate(g) == 0) return;
	if (emulate(g, x) < 0) {
		forward(SIGILL, si, ctx);
		return;
	}
	/* most emulated instructions sit in loops: from the second time on,
	 * run them through __ish_xlat_thunk instead of a signal */
	translate_site(ip, (unsigned)((unsigned char *)g[G_EIP] - ip));
}

/* called by __ish_xlat_thunk with g[G_EIP] pointing at the copy of the
 * instruction; it was emulated once already, so this cannot fail */
hidden void __ish_xlat_emulate(unsigned long *g, unsigned char (*x)[16])
{
	emulate(g, x);
}

#pragma GCC push_options
#pragma GCC target("general-regs-only")

/* ---------- SIGSEGV: gs prefix lost before 0x66 ---------- */

static int is_prefix(unsigned c)
{
	switch (c) {
	case 0x26: case 0x2e: case 0x36: case 0x3e: case 0x64: case 0x65:
	case 0x66: case 0x67: case 0xf0: case 0xf2: case 0xf3:
		return 1;
	}
	return 0;
}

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

/* protection of the mapping holding addr, from /proc/self/maps; -1 if unknown */
/* the protection of the mapping holding addr, and the file and offset
 * behind it if path is given ("" when anonymous) */
static int map_of(unsigned long addr, char *path, unsigned long *foff)
{
	char buf[2048];
	long keep = 0, got;
	int fd = R(NR_open, "/proc/self/maps", 02000000, 0, 0, 0, 0), prot = -1;
	if (path) path[0] = 0;
	if (fd < 0) return -1;
	while (prot < 0 && (got = R(NR_read, fd, buf + keep, sizeof buf - keep, 0, 0, 0)) > 0) {
		char *q = buf, *end = buf + keep + got, *nl;
		for (;;) {
			for (nl = q; nl < end && *nl != '\n'; nl++);
			if (nl == end) break;
			const char *t = q;
			unsigned long s = hexval(&t), e;
			if (*t == '-') {
				t++;
				e = hexval(&t);
				if (*t == ' ' && addr >= s && addr < e && nl - t > 4) {
					prot = (t[1] == 'r') | (t[2] == 'w') << 1 | (t[3] == 'x') << 2;
					/* " rwxp offset dev inode path" */
					const char *u = t + 6;
					unsigned long off = hexval(&u);
					while (u < nl && *u != '/') u++;
					long n = nl - u;
					if (path && n > 0 && n < 256) {
						for (long i = 0; i < n; i++) path[i] = u[i];
						path[n] = 0;
						*foff = off + (addr - s);
					}
				}
			}
			q = nl + 1;
		}
		keep = end - q;
		if (keep == sizeof buf) keep = 0;
		for (long i = 0; i < keep; i++) buf[i] = q[i];
	}
	R(NR_close, fd, 0, 0, 0, 0, 0);
	return prot;
}

/* Write a fix of the same length into the file the code came from, so
 * later processes never trap on it. Only for rewrites a real CPU runs
 * the same way (a prefix it ignores, prefixes reordered), and only if
 * the file still holds the old bytes there. The code ran, so these are
 * instructions, never data. Errors (no write access) are ignored. */
#define NR_pread64 180
#define NR_pwrite64 181
static void persist(const char *path, unsigned long foff, const unsigned char *old, const unsigned char *new, int n)
{
	if (path[0] != '/') return;
	for (const char *q = path; *q; q++)
		if (*q == '(') return;   /* " (deleted)": a temporary copy of ours */
	long fd = R(NR_open, path, 02 | 02000000 /* O_RDWR|O_CLOEXEC */, 0, 0, 0, 0);
	if (fd < 0) return;
	unsigned char cur[16];
	if (R(NR_pread64, fd, cur, n, foff, 0, 0) == n) {
		int same = 1;
		for (int i = 0; i < n; i++) same &= cur[i] == old[i];
		if (same) R(NR_pwrite64, fd, new, n, foff, 0, 0);
	}
	R(NR_close, fd, 0, 0, 0, 0, 0);
}

/* Replace code pages with patched copies. iSH keeps running code it has
 * already translated when that code is overwritten in place, but drops
 * the translations of pages that are unmapped. Mapping a file over the
 * pages replaces them in one step, so other threads never see a gap:
 * write the new bytes to a temporary file, mmap it with MAP_FIXED, and
 * unlink it (the mapping keeps the data). */
#define NR_write 4
#define NR_unlink 10
#define NR_getpid 20
#define NR_sched_yield 158
static volatile int code_lock;
static unsigned char code_buf[8192];
static unsigned code_seq;

/* Pages replaced by replace_code map a temporary file from then on;
 * remember which file each came from, for persist. */
static struct { unsigned long page, foff; char path[120]; } origin[32];
static int n_origin;

static void note_origin(unsigned long page, unsigned long len)
{
	for (unsigned long p = page; p < page + len; p += 4096) {
		int i;
		for (i = 0; i < n_origin && origin[i].page != p; i++) ;
		if (i < n_origin || n_origin == 32) continue;
		char path[256];
		unsigned long foff = 0;
		map_of(p, path, &foff);
		int l = 0;
		while (path[l] && l < 119) l++;
		if (!path[0] || path[l]) continue;   /* anonymous, or too long */
		for (int k = 0; k <= l; k++) origin[n_origin].path[k] = path[k];
		origin[n_origin].page = p, origin[n_origin].foff = foff;
		n_origin++;
	}
}

/* the file and offset behind addr, as the program mapped it */
static void file_of(unsigned long addr, char *path, unsigned long *foff)
{
	for (int i = 0; i < n_origin; i++)
		if (addr - origin[i].page < 4096) {
			for (int k = 0; (path[k] = origin[i].path[k]); k++) ;
			*foff = origin[i].foff + (addr - origin[i].page);
			return;
		}
	map_of(addr, path, foff);
}

static int replace_code(unsigned long page, unsigned long len, int prot)
{
	note_origin(page, len);
	/* no pointer tables: the blob must stay free of relocations */
	static const char dirs[] = "/dev/shm/\0/tmp/\0/var/tmp/\0";
	char path[64];
	for (const char *dir = dirs; *dir; ) {
		/* path = dir + ".ish-compat-" + pid + "-" + seq */
		char *q = path;
		while (*dir) *q++ = *dir++;
		dir++;
		for (const char *c = ".ish-compat-"; *c; ) *q++ = *c++;
		unsigned long v[2] = { (unsigned long)R(NR_getpid, 0, 0, 0, 0, 0, 0), code_seq++ };
		for (int k = 0; k < 2; k++) {
			char t[12];
			int m = 0;
			do t[m++] = '0' + v[k] % 10; while (v[k] /= 10);
			while (m) *q++ = t[--m];
			if (!k) *q++ = '-';
		}
		*q = 0;
		long fd = R(NR_open, path, 0302 | 02000000 /* O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC */, 0600, 0, 0, 0);
		if (fd < 0) continue;
		long w = R(NR_write, fd, code_buf, len, 0, 0, 0);
		long r = -1;
		if (w == (long)len)
			r = R(NR_mmap2, page, len, prot, 0x12 /* MAP_PRIVATE|MAP_FIXED */, fd, 0);
		R(NR_unlink, path, 0, 0, 0, 0, 0);
		R(NR_close, fd, 0, 0, 0, 0, 0);
		if (r == (long)page) return 0;
		if (w == (long)len) return -1; /* the old pages may be gone: give up */
	}
	return -1;
}

/* ---------- translation of emulated instructions ----------
 * An instruction of at least 5 bytes is replaced by "jmp stub" plus nops.
 * The stub (15 bytes) and a copy of the instruction live in a pool of
 * fresh pages, which iSH has never translated. Shorter instructions
 * cannot hold the jump without overwriting the next instruction, which
 * might be a branch target, so they stay on the signal path. */
hidden void __ish_xlat_thunk(void);
#define POOL_SIZE 65536
#define SITE_SIZE 32
static unsigned char *pool;
static unsigned pool_used;

static void translate_site(unsigned char *ip, unsigned n)
{
	if (n < 5 || n > 15) return;
	while (__sync_lock_test_and_set(&code_lock, 1)) R(NR_sched_yield, 0, 0, 0, 0, 0, 0);
	if (ip[0] == 0xe9) goto out; /* another thread translated it */
	if (!pool || pool_used + SITE_SIZE > POOL_SIZE) {
		long m = R(NR_mmap2, 0, POOL_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC,
		           0x22 /* MAP_PRIVATE|MAP_ANONYMOUS */, -1, 0);
		if ((unsigned long)m > -4096UL) goto out;
		pool = (unsigned char *)m;
		pool_used = 0;
	}
	unsigned char *st = pool + pool_used, *copy = st + 16;
	for (unsigned i = 0; i < n; i++) copy[i] = ip[i];
	unsigned long next = (unsigned long)ip + n;
	st[0] = 0x68; /* push $next */
	for (int i = 0; i < 4; i++) st[1 + i] = next >> (8 * i);
	st[5] = 0x68; /* push $copy */
	for (int i = 0; i < 4; i++) st[6 + i] = (unsigned long)copy >> (8 * i);
	long rel = (long)__ish_xlat_thunk - (long)(st + 15);
	st[10] = 0xe9; /* jmp __ish_xlat_thunk */
	for (int i = 0; i < 4; i++) st[11 + i] = rel >> (8 * i);

	unsigned long page = (unsigned long)ip & -4096UL;
	unsigned long len = ((unsigned long)ip + n - page + 4095) & -4096UL;
	int prot = map_of((unsigned long)ip, 0, 0);
	if (prot < 0) prot = PROT_READ | PROT_EXEC;
	for (unsigned long i = 0; i < len; i++) code_buf[i] = ((unsigned char *)page)[i];
	unsigned char *at = code_buf + ((unsigned long)ip - page);
	rel = (long)st - (long)(ip + 5);
	at[0] = 0xe9;
	for (int i = 0; i < 4; i++) at[1 + i] = rel >> (8 * i);
	for (unsigned i = 5; i < n; i++) at[i] = 0x90;
	if (replace_code(page, len, prot) == 0) pool_used += SITE_SIZE;
out:
	__sync_lock_release(&code_lock);
}

/* ---------- SIGILL: rep prefix on a non-string instruction ----------
 * x86 ignores rep/repne in front of instructions other than the string
 * ones, and some hand-written code uses them as padding or branch hints
 * (OpenBLAS's KATMAI kernels: "rep dec %esi; rep jne", "rep fmul").
 * iSH treats them as illegal.
 * Replace the prefix with a ds segment prefix, which iSH ignores and which
 * has no effect on these instructions either, so the code then runs at
 * full speed. */
static int fix_rep_prefix(unsigned long *g)
{
	unsigned char *ip = (unsigned char *)g[G_EIP];
	int n, rep = -1;
	for (n = 0; n < 4 && is_prefix(ip[n]); n++)
		if (ip[n] == 0xf2 || ip[n] == 0xf3) rep = n;
	if (rep < 0) return -1;
	unsigned op = ip[n], op2 = ip[n + 1];
	/* everything but the string instructions, pause, and 0f-escaped
	 * opcodes, where f2/f3 select a different (SSE) instruction; of
	 * those, only the jcc rel32 forms ignore the prefix */
	int string = (op >= 0xa4 && op <= 0xa7) || (op >= 0xaa && op <= 0xaf) || (op >= 0x6c && op <= 0x6f);
	int harmless = (op != 0x0f && op != 0x90 && !string && !is_prefix(op))
		|| (op == 0x0f && op2 >= 0x80 && op2 <= 0x8f);
	if (!harmless) return -1;

	unsigned long page = (unsigned long)ip & -4096UL;
	unsigned long len = ((unsigned long)ip + rep + 1 - page + 4095) & -4096UL;
	char path[256];
	unsigned long foff = 0;
	int prot = map_of((unsigned long)ip, 0, 0);
	if (prot < 0) prot = PROT_READ | PROT_EXEC;
	while (__sync_lock_test_and_set(&code_lock, 1)) R(NR_sched_yield, 0, 0, 0, 0, 0, 0);
	file_of((unsigned long)ip + rep, path, &foff);
	int ok = 1;
	if (ip[rep] == 0xf2 || ip[rep] == 0xf3) {
		for (unsigned long i = 0; i < len; i++) code_buf[i] = ((unsigned char *)page)[i];
		code_buf[(unsigned long)ip - page + rep] = 0x3e;
		persist(path, foff, ip + rep, (const unsigned char *)"\x3e", 1);
		ok = replace_code(page, len, prot) == 0;
	}
	__sync_lock_release(&code_lock);
	return ok ? 0 : -1;
}

/* ---------- SIGSEGV: code written in place ----------
 * iSH runs its old translation of code that a program rewrites in place:
 * its emulated writes never drop translations; only unmapping a page, or
 * a kernel-side write (a copy-on-write fault, /proc/PID/mem) does. A JIT
 * that writes code into writable and executable memory (V8, so Node.js
 * and npm) then runs stale code: wrong results, crashes. iSH ignores
 * PROT_EXEC and PROT_READ, so the only fault to catch is a write to a
 * read-only page. Such memory is therefore kept read-only but for the
 * last few pages written: a write elsewhere faults, and the handler drops
 * that page's translations (a write of one of its bytes through
 * /proc/PID/mem, which also gives the page a private copy, atomically),
 * makes it writable, and makes the least recently opened one read-only
 * again. Four stay open, so a write across two pages, or two threads
 * writing, cannot make them take turns forever. Every change to the
 * memory map (a JIT's garbage collector makes some) closes them all. A
 * page rewritten after it ran, while it is still open, keeps stale code;
 * JITs rarely do that.
 * __ish_jit_map sees every successful mmap2, mprotect and munmap. */
static struct { unsigned long s, e; } jitr[64];   /* page aligned, sorted */
static int njit;
static unsigned long jit_open[4];                  /* writable pages, oldest first; 0: none */
static volatile int jit_lock;

/* forget [s, e): it was unmapped or remapped */
static void jit_cut(unsigned long s, unsigned long e)
{
	for (int i = 0; i < 4; i++)
		if (jit_open[i] >= s && jit_open[i] < e) jit_open[i] = 0;
	for (int i = 0; i < njit; i++) {
		unsigned long a = jitr[i].s, b = jitr[i].e;
		if (b <= s || a >= e) continue;
		if (a < s && b > e) {                      /* split */
			if (njit == 64) { jitr[i].e = s; continue; }
			for (int k = njit; k > i + 1; k--) jitr[k] = jitr[k - 1];
			jitr[i].e = s, jitr[i + 1].s = e, jitr[i + 1].e = b, njit++;
			return;
		}
		if (a < s) jitr[i].e = s;
		else if (b > e) jitr[i].s = e;
		else { for (int k = i; k < njit - 1; k++) jitr[k] = jitr[k + 1]; njit--, i--; }
	}
}

static int jit_add(unsigned long s, unsigned long e)
{
	int i = 0;
	while (i < njit && jitr[i].e < s) i++;
	if (i < njit && jitr[i].s <= e) {              /* touches region i: merge */
		if (s < jitr[i].s) jitr[i].s = s;
		if (e > jitr[i].e) jitr[i].e = e;
		while (i + 1 < njit && jitr[i + 1].s <= jitr[i].e) {
			if (jitr[i + 1].e > jitr[i].e) jitr[i].e = jitr[i + 1].e;
			for (int k = i + 1; k < njit - 1; k++) jitr[k] = jitr[k + 1];
			njit--;
		}
		return 1;
	}
	if (njit == 64) return 0;
	for (int k = njit; k > i; k--) jitr[k] = jitr[k - 1];
	jitr[i].s = s, jitr[i].e = e, njit++;
	return 1;
}

/* r: the result of a successful call */
hidden void __ish_jit_map(long nr, long r, unsigned long a, unsigned long len, long prot)
{
	unsigned long s = (nr == NR_mmap2 ? (unsigned long)r : a) & -4096UL;
	unsigned long e = (s + len + 4095) & -4096UL;
	int rwx = nr != NR_munmap && (prot & (PROT_WRITE | PROT_EXEC)) == (PROT_WRITE | PROT_EXEC);
	if (!rwx && !njit) return;
	while (__sync_lock_test_and_set(&jit_lock, 1)) R(NR_sched_yield, 0, 0, 0, 0, 0, 0);
	for (int i = 0; i < 4; i++)
		if (jit_open[i]) {
			if (jit_open[i] < s || jit_open[i] >= e)
				R(NR_mprotect, jit_open[i], 4096, PROT_READ | PROT_EXEC, 0, 0, 0);
			jit_open[i] = 0;
		}
	jit_cut(s, e);
	if (rwx && jit_add(s, e)) R(NR_mprotect, s, e - s, prot & ~PROT_WRITE, 0, 0, 0);
	__sync_lock_release(&jit_lock);
}

/* drop iSH's translations of one page: rewrite a byte of it through
 * /proc/PID/mem (opened again after a fork) */
static int jit_memfd = -1, jit_pid;
static void jit_flush(unsigned long page)
{
	long pid = R(NR_getpid, 0, 0, 0, 0, 0, 0);
	if (pid != jit_pid) {
		char path[24] = "/proc/", *q = path + 6, t[12];
		int n = 0;
		for (long v = pid; v; v /= 10) t[n++] = '0' + v % 10;
		while (n) *q++ = t[--n];
		for (const char *m = "/mem"; (*q++ = *m++); ) ;
		if (jit_memfd >= 0) R(NR_close, jit_memfd, 0, 0, 0, 0, 0);
		jit_memfd = R(NR_open, path, 02 | 02000000 /* O_RDWR|O_CLOEXEC */, 0, 0, 0, 0);
		jit_pid = pid;
	}
	unsigned char b = *(volatile unsigned char *)page;
	if (jit_memfd >= 0) R(NR_pwrite64, jit_memfd, &b, 1, page, 0, 0);
}

static int jit_fault(unsigned long addr)
{
	unsigned long page = addr & -4096UL;
	int hit = 0;
	while (__sync_lock_test_and_set(&jit_lock, 1)) R(NR_sched_yield, 0, 0, 0, 0, 0, 0);
	for (int i = 0; i < njit && !hit; i++) hit = page >= jitr[i].s && page < jitr[i].e;
	int open = 0;
	for (int i = 0; i < 4; i++) open |= jit_open[i] == page;
	if (hit && !open) {
		if (jit_open[0]) R(NR_mprotect, jit_open[0], 4096, PROT_READ | PROT_EXEC, 0, 0, 0);
		for (int i = 0; i < 3; i++) jit_open[i] = jit_open[i + 1];
		jit_flush(page);
		R(NR_mprotect, page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, 0, 0, 0);
		jit_open[3] = page;
	}
	__sync_lock_release(&jit_lock);
	return hit;
}

static void ish_sigsegv(int sig, siginfo_t *si, void *ctx)
{
	unsigned long *g = gregs(ctx);
	unsigned char *ip = (unsigned char *)g[G_EIP];
	unsigned long addr = (unsigned long)si->si_addr;
	int n, gs = -1, os = -1;

	if (njit && jit_fault(addr)) return;   /* retry the write */

	for (n = 0; n < 5 && is_prefix(ip[n]); n++) {
		if (ip[n] == 0x65) gs = n;
		if (ip[n] == 0x66 && os < 0) os = n;
	}
	/* a gs-relative TLS access that lost its segment base lands just
	 * below 4 GiB, where nothing is mapped */
	if (gs < 0 || os < 0 || addr < 0xffff0000UL) {
		forward(SIGSEGV, si, ctx);
		return;
	}
	if (gs > os) return; /* already reordered (by another thread): retry */

	unsigned char fixed[5];
	int k = 0;
	fixed[k++] = 0x66;
	for (int i = 0; i < n; i++) if (i != os) fixed[k++] = ip[i];

	unsigned long page = (unsigned long)ip & -4096UL;
	unsigned long len = ((unsigned long)ip + n - page + 4095) & -4096UL;
	char path[256];
	unsigned long foff = 0;
	int prot = map_of((unsigned long)ip, 0, 0);
	if (prot < 0) prot = PROT_READ | PROT_EXEC;
	while (__sync_lock_test_and_set(&code_lock, 1)) R(NR_sched_yield, 0, 0, 0, 0, 0, 0);
	file_of((unsigned long)ip, path, &foff);
	if (ip[gs] != 0x65 || ip[os] != 0x66) {
		/* another thread fixed it meanwhile */
		__sync_lock_release(&code_lock);
		return;
	}
	for (unsigned long i = 0; i < len; i++) code_buf[i] = ((unsigned char *)page)[i];
	for (int i = 0; i < n; i++) code_buf[(unsigned long)ip - page + i] = fixed[i];
	persist(path, foff, ip, fixed, n);
	int ok = replace_code(page, len, prot) == 0;
	__sync_lock_release(&code_lock);
	if (!ok) forward(SIGSEGV, si, ctx);
}

/* ---------- installation ---------- */

static void install(int sig, void (*h)(int, siginfo_t *, void *))
{
	struct k_sigaction old, ka = {
		.handler = (void (*)(int))(void (*)(void))h,
		/* no restorer: iSH always returns through its vDSO, and the
		 * stubs return through __ish_sigreturn */
		.flags = SA_SIGINFO,
	};
	int i = slot(sig);
	if (R(NR_rt_sigaction, sig, 0, &old, _NSIG/8, 0, 0) == 0 && old.handler == SIG_DFL
	    && R(NR_rt_sigaction, sig, &ka, 0, _NSIG/8, 0, 0) == 0) {
		owned[i] = 1;
		app_act[i] = old;
	}
}

/* SIGSYS: the syscall in eax does not exist in this iSH. Emulate it like
 * a call that returned ENOSYS; __ish_fix also marks it so later calls
 * through %gs:16 skip the real syscall (and the signal). */
hidden long __ish_fix(long, long, long, long, long, long, long, long);
hidden void __ish_sigsys(int, siginfo_t *, void *);
extern hidden unsigned char __ish_skip[512];

hidden void __ish_emu_sys(void *ctx, unsigned char (*x)[16])
{
	unsigned long *g = gregs(ctx);
	if (g[G_EAX] < 512) __ish_skip[g[G_EAX]] = 1;   /* missing: not called again (ISH_STRACE) */
	g[G_EAX] = __ish_fix(-ENOSYS, g[G_EAX], g[G_EBX], g[G_ECX], g[G_EDX],
	                     g[G_ESI], g[G_EDI], g[G_EBP]);
}

void __ish_install_traps(void)
{
	install(SIGSYS, __ish_sigsys);
	install(SIGILL, __ish_sigill);
	install(SIGSEGV, ish_sigsegv);
}

#pragma GCC pop_options
