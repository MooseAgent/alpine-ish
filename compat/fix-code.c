/* fix-code: rewrite, on disk, i386 instructions that iSH executes wrongly
 * without raising any error.
 *
 *   fix-code [-n] [-v] [-r] [--since FILE] PATH...   fix files, or the
 *            files in directories (-r: and below); -n: report only
 *   fix-code --list FILE                             instruction starts,
 *            one virtual address per line (to check the decoder)
 *
 * The ish-compat apk trigger runs it on every directory a package
 * changed, so binaries stay Alpine's own and are fixed again after each
 * upgrade, like musl's libc. --since skips files whose status did not
 * change after FILE was last modified, and touches FILE when done.
 *
 * Executable sections are decoded linearly (x86len.h), the way objdump
 * does. A site is rewritten only after the decoder has been in step for
 * a run of valid instructions, and only into an instruction of the same
 * length with the result the original has on a real CPU.
 *
 * Fixed:
 *   shufpd $imm,%xmmN,%xmmN with imm&3 == 1 (swap the halves): iSH writes
 *   the low half before reading it, so both halves end up equal. GCC 15's
 *   own code has it (varargs, wide integers). Rewritten as pshufd $0x4e.
 * Counted with -v, not fixed yet (no same-length equivalent): the register
 * forms of movlhps/movhlps, shufps lane orders iSH gets wrong, cmpps,
 * cmppd. See docs/ish-bugs.md.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "x86len.h"

enum { F_SHUFPD, U_MOVLHPS, U_MOVHLPS, U_SHUFPS, U_CMPPS, U_CMPPD, NKIND };
static const char *kind_name[NKIND] = { "shufpd", "movlhps", "movhlps", "shufps", "cmpps", "cmppd" };
static int dry, verbose, recursive;
static struct timespec since;
static int have_since;
static unsigned long total[NKIND], files_fixed;

/* 1 if the instruction at p is one iSH gets wrong; *fix gets the
 * replacement when one exists */
static int classify(const unsigned char *p, const struct x86_insn *d, unsigned char *fix)
{
	if (d->map != 1 || !d->modrm_at) return -1;
	unsigned m = p[d->modrm_at], reg = (m >> 3) & 7, rm = m & 7, isreg = (m >> 6) == 3;
	unsigned imm = d->imm_at ? p[d->imm_at] : 0;
	switch (d->op) {
	case 0xc6:
		if (d->opsz16) {
			if (!(isreg && reg == rm && (imm & 3) == 1)) return -1;
			if (d->npfx != 1 || d->len != 5) return -1;
			memcpy(fix, (const unsigned char[]){ 0x66, 0x0f, 0x70, m, 0x4e }, 5);
			return F_SHUFPD;
		} else {
			unsigned s0 = imm & 3, s1 = (imm >> 2) & 3, s2 = (imm >> 4) & 3, s3 = imm >> 6;
			/* iSH: d0 = d[s0]; d1 = d[s1]; d2 = src[s2]; d3 = src[s3], in place */
			int lane0 = s0 != 0, lane1 = s1 != 1;
			if (s1 == 0 && lane0) return U_SHUFPS;
			if (isreg && reg == rm && (((s2 == 0 || s3 == 0) && lane0) || ((s2 == 1 || s3 == 1) && lane1)))
				return U_SHUFPS;
			return -1;
		}
	case 0x16: return isreg && !d->opsz16 && d->npfx == 0 ? U_MOVLHPS : -1;
	case 0x12: return isreg && !d->opsz16 && d->npfx == 0 ? U_MOVHLPS : -1;
	case 0xc2:
		if (d->npfx == 0) return U_CMPPS;
		if (d->opsz16 && d->npfx == 1) return U_CMPPD;
		return -1;
	}
	return -1;
}

