/* fix-code: rewrite, in installed files, the i386 instructions that iSH
 * executes wrongly without raising any error (docs/ish-bugs.md), the ones
 * it lacks (each would cost a SIGILL and the layer's emulation), and the
 * int $0x80 of Go programs, which bypass the layer.
 *
 *   fix-code [-n] [-v] [-r] [--since FILE] PATH...   fix files, or the
 *            files in directories (-r: and below); -n: report only
 *   fix-code --list FILE     instruction starts of a full linear sweep,
 *                            one address per line (to check x86len.h)
 *
 * Run by the ish-compat apk trigger on every directory a package
 * changed. --since skips files whose status did not change after FILE
 * was last modified, and touches FILE when done.
 *
 * Cost model (iSH runs this code emulated, so every byte decoded counts):
 *  - Only some byte pairs (0F 12, 0F 16, 0F C2, 0F C6, the opcodes in
 *    ish_insn.h, and CD 80 in Go code) can start an instruction to fix.
 *    One pass finds them; only the functions that contain one are
 *    decoded, from the function start (from .eh_frame_hdr, the symbol
 *    tables and Go's .gopclntab), which gives the same boundaries as a
 *    sweep of the whole section.
 *  - Files are changed in place: a fix of the same length is a 5-byte
 *    write, other fixes add a segment of stubs at the end of the file.
 *    The whole file is written again only when a running process has
 *    it mapped (its pages would see jumps to a segment it lacks).
 *  - Every fix gives the result the original gives on a real CPU, so a
 *    file stays correct on any x86, and any subset of the writes (an
 *    interrupted run) is still a correct file.
 *
 * Fixes:
 *  shufpd $1,x,x (same register)  -> pshufd $0x4e,x,x (same length)
 *  movlhps s,d                    -> unpcklpd s,d, or pshufd $0x44,d,d
 *  movhlps s,d                    -> unpckhpd s,d; pshufd $0x4e,d,d,
 *                                    or pshufd $0xee,d,d
 *  shufps (masks iSH gets wrong)  -> pshufd on d, then a shufps whose
 *                                    first two lanes stay in place
 *  cmppd, cmpps                   -> cmpsd/cmpss per lane, through 48 or
 *                                    64 bytes of stack below %esp
 *  an instruction iSH lacks       -> a call to the layer's emulator when
 *  (dynamic files only)              the libc carries ISH_ABI_MARK, the
 *                                    instruction itself otherwise
 *  int $0x80 in Go code           -> -ENOSYS for a syscall iSH lacks when
 *                                    the CPU is iSH's, the call otherwise
 * A fix longer than the original goes in a stub: the site becomes
 * "jmp stub", and the stub ends with a jump back. A site shorter than 5
 * bytes takes the next instructions into the stub with it, but only
 * straight-line instructions that no branch, jump table or return can
 * enter (a superset of all such targets is collected first).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "x86len.h"
#include "ish_abi.h"
#include "ish_insn.h"

enum { K_SHUFPD, K_MOVLHPS, K_MOVHLPS, K_SHUFPS, K_CMPPS, K_CMPPD, K_EMU, K_SYS, NKIND };
static const char *kind_name[NKIND] = { "shufpd", "movlhps", "movhlps", "shufps", "cmpps", "cmppd", "emulated", "syscall" };
static int dry, verbose, recursive;
static struct timespec since;
static int have_since;
static unsigned long total_found[NKIND], total_fixed[NKIND], files_changed, files_copied;
static char **in_use;          /* paths some process has mapped */
static size_t n_in_use;

/* ---------- small growable arrays ---------- */
#define VEC(T) struct { T *v; size_t n, cap; }
#define PUSH(a, x) do { if ((a).n == (a).cap) { (a).cap = (a).cap ? 2 * (a).cap : 64; \
	(a).v = realloc((a).v, (a).cap * sizeof *(a).v); if (!(a).v) abort(); } (a).v[(a).n++] = (x); } while (0)
typedef VEC(unsigned) uvec;
static int cmp_u32(const void *a, const void *b)
{
	unsigned x = *(const unsigned *)a, y = *(const unsigned *)b;
	return x < y ? -1 : x > y;
}

/* ---------- the file ---------- */
struct img {
	unsigned char *m;           /* private, writable copy of the file */
	size_t size;
	const Elf32_Ehdr *eh;
	Elf32_Phdr *ph;
	const Elf32_Shdr *sh;
	unsigned got;               /* .got.plt (or .got) address: base of @GOTOFF */
	int has_stubs;              /* already has our stub segment */
	int dynamic;                /* runs with musl's shared libc, so with the layer */
	unsigned pcln_off, pcln_size, pcln_sh;   /* Go's .gopclntab: a Go program */
};
struct sect { unsigned va, off, size; };

static long va2off(const struct img *f, unsigned va)
{
	for (unsigned i = 0; i < f->eh->e_phnum; i++) {
		const Elf32_Phdr *p = &f->ph[i];
		if (p->p_type == PT_LOAD && va >= p->p_vaddr && va - p->p_vaddr < p->p_filesz)
			return p->p_offset + (va - p->p_vaddr);
	}
	return -1;
}

static int elf_ok(const unsigned char *m, size_t size)
{
	const Elf32_Ehdr *e = (const void *)m;
	if (size < sizeof *e || memcmp(e->e_ident, ELFMAG, SELFMAG) || e->e_ident[EI_CLASS] != ELFCLASS32
	    || e->e_ident[EI_DATA] != ELFDATA2LSB || e->e_machine != EM_386
	    || (e->e_type != ET_EXEC && e->e_type != ET_DYN))
		return 0;
	if (e->e_phentsize != sizeof(Elf32_Phdr) || e->e_phoff + (size_t)e->e_phnum * sizeof(Elf32_Phdr) > size)
		return 0;
	return 1;
}

#define STUB_MAGIC "ISHFIX1"

static void img_init(struct img *f, unsigned char *m, size_t size)
{
	memset(f, 0, sizeof *f);
	f->m = m, f->size = size;
	f->eh = (const void *)m;
	f->ph = (void *)(m + f->eh->e_phoff);
	if (f->eh->e_shoff && f->eh->e_shentsize == sizeof(Elf32_Shdr)
	    && f->eh->e_shoff + (size_t)f->eh->e_shnum * sizeof(Elf32_Shdr) <= size)
		f->sh = (const void *)(m + f->eh->e_shoff);
	if (f->sh && f->eh->e_shstrndx < f->eh->e_shnum) {
		const Elf32_Shdr *ss = &f->sh[f->eh->e_shstrndx];
		for (unsigned i = 0; i < f->eh->e_shnum; i++) {
			if (f->sh[i].sh_name >= ss->sh_size || ss->sh_offset + ss->sh_size > size) continue;
			const char *n = (const char *)m + ss->sh_offset + f->sh[i].sh_name;
			if (!strcmp(n, ".got.plt") || (!f->got && !strcmp(n, ".got"))) f->got = f->sh[i].sh_addr;
			if (!strcmp(n, ".gopclntab") && f->sh[i].sh_offset + (size_t)f->sh[i].sh_size <= size)
				f->pcln_off = f->sh[i].sh_offset, f->pcln_size = f->sh[i].sh_size, f->pcln_sh = i;
		}
	}
	for (unsigned i = 0; i < f->eh->e_phnum; i++)
		if (f->ph[i].p_type == PT_LOAD && f->ph[i].p_offset + 8 <= size && f->ph[i].p_filesz >= 8
		    && !memcmp(m + f->ph[i].p_offset, STUB_MAGIC, 8))
			f->has_stubs = 1;
	/* dynamic: an interpreter, or a library that needs others (musl's
	 * libc among them); static and static-pie files have neither */
	for (unsigned i = 0; i < f->eh->e_phnum; i++) {
		const Elf32_Phdr *p = &f->ph[i];
		if (p->p_type == PT_INTERP) f->dynamic = 1;
		if (p->p_type != PT_DYNAMIC || p->p_offset + (size_t)p->p_filesz > size) continue;
		const Elf32_Dyn *d = (const void *)(m + p->p_offset);
		for (unsigned j = 0; j < p->p_filesz / sizeof *d && d[j].d_tag != DT_NULL; j++)
			if (d[j].d_tag == DT_NEEDED) f->dynamic = 1;
	}
}

