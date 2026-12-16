/* patch-libc: add the iSH compatibility layer to musl's libc.so.
 *
 *   patch-libc [--undo] [--check] [--no-verify] [FILE]
 *
 * FILE defaults to /lib/ld-musl-i386.so.1 (musl's libc and dynamic
 * loader in one file). The apk trigger of the ish-compat package runs
 * this after every transaction that changes /lib, so a musl update from
 * Alpine is patched again right away.
 *
 * Changes made, all recorded in the blob header so --undo restores the
 * original bytes exactly:
 *   1. the blob (entry.s, ish_*.c) is appended as a new PT_LOAD, which
 *      takes over the PT_GNU_STACK program header (musl only reads it for
 *      a stack size hint; iSH ignores it);
 *   2. e_entry points at the blob's entry shim, which then jumps to musl;
 *   3. in __syscall_cp_asm, the 8 bytes before int $0x80 become a call
 *      to the blob (so known-missing syscalls skip the real call) and the
 *      5 bytes after it a jump to the blob (so failed cancellable
 *      syscalls get the same fixup as the others);
 *   4. the exported recvmsg and __clock_gettime64 symbols point at the
 *      blob's wrappers.
 * Steps 3 and 4 are only done on an exact byte or name match; when musl
 * changes so that they no longer match, the patch is refused and the file
 * is left alone (stock musl keeps working, without the fixes).
 *
 * The result is written next to FILE, run once as a program (musl's loader
 * prints its version when run without arguments) and renamed over FILE.
 * Exit status: 0 patched or already current, 1 error, 2 refused (unknown
 * musl layout), 3 --check: not patched.
 */

#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "ish_blob.h"
#include "blob_syms.h"

extern const unsigned char blob_bin[], blob_bin_end[];

static const unsigned char cp_tail[] = {
	0x8b, 0x44, 0x24, 0x18, 0x8b, 0x5c, 0x24, 0x1c, 0x8b, 0x4c, 0x24, 0x20,
	0x8b, 0x54, 0x24, 0x24, 0x8b, 0x74, 0x24, 0x28, 0x8b, 0x7c, 0x24, 0x2c,
	0x8b, 0x6c, 0x24, 0x30, /* movl 24..48(%esp), eax..ebp */
	0xcd, 0x80,             /* int $128 */
	0x5d, 0x5f, 0x5e, 0x5b, /* __cp_end: pop ebp, edi, esi, ebx */
	0xc3,                   /* ret */
};

static const char *prog = "patch-libc";
static unsigned char *buf;
static size_t size;

static void die(const char *m)
{
	fprintf(stderr, "%s: %s\n", prog, m);
	exit(1);
}

static int refuse(const char *m)
{
	fprintf(stderr, "%s: not patching: %s; musl stays unpatched\n", prog, m);
	return 2;
}

static Elf32_Ehdr *eh(void) { return (Elf32_Ehdr *)buf; }
static Elf32_Phdr *ph(int i) { return (Elf32_Phdr *)(buf + eh()->e_phoff) + i; }

static void read_file(const char *path)
{
	int fd = open(path, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st)) die(strerror(errno));
	size = st.st_size;
	buf = malloc(size + 2 * 4096 + (blob_bin_end - blob_bin) + 4096);
	if (!buf) die("out of memory");
	for (size_t got = 0; got < size;) {
		ssize_t r = read(fd, buf + got, size - got);
		if (r <= 0) die("short read");
		got += r;
	}
	close(fd);
	if (size < sizeof(Elf32_Ehdr) || memcmp(buf, ELFMAG, SELFMAG) || buf[EI_CLASS] != ELFCLASS32
	    || eh()->e_machine != EM_386 || eh()->e_type != ET_DYN
	    || eh()->e_phoff + (size_t)eh()->e_phnum * sizeof(Elf32_Phdr) > size)
		die("not an i386 shared object");
}