/* decode [p, p+n) at address va; returns the number of sites fixed */
static unsigned long sweep(unsigned char *p, size_t n, unsigned long va, unsigned long *count, int list)
{
	struct x86_insn d;
	unsigned char fix[15];
	unsigned long fixed = 0;
	unsigned run = 0;
	for (size_t i = 0; i < n;) {
		unsigned len = x86_insn(p + i, n - i, &d);
		if (!len) { /* not an instruction: step one byte, like objdump */
			if (list) printf("%lx\n", va + i);
			i++, run = 0;
			continue;
		}
		if (list) printf("%lx\n", va + i);
		int k = run >= 8 ? classify(p + i, &d, fix) : -1;
		if (k >= 0) {
			count[k]++;
			if (k == F_SHUFPD) {
				if (!dry) memcpy(p + i, fix, len);
				fixed++;
			}
		}
		run++;
		i += len;
	}
	return fixed;
}

static int elf_ok(const unsigned char *m, size_t size)
{
	const Elf32_Ehdr *e = (const void *)m;
	return size >= sizeof *e && !memcmp(e->e_ident, ELFMAG, SELFMAG) && e->e_ident[EI_CLASS] == ELFCLASS32
	    && e->e_ident[EI_DATA] == ELFDATA2LSB && e->e_machine == EM_386
	    && (e->e_type == ET_EXEC || e->e_type == ET_DYN);
}

/* sweep every executable section; 0 when nothing would change */
static unsigned long scan(unsigned char *m, size_t size, unsigned long *count, int list)
{
	const Elf32_Ehdr *e = (const void *)m;
	unsigned long fixed = 0;
	int any = 0;
	if (e->e_shoff && e->e_shentsize == sizeof(Elf32_Shdr) && e->e_shoff + (size_t)e->e_shnum * sizeof(Elf32_Shdr) <= size) {
		const Elf32_Shdr *s = (const void *)(m + e->e_shoff);
		for (unsigned i = 0; i < e->e_shnum; i++) {
			if (s[i].sh_type != SHT_PROGBITS || !(s[i].sh_flags & SHF_EXECINSTR)) continue;
			if (s[i].sh_offset + (size_t)s[i].sh_size > size) continue;
			fixed += sweep(m + s[i].sh_offset, s[i].sh_size, s[i].sh_addr, count, list);
			any = 1;
		}
	}
	if (!any && e->e_phoff && e->e_phentsize == sizeof(Elf32_Phdr) && e->e_phoff + (size_t)e->e_phnum * sizeof(Elf32_Phdr) <= size) {
		const Elf32_Phdr *ph = (const void *)(m + e->e_phoff);
		for (unsigned i = 0; i < e->e_phnum; i++)
			if (ph[i].p_type == PT_LOAD && (ph[i].p_flags & PF_X) && ph[i].p_offset + (size_t)ph[i].p_filesz <= size)
				fixed += sweep(m + ph[i].p_offset, ph[i].p_filesz, ph[i].p_vaddr, count, list);
	}
	return fixed;
}

static int newer(const struct stat *st)
{
	return !have_since || st->st_ctim.tv_sec > since.tv_sec
	    || (st->st_ctim.tv_sec == since.tv_sec && st->st_ctim.tv_nsec >= since.tv_nsec);
}

static void fix_file(int dirfd, const char *name, const char *path)
{
	struct stat st;
	int fd = openat(dirfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < (off_t)sizeof(Elf32_Ehdr) || !newer(&st)) {
		close(fd);
		return;
	}
	unsigned char magic[4];
	if (pread(fd, magic, 4, 0) != 4 || memcmp(magic, ELFMAG, 4)) { close(fd); return; }
	size_t size = st.st_size;
	/* a private copy: scanning writes the fixes into it */
	unsigned char *m = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m == MAP_FAILED) return;
	unsigned long count[NKIND] = {0}, fixed = 0;
	if (elf_ok(m, size)) fixed = scan(m, size, count, 0);
	if (verbose && (count[0] || count[1] || count[2] || count[3] || count[4] || count[5])) {
		printf("%s:", path);
		for (int k = 0; k < NKIND; k++) if (count[k]) printf(" %s %lu%s", kind_name[k], count[k], k == F_SHUFPD ? " (fixed)" : "");
		putchar('\n');
	}
	for (int k = 0; k < NKIND; k++) total[k] += count[k];
	if (fixed && !dry) {
		/* write a new file next to it and rename it over the old one,
		 * so running programs keep the old one */
		char tmp[64];
		snprintf(tmp, sizeof tmp, ".%.40s.ish-fix", name);
		int out = openat(dirfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		size_t done = 0;
		while (out >= 0 && done < size) {
			ssize_t w = write(out, m + done, size - done);
			if (w <= 0) break;
			done += w;
		}
		struct timespec t[2] = { st.st_atim, st.st_mtim };
		if (out >= 0 && done == size && !fchown(out, st.st_uid, st.st_gid) && !fchmod(out, st.st_mode & 07777)
		    && !futimens(out, t) && !close(out) && !renameat(dirfd, tmp, dirfd, name)) {
			files_fixed++;
		} else {
			fprintf(stderr, "fix-code: %s: %s\n", path, strerror(errno));
			if (out >= 0) close(out);
			unlinkat(dirfd, tmp, 0);
		}
	}
	munmap(m, size);
}