/* Go functions from .gopclntab (Go 1.18 and later): pcHeader, then a
 * table of nfunc+1 (entry offset, data offset) pairs from the start of
 * Go's text; the last entry is the end of the text. That start is in
 * runtime.firstmoduledata (pcHeader's textStart is 0): the words
 * { pcHeader, funcnametab } in writable data, text at +88. */
static unsigned go_text(const struct img *f, const unsigned char *h)
{
	uint32_t pcva = f->sh[f->pcln_sh].sh_addr, names, w[2], text;
	memcpy(&names, h + 20, 4);
	for (unsigned i = 0; i < f->eh->e_shnum; i++) {
		const Elf32_Shdr *sc = &f->sh[i];
		if (sc->sh_type != SHT_PROGBITS || (sc->sh_flags & (SHF_WRITE | SHF_EXECINSTR)) != SHF_WRITE
		    || sc->sh_offset + (size_t)sc->sh_size > f->size || sc->sh_size < 96)
			continue;
		const unsigned char *p = f->m + sc->sh_offset;
		for (unsigned j = 0; j + 96 <= sc->sh_size; j += 4) {
			memcpy(w, p + j, 8);
			if (w[0] == pcva && w[1] == pcva + names) return memcpy(&text, p + j + 88, 4), text;
		}
	}
	return 0;
}

static void add_go_funcs(const struct img *f, uvec *a, uvec *rs)
{
	const unsigned char *h = f->m + f->pcln_off;
	uint32_t magic, nfunc, text, tab;
	if (f->pcln_size < 40) return;
	memcpy(&magic, h, 4), memcpy(&nfunc, h + 8, 4), memcpy(&tab, h + 36, 4);
	if ((magic != 0xfffffff1 && magic != 0xfffffff0) || h[6] != 1 || h[7] != 4 || tab > f->pcln_size
	    || nfunc >= (f->pcln_size - tab) / 8 || !(text = go_text(f, h)))
		return;
	for (uint32_t i = 0; i < nfunc; i++) {
		uint32_t s, e;
		memcpy(&s, h + tab + 8 * i, 4), memcpy(&e, h + tab + 8 * i + 8, 4);
		PUSH(*a, text + s);
		if (e > s) { PUSH(*rs, text + s); PUSH(*rs, text + e); }
	}
}

/* executable code to look at: SHF_EXECINSTR sections, else PF_X segments
 * (never our own stub segment) */
static size_t code_ranges(const struct img *f, struct sect *out, size_t max)
{
	size_t n = 0;
	if (f->sh)
		for (unsigned i = 0; i < f->eh->e_shnum && n < max; i++) {
			const Elf32_Shdr *s = &f->sh[i];
			if (s->sh_type == SHT_PROGBITS && (s->sh_flags & SHF_EXECINSTR) && s->sh_size
			    && s->sh_offset + (size_t)s->sh_size <= f->size)
				out[n++] = (struct sect){ s->sh_addr, s->sh_offset, s->sh_size };
		}
	if (!n)
		for (unsigned i = 0; i < f->eh->e_phnum && n < max; i++) {
			const Elf32_Phdr *p = &f->ph[i];
			if (p->p_type == PT_LOAD && (p->p_flags & PF_X) && p->p_offset + (size_t)p->p_filesz <= f->size
			    && !(p->p_filesz >= 8 && !memcmp(f->m + p->p_offset, STUB_MAGIC, 8)))
				out[n++] = (struct sect){ p->p_vaddr, p->p_offset, p->p_filesz };
		}
	return n;
}

/* ---------- function starts (decoding anchors) ---------- */
static long read_enc(const unsigned char *p, const unsigned char *end, int enc, unsigned pc, unsigned base, unsigned *out)
{
	long v;
	switch (enc & 0x0f) {
	case 0x00: case 0x03: case 0x0b: if (p + 4 > end) return -1; memcpy(out, p, 4); v = 4; break; /* absptr, udata4, sdata4 */
	case 0x02: case 0x0a: if (p + 2 > end) return -1; *out = enc & 8 ? (unsigned)(int16_t)(p[0] | p[1] << 8) : (unsigned)(p[0] | p[1] << 8); v = 2; break;
	default: return -1;
	}
	switch (enc & 0x70) {
	case 0x00: break;
	case 0x10: *out += pc; break;    /* pcrel */
	case 0x30: *out += base; break;  /* datarel */
	default: return -1;
	}
	return v;
}

static unsigned uleb(const unsigned char **pp, const unsigned char *end)
{
	unsigned v = 0, sh = 0;
	while (*pp < end) {
		unsigned c = *(*pp)++;
		if (sh < 32) v |= (c & 0x7f) << sh;
		sh += 7;
		if (!(c & 0x80)) break;
	}
	return v;
}

/* the pointer encoding of a CIE's FDEs ('R' in its augmentation) */
static int cie_enc(const struct img *f, long off)
{
	const unsigned char *end = f->m + f->size, *p = f->m + off;
	if (off < 0 || p + 9 > end) return -1;
	unsigned len, id;
	memcpy(&len, p, 4), memcpy(&id, p + 4, 4);
	if (len == 0xffffffff || id != 0 || p + 4 + len > end) return -1;
	end = p + 4 + len;
	unsigned version = p[8];
	const char *aug = (const char *)p + 9;
	const unsigned char *q = memchr(aug, 0, end - (const unsigned char *)aug);
	if (!q) return -1;
	q++;
	uleb(&q, end), uleb(&q, end);                  /* code, data alignment */
	if (version == 1) q++; else uleb(&q, end);    /* return register */
	if (aug[0] != 'z') return 0;
	uleb(&q, end);
	for (const char *c = aug + 1; *c && q < end; c++)
		switch (*c) {
		case 'R': return *q;
		case 'L': q++; break;
		case 'P': { unsigned enc = *q++; q += (enc & 0x0f) == 0x02 || (enc & 0x0f) == 0x0a ? 2 : 4; break; }
		case 'S': case 'B': break;
		default: return -1;
		}
	return 0;
}

/* Function starts, to decode from: every FDE (from .eh_frame_hdr's sorted
 * table) and every function symbol. FDEs and sized symbols also give
 * exact [start, end) ranges; code there is known to be code. */
static void add_anchors(const struct img *f, uvec *a, uvec *rs)
{
	if (f->pcln_size) add_go_funcs(f, a, rs);
	for (unsigned i = 0; i < f->eh->e_phnum; i++) {
		if (f->ph[i].p_type != PT_GNU_EH_FRAME) continue;
		long off = va2off(f, f->ph[i].p_vaddr);
		if (off < 0 || off + 12 > (long)f->size) break;
		const unsigned char *h = f->m + off, *end = f->m + f->size, *p = h + 4;
		unsigned hva = f->ph[i].p_vaddr, x, count;
		if (h[0] != 1 || h[3] == 0xff || h[2] == 0xff) break;
		long k = read_enc(p, end, h[1], hva + 4, hva, &x);
		if (k < 0) break;
		p += k;
		if ((k = read_enc(p, end, h[2], hva + (p - h), hva, &count)) < 0) break;
		p += k;
		long last_cie = -1;
		int enc = -1;
		for (unsigned j = 0; j < count; j++) {
			unsigned loc, fde, len, b, r;
			if ((k = read_enc(p, end, h[3], hva + (p - h), hva, &loc)) < 0) break;
			p += k;
			if ((k = read_enc(p, end, h[3], hva + (p - h), hva, &fde)) < 0) break;
			p += k;
			PUSH(*a, loc);
			long fo = va2off(f, fde);
			if (fo < 0 || fo + 16 > (long)f->size) continue;
			int32_t cie;
			memcpy(&len, f->m + fo, 4), memcpy(&cie, f->m + fo + 4, 4);
			if (len == 0xffffffff || !cie) continue;
			long co = fo + 4 - cie;
			if (co != last_cie) last_cie = co, enc = cie_enc(f, co);
			if (enc < 0) continue;
			const unsigned char *q = f->m + fo + 8;
			if ((k = read_enc(q, end, enc, fde + 8, 0, &b)) < 0 || b != loc) continue;
			if (read_enc(q + k, end, enc & 0x0f, 0, 0, &r) < 0 || !r) continue;
			PUSH(*rs, loc);
			PUSH(*rs, loc + r);
		}
		break;
	}
	if (f->sh)
		for (unsigned i = 0; i < f->eh->e_shnum; i++) {
			const Elf32_Shdr *s = &f->sh[i];
			if ((s->sh_type != SHT_SYMTAB && s->sh_type != SHT_DYNSYM) || s->sh_entsize != sizeof(Elf32_Sym)
			    || s->sh_offset + (size_t)s->sh_size > f->size)
				continue;
			const Elf32_Sym *sym = (const void *)(f->m + s->sh_offset);
			for (unsigned j = 0; j < s->sh_size / sizeof *sym; j++)
				if (ELF32_ST_TYPE(sym[j].st_info) == STT_FUNC && sym[j].st_shndx != SHN_UNDEF && sym[j].st_value) {
					PUSH(*a, sym[j].st_value);
					if (sym[j].st_size) {
						PUSH(*rs, sym[j].st_value);
						PUSH(*rs, sym[j].st_value + sym[j].st_size);
					}
				}
		}
}

