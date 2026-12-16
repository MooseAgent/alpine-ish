/* Runs SSE/SSE2 instructions with fixed inputs and prints the results, one
 * child process per instruction so a SIGILL only loses that line.
 * Compare the output from iSH with a native run. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/wait.h>

static float fa[4] __attribute__((aligned(16))) = { 1.5f, -2.25f, 9.0f, -0.0f };
static float fb[4] __attribute__((aligned(16))) = { 2.0f, -3.0f, 4.0f, 7.5f };
static double da[2] __attribute__((aligned(16))) = { 2.5, -16.0 };
static double db[2] __attribute__((aligned(16))) = { 0.5, -4.0 };
static int32_t ia[4] __attribute__((aligned(16))) = { 7, -8, 123456789, -2147483647 };
static float fr[4] __attribute__((aligned(16))) = { 2.5f, 3.5f, -1.5f, 1e10f };

static void hex(const void *p, int n) { const unsigned char *b = p; for (int i = 0; i < n; i++) printf("%02x", b[i]); }

#define OPX(name, asmtext, src, dst) static void name(void) { \
	unsigned char out[16] __attribute__((aligned(16))); \
	__asm__ volatile("movaps %1, %%xmm1\n\tmovaps %2, %%xmm0\n\t" asmtext "\n\tmovups %%xmm0, %0" \
		: "=m"(out) : "m"(*(char(*)[16])dst), "m"(*(char(*)[16])src) : "xmm0", "xmm1"); \
	hex(out, 16); }
#define OPM(name, asmtext, src, dst) static void name(void) { \
	unsigned char out[16] __attribute__((aligned(16))); \
	__asm__ volatile("movaps %1, %%xmm1\n\t" asmtext " %2, %%xmm1\n\tmovups %%xmm1, %0" \
		: "=m"(out) : "m"(*(char(*)[16])dst), "m"(*(char(*)[16])src) : "xmm1"); \
	hex(out, 16); }

/* register forms: xmm0 = src, xmm1 = dst; result is dst copied to xmm0 */
OPX(sqrtps_r,   "sqrtps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(sqrtpd_r,   "sqrtpd %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", db, da)
OPX(rcpps_r,    "rcpps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(rsqrtps_r,  "rsqrtps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(minps_r,    "minps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(maxps_r,    "maxps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(divps_r,    "divps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(minpd_r,    "minpd %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", db, da)
OPX(maxpd_r,    "maxpd %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", db, da)
OPX(divpd_r,    "divpd %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", db, da)
OPX(cvtdq2ps_r, "cvtdq2ps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", ia, fa)
OPX(cvtps2dq_r, "cvtps2dq %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fr, fa)
OPX(cvttps2dq_r,"cvttps2dq %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fr, fa)
OPX(cvtps2pd_r, "cvtps2pd %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fa, da)
OPX(cvtpd2ps_r, "cvtpd2ps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", da, fa)
OPX(cvtdq2pd_r, "cvtdq2pd %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", ia, da)
OPX(cvtpd2dq_r, "cvtpd2dq %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", da, fa)
OPX(cmpltps_r,  "cmpltps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(cmpleps_r,  "cmpleps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(addps_r,    "addps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(mulps_r,    "mulps %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", fb, fa)
OPX(pshufb_r,    "pshufb %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", ia, fa)
OPX(palignr_r,   "palignr $5, %%xmm0, %%xmm1\n\tmovaps %%xmm1, %%xmm0", ia, fa)
/* memory forms */
OPM(sqrtps_m, "sqrtps", fb, fa)
OPM(divps_m, "divps", fb, fa)
OPM(maxps_m, "maxps", fb, fa)
OPM(divpd_m, "divpd", db, da)
OPM(cvtdq2ps_m, "cvtdq2ps", ia, fa)
static void palignr_m(void) {
	unsigned char out[16] __attribute__((aligned(16)));
	__asm__ volatile("movaps %1, %%xmm1\n\tpalignr $11, %2, %%xmm1\n\tmovups %%xmm1, %0" : "=m"(out) : "m"(*(char(*)[16])fa), "m"(*(char(*)[16])ia) : "xmm1");
	hex(out, 16);
}

static void movmskps_r(void) {
	int r;
	__asm__ volatile("movaps %1, %%xmm1\n\tmovmskps %%xmm1, %0" : "=r"(r) : "m"(*(char(*)[16])fa) : "xmm1");
	printf("%d", r);
}
static void movmskps_preserve(void) {
	/* check that registers around the emulated instruction survive */
	int r, a = 0x11111111, d = 0x22222222;
	unsigned char out[16];
	__asm__ volatile("movaps %3, %%xmm1\n\tmovaps %4, %%xmm5\n\tmovmskps %%xmm1, %0\n\tmovups %%xmm5, %2"
		: "=r"(r), "+a"(a), "=m"(out) : "m"(*(char(*)[16])fa), "m"(*(char(*)[16])fb), "d"(d) : "xmm1", "xmm5");
	printf("%d %x ", r, a); hex(out, 16);
}

static struct { const char *n; void (*f)(void); } T[] = {
#define E(x) { #x, x },
	E(movmskps_r) E(movmskps_preserve) E(sqrtps_r) E(sqrtpd_r) E(rcpps_r) E(rsqrtps_r) E(minps_r) E(maxps_r) E(divps_r)
	E(minpd_r) E(maxpd_r) E(divpd_r) E(cvtdq2ps_r) E(cvtps2dq_r) E(cvttps2dq_r) E(cvtps2pd_r) E(cvtpd2ps_r)
	E(cvtdq2pd_r) E(cvtpd2dq_r) E(cmpltps_r) E(cmpleps_r) E(addps_r) E(mulps_r)
	E(pshufb_r) E(palignr_r) E(palignr_m) E(sqrtps_m) E(divps_m) E(maxps_m) E(divpd_m) E(cvtdq2ps_m)
};

int main(void) {
	setvbuf(stdout, 0, _IONBF, 0);
	for (unsigned i = 0; i < sizeof T / sizeof *T; i++) {
		printf("%-18s ", T[i].n);
		pid_t p = fork();
		if (!p) { T[i].f(); printf("\n"); _exit(0); }
		int st; waitpid(p, &st, 0);
		if (WIFSIGNALED(st)) printf("SIGNAL %d\n", WTERMSIG(st));
	}
	return 0;
}
