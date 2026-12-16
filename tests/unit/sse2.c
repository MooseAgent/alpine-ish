/* SSE/SSE2 packed operations that iSH implements itself (no emulation in
 * the layer). Output must match native; the known iSH bugs are listed in
 * allowed-diffs.txt. */
#include <stdio.h>
typedef unsigned char v16 __attribute__((vector_size(16), aligned(16)));
static v16 A, B;
static void show(const char *n, v16 v){printf("%-14s ",n);for(int i=0;i<16;i++)printf("%02x",v[i]);printf("\n");}
#define BIN(ins) do { v16 d = A; __asm__ volatile(ins " %1,%0" : "+x"(d) : "x"(B)); show(ins, d); d = A; __asm__ volatile(ins " %1,%0" : "+x"(d) : "m"(B)); show(ins "_m", d);} while (0)
#define IMM(ins,i) do { v16 d = A; __asm__ volatile(ins " $" #i ",%1,%0" : "+x"(d) : "x"(B)); show(ins #i, d); d = A; __asm__ volatile(ins " $" #i ",%1,%0" : "+x"(d) : "m"(B)); show(ins #i "_m", d);} while (0)
int main(void){
 double da[2]={1.25,-3.5}, db[2]={10.0,0.125};
 __builtin_memcpy(&A,da,16); __builtin_memcpy(&B,db,16);
 BIN("unpcklpd");BIN("unpckhpd");BIN("addpd");BIN("subpd");BIN("mulpd");BIN("divpd");BIN("xorpd");BIN("andpd");BIN("andnpd");BIN("orpd");BIN("maxpd");BIN("minpd");BIN("sqrtpd");
 BIN("addsd");BIN("subsd");BIN("mulsd");BIN("divsd");BIN("movsd");BIN("unpcklps");BIN("unpckhps");{ v16 d=A; __asm__ volatile("movlhps %1,%0":"+x"(d):"x"(B)); show("movlhps",d); d=A; __asm__ volatile("movhlps %1,%0":"+x"(d):"x"(B)); show("movhlps",d);}BIN("addps");BIN("mulps");BIN("subps");BIN("xorps");BIN("andps");BIN("movaps");BIN("movapd");BIN("movups");BIN("movupd");
 BIN("punpcklqdq");BIN("punpckhqdq");BIN("paddq");BIN("psubq");BIN("pmuludq");
 IMM("shufpd",0);IMM("shufpd",1);IMM("shufpd",2);IMM("shufpd",3);IMM("shufps",0x1b);IMM("shufps",0x4e);IMM("shufps",0xb1);IMM("pshufd",0x4e);IMM("pshuflw",0x1b);IMM("pshufhw",0x1b);
 /* same register: iSH gets $1 wrong; fix-code rewrites it (compat/fix-code.c) */
 { v16 d=A; __asm__ volatile("shufpd $1,%0,%0":"+x"(d)); show("shufpd1_same",d); d=A; __asm__ volatile("shufpd $3,%0,%0":"+x"(d)); show("shufpd3_same",d); }
 { v16 d=A; double m=7.5; __asm__ volatile("movhpd %1,%0":"+x"(d):"m"(m)); show("movhpd",d); d=A; __asm__ volatile("movlpd %1,%0":"+x"(d):"m"(m)); show("movlpd",d);
   d=A; __asm__ volatile("movhps %1,%0":"+x"(d):"m"(db)); show("movhps",d); d=A; __asm__ volatile("movlps %1,%0":"+x"(d):"m"(db)); show("movlps",d);
   double o=0; __asm__ volatile("movhpd %1,%0":"=m"(o):"x"(A)); printf("movhpd_st %g\n",o); __asm__ volatile("movlpd %1,%0":"=m"(o):"x"(A)); printf("movlpd_st %g\n",o);
   __asm__ volatile("movhps %1,%0":"=m"(o):"x"(A)); printf("movhps_st %g\n",o);}
 return 0;}
