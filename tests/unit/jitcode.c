/* Code a program rewrites in writable and executable memory, as JITs do
 * (V8). iSH would run its old translation; the layer makes each page
 * read-only again once other pages were written since, or the memory
 * map changed, so the rewrite faults and the page's translations go. */
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

typedef int (*fn)(void);

static void put(unsigned char *p, int v)
{
	unsigned char code[] = { 0xb8, v, v >> 8, 0, 0, 0xc3 };   /* mov $v,%eax; ret */
	memcpy(p, code, sizeof code);
}

int main(void)
{
	unsigned char *p = mmap(0, 8 * 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED) return 1;
	int stale = 0;
	/* pages in turn: each is rewritten after seven others */
	for (int i = 0; i < 64; i++) {
		unsigned char *c = p + (i % 8) * 4096 + 100;
		put(c, i);
		stale += ((fn)c)() != i;
	}
	printf("round robin: %d stale of 64\n", stale);
	/* one page, with a change of the memory map in between */
	stale = 0;
	for (int i = 0; i < 16; i++) {
		put(p, 1000 + i);
		stale += ((fn)p)() != 1000 + i;
		munmap(mmap(0, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), 4096);
	}
	printf("after mmap: %d stale of 16\n", stale);
	/* a write across two pages */
	unsigned char *x = p + 3 * 4096 - 2;
	memcpy(x, "\x90\x90\x90\x90", 4);
	printf("cross-page write: %s\n", memcmp(x, "\x90\x90\x90\x90", 4) ? "lost" : "ok");
	return 0;
}
