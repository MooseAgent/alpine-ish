/* iSH drops a gs segment prefix that comes before an operand-size prefix
 * (65 66 ...). Real code has this (Rust's TLS, node, libLLVM). The SIGSEGV
 * handler in compat/ish_traps.c reorders the prefixes; the code must then
 * run at full speed, so the fault must happen once, not per execution.
 * Threads exercise the case where several threads hit the same site. */
#include <pthread.h>
#include <stdio.h>
static __thread volatile short tv[8];

static void *work(void *arg)
{
	long v = 0;
	for (int i = 0; i < 20000; i++) {
		/* 65 66 89 05 <disp32>: mov %ax,%gs:disp32 with gs first */
		__asm__ volatile(".byte 0x65, 0x66, 0x89, 0x05\n\t.long tv@ntpoff\n" :: "a"(i) : "memory");
		v += tv[0];
	}
	return (void *)v;
}

int main(void)
{
	pthread_t t[4];
	void *r;
	long sum = 0;
	for (int i = 0; i < 4; i++) pthread_create(&t[i], 0, work, 0);
	for (int i = 0; i < 4; i++) { pthread_join(t[i], &r); sum += (long)r; }
	printf("gs66 sum %ld (expect %ld)\n", sum, 4L * 19999 * 20000 / 2);
	return 0;
}