/* ---------- instruction classes ---------- */
static int is_branch(const unsigned char *p, const struct x86_insn *d)
{
	unsigned o = d->op;
	if (d->map == 0)
		return o == 0xe8 || o == 0xe9 || o == 0xeb || (o >= 0x70 && o <= 0x7f) || (o >= 0xe0 && o <= 0xe3)
		    || o == 0xc2 || o == 0xc3 || o == 0xca || o == 0xcb || o == 0xcc || o == 0xcd || o == 0xce
		    || o == 0xcf || o == 0x9a || o == 0xea || o == 0xf4
		    || (o == 0xff && ((p[d->modrm_at] >> 3) & 7) >= 2 && ((p[d->modrm_at] >> 3) & 7) <= 5);
	if (d->map == 1)
		return (o >= 0x80 && o <= 0x8f) || o == 0x05 || o == 0x34 || o == 0x35 || o == 0x0b || o == 0xb9 || o == 0xff;
	return 0;
}
static int is_indirect_jmp(const unsigned char *p, const struct x86_insn *d)
{
	return d->map == 0 && d->op == 0xff && ((p[d->modrm_at] >> 3) & 7) == 4;
}

/* iSH lacks it and the layer emulates it (ish_insn.h, from the probe) */
static int emulated(const unsigned char *p, const struct x86_insn *d)
{
	if (d->map < 1 || d->map > 3 || !d->modrm_at || d->npfx > 1) return 0;
	unsigned pi = 0;
	if (d->npfx) switch (p[0]) {
		case 0x66: pi = 1; break;
		case 0xf2: pi = 2; break;
		case 0xf3: pi = 3; break;
		default: return 0;
		}
	unsigned form = (p[d->modrm_at] >> 6) != 3;
	return (ish_emulated[d->map - 1][pi][form][d->op >> 5] >> (d->op & 31)) & 1;
}

/* the wrong forms; -1 for anything else */
static int classify(const unsigned char *p, const struct x86_insn *d)
{
	if (emulated(p, d)) return K_EMU;
	if (d->map != 1 || !d->modrm_at) return -1;
	/* only a plain 66 prefix, or none: other prefixes are not expected
	 * on these and are left alone */
	if (d->npfx > 1 || (d->npfx == 1 && !d->opsz16)) return -1;
	unsigned m = p[d->modrm_at], reg = (m >> 3) & 7, rm = m & 7, isreg = (m >> 6) == 3;
	unsigned imm = d->imm_at ? p[d->imm_at] : 0;
	switch (d->op) {
	case 0xc6:
		if (d->opsz16) return isreg && reg == rm && (imm & 3) == 1 ? K_SHUFPD : -1;
		{
			unsigned s0 = imm & 3, s1 = (imm >> 2) & 3, s2 = (imm >> 4) & 3, s3 = imm >> 6;
			/* iSH: d0 = d[s0]; d1 = d[s1]; d2 = src[s2]; d3 = src[s3], in place */
			int lane0 = s0 != 0, lane1 = s1 != 1;
			if (s1 == 0 && lane0) return K_SHUFPS;
			if (isreg && reg == rm && (((s2 == 0 || s3 == 0) && lane0) || ((s2 == 1 || s3 == 1) && lane1)))
				return K_SHUFPS;
			return -1;
		}
	case 0x16: return isreg && !d->opsz16 ? K_MOVLHPS : -1;
	case 0x12: return isreg && !d->opsz16 ? K_MOVHLPS : -1;
	case 0xc2: return imm < 8 ? (d->opsz16 ? K_CMPPD : K_CMPPS) : -1;
	}
	return -1;
}

/* ---------- stub code ---------- */
struct buf { unsigned char *v; size_t n, cap; };
static void emit(struct buf *b, const void *x, size_t n)
{
	if (b->n + n > b->cap) {
		b->cap = (b->n + n) * 2 + 256;
		b->v = realloc(b->v, b->cap);
		if (!b->v) abort();
	}
	memcpy(b->v + b->n, x, n);
	b->n += n;
}
#define E(...) emit(b, (const unsigned char[]){ __VA_ARGS__ }, sizeof((const unsigned char[]){ __VA_ARGS__ }))

/* the memory operand of insn (ModRM at p[d->modrm_at]) with reg field r,
 * its base %esp moved by delta: [modrm][sib][disp] */
static int emit_mem(struct buf *b, const unsigned char *p, const struct x86_insn *d, unsigned r, int delta)
{
	const unsigned char *q = p + d->modrm_at;
	unsigned m = q[0], mod = m >> 6, rm = m & 7;
	if (mod == 3) return -1;
	int has_sib = rm == 4, esp = has_sib && (q[1] & 7) == 4 && !(mod == 0 && (q[1] & 7) == 5);
	int32_t disp = 0;
	unsigned dl = 0;
	const unsigned char *dp = q + 1 + has_sib;
	if (mod == 1) dl = 1, disp = (int8_t)dp[0];
	else if (mod == 2 || (mod == 0 && rm == 5) || (mod == 0 && has_sib && (q[1] & 7) == 5)) dl = 4, memcpy(&disp, dp, 4);
	if (!esp || !delta) { /* verbatim, new reg field */
		unsigned char c = (m & 0xc7) | r << 3;
		emit(b, &c, 1);
		emit(b, q + 1, has_sib + dl);
		return 0;
	}
	disp += delta;
	if (disp >= -128 && disp <= 127) {
		E(0x40 | r << 3 | 4, q[1], (unsigned char)disp);
	} else {
		E(0x80 | r << 3 | 4, q[1]);
		emit(b, &disp, 4);
	}
	return 0;
}

/* copy of the source operand into xmm x: movups mem/movaps reg */
static void load_src(struct buf *b, const unsigned char *p, const struct x86_insn *d, unsigned x, int delta)
{
	unsigned m = p[d->modrm_at];
	if ((m >> 6) == 3) E(0x0f, 0x28, 0xc0 | x << 3 | (m & 7));
	else { E(0x0f, 0x10); emit_mem(b, p, d, x, delta); }
}

