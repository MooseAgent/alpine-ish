/* Instructions iSH executes wrongly without trapping, which fix-code
 * rewrites in installed binaries (compat/fix-code.c). test-unit.sh runs
 * fix-code on this binary first, so the output must match native. Each
 * form is tried with two registers, one register, a memory operand and
 * an %esp-relative one, and between a compare and the jump that reads
 * its flags. */
#include <stdio.h>
#include <string.h>
typedef float v4 __attribute__((vector_size(16), aligned(16)));
static v4 A = { 1.5f, -2.0f, 0.0f / 0.0f, 7.25f }, B = { 1.5f, 3.0f, 4.0f, -7.25f };
static int fails;
static void show(const char *n, v4 v)
{
	unsigned char b[16];
	memcpy(b, &v, 16);
	printf("%-16s ", n);
	for (int i = 0; i < 16; i++) printf("%02x", b[i]);
	printf("\n");
}

#define REG2(name, ins) do { v4 d = A; __asm__ volatile(ins " %1,%0\n\tnop\n\tnop" : "+x"(d) : "x"(B)); show(name, d); } while (0)
#define SAME(name, ins) do { v4 d = A; __asm__ volatile(ins " %0,%0\n\tnop\n\tnop" : "+x"(d)); show(name "_same", d); } while (0)
#define MEM(name, ins) do { v4 d = A; __asm__ volatile(ins " %1,%0\n\tnop\n\tnop" : "+x"(d) : "m"(B)); show(name "_m", d); } while (0)
#define ESP(name, ins) do { v4 d = A; __asm__ volatile("lea -16(%%esp),%%esp\n\tmovups %1,(%%esp)\n\t" ins " (%%esp),%0\n\tnop\n\tnop\n\tlea 16(%%esp),%%esp" : "+x"(d) : "x"(B)); show(name "_esp", d); } while (0)
#define ALL(name, ins) do { REG2(name, ins); SAME(name, ins); MEM(name, ins); ESP(name, ins); } while (0)

int main(void)
{
	REG2("movlhps", "movlhps"); SAME("movlhps", "movlhps");
	REG2("movhlps", "movhlps"); SAME("movhlps", "movhlps");
	ALL("shufps_b1", "shufps $0xb1,");
	ALL("shufps_1b", "shufps $0x1b,");
	ALL("shufps_e4", "shufps $0xe4,");
	ALL("shufps_44", "shufps $0x44,");
	REG2("shufpd_1", "shufpd $1,"); SAME("shufpd_1", "shufpd $1,");
	ALL("cmpeqps", "cmpeqps"); ALL("cmpltps", "cmpltps"); ALL("cmpleps", "cmpleps"); ALL("cmpunordps", "cmpunordps");
	ALL("cmpneqps", "cmpneqps"); ALL("cmpnltps", "cmpnltps"); ALL("cmpnleps", "cmpnleps"); ALL("cmpordps", "cmpordps");
	ALL("cmpeqpd", "cmpeqpd"); ALL("cmpltpd", "cmpltpd"); ALL("cmpunordpd", "cmpunordpd"); ALL("cmpnlepd", "cmpnlepd");
	/* flags set before the site must reach the jump after it */
	for (int k = 0; k < 2; k++) {
		v4 d = A;
		int r;
		__asm__ volatile("cmpl $1,%2\n\tcmpltps %3,%0\n\tmovlhps %3,%0\n\tsetb %b1\n\tmovzbl %b1,%1"
		                 : "+x"(d), "=&q"(r) : "r"(k), "x"(B) : "cc");
		printf("flags kept %d: %d\n", k, r);
		show("flags_seq", d);
	}
	printf("%d failures\n", fails);
	return 0;
}
