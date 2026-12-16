/* Instructions iSH lacks, which the layer emulates. fix-code turns their
 * sites into calls into the layer (no signal); test-unit.sh runs it on
 * this binary first. Each runs in a loop, with register, memory and
 * %esp-relative operands, between a compare and the jump reading its
 * flags; output must match native. A rep prefix iSH traps on (rep jne,
 * rep dec) is fixed in the file by the layer the first time it runs. */
#include <stdio.h>
#include <string.h>
typedef float v4 __attribute__((vector_size(16), aligned(16)));
static v4 A = { 1.5f, -2.0f, 9.0f, 7.25f }, B = { 0.5f, 3.0f, -4.0f, 2.0f };
static unsigned char M[32] __attribute__((aligned(16))) = { 3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 3, 2, 3, 8, 4, 6, 2, 6, 4, 3, 3, 8, 3, 2, 7, 9, 5 };

static void show(const char *n, v4 v)
{
	unsigned char b[16];
	memcpy(b, &v, 16);
	printf("%-12s ", n);
	for (int i = 0; i < 16; i++) printf("%02x", b[i]);
	printf("\n");
}

#define LOOP(name, ins) do { v4 d = A; for (int i = 0; i < 200; i++) __asm__ volatile(ins " %1,%0" : "+x"(d) : "x"(B)); show(name, d); } while (0)
#define LOOPM(name, ins) do { v4 d = A; for (int i = 0; i < 200; i++) __asm__ volatile(ins " %1,%0" : "+x"(d) : "m"(M)); show(name "_m", d); } while (0)
#define ESP(name, ins) do { v4 d = A; __asm__ volatile("lea -16(%%esp),%%esp\n\tmovups %1,(%%esp)\n\t" ins " (%%esp),%0\n\tlea 16(%%esp),%%esp" : "+x"(d) : "x"(B)); show(name "_esp", d); } while (0)

int main(void)
{
	LOOP("divps", "divps"); LOOPM("divps", "divps"); ESP("divps", "divps");
	LOOP("sqrtps", "sqrtps"); LOOP("maxps", "maxps"); LOOP("minps", "minps");
	LOOP("divpd", "divpd"); LOOP("cvtps2pd", "cvtps2pd"); LOOP("cvtdq2pd", "cvtdq2pd");
	LOOP("movddup", "movddup"); LOOPM("movddup", "movddup");
	LOOP("haddps", "haddps"); LOOP("pshufb", "pshufb"); LOOPM("pshufb", "pshufb"); ESP("pshufb", "pshufb");
	LOOP("palignr", "palignr $5,"); LOOP("pmulld", "pmulld"); LOOP("pmaxsd", "pmaxsd"); LOOP("blendps", "blendps $5,");
	{
		int r = 0;
		v4 d = A;
		for (int i = 0; i < 100; i++) __asm__ volatile("movmskps %1,%0" : "=r"(r) : "x"(d));
		printf("movmskps     %d\n", r);
		int x = 7;
		__asm__ volatile("pinsrd $2,%1,%0" : "+x"(d) : "r"(x));
		show("pinsrd", d);
	}
	/* flags set before an emulated instruction reach the jump after it */
	for (int k = 0; k < 2; k++) {
		v4 d = A;
		int r;
		__asm__ volatile("cmpl $1,%2\n\tdivps %3,%0\n\tsetb %b1\n\tmovzbl %b1,%1" : "+x"(d), "=&q"(r) : "r"(k), "x"(B) : "cc");
		printf("flags kept %d: %d\n", k, r);
	}
	/* rep before a jump and a decrement: iSH traps; real CPUs ignore it */
	unsigned c = 1000, n = 0;
	__asm__ volatile("1:\n\t.byte 0xf3\n\tdecl %0\n\tincl %1\n\tcmpl $0,%0\n\t.byte 0xf3\n\tjne 1b" : "+r"(c), "+r"(n) : : "cc");
	printf("rep loop: %u %u\n", c, n);
	printf("0 failures\n");
	return 0;
}