/* the blob header, if FILE is already patched */
static struct ish_blob_hdr *find_blob(void)
{
	for (int i = 0; i < eh()->e_phnum; i++) {
		Elf32_Phdr *p = ph(i);
		if (p->p_type == PT_LOAD && p->p_filesz >= sizeof(struct ish_blob_hdr)
		    && p->p_offset + p->p_filesz <= size
		    && !memcmp(buf + p->p_offset, ISH_BLOB_MAGIC, 8))
			return (struct ish_blob_hdr *)(buf + p->p_offset);
	}
	return 0;
}

static void undo(struct ish_blob_hdr *h)
{
	struct ish_blob_hdr hc = *h; /* h points into the part being cut off */
	eh()->e_entry = hc.orig_e_entry;
	memcpy(buf + hc.phdr_off, hc.orig_phdr, sizeof hc.orig_phdr);
	memcpy(buf + hc.cp_off, hc.orig_cp, 5);
	if (hc.sym_off) memcpy(buf + hc.sym_off, &hc.orig_sym_value, 4);
	if (hc.version >= 2) {
		memcpy(buf + hc.cp_pre_off, hc.orig_cp_pre, 8);
		if (hc.cgt_sym_off) memcpy(buf + hc.cgt_sym_off, &hc.orig_cgt_value, 4);
	}
	size = hc.orig_size;
}

static long vaddr_to_off(uint32_t va)
{
	for (int i = 0; i < eh()->e_phnum; i++) {
		Elf32_Phdr *p = ph(i);
		if (p->p_type == PT_LOAD && va >= p->p_vaddr && va < p->p_vaddr + p->p_filesz)
			return p->p_offset + (va - p->p_vaddr);
	}
	return -1;
}

