/* Runs every SSE-family instruction encoding once per input set and
 * prints a hash of the resulting registers, flags and memory, or the
 * signal it raised. scripts/insn-probe.sh runs it natively and in iSH
 * (without and with the layer) and compares, which tells which
 * instructions iSH lacks, which it gets wrong, and which the layer
 * emulates correctly.
 *   insn-probe            one line per encoding: bytes, then results */
#define _GNU_SOURCE
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "../../compat/x86len.h"

struct state {
	unsigned char xmm[8][16];   /* 0 */
	unsigned char mm[8][8];     /* 128 */
	uint32_t g[8];              /* 192: eax ecx edx ebx esi edi ebp - */
	uint32_t flags;             /* 224 */
};
struct state *g_in, *g_out;
void *g_code;
uint32_t g_saved_esp;
void run_code(void);
__asm__(
	".text\n.globl run_code\nrun_code:\n"
	"pushal\n movl %esp,g_saved_esp\n movl g_in,%eax\n"
	"movups 0(%eax),%xmm0\n movups 16(%eax),%xmm1\n movups 32(%eax),%xmm2\n movups 48(%eax),%xmm3\n"
	"movups 64(%eax),%xmm4\n movups 80(%eax),%xmm5\n movups 96(%eax),%xmm6\n movups 112(%eax),%xmm7\n"
	"movq 128(%eax),%mm0\n movq 136(%eax),%mm1\n movq 144(%eax),%mm2\n movq 152(%eax),%mm3\n"
	"movq 160(%eax),%mm4\n movq 168(%eax),%mm5\n movq 176(%eax),%mm6\n movq 184(%eax),%mm7\n"
	"movl 196(%eax),%ecx\n movl 200(%eax),%edx\n movl 204(%eax),%ebx\n movl 208(%eax),%esi\n"
	"movl 212(%eax),%edi\n movl 216(%eax),%ebp\n pushl 224(%eax)\n popfl\n movl 192(%eax),%eax\n"
	"call *g_code\n"
	"pushfl\n pushl %eax\n movl g_out,%eax\n popl 192(%eax)\n popl 224(%eax)\n"
	"movl %ecx,196(%eax)\n movl %edx,200(%eax)\n movl %ebx,204(%eax)\n movl %esi,208(%eax)\n"
	"movl %edi,212(%eax)\n movl %ebp,216(%eax)\n"
	"movups %xmm0,0(%eax)\n movups %xmm1,16(%eax)\n movups %xmm2,32(%eax)\n movups %xmm3,48(%eax)\n"
	"movups %xmm4,64(%eax)\n movups %xmm5,80(%eax)\n movups %xmm6,96(%eax)\n movups %xmm7,112(%eax)\n"
	"movq %mm0,128(%eax)\n movq %mm1,136(%eax)\n movq %mm2,144(%eax)\n movq %mm3,152(%eax)\n"
	"movq %mm4,160(%eax)\n movq %mm5,168(%eax)\n movq %mm6,176(%eax)\n movq %mm7,184(%eax)\n"
	"emms\n movl g_saved_esp,%esp\n popal\n ret\n");

static sigjmp_buf env;
static void on_sig(int sig) { siglongjmp(env, sig); }

static unsigned char buf[4096] __attribute__((aligned(64)));

static uint32_t fnv(uint32_t h, const void *p, size_t n)
{
	for (size_t i = 0; i < n; i++) h = (h ^ ((const unsigned char *)p)[i]) * 16777619u;
	return h;
}

static void fill(struct state *s, unsigned seed)
{
	static const float f[] = { 1.5f, -2.25f, 0.0f, 3.0e7f, -0.0f, 1e-30f, 7.0f, 0.0f / 0.0f };
	static const double d[] = { 2.5, -1.0 / 3.0, 1e300, -0.0 };
	uint32_t x = 0x9e3779b9u * (seed + 1);
	for (int r = 0; r < 8; r++) {
		if ((r + seed) % 3 == 0) memcpy(s->xmm[r], &f[(r + seed) % 5], 12), memcpy(s->xmm[r] + 12, &f[(r * 3 + seed) % 8], 4);
		else if ((r + seed) % 3 == 1) memcpy(s->xmm[r], &d[(r + seed) % 3], 16);
		else for (int i = 0; i < 16; i++) x = x * 1103515245u + 12345u, s->xmm[r][i] = x >> 24;
		for (int i = 0; i < 8; i++) x = x * 1103515245u + 12345u, s->mm[r][i] = x >> 24;
	}
	for (int i = 0; i < 4096; i++) x = x * 1103515245u + 12345u, buf[i] = x >> 24;
	s->g[0] = 0x12345678u + seed;
	s->g[1] = (uint32_t)(uintptr_t)(buf + 256);   /* ecx: memory operand */
	s->g[2] = 0x80000001u;
	s->g[3] = 0x0000ffffu;
	s->g[4] = (uint32_t)(uintptr_t)(buf + 512);   /* esi */
	s->g[5] = (uint32_t)(uintptr_t)(buf + 768);   /* edi (maskmov) */
	s->g[6] = 7;
	s->flags = 0x202 | (seed & 1);
}