/* the correct code for one wrong instruction; -1 if not possible */
static int emit_fix(struct buf *b, const unsigned char *p, const struct x86_insn *d, int kind)
{
	unsigned m = p[d->modrm_at], dr = (m >> 3) & 7, sr = m & 7, isreg = (m >> 6) == 3;
	unsigned imm = d->imm_at ? p[d->imm_at] : 0;
	unsigned x = 0;      /* scratch: not d, not a register source */
	while (x == dr || (isreg && x == sr)) x++;
	switch (kind) {
	case K_SHUFPD:
		E(0x66, 0x0f, 0x70, m, 0x4e);
		return 0;
	case K_MOVLHPS:
		if (sr == dr) E(0x66, 0x0f, 0x70, m, 0x44);
		else E(0x66, 0x0f, 0x14, m);                       /* unpcklpd */
		return 0;
	case K_MOVHLPS:
		if (sr == dr) E(0x66, 0x0f, 0x70, m, 0xee);
		else { E(0x66, 0x0f, 0x15, m); E(0x66, 0x0f, 0x70, 0xc0 | dr << 3 | dr, 0x4e); } /* unpckhpd; swap */
		return 0;
	case K_SHUFPS: {
		unsigned s0 = imm & 3, s1 = (imm >> 2) & 3, s2 = (imm >> 4) & 3, s3 = imm >> 6;
		if (isreg && sr == dr) { E(0x66, 0x0f, 0x70, m, imm); return 0; }
		E(0x66, 0x0f, 0x70, 0xc0 | dr << 3 | dr, s0 | s1 << 2 | 2 << 4 | 3 << 6);
		E(0x0f, 0xc6);
		if (isreg) E(m);
		else emit_mem(b, p, d, dr, 0);
		E(0 | 1 << 2 | s2 << 4 | s3 << 6);
		return 0;
	}
	case K_CMPPD:
		E(0x8d, 0x64, 0x24, 0xd0);                         /* lea -48(%esp),%esp */
		E(0x0f, 0x11, 0x04 | x << 3, 0x24);                /* movups x,(%esp) */
		E(0x0f, 0x11, 0x44 | dr << 3, 0x24, 16);           /* movups d,16(%esp) */
		load_src(b, p, d, x, 48);
		E(0x0f, 0x11, 0x44 | x << 3, 0x24, 32);            /* movups x,32(%esp) */
		E(0xf2, 0x0f, 0xc2, 0x44 | dr << 3, 0x24, 32, imm);/* cmpsd 32(%esp),d */
		E(0xf2, 0x0f, 0x10, 0x44 | x << 3, 0x24, 24);      /* movsd 24(%esp),x */
		E(0xf2, 0x0f, 0xc2, 0x44 | x << 3, 0x24, 40, imm); /* cmpsd 40(%esp),x */
		E(0x66, 0x0f, 0x14, 0xc0 | dr << 3 | x);           /* unpcklpd x,d */
		E(0x0f, 0x10, 0x04 | x << 3, 0x24);                /* movups (%esp),x */
		E(0x8d, 0x64, 0x24, 0x30);                         /* lea 48(%esp),%esp */
		return 0;
	case K_EMU: {
		/* ask the layer to emulate it: __ish_vsyscall sends ISH_EMU_CALL
		 * to __ish_static_emu, which runs the copy after the call and
		 * returns past it. Without the layer (another libc, a real CPU),
		 * %gs:16 holds something else and the instruction runs as is. */
		unsigned n = d->len, back = 5 + 7 + 1 + n + 2;
		uint32_t mark = ISH_ABI_MARK, call = ISH_EMU_CALL;
		E(0x9c, 0x50);                                     /* pushfl; push %eax */
		E(0x65, 0xa1, 0x10, 0, 0, 0);                      /* mov %gs:16,%eax */
		E(0x81, 0x78, 0xfc); emit(b, &mark, 4);            /* cmpl $mark,-4(%eax) */
		E(0x75, back);                                     /* jne 1f */
		E(0xb8); emit(b, &call, 4);                        /* mov $ISH_EMU_CALL,%eax */
		E(0x65, 0xff, 0x15, 0x10, 0, 0, 0);                /* call *%gs:16 */
		E(n); emit(b, p, n);                               /* the instruction, emulated */
		E(0xeb, 2 + n);                                    /* jmp 2f */
		E(0x58, 0x9d); emit(b, p, n);                      /* 1: pop %eax; popfl; the instruction */
		return 0;                                          /* 2: */
	}
	case K_SYS: {
		/* A syscall iSH lacks fails with ENOSYS here instead of raising
		 * SIGSYS, which kills a Go program (os/exec probes pidfd_open).
		 * "Lacks": not in iSH's table (ish_insn.h), and the CPU is iSH's
		 * (CPUID leaf 1 has SSE2 without SSE, which no real CPU has), so
		 * a real kernel still gets every call. No stack is touched after
		 * the int $0x80 (clone, vfork). */
		uint32_t nsys = ISH_NSYSCALLS, z = 0, sse = 0x06000000, sse2 = 0x04000000;
		E(0x9c, 0x3d); emit(b, &nsys, 4);                  /* pushfl; cmp $n,%eax */
		E(0x73, 0); size_t j1 = b->n - 1;                  /* jae 1f */
		E(0x51, 0xe8, 0, 0, 0, 0); size_t l0 = b->n;       /* push %ecx; call 0f */
		E(0x59, 0x0f, 0xa3, 0x81); size_t dsp = b->n;      /* 0: pop %ecx; bt %eax,table-0b(%ecx) */
		emit(b, &z, 4);
		E(0x59, 0x72, 0); size_t j2 = b->n - 1;            /* pop %ecx; jc 3f */
		size_t l1 = b->n;
		E(0x53, 0x51, 0x52, 0x50);                         /* 1: push %ebx, %ecx, %edx, %eax */
		E(0xb8, 1, 0, 0, 0, 0x0f, 0xa2);                   /* mov $1,%eax; cpuid */
		E(0x81, 0xe2); emit(b, &sse, 4);                   /* and $(SSE|SSE2),%edx */
		E(0x81, 0xfa); emit(b, &sse2, 4);                  /* cmp $SSE2,%edx */
		E(0x58, 0x5a, 0x59, 0x5b);                         /* pop %eax, %edx, %ecx, %ebx */
		E(0x75, 0); size_t j3 = b->n - 1;                  /* jne 3f: a real CPU */
		E(0x9d, 0xb8, 0xda, 0xff, 0xff, 0xff);            /* popfl; mov $-ENOSYS,%eax */
		E(0xeb, 0); size_t j4 = b->n - 1;                  /* jmp 2f */
		size_t l3 = b->n;
		E(0x9d, 0xcd, 0x80);                               /* 3: popfl; int $0x80 */
		E(0xeb, sizeof ish_syscalls);                      /* jmp 2f */
		size_t tab = b->n;
		emit(b, ish_syscalls, sizeof ish_syscalls);        /* bit set for each syscall iSH has */
		b->v[j1] = l1 - (j1 + 1), b->v[j2] = l3 - (j2 + 1), b->v[j3] = l3 - (j3 + 1), b->v[j4] = b->n - (j4 + 1);
		int32_t d32 = (int32_t)(tab - l0);
		memcpy(b->v + dsp, &d32, 4);
		return 0;                                          /* 2: */
	}
	case K_CMPPS:
		E(0x8d, 0x64, 0x24, 0xc0);                         /* lea -64(%esp),%esp */
		E(0x0f, 0x11, 0x04 | x << 3, 0x24);
		E(0x0f, 0x11, 0x44 | dr << 3, 0x24, 16);
		load_src(b, p, d, x, 64);
		E(0x0f, 0x11, 0x44 | x << 3, 0x24, 32);
		for (unsigned i = 0; i < 4; i++) {
			E(0xf3, 0x0f, 0x10, 0x44 | x << 3, 0x24, 16 + 4 * i);       /* movss d[i],x */
			E(0xf3, 0x0f, 0xc2, 0x44 | x << 3, 0x24, 32 + 4 * i, imm);  /* cmpss s[i],x */
			E(0xf3, 0x0f, 0x11, 0x44 | x << 3, 0x24, 48 + 4 * i);       /* movss x,r[i] */
		}
		E(0x0f, 0x10, 0x44 | dr << 3, 0x24, 48);           /* movups r,d */
		E(0x0f, 0x10, 0x04 | x << 3, 0x24);
		E(0x8d, 0x64, 0x24, 0x40);                         /* lea 64(%esp),%esp */
		return 0;
	}
	return -1;
}

/* first byte b in [p, end), or end. "repne scasb" runs as one native loop
 * in iSH's JIT, about twice as fast as a word-at-a-time C loop there */
static const unsigned char *find_byte(const unsigned char *p, const unsigned char *end, unsigned char b)
{
	if (p >= end) return end;
	size_t n = end - p;
	const unsigned char *d = p;
	__asm__("repne scasb" : "+D"(d), "+c"(n) : "a"(b) : "cc", "memory");
	return d[-1] == b ? d - 1 : end;
}

/* ---------- per file analysis ---------- */
struct insn { unsigned va, off; unsigned char len, kind, flags; };
#define F_BRANCH 1
#define F_INDIRECT 2
struct site {              /* one patch: [va, va+len) becomes jmp stub, or same-length bytes */
	unsigned va, off, len;
	unsigned first, n;     /* instructions covered, in the region's list */
	int inplace;           /* same-length rewrite */
	unsigned region;
};
struct region { unsigned start, end; int indirect, exact; VEC(struct insn) ins; };

struct plan {
	VEC(struct region) reg;
	VEC(struct site) sites;
	unsigned long found[NKIND], fixed[NKIND];
};

static unsigned next_anchor(const unsigned *a, size_t n, unsigned va, unsigned *start)
{
	/* greatest anchor <= va into *start, next one returned */
	size_t lo = 0, hi = n;
	while (lo < hi) { size_t mid = (lo + hi) / 2; if (a[mid] <= va) lo = mid + 1; else hi = mid; }
	*start = lo ? a[lo - 1] : 0;
	return lo < n ? a[lo] : ~0u;
}

