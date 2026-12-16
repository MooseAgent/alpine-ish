/* SSE3 and SSSE3 instructions iSH lacks, as used by OpenBLAS and numpy.
 * Built with -mssse3; output must match a native run. */
#include <stdio.h>
#include <stdint.h>

typedef unsigned char v16 __attribute__((vector_size(16), aligned(16)));
static v16 A, B;

static void show(const char *n, v16 v)
{
	printf("%-12s", n);
	for (int i = 0; i < 16; i++) printf("%02x", v[i]);
	printf("\n");
}

#define BIN(ins) do { v16 d = A; __asm__ volatile(ins " %1,%0" : "+x"(d) : "x"(B)); show(ins, d); } while (0)
#define BINM(ins) do { v16 d = A; __asm__ volatile(ins " %1,%0" : "+x"(d) : "m"(B)); show(ins "_m", d); } while (0)

int main(void)
{
	float fa[4] = { 1.5f, -2.25f, 3.0f, 1e10f }, fb[4] = { 0.5f, 4.0f, -1.0f, 7.75f };
	double da[2] = { 1.25, -3.5 }, db[2] = { 10.0, 0.125 };
	for (int i = 0; i < 16; i++) { A[i] = (unsigned char)(i * 37 + 200); B[i] = (unsigned char)(i * 91 + 7); }
	BIN("pabsb"); BIN("pabsw"); BIN("pabsd");
	BIN("phaddw"); BIN("phaddd"); BIN("phsubw"); BIN("phsubd");
	BIN("psignb"); BIN("psignw"); BIN("psignd");
	BIN("pmaddubsw"); BIN("pmulhrsw"); BINM("pmulhrsw");
	BIN("movsldup"); BIN("movshdup");
	{ v16 d; __asm__ volatile("movddup %1,%0" : "=x"(d) : "x"(B)); show("movddup", d);
	  double m = 2.5; __asm__ volatile("movddup %1,%0" : "=x"(d) : "m"(m)); show("movddup_m", d);
	  __asm__ volatile("lddqu %1,%0" : "=x"(d) : "m"(B)); show("lddqu", d); }
	__builtin_memcpy(&A, fa, 16); __builtin_memcpy(&B, fb, 16);
	BIN("haddps"); BIN("hsubps"); BIN("addsubps");
	__builtin_memcpy(&A, da, 16); __builtin_memcpy(&B, db, 16);
	BIN("haddpd"); BIN("hsubpd"); BIN("addsubpd");
	return 0;
}