/* one encoding: returns a hash, or a negative signal number */
static long long probe(const unsigned char *code, unsigned len, unsigned seed)
{
	struct state in, out;
	fill(&in, seed);
	memset(&out, 0, sizeof out);
	unsigned char *page = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (page == MAP_FAILED) return -999;
	memcpy(page, code, len);
	page[len] = 0xc3;
	g_in = &in, g_out = &out, g_code = page;
	int sig = sigsetjmp(env, 1);
	if (!sig) run_code();
	else __asm__ volatile("emms");
	munmap(page, 4096);   /* iSH drops its translation only on unmap */
	if (sig) return -sig;
	for (int i = 0; i < 8; i++)   /* pointers into buf: position independent */
		if (out.g[i] - (uint32_t)(uintptr_t)buf < sizeof buf) out.g[i] -= (uint32_t)(uintptr_t)buf;
	uint32_t h = fnv(2166136261u, out.xmm, sizeof out.xmm);
	h = fnv(h, out.mm, sizeof out.mm);
	h = fnv(h, out.g, sizeof out.g);
	uint32_t fl = out.flags & 0x8d5;
	h = fnv(h, &fl, 4);
	h = fnv(h, buf + 256, 64);
	h = fnv(h, buf + 768, 16);
	return h;
}

static void one(const unsigned char *b, unsigned n)
{
	struct x86_insn d;
	unsigned char code[16];
	memcpy(code, b, n);
	memset(code + n, 0x1b, sizeof code - n);   /* immediate, if any */
	unsigned len = x86_insn(code, sizeof code, &d);
	if (!len) return;
	for (unsigned i = 0; i < len; i++) printf("%02x", code[i]);
	for (unsigned s = 0; s < 3; s++) {
		long long r = probe(code, len, s);
		if (r < 0) printf(" S%lld", -r);
		else printf(" %08llx", r);
	}
	putchar('\n');
	fflush(stdout);
}

static int skip0f(unsigned op)
{
	/* not SIMD, or not safe to run here */
	return op < 0x10 || (op >= 0x18 && op <= 0x27) || (op >= 0x30 && op <= 0x3f && op != 0x38 && op != 0x3a)
	    || (op >= 0x40 && op <= 0x4f) || (op >= 0x80 && op <= 0xb7 && op != 0xb8) || op == 0xb9 || op == 0xba
	    || op == 0xbb || op == 0xbe || op == 0xbf || op == 0xc0 || op == 0xc1 || op == 0xc7
	    || (op >= 0xc8 && op <= 0xcf) || op == 0xff || op == 0x38 || op == 0x3a;
}

int main(void)
{
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_sig;
	sa.sa_flags = SA_NODEFER;
	sigaction(SIGILL, &sa, 0);
	sigaction(SIGSEGV, &sa, 0);
	sigaction(SIGBUS, &sa, 0);
	sigaction(SIGFPE, &sa, 0);
	static const unsigned char pfx[] = { 0, 0x66, 0xf2, 0xf3 };
	static const unsigned char modrm[] = { 0xc2, 0x01 };   /* xmm0,xmm2 (edx) / [ecx] */
	for (unsigned p = 0; p < 4; p++)
		for (unsigned m = 0; m < 2; m++) {
			for (unsigned op = 0; op < 256; op++) {
				if (skip0f(op)) continue;
				unsigned char b[8], n = 0;
				if (pfx[p]) b[n++] = pfx[p];
				b[n++] = 0x0f, b[n++] = op, b[n++] = modrm[m];
				one(b, n);
			}
			for (unsigned map = 0x38; map <= 0x3a; map += 2)
				for (unsigned op = 0; op < 256; op++) {
					unsigned char b[8], n = 0;
					if (pfx[p]) b[n++] = pfx[p];
					b[n++] = 0x0f, b[n++] = map, b[n++] = op, b[n++] = modrm[m];
					one(b, n);
				}
		}
	return 0;
}