static void decode_region(const struct img *f, const struct sect *s, struct region *r, struct plan *pl)
{
	/* a call into the layer needs the layer (a dynamic file) and code
	 * known to be code: one byte pattern in 256 asks for it, so a guess
	 * in data embedded in hand-written assembly would be likely */
	int emu_ok = f->dynamic && r->exact;
	struct x86_insn d;
	unsigned va = r->start;
	while (va < r->end && va < s->va + s->size) {
		unsigned off = s->off + (va - s->va);
		const unsigned char *p = f->m + off;
		unsigned len = x86_insn(p, s->va + s->size - va, &d);
		if (!len) { va++; continue; }
		struct insn in = { va, off, len, 0xff, 0 };
		if (is_branch(p, &d)) in.flags |= F_BRANCH;
		if (is_indirect_jmp(p, &d)) in.flags |= F_INDIRECT, r->indirect = 1;
		int k = classify(p, &d);
		/* int $0x80 in Go code: Go makes its own syscalls */
		if (f->pcln_size && d.map == 0 && d.op == 0xcd && p[d.imm_at] == 0x80) k = K_SYS, in.flags = 0;
		if (k >= 0) pl->found[k]++;
		if (k >= 0 && (k != K_EMU || emu_ok) && (k != K_SYS || r->exact)) in.kind = k;
		PUSH(r->ins, in);
		va += len;
	}
}

/* sorted, unique potential targets inside the planned ranges */
static int range_hit(const struct plan *pl, unsigned t)
{
	size_t lo = 0, hi = pl->sites.n;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		const struct site *s = &pl->sites.v[mid];
		if (t <= s->va) hi = mid;
		else if (t >= s->va + s->len) lo = mid + 1;
		else return 1;   /* strictly inside */
	}
	return 0;
}

/* inside some decoded region (regions are in address order) */
static int in_region(const struct plan *pl, unsigned va)
{
	size_t lo = 0, hi = pl->reg.n;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		if (va < pl->reg.v[mid].start) hi = mid;
		else if (va >= pl->reg.v[mid].end) lo = mid + 1;
		else return 1;
	}
	return 0;
}

static int cmp_site(const void *a, const void *b)
{
	const struct site *x = a, *y = b;
	return x->va < y->va ? -1 : x->va > y->va;
}

static int in_code(const struct sect *secs, size_t nsec, unsigned va)
{
	for (size_t i = 0; i < nsec; i++)
		if (va - secs[i].va < secs[i].size) return 1;
	return 0;
}

/* drop stub sites some branch, jump table or address in data may enter */
/* addresses of the words R_386_RELATIVE relocates (REL and RELR
 * sections); 0 without section headers */
static int relative_relocs(const struct img *f, uvec *out)
{
	if (!f->sh) return 0;
	for (unsigned i = 0; i < f->eh->e_shnum; i++) {
		const Elf32_Shdr *sc = &f->sh[i];
		if (sc->sh_offset + (size_t)sc->sh_size > f->size) continue;
		const unsigned char *p = f->m + sc->sh_offset;
		if (sc->sh_type == SHT_REL && sc->sh_entsize == sizeof(Elf32_Rel))
			for (unsigned j = 0; j + sizeof(Elf32_Rel) <= sc->sh_size; j += sizeof(Elf32_Rel)) {
				Elf32_Rel r;
				memcpy(&r, p + j, sizeof r);
				if (ELF32_R_TYPE(r.r_info) == R_386_RELATIVE) PUSH(*out, r.r_offset);
			}
		if (sc->sh_type == 19 /* SHT_RELR */) {
			unsigned next = 0;
			for (unsigned j = 0; j + 4 <= sc->sh_size; j += 4) {
				uint32_t e;
				memcpy(&e, p + j, 4);
				if (!(e & 1)) { PUSH(*out, e); next = e + 4; continue; }
				for (int b = 1; b < 32; b++)
					if (e >> b & 1) PUSH(*out, next + 4 * (b - 1));
				next += 31 * 4;
			}
		}
	}
	return 1;
}

static void prune_targets(const struct img *f, const struct sect *secs, size_t nsec, struct plan *pl)
{
	uvec bad = {0};
	int any = 0;
	for (size_t i = 0; i < pl->sites.n; i++) any |= !pl->sites.v[i].inplace;
	if (!any) return;
	qsort(pl->sites.v, pl->sites.n, sizeof *pl->sites.v, cmp_site);
	/* near jumps from anywhere (GCC's .cold parts jump back into the
	 * middle of their function): every E9 and 0F 8x byte pattern taken
	 * as a jump; calls only reach function starts and the instruction
	 * after a call, never the inside of a stolen range */
	unsigned lo_va = pl->sites.v[0].va, hi_va = 0;
	for (size_t i = 0; i < pl->sites.n; i++)
		if (pl->sites.v[i].va + pl->sites.v[i].len > hi_va) hi_va = pl->sites.v[i].va + pl->sites.v[i].len;
	for (size_t i = 0; i < nsec; i++) {
		const unsigned char *p = f->m + secs[i].off, *end = p + secs[i].size, *q;
		int32_t rel;
		for (q = p; (q = find_byte(q, end, 0xe9)) + 5 <= end; q++) {
			memcpy(&rel, q + 1, 4);
			unsigned t = secs[i].va + (unsigned)(q - p) + 5 + rel;
			if (t > lo_va && t < hi_va && range_hit(pl, t)) PUSH(bad, t);
		}
		for (q = p; (q = find_byte(q, end, 0x0f)) + 6 <= end; q++) {
			if ((q[1] & 0xf0) != 0x80) continue;
			memcpy(&rel, q + 2, 4);
			unsigned t = secs[i].va + (unsigned)(q - p) + 6 + rel;
			if (t > lo_va && t < hi_va && range_hit(pl, t)) PUSH(bad, t);
		}
	}
	/* short jumps reach 128 bytes: look near each stub site, outside the
	 * decoded code (inside it, the decoded branches below are exact) */
	for (size_t i = 0; i < pl->sites.n; i++) {
		const struct site *st = &pl->sites.v[i];
		if (st->inplace) continue;
		for (size_t k = 0; k < nsec; k++) {
			const struct sect *sc = &secs[k];
			if (st->va < sc->va || st->va >= sc->va + sc->size) continue;
			unsigned a = st->va > sc->va + 130 ? st->va - 130 : sc->va;
			unsigned z = st->va + st->len + 128 < sc->va + sc->size ? st->va + st->len + 128 : sc->va + sc->size - 1;
			for (unsigned v = a; v < z; v++) {
				const unsigned char *q = f->m + sc->off + (v - sc->va);
				unsigned b = q[0];
				if (!(b == 0xeb || (b >= 0x70 && b <= 0x7f) || (b >= 0xe0 && b <= 0xe3)) || in_region(pl, v)) continue;
				unsigned t = v + 2 + (int8_t)q[1];
				if (range_hit(pl, t)) PUSH(bad, t);
			}
		}
	}
	/* branches of the decoded code */
	for (size_t r = 0; r < pl->reg.n; r++)
		for (size_t k = 0; k < pl->reg.v[r].ins.n; k++) {
			const struct insn *in = &pl->reg.v[r].ins.v[k];
			const unsigned char *p = f->m + in->off;
			unsigned b = p[0], t;
			int32_t rel;
			if (!(in->flags & F_BRANCH)) continue;
			if (b == 0xeb || (b >= 0x70 && b <= 0x7f) || (b >= 0xe0 && b <= 0xe3)) t = in->va + 2 + (int8_t)p[1];
			else if (b == 0xe8 || b == 0xe9) { memcpy(&rel, p + 1, 4); t = in->va + 5 + rel; }
			else if (b == 0x0f && (p[1] & 0xf0) == 0x80) { memcpy(&rel, p + 2, 4); t = in->va + 6 + rel; }
			else continue;
			if (range_hit(pl, t)) PUSH(bad, t);
		}
	/* code addresses in data: jump tables (GCC's hold @GOTOFF values) and
	 * pointers to labels. Every word of the non-code sections is taken as
	 * one, absolute and @GOTOFF: tables of any function, including those
	 * never decoded, may point into a stub's range (a .cold part). In a
	 * position-independent file an absolute address needs a relocation,
	 * so there only the words R_386_RELATIVE relocates are absolute
	 * ones (small integers in data would look like addresses). */
	uvec rel = {0};
	int pic = f->eh->e_type == ET_DYN && relative_relocs(f, &rel);
	for (size_t i = 0; i < rel.n; i++) {
		long o = va2off(f, rel.v[i]);
		unsigned w;
		if (o < 0 || o + 4 > (long)f->size) continue;
		memcpy(&w, f->m + o, 4);
		if (w - lo_va < hi_va - lo_va && range_hit(pl, w)) PUSH(bad, w);
	}
	free(rel.v);
	if (f->sh)
		for (unsigned i = 0; i < f->eh->e_shnum; i++) {
			const Elf32_Shdr *sc = &f->sh[i];
			if (sc->sh_type != SHT_PROGBITS || (sc->sh_flags & SHF_EXECINSTR) || !(sc->sh_flags & SHF_ALLOC)
			    || sc->sh_offset + (size_t)sc->sh_size > f->size || i == f->pcln_sh)
				continue;   /* Go's pclntab holds offsets only */
			const unsigned char *p = f->m + sc->sh_offset;
			for (unsigned j = 0; j + 4 <= sc->sh_size; j += 4) {
				unsigned w, g;
				memcpy(&w, p + j, 4);
				g = f->got + w;
				if (!pic && w - lo_va < hi_va - lo_va && range_hit(pl, w)) PUSH(bad, w);
				if (f->got && g - lo_va < hi_va - lo_va && range_hit(pl, g)) PUSH(bad, g);
			}
		}
	/* a function with an indirect jump needs a table we can read, found
	 * from the displacement of one of its memory operands (absolute or
	 * @GOTOFF, entries absolute, @GOTOFF or relative to the table, and
	 * pointing at code). Table-relative entries are not in the scan
	 * above, so those are checked here. Without a table, the jump's
	 * targets are unknown and the function keeps no stub site. */
	for (size_t r = 0; r < pl->reg.n; r++) {
		const struct region *R = &pl->reg.v[r];
		if (!R->indirect) continue;
		int found = 0;
		for (size_t k = 0; k < R->ins.n; k++) {
			const struct insn *in = &R->ins.v[k];
			struct x86_insn d;
			const unsigned char *p = f->m + in->off;
			if (!x86_insn(p, in->len, &d) || !d.modrm_at) continue;
			unsigned m = p[d.modrm_at], mod = m >> 6, rm = m & 7;
			const unsigned char *dp = p + d.modrm_at + 1 + (rm == 4 && mod != 3);
			if (!(mod == 2 || (mod == 0 && (rm == 5 || (rm == 4 && (p[d.modrm_at + 1] & 7) == 5))))) continue;
			unsigned disp;
			memcpy(&disp, dp, 4);
			unsigned bases[2] = { disp, f->got ? f->got + disp : disp };
			for (int b = 0; b < 2; b++) {
				long off = va2off(f, bases[b]);
				if (off < 0) continue;
				long j = 0;
				for (; j < 4096 && off + 4 * (j + 1) <= (long)f->size; j++) {
					unsigned w, t = 0;
					memcpy(&w, f->m + off + 4 * j, 4);
					unsigned c[3] = { w, f->got + w, bases[b] + w };
					for (int z = 0; z < 3 && !t; z++)
						if (in_code(secs, nsec, c[z])) t = c[z];
					if (!t) break;
					if (range_hit(pl, t)) PUSH(bad, t);
				}
				found |= j >= 2;
			}
		}
		if (!found) {
			/* drop every stub site of the region */
			for (size_t i = 0; i < pl->sites.n; i++)
				if (pl->sites.v[i].region == r && !pl->sites.v[i].inplace) PUSH(bad, pl->sites.v[i].va + 1);
		}
	}
	if (!bad.n) return;
	qsort(bad.v, bad.n, sizeof *bad.v, cmp_u32);
	size_t w = 0;
	for (size_t i = 0; i < pl->sites.n; i++) {
		struct site *s = &pl->sites.v[i];
		size_t lo = 0, hi = bad.n;
		while (lo < hi) { size_t mid = (lo + hi) / 2; if (bad.v[mid] <= s->va) lo = mid + 1; else hi = mid; }
		if (!s->inplace && lo < bad.n && bad.v[lo] < s->va + s->len) continue;   /* dropped */
		pl->sites.v[w++] = *s;
	}
	pl->sites.n = w;
	free(bad.v);
}

