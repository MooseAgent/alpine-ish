/* rep prefixes in front of non-string instructions, which x86 ignores and
 * iSH rejects (OpenBLAS's KATMAI dgemm kernel uses "rep dec; rep jne").
 * compat/ish_traps.c rewrites the prefix; output must match native. */
#include <stdio.h>

__attribute__((noinline)) static int count(int n)
{
	int k = 0;
	__asm__ volatile(
		"1:\n\t"
		"incl %0\n\t"
		".byte 0xf3, 0x4e\n\t"              /* rep dec %esi */
		".byte 0xf3, 0x0f, 0x85\n\t"        /* rep jne rel32 */
		".long 1b - (. + 4)\n\t"
		: "+r"(k), "+S"(n) :: "cc");
	return k;
}

__attribute__((noinline)) static int rep_ret(void)
{
	int r;
	__asm__ volatile(
		"call 1f\n\t"
		"jmp 2f\n"
		"1:\tmovl $7, %0\n\t"
		".byte 0xf3, 0xc3\n"                /* rep ret */
		"2:\n\t"
		: "=r"(r));
	return r;
}

int main(void)
{
	long s = 0;
	for (int i = 0; i < 2000; i++) s += count(50);
	printf("rep dec/jne %ld\n", s);
	printf("rep ret %d\n", rep_ret());
	return 0;
}