static int patch(void)
{
	size_t blob_size = blob_bin_end - blob_bin;
	int stack = -1;
	uint32_t vend = 0;
	unsigned char *cp = 0;

	for (int i = 0; i < eh()->e_phnum; i++) {
		Elf32_Phdr *p = ph(i);
		if (p->p_type == PT_GNU_STACK) stack = i;
		if (p->p_type != PT_LOAD) continue;
		if (p->p_vaddr + p->p_memsz > vend) vend = p->p_vaddr + p->p_memsz;
		if (!(p->p_flags & PF_X) || p->p_offset + p->p_filesz > size) continue;
		unsigned char *s = buf + p->p_offset, *e = s + p->p_filesz;
		for (unsigned char *q = s; (q = memmem(q, e - q, cp_tail, sizeof cp_tail)); q++) {
			if (cp) return refuse("__syscall_cp_asm pattern found twice");
			cp = q;
		}
	}
	if (stack < 0) return refuse("no PT_GNU_STACK header to reuse");
	if (!cp) return refuse("__syscall_cp_asm pattern not found");

	/* recvmsg and __clock_gettime64 in .dynsym, through the section headers */
	uint32_t sym_off = 0, sym_value = 0, cgt_off = 0, cgt_value = 0;
	Elf32_Shdr *sh = (Elf32_Shdr *)(buf + eh()->e_shoff);
	if (eh()->e_shoff && eh()->e_shoff + (size_t)eh()->e_shnum * sizeof *sh <= size) {
		for (int i = 0; i < eh()->e_shnum; i++) {
			if (sh[i].sh_type != SHT_DYNSYM || sh[i].sh_link >= eh()->e_shnum) continue;
			Elf32_Sym *sym = (Elf32_Sym *)(buf + sh[i].sh_offset);
			const char *str = (const char *)buf + sh[sh[i].sh_link].sh_offset;
			size_t n = sh[i].sh_size / sizeof *sym;
			for (size_t k = 0; k < n; k++) {
				if (!sym[k].st_value || ELF32_ST_TYPE(sym[k].st_info) != STT_FUNC) continue;
				const char *name = str + sym[k].st_name;
				uint32_t off = (unsigned char *)&sym[k].st_value - buf;
				if (!strcmp(name, "recvmsg")) { sym_off = off; sym_value = sym[k].st_value; }
				if (!strcmp(name, "__clock_gettime64")) { cgt_off = off; cgt_value = sym[k].st_value; }
			}
		}
	}
	if (!sym_off) return refuse("recvmsg not found in .dynsym");
	if (!cgt_off) return refuse("__clock_gettime64 not found in .dynsym");

	uint32_t off = (size + 4095) & ~4095u;
	uint32_t va = (vend + 4095) & ~4095u;
	memset(buf + size, 0, off - size);
	memcpy(buf + off, blob_bin, blob_size);

	struct ish_blob_hdr *h = (struct ish_blob_hdr *)(buf + off);
	memset(h, 0, sizeof *h);
	memcpy(h->magic, ISH_BLOB_MAGIC, 8);
	h->version = ISH_BLOB_VERSION;
	h->hdr_size = sizeof *h;
	h->entry_rel = (int32_t)(eh()->e_entry - va);
	h->recvmsg_rel = (int32_t)(sym_value - va);
	h->orig_size = size;
	h->orig_e_entry = eh()->e_entry;
	h->phdr_off = (unsigned char *)ph(stack) - buf;
	memcpy(h->orig_phdr, ph(stack), sizeof h->orig_phdr);
	h->cp_off = cp + sizeof cp_tail - 5 - buf;
	memcpy(h->orig_cp, buf + h->cp_off, 5);
	h->sym_off = sym_off;
	h->orig_sym_value = sym_value;
	h->cp_pre_off = cp + 20 - buf; /* the movs into edi and ebp */
	memcpy(h->orig_cp_pre, buf + h->cp_pre_off, 8);
	h->cgt_sym_off = cgt_off;
	h->orig_cgt_value = cgt_value;
	h->cgt_rel = (int32_t)(cgt_value - va);
	snprintf(h->musl_note, sizeof h->musl_note, "blob v%d", ISH_BLOB_VERSION);

	/* the jump at __cp_end */
	long cp_va = -1;
	for (int i = 0; i < eh()->e_phnum; i++) {
		Elf32_Phdr *p = ph(i);
		if (p->p_type == PT_LOAD && h->cp_off >= p->p_offset && h->cp_off < p->p_offset + p->p_filesz)
			cp_va = p->p_vaddr + (h->cp_off - p->p_offset);
	}
	if (cp_va < 0 || vaddr_to_off(cp_va) != (long)h->cp_off) return refuse("cannot map __cp_end");
	int32_t rel = (int32_t)(va + BLOB_CP_RET - (cp_va + 5));
	buf[h->cp_off] = 0xe9;
	memcpy(buf + h->cp_off + 1, &rel, 4);

	/* call __ish_cp_pre; nop; nop; nop */
	int32_t rel_pre = (int32_t)(va + BLOB_CP_PRE - (cp_va - 10 + 5));
	unsigned char *pre = buf + h->cp_pre_off;
	pre[0] = 0xe8;
	memcpy(pre + 1, &rel_pre, 4);
	pre[5] = pre[6] = pre[7] = 0x90;

	uint32_t v = va + BLOB_RECVMSG;
	memcpy(buf + sym_off, &v, 4);
	v = va + BLOB_CGT;
	memcpy(buf + cgt_off, &v, 4);

	Elf32_Phdr *p = ph(stack);
	p->p_type = PT_LOAD;
	p->p_offset = off;
	p->p_vaddr = p->p_paddr = va;
	p->p_filesz = blob_size;
	p->p_memsz = BLOB_MEMSZ;
	p->p_flags = PF_R | PF_W | PF_X;
	p->p_align = 4096;
	eh()->e_entry = va + BLOB_ENTRY;
	size = off + blob_size;
	return 0;
}

static void write_file(const char *path, mode_t mode)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
	if (fd < 0) die(strerror(errno));
	for (size_t done = 0; done < size;) {
		ssize_t r = write(fd, buf + done, size - done);
		if (r <= 0) die("write failed");
		done += r;
	}
	if (fsync(fd) || close(fd)) die("write failed");
}