/* whether bytes 0F xx ... at q could be a wrong instruction, if an
 * instruction started there (a superset; decoding decides) */
static unsigned char emu_any[3][32];   /* opcode emulated with some prefix or form */
static void init_emu_any(void)
{
	for (int m = 0; m < 3; m++)
		for (int p = 0; p < 4; p++)
			for (int f = 0; f < 2; f++)
				for (int w = 0; w < 8; w++)
					for (int bit = 0; bit < 32; bit++)
						if (ish_emulated[m][p][f][w] >> bit & 1) emu_any[m][(w * 32 + bit) >> 3] |= 1 << (bit & 7);
}
static int emu_any_has(int m, unsigned op) { return emu_any[m][op >> 3] >> (op & 7) & 1; }

static int maybe_wrong(const unsigned char *q, const unsigned char *end)
{
	unsigned b = q[1];
	if (b == 0x38 || b == 0x3a) return q + 2 < end && emu_any_has(b == 0x38 ? 1 : 2, q[2]);
	if (emu_any_has(0, b)) return 1;
	if (b == 0x12 || b == 0x16) return q + 2 < end && q[2] >= 0xc0;   /* register forms only */
	if (b != 0xc6 && b != 0xc2) return 0;
	if (q + 3 >= end) return 0;
	unsigned ml = x86_modrm_len(q + 2, end - q - 2, 0);
	if (!ml || q + 2 + ml >= end) return 0;
	unsigned m = q[2], imm = q[2 + ml];
	if (b == 0xc2) return imm < 8;
	int same = m >= 0xc0 && ((m >> 3) & 7) == (m & 7);
	unsigned s0 = imm & 3, s1 = (imm >> 2) & 3, s2 = (imm >> 4) & 3, s3 = imm >> 6;
	return (same && (imm & 3) == 1)                                    /* shufpd swap */
	    || (s1 == 0 && s0 != 0)
	    || (same && (((s2 == 0 || s3 == 0) && s0 != 0) || ((s2 == 1 || s3 == 1) && s1 != 1)));
}

/* the exact range (FDE or sized symbol) holding va, if any: the
 * innermost of those starting at or before va */
static int exact_range(const uvec *rs, unsigned va, unsigned *start, unsigned *end)
{
	size_t lo = 0, hi = rs->n / 2;
	while (lo < hi) { size_t mid = (lo + hi) / 2; if (rs->v[2 * mid] <= va) lo = mid + 1; else hi = mid; }
	for (size_t i = lo; i-- > 0 && i + 8 >= lo; )   /* a few back: nested symbols */
		if (va < rs->v[2 * i + 1]) { *start = rs->v[2 * i], *end = rs->v[2 * i + 1]; return 1; }
	return 0;
}

/* a branch a stub can carry: a near jump or conditional jump (re-encoded
 * with a 32-bit offset to the same target), or a return */
static int movable_branch(const unsigned char *p)
{
	return (p[0] >= 0x70 && p[0] <= 0x7f) || p[0] == 0xeb || p[0] == 0xe9 || p[0] == 0xc3 || p[0] == 0xc2
	    || (p[0] == 0x0f && (p[1] & 0xf0) == 0x80);
}

/* the sites of one decoded region */
static void plan_region(const struct img *f, struct plan *pl, unsigned ri, const struct region *r)
{
	PUSH(pl->reg, *r);
	const struct region *R = &pl->reg.v[ri];
	for (size_t k = 0; k < R->ins.n; k++) {
		const struct insn *in = &R->ins.v[k];
		if (in->kind == 0xff) continue;
		if (in->kind == K_SHUFPD) {
			struct site st = { in->va, in->off, in->len, (unsigned)k, 1, 1, ri };
			PUSH(pl->sites, st);
			continue;
		}
		/* take following straight-line instructions up to 5 bytes; a
		 * branch can be the last one */
		unsigned len = in->len, n = 1;
		while (len < 5 && k + n < R->ins.n && R->ins.v[k + n].va == in->va + len) {
			const struct insn *nx = &R->ins.v[k + n];
			int br = nx->flags & F_BRANCH;
			if (br && !movable_branch(f->m + nx->off)) break;
			len += nx->len, n++;
			if (br) break;
		}
		if (len < 5) continue;
		struct site st = { in->va, in->off, len, (unsigned)k, n, 0, ri };
		PUSH(pl->sites, st);
		k += n - 1;
	}
}

