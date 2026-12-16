#include <stdio.h>
#include <math.h>
volatile double a=1e-10,b=10,c=3,d=4; volatile float e=0.5f,f=7,g=2; volatile long double h=2;
int main(){int q; double r=remquo(b,d,&q); printf("%.17g %.9g %.17Lg %.17g %.9g %.17g %d\n", log1p(a), log1pf(e), log1pl(h), remainder(b,c), remainderf(f,g), r, q);}