/* run the new loader without arguments: it must print its banner */
static int works(const char *path)
{
	int pfd[2];
	if (pipe(pfd)) return 0;
	pid_t pid = fork();
	if (pid < 0) return 0;
	if (pid == 0) {
		dup2(pfd[1], 1);
		dup2(pfd[1], 2);
		close(pfd[0]);
		char *argv[] = { (char *)path, 0 }, *envp[] = { 0 };
		execve(path, argv, envp);
		_exit(127);
	}
	close(pfd[1]);
	char out[512];
	size_t n = 0;
	ssize_t r;
	while (n < sizeof out - 1 && (r = read(pfd[0], out + n, sizeof out - 1 - n)) > 0) n += r;
	out[n] = 0;
	close(pfd[0]);
	int st;
	waitpid(pid, &st, 0);
	return WIFEXITED(st) && strstr(out, "musl libc") != 0;
}

/* --check reads only the headers (it runs in every login shell, see
 * apk/ish-compat.sh): 3 if FILE carries no blob or an older one */
static int check(const char *path)
{
	int fd = open(path, O_RDONLY);
	Elf32_Ehdr e;
	if (fd < 0 || pread(fd, &e, sizeof e, 0) != sizeof e || memcmp(e.e_ident, ELFMAG, SELFMAG)
	    || e.e_phnum > 64)
		die("not an ELF file");
	Elf32_Phdr ph[64];
	size_t n = (size_t)e.e_phnum * sizeof *ph;
	if (pread(fd, ph, n, e.e_phoff) != (ssize_t)n) die("short read");
	for (int i = 0; i < e.e_phnum; i++) {
		struct ish_blob_hdr h;
		if (ph[i].p_type != PT_LOAD || ph[i].p_filesz < sizeof h
		    || pread(fd, &h, sizeof h, ph[i].p_offset) != sizeof h
		    || memcmp(h.magic, ISH_BLOB_MAGIC, 8))
			continue;
		printf("%s: patched (blob v%u, this patch-libc v%d)\n", path, h.version, ISH_BLOB_VERSION);
		return h.version == ISH_BLOB_VERSION ? 0 : 3;
	}
	printf("%s: not patched\n", path);
	return 3;
}

int main(int argc, char **argv)
{
	int do_undo = 0, check_only = 0, verify = 1;
	const char *path = "/lib/ld-musl-i386.so.1";
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--undo")) do_undo = 1;
		else if (!strcmp(argv[i], "--check")) check_only = 1;
		else if (!strcmp(argv[i], "--no-verify")) verify = 0;
		else if (argv[i][0] == '-') die("usage: patch-libc [--undo] [--check] [--no-verify] [FILE]");
		else path = argv[i];
	}
	char real[4096];
	if (!realpath(path, real)) die(strerror(errno));
	if (check_only) return check(real);
	struct stat st;
	if (stat(real, &st)) die(strerror(errno));
	read_file(real);

	struct ish_blob_hdr *h = find_blob();
	if (h && !do_undo && h->version == ISH_BLOB_VERSION
	    && h->hdr_size == sizeof *h && size - ((unsigned char *)h - buf) == (size_t)(blob_bin_end - blob_bin)
	    && !memcmp((unsigned char *)h + sizeof *h, blob_bin + sizeof *h,
	               (blob_bin_end - blob_bin) - sizeof *h))
		return 0; /* already current */
	if (h) undo(h);
	if (!do_undo) {
		int r = patch();
		if (r) return r;
	} else if (!h) {
		return 0;
	}

	char tmp[4200];
	snprintf(tmp, sizeof tmp, "%s.ish-new", real);
	write_file(tmp, st.st_mode & 07777);
	if (verify && !do_undo && !works(tmp)) {
		unlink(tmp);
		fprintf(stderr, "%s: the patched loader failed its test run; musl stays unpatched\n", prog);
		return 1;
	}
	if (rename(tmp, real)) {
		unlink(tmp);
		die(strerror(errno));
	}
	return 0;
}