static void plan_file(const struct img *f, struct plan *pl)
{
	struct sect secs[64];
	size_t nsec = code_ranges(f, secs, 64);
	uvec anc = {0}, rs = {0};
	add_anchors(f, &anc, &rs);
	for (size_t i = 0; i < nsec; i++) PUSH(anc, secs[i].va);
	qsort(anc.v, anc.n, sizeof *anc.v, cmp_u32);
	qsort(rs.v, rs.n / 2, 2 * sizeof *rs.v, cmp_u32);   /* pairs, by start */

	uvec cand = {0};
	for (size_t i = 0; i < nsec; i++) {
		const struct sect *s = &secs[i];
		const unsigned char *p = f->m + s->off, *end = p + s->size;
		/* where an instruction to fix could start: one pass over the
		 * bytes 0F, and in Go code over CD (int $0x80) */
		cand.n = 0;
		for (const unsigned char *q = p; (q = find_byte(q, end, 0x0f)) < end; q++)
			if (q + 1 < end && maybe_wrong(q, end)) PUSH(cand, s->va + (unsigned)(q - p));
		for (const unsigned char *q = p; f->pcln_size && (q = find_byte(q, end, 0xcd)) + 1 < end; q++)
			if (q[1] == 0x80) PUSH(cand, s->va + (unsigned)(q - p));
		qsort(cand.v, cand.n, sizeof *cand.v, cmp_u32);
		unsigned last_end = 0;
		for (size_t c = 0; c < cand.n; c++) {
			unsigned va = cand.v[c], start;
			if (va < last_end) continue;   /* region already decoded */
			unsigned rend = next_anchor(anc.v, anc.n, va, &start);
			int exact = exact_range(&rs, va, &start, &rend);
			if (start < s->va) start = s->va;
			if (rend > s->va + s->size) rend = s->va + s->size;
			struct region r = { start, rend, 0, exact, {0} };
			decode_region(f, s, &r, pl);
			last_end = rend;
			plan_region(f, pl, pl->reg.n, &r);
		}
	}
	free(cand.v);
	prune_targets(f, secs, nsec, pl);
	for (size_t i = 0; i < pl->sites.n; i++) {
		const struct site *s = &pl->sites.v[i];
		const struct region *R = &pl->reg.v[s->region];
		for (unsigned j = 0; j < s->n; j++)
			if (R->ins.v[s->first + j].kind != 0xff) pl->fixed[R->ins.v[s->first + j].kind]++;
	}
	free(anc.v), free(rs.v);
}

/* ---------- writing ---------- */
static int pwrite_all(int fd, const void *b, size_t n, off_t off)
{
	while (n) {
		/* the plain pwrite64 syscall: musl 1.2.6's pwrite tries
		 * pwritev2 first, which iSH 1.3.2 lacks (SIGSYS) */
		long w = syscall(181 /* pwrite64 */, fd, b, n, (long)(off & 0xffffffff), (long)((uint64_t)off >> 32));
		if (w <= 0) return -1;
		b = (const char *)b + w, n -= w, off += w;
	}
	return 0;
}

/* a branch taken into a stub at address at: same target, 32-bit offset */
static void emit_branch(struct buf *b, const unsigned char *p, unsigned va, unsigned at)
{
	int32_t rel;
	unsigned t;
	if (p[0] == 0xc3 || p[0] == 0xc2) { emit(b, p, p[0] == 0xc3 ? 1 : 3); return; }
	if (p[0] == 0x0f) { memcpy(&rel, p + 2, 4); t = va + 6 + rel; }
	else if (p[0] == 0xe9) { memcpy(&rel, p + 1, 4); t = va + 5 + rel; }
	else t = va + 2 + (int8_t)p[1];
	if (p[0] == 0xe9 || p[0] == 0xeb) {
		rel = (int32_t)(t - (at + 5));
		E(0xe9);
	} else {
		rel = (int32_t)(t - (at + 6));
		E(0x0f, 0x80 | ((p[0] == 0x0f ? p[1] : p[0]) & 0x0f));
	}
	emit(b, &rel, 4);
}

/* zero bytes after the program headers, before any section: room for
 * one more header (Go's linker leaves a page there) */
static int phdr_room(const struct img *f)
{
	size_t end = f->eh->e_phoff + (size_t)f->eh->e_phnum * sizeof(Elf32_Phdr);
	if (end + sizeof(Elf32_Phdr) > f->size || !f->sh) return 0;
	for (size_t i = 0; i < sizeof(Elf32_Phdr); i++)
		if (f->m[end + i]) return 0;
	for (unsigned i = 0; i < f->eh->e_shnum; i++)
		if (f->sh[i].sh_type != SHT_NULL && f->sh[i].sh_offset >= f->eh->e_phoff
		    && f->sh[i].sh_offset < end + sizeof(Elf32_Phdr) && f->sh[i].sh_size)
			return 0;
	return 1;
}

/* stub segment: placed after every other segment, page aligned in the
 * file and in memory; uses the PT_NOTE program header (only tools read
 * notes), which must come after the first PT_LOAD (iSH takes AT_PHDR's
 * base from the first one), or a new header after the others when there
 * is room (*append) */
static int build(const struct img *f, struct plan *pl, struct buf *stubs, struct buf *patches,
                 Elf32_Phdr *newph, unsigned *phidx, size_t *stub_off, int *append)
{
	unsigned maxva = 0, first_load = ~0u, note = ~0u, seg = ~0u;
	int any_stub = 0;
	for (size_t i = 0; i < pl->sites.n; i++) any_stub |= !pl->sites.v[i].inplace;
	for (unsigned i = 0; i < f->eh->e_phnum; i++) {
		const Elf32_Phdr *p = &f->ph[i];
		if (p->p_type == PT_LOAD) {
			if (first_load == ~0u) first_load = i;
			if (p->p_vaddr + p->p_memsz > maxva) maxva = p->p_vaddr + p->p_memsz;
			if (p->p_filesz >= 8 && !memcmp(f->m + p->p_offset, STUB_MAGIC, 8)) seg = i;
		}
		if (p->p_type == PT_NOTE && note == ~0u && first_load != ~0u) note = i;
	}
	/* stubs added by an earlier run are at the end of the file and of the
	 * address space: new ones extend that segment */
	const Elf32_Phdr *old = seg != ~0u ? &f->ph[seg] : 0;
	int grow = old && old->p_offset + old->p_filesz == f->size && old->p_vaddr + old->p_memsz == maxva;
	unsigned base = grow ? old->p_vaddr + old->p_filesz : (maxva + 0xfff) & ~0xfffu;
	*stub_off = grow ? f->size : (f->size + 0xfff) & ~(size_t)0xfff;
	if (any_stub && !grow && note == ~0u && !f->has_stubs && phdr_room(f)) note = f->eh->e_phnum, *append = 1;
	if (any_stub && !grow && (note == ~0u || f->has_stubs)) {
		/* no slot (or stubs added before): keep same-length fixes only */
		size_t w = 0;
		for (size_t i = 0; i < pl->sites.n; i++)
			if (pl->sites.v[i].inplace) pl->sites.v[w++] = pl->sites.v[i];
			else {
				const struct region *R = &pl->reg.v[pl->sites.v[i].region];
				for (unsigned j = 0; j < pl->sites.v[i].n; j++)
					if (R->ins.v[pl->sites.v[i].first + j].kind != 0xff) pl->fixed[R->ins.v[pl->sites.v[i].first + j].kind]--;
			}
		pl->sites.n = w;
		any_stub = 0;
	}
	if (any_stub && !grow) emit(stubs, STUB_MAGIC, 8);
	for (size_t i = 0; i < pl->sites.n; i++) {
		const struct site *s = &pl->sites.v[i];
		const struct region *R = &pl->reg.v[s->region];
		struct buf one = {0};
		if (s->inplace) {
			struct x86_insn d;
			const unsigned char *p = f->m + s->off;
			x86_insn(p, s->len, &d);
			emit_fix(&one, p, &d, R->ins.v[s->first].kind);
		} else {
			unsigned at = base + stubs->n;
			for (unsigned j = 0; j < s->n; j++) {
				const struct insn *in = &R->ins.v[s->first + j];
				const unsigned char *p = f->m + in->off;
				struct x86_insn d;
				x86_insn(p, in->len, &d);
				if (in->flags & F_BRANCH) emit_branch(stubs, p, in->va, base + stubs->n);
				else if (in->kind == 0xff || emit_fix(stubs, p, &d, in->kind) < 0) emit(stubs, p, in->len);
			}
			int32_t back = (int32_t)(s->va + s->len - (base + stubs->n + 5));
			emit(stubs, (const unsigned char[]){ 0xe9 }, 1);
			emit(stubs, &back, 4);
			int32_t rel = (int32_t)(at - (s->va + 5));
			emit(&one, (const unsigned char[]){ 0xe9 }, 1);
			emit(&one, &rel, 4);
			while (one.n < s->len) emit(&one, (const unsigned char[]){ 0xcc }, 1); /* never reached */
		}
		uint32_t hdr[2] = { s->off, (uint32_t)one.n };
		emit(patches, hdr, sizeof hdr);
		emit(patches, one.v, one.n);
		free(one.v);
	}
	if (any_stub && grow) {
		*phidx = seg;
		*newph = *old;
		newph->p_filesz += stubs->n, newph->p_memsz += stubs->n;
	} else if (any_stub) {
		*phidx = note;
		*newph = (Elf32_Phdr){ PT_LOAD, (Elf32_Off)*stub_off, base, base, (Elf32_Word)stubs->n, (Elf32_Word)stubs->n,
		                       PF_R | PF_X, 0x1000 };
	}
	return any_stub;
}

