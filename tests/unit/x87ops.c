/* x87 instructions iSH lacks; compare output with a native run. */
#include <stdio.h>
int main(void) {
	long double r1, r2, r3, s, c, t, one, keep = 42.0L;
	long double x = 1e-9L, y = 3.0L, z = 0.75L;
	/* keep an extra value below the operands to check stack handling */
	__asm__ volatile("fldt %3\n\tfldt %2\n\tfldt %1\n\tfyl2xp1\n\tfstpt %0\n\tfstpt %2" : "=m"(r1) : "m"(x), "m"(y), "m"(keep));
	__asm__ volatile("fldt %2\n\tfldt %1\n\tfprem1\n\tfstpt %0\n\tfstp %%st(0)" : "=m"(r2) : "m"(y), "m"((long double){10.0L}));
	__asm__ volatile("fldt %2\n\tfptan\n\tfstpt %0\n\tfstpt %1" : "=m"(one), "=m"(t) : "m"(z));
	__asm__ volatile("fldt %2\n\tfsincos\n\tfstpt %0\n\tfstpt %1" : "=m"(c), "=m"(s) : "m"(z));
	r3 = y;
	printf("fyl2xp1 %.18Lg keep %.3Lg\nfprem1 %.18Lg\nfptan %.18Lg %.3Lg\nfsincos %.18Lg %.18Lg %.3Lg\n", r1, y, r2, t, one, s, c, r3);
	return 0;
}
