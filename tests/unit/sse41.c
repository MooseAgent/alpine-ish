/* SSE4.1 and popcnt instructions that Alpine x86 packages use although
 * iSH lacks them (compat/ish_traps.c emulates them). Output must match
 * a native run. Built with -msse4.1 -mpopcnt; every instruction is in
 * inline asm so the compiler cannot fold it. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

typedef unsigned char v16 __attribute__((vector_size(16), aligned(16)));
static v16 A, B, M;

static void show(const char *n, v16 v)
{
	printf("%-12s", n);
	for (int i = 0; i < 16; i++) printf("%02x", v[i]);
	printf("\n");
}

#define BIN(name, ins) do { v16 d = A; __asm__ volatile(ins " %1,%0" : "+x"(d) : "x"(B)); show(name, d); } while (0)
#define BINM(name, ins) do { v16 d = A; __asm__ volatile(ins " %1,%0" : "+x"(d) : "m"(B)); show(name "_m", d); } while (0)
#define IMM(name, ins, imm) do { v16 d = A; __asm__ volatile(ins " $" #imm ",%1,%0" : "+x"(d) : "x"(B)); show(name, d); } while (0)

int main(void)
{
	for (int i = 0; i < 16; i++) {
		A[i] = (unsigned char)(i * 37 + 200);
		B[i] = (unsigned char)(i * 91 + 7);
		M[i] = i & 1 ? 0x80 : 0;
	}
	BIN("pminsb", "pminsb"); BIN("pmaxsb", "pmaxsb");
	BIN("pminsd", "pminsd"); BIN("pmaxsd", "pmaxsd");
	BIN("pminud", "pminud"); BIN("pmaxud", "pmaxud");
	BIN("pminuw", "pminuw"); BIN("pmaxuw", "pmaxuw");
	BIN("pmulld", "pmulld"); BINM("pmulld", "pmulld");
	BIN("pcmpeqq", "pcmpeqq"); BIN("packusdw", "packusdw");
	BIN("pmovsxbw", "pmovsxbw"); BIN("pmovzxbw", "pmovzxbw");
	BIN("pmovsxbd", "pmovsxbd"); BIN("pmovzxbq", "pmovzxbq");
	BIN("pmovsxwd", "pmovsxwd"); BIN("pmovzxwq", "pmovzxwq");
	BIN("pmovsxdq", "pmovsxdq"); BIN("pmovzxdq", "pmovzxdq");
	BINM("pmovzxbd", "pmovzxbd");
	IMM("pblendw", "pblendw", 0xa5); IMM("blendps", "blendps", 5); IMM("blendpd", "blendpd", 2);
	IMM("insertps", "insertps", 0x9a);
	{ v16 d = A; register v16 m __asm__("xmm0") = M;
	  __asm__ volatile("pblendvb %%xmm0,%1,%0" : "+x"(d) : "x"(B), "x"(m)); show("pblendvb", d); }
	{ v16 d = A; uint32_t r = 0xdeadbeef; __asm__ volatile("pinsrd $2,%1,%0" : "+x"(d) : "r"(r)); show("pinsrd", d);
	  d = A; __asm__ volatile("pinsrd $1,%1,%0" : "+x"(d) : "m"(r)); show("pinsrd_m", d);
	  d = A; __asm__ volatile("pinsrb $9,%1,%0" : "+x"(d) : "r"(r)); show("pinsrb", d); }
	{ uint32_t r; __asm__ volatile("pextrd $3,%1,%0" : "=r"(r) : "x"(B)); printf("pextrd      %08x\n", r);
	  __asm__ volatile("pextrb $5,%1,%0" : "=r"(r) : "x"(B)); printf("pextrb      %08x\n", r);
	  __asm__ volatile("pextrw $6,%1,%0" : "=r"(r) : "x"(B)); printf("pextrw      %08x\n", r);
	  uint32_t m = 0; __asm__ volatile("pextrd $2,%1,%0" : "=m"(m) : "x"(B)); printf("pextrd_m    %08x\n", m);
	  __asm__ volatile("extractps $1,%1,%0" : "=r"(r) : "x"(B)); printf("extractps   %08x\n", r); }
	{ v16 z = { 0 }; unsigned char zf, cf;
	  __asm__ volatile("ptest %2,%3; setz %0; setc %1" : "=r"(zf), "=r"(cf) : "x"(A), "x"(B)); printf("ptest       %d %d\n", zf, cf);
	  __asm__ volatile("ptest %2,%3; setz %0; setc %1" : "=r"(zf), "=r"(cf) : "x"(z), "x"(B)); printf("ptest_z     %d %d\n", zf, cf);
	  __asm__ volatile("ptest %2,%3; setz %0; setc %1" : "=r"(zf), "=r"(cf) : "x"(B), "x"(B)); printf("ptest_c     %d %d\n", zf, cf); }
	{ uint32_t v[3] = { 0, 0xf0f0f0f1, 0xffffffff }, r; unsigned char zf;
	  for (int i = 0; i < 3; i++) { __asm__ volatile("popcnt %2,%0; setz %1" : "=r"(r), "=r"(zf) : "r"(v[i])); printf("popcnt      %u %d\n", r, zf); }
	  __asm__ volatile("popcnt %1,%0" : "=r"(r) : "m"(v[1])); printf("popcnt_m    %u\n", r); }
	return 0;
}