static void load_in_use(void)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	if (!d) return;
	while ((e = readdir(d))) {
		if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
		char path[300], line[4200];
		snprintf(path, sizeof path, "/proc/%s/maps", e->d_name);
		FILE *m = fopen(path, "re");
		if (!m) continue;
		while (fgets(line, sizeof line, m)) {
			char *p = strchr(line, '/');
			if (!p) continue;
			p[strcspn(p, "\n")] = 0;
			char *s = strstr(p, " (deleted)");
			if (s) *s = 0;
			size_t i;
			for (i = 0; i < n_in_use && strcmp(in_use[i], p); i++) ;
			if (i == n_in_use) {
				in_use = realloc(in_use, (n_in_use + 1) * sizeof *in_use);
				in_use[n_in_use++] = strdup(p);
			}
		}
		fclose(m);
	}
	closedir(d);
}
static int is_in_use(const char *path)
{
	char real[4096];
	if (!realpath(path, real)) return 1;
	for (size_t i = 0; i < n_in_use; i++)
		if (!strcmp(in_use[i], real)) return 1;
	return 0;
}

/* futimens through the 32-bit utimensat: fix-code is static, so it runs
 * without the iSH layer, and musl's futimens uses utimensat_time64,
 * which iSH 1.3.2 lacks (it kills the process with SIGSYS) */
static int set_times(int fd, const struct timespec *t)
{
	long t32[4] = { (long)t[0].tv_sec, t[0].tv_nsec, (long)t[1].tv_sec, t[1].tv_nsec };
	return syscall(320 /* utimensat */, fd, 0, t32, 0) ? -1 : 0;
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
	unsigned char *m = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m == MAP_FAILED) return;
	if (!elf_ok(m, size)) { munmap(m, size); return; }

	struct img f;
	struct plan pl = {0};
	img_init(&f, m, size);
	plan_file(&f, &pl);

	struct buf stubs = {0}, patches = {0};
	Elf32_Phdr nph;
	unsigned phidx = 0;
	size_t stub_off = 0;
	int append = 0;
	int any_stub = pl.sites.n ? build(&f, &pl, &stubs, &patches, &nph, &phidx, &stub_off, &append) : 0;

	unsigned long found = 0, fixed = 0;
	for (int k = 0; k < NKIND; k++) {
		found += pl.found[k], fixed += pl.fixed[k];
		total_found[k] += pl.found[k], total_fixed[k] += pl.fixed[k];
	}
	if (verbose && found) {
		printf("%s:", path);
		for (int k = 0; k < NKIND; k++)
			if (pl.found[k]) printf(" %s %lu/%lu", kind_name[k], pl.fixed[k], pl.found[k]);
		printf("%s\n", any_stub ? "" : " (in place)");
	}

	if (!dry && pl.sites.n) {
		int copy = any_stub && is_in_use(path);
		int out = -1;
		char tmp[64];
		if (copy) {
			/* a running process has it mapped: write a new file and
			 * rename it over the old one, which stays as it was */
			snprintf(tmp, sizeof tmp, ".%.40s.ish-fix", name);
			out = openat(dirfd, tmp, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
			if (out >= 0 && pwrite_all(out, m, size, 0)) { close(out); out = -1; unlinkat(dirfd, tmp, 0); }
		} else {
			out = openat(dirfd, name, O_WRONLY | O_CLOEXEC);
		}
		int ok = out >= 0;
		/* order: stubs, then the program header (a new one counts once
		 * e_phnum does), then the sites, so every intermediate file is
		 * correct */
		if (ok && any_stub) {
			static const unsigned char zero[4096];
			size_t pad = stub_off - size;
			ok = !pwrite_all(out, zero, pad, size) && !pwrite_all(out, stubs.v, stubs.n, stub_off)
			  && !pwrite_all(out, &nph, sizeof nph, f.eh->e_phoff + (off_t)phidx * sizeof nph);
			for (unsigned i = 0; ok && append && i < f.eh->e_phnum; i++)
				if (f.ph[i].p_type == PT_PHDR) {
					Elf32_Word sz[2] = { f.ph[i].p_filesz + sizeof nph, f.ph[i].p_memsz + sizeof nph };
					ok = !pwrite_all(out, sz, sizeof sz, f.eh->e_phoff + (off_t)i * sizeof nph + 16);
				}
			Elf32_Half n = f.eh->e_phnum + 1;
			if (ok && append) ok = !pwrite_all(out, &n, sizeof n, offsetof(Elf32_Ehdr, e_phnum));
		}
		for (size_t i = 0; ok && i < patches.n; ) {
			uint32_t hdr[2];
			memcpy(hdr, patches.v + i, sizeof hdr);
			ok = !pwrite_all(out, patches.v + i + sizeof hdr, hdr[1], hdr[0]);
			i += sizeof hdr + hdr[1];
		}
		if (ok && copy) {
			struct timespec t[2] = { st.st_atim, st.st_mtim };
			ok = !fchown(out, st.st_uid, st.st_gid) && !fchmod(out, st.st_mode & 07777) && !set_times(out, t)
			  && !renameat(dirfd, tmp, dirfd, name);
			if (!ok) unlinkat(dirfd, tmp, 0);
		} else if (ok) {
			struct timespec t[2] = { st.st_atim, st.st_mtim };
			set_times(out, t);   /* keep the package's mtime */
		}
		if (out >= 0) close(out);
		if (ok) files_changed++, files_copied += copy;
		else fprintf(stderr, "fix-code: %s: %s\n", path, strerror(errno));
	}
	for (size_t i = 0; i < pl.reg.n; i++) free(pl.reg.v[i].ins.v);
	free(pl.reg.v), free(pl.sites.v), free(stubs.v), free(patches.v);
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
		/* hidden names: ours (temporary files) and . and ..; musl's libc
		 * belongs to patch-libc */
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

/* full linear sweep of every code range, for checking the decoder */
static int list(const char *file)
{
	int fd = open(file, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st)) { perror(file); return 1; }
	unsigned char *m = mmap(0, st.st_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	if (m == MAP_FAILED || !elf_ok(m, st.st_size)) { fprintf(stderr, "%s: not an i386 ELF file\n", file); return 1; }
	struct img f;
	struct sect secs[64];
	img_init(&f, m, st.st_size);
	size_t n = code_ranges(&f, secs, 64);
	for (size_t i = 0; i < n; i++) {
		struct x86_insn d;
		for (unsigned j = 0; j < secs[i].size;) {
			printf("%x\n", secs[i].va + j);
			unsigned len = x86_insn(m + secs[i].off + j, secs[i].size - j, &d);
			j += len ? len : 1;
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *stamp = 0;
	int i = 1;
	if (argc == 3 && !strcmp(argv[1], "--list")) return list(argv[2]);
	init_emu_any();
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
	if (!dry) load_in_use();
	for (; i < argc; i++) walk(argv[i], 0);
	if (stamp && !dry) {
		int fd = open(stamp, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		struct timespec t[2] = { start, start };
		if (fd >= 0) { set_times(fd, t); close(fd); }
	}
	if (verbose) {
		printf("total (fixed/found):");
		for (int k = 0; k < NKIND; k++) printf(" %s %lu/%lu", kind_name[k], total_fixed[k], total_found[k]);
		printf("; files changed %lu (%lu copied)\n", files_changed, files_copied);
	}
	return 0;
}