static void walk(const char *path, int depth)
{
	struct stat st;
	if (lstat(path, &st)) return;
	if (S_ISREG(st.st_mode)) {
		const char *slash = strrchr(path, '/');
		char dir[4096];
		if (slash) snprintf(dir, sizeof dir, "%.*s", (int)(slash - path) ?: 1, path);
		int dfd = open(slash ? dir : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (dfd >= 0) { fix_file(dfd, slash ? slash + 1 : path, path); close(dfd); }
		return;
	}
	if (!S_ISDIR(st.st_mode) || depth > 32) return;
	DIR *d = opendir(path);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2]))) continue;
		/* musl's libc is patch-libc's (and hidden temp files are ours) */
		if (e->d_name[0] == '.' || !strncmp(e->d_name, "ld-musl-", 8)) continue;
		char sub[4096];
		if (snprintf(sub, sizeof sub, "%s/%s", strcmp(path, "/") ? path : "", e->d_name) >= (int)sizeof sub) continue;
		if (e->d_type == DT_DIR || e->d_type == DT_UNKNOWN) {
			struct stat s2;
			if (lstat(sub, &s2)) continue;
			if (S_ISDIR(s2.st_mode)) { if (recursive) walk(sub, depth + 1); continue; }
		}
		if (e->d_type == DT_REG || e->d_type == DT_UNKNOWN) fix_file(dirfd(d), e->d_name, sub);
	}
	closedir(d);
}

int main(int argc, char **argv)
{
	const char *stamp = 0;
	int i = 1;
	if (argc == 3 && !strcmp(argv[1], "--list")) {
		int fd = open(argv[2], O_RDONLY);
		struct stat st;
		if (fd < 0 || fstat(fd, &st)) { perror(argv[2]); return 1; }
		unsigned char *m = mmap(0, st.st_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
		unsigned long count[NKIND] = {0};
		if (m == MAP_FAILED || !elf_ok(m, st.st_size)) { fprintf(stderr, "%s: not an i386 ELF file\n", argv[2]); return 1; }
		dry = 1;
		scan(m, st.st_size, count, 1);
		return 0;
	}
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-n")) dry = 1;
		else if (!strcmp(argv[i], "-v")) verbose = 1;
		else if (!strcmp(argv[i], "-r")) recursive = 1;
		else if (!strcmp(argv[i], "--since") && i + 1 < argc) stamp = argv[++i];
		else { fprintf(stderr, "usage: fix-code [-n] [-v] [-r] [--since FILE] PATH...\n"); return 2; }
	}
	struct timespec start;
	clock_gettime(CLOCK_REALTIME, &start);
	if (stamp) {
		struct stat st;
		if (!stat(stamp, &st)) { since = st.st_mtim; have_since = 1; }
	}
	for (; i < argc; i++) walk(argv[i], 0);
	if (stamp && !dry) {
		int fd = open(stamp, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		struct timespec t[2] = { start, start };
		if (fd >= 0) { futimens(fd, t); close(fd); }
	}
	if (verbose) {
		printf("total:");
		for (int k = 0; k < NKIND; k++) printf(" %s %lu", kind_name[k], total[k]);
		printf("; files rewritten %lu\n", files_fixed);
	}
	return 0;
}
