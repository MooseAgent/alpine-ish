/* Length of one i386 (32-bit mode) instruction, for the code fixer.
 *
 * x86_insn() decodes prefixes, the opcode (one byte, 0F, 0F 38, 0F 3A,
 * VEX, EVEX), ModRM/SIB/displacement and the immediate, and returns the
 * length, or 0 for bytes that are not a valid instruction start. It does
 * not need to know what an instruction does, only where it ends.
 */
#ifndef X86LEN_H
#define X86LEN_H
#include <stddef.h>
#include <stdint.h>

struct x86_insn {
	unsigned len;
	unsigned npfx;      /* legacy prefix bytes */
	unsigned char opsz16, map; /* map: 0 one-byte, 1 0F, 2 0F38, 3 0F3A; +4 VEX/EVEX */
	unsigned char op;   /* opcode byte within its map */
	unsigned modrm_at;  /* offset of ModRM, 0 if none */
	unsigned imm_at;    /* offset of the immediate, 0 if none */
};

static int x86_modrm_1byte(unsigned b)
{
	if (b < 0x40) return (b & 7) < 4;
	return b == 0x62 || b == 0x63 || b == 0x69 || b == 0x6b || (b >= 0x80 && b <= 0x8f)
	    || b == 0xc0 || b == 0xc1 || (b >= 0xc4 && b <= 0xc7) || (b >= 0xd0 && b <= 0xd3)
	    || (b >= 0xd8 && b <= 0xdf) || b == 0xf6 || b == 0xf7 || b == 0xfe || b == 0xff;
}
/* 0F xx: 1 with ModRM, 0 without, -1 not an instruction */
static int x86_modrm_0f(unsigned o)
{
	switch (o) {
	case 0x05: case 0x06: case 0x07: case 0x08: case 0x09: case 0x0b: case 0x0e: case 0x77:
	case 0xa0: case 0xa1: case 0xa2: case 0xa8: case 0xa9: case 0xaa:
		return 0;
	case 0x04: case 0x0a: case 0x0c: case 0x24: case 0x25: case 0x26: case 0x27: case 0x36:
	case 0x39: case 0x3b: case 0x3c: case 0x3d: case 0x3e: case 0x3f: case 0x7a: case 0x7b:
	case 0xa6: case 0xa7:
		return -1;
	}
	if ((o >= 0x30 && o <= 0x37) || (o >= 0x80 && o <= 0x8f) || (o >= 0xc8 && o <= 0xcf)) return 0;
	return 1;
}

static unsigned x86_modrm_len(const unsigned char *p, size_t avail, int addr16)
{
	if (avail < 1) return 0;
	unsigned m = p[0], mod = m >> 6, rm = m & 7;
	if (mod == 3) return 1;
	if (addr16) {
		if (mod == 0) return rm == 6 ? 3 : 1;
		return mod == 1 ? 2 : 3;
	}
	unsigned n = 1;
	if (rm == 4) {
		if (avail < 2) return 0;
		n++;
		if (mod == 0 && (p[1] & 7) == 5) return n + 4;
	}
	if (mod == 0) return rm == 5 ? n + 4 : n;
	return n + (mod == 1 ? 1 : 4);
}

static unsigned x86_insn(const unsigned char *p, size_t avail, struct x86_insn *d)
{
	unsigned i = 0, o16 = 0, a16 = 0, rep = 0;
	if (avail > 15) avail = 15;
	for (;; i++) {
		if (i >= avail) return 0;
		unsigned b = p[i];
		if (b == 0x66) o16 = 1;
		else if (b == 0x67) a16 = 1;
		else if (b == 0xf2 || b == 0xf3) rep = b;
		else if (b == 0x9b && i + 1 < avail && (p[i + 1] | 6) == 0xdf) ; /* fwait before fnstcw etc. */
		else if (b != 0xf0 && b != 0x2e && b != 0x36 && b != 0x3e && b != 0x26 && b != 0x64 && b != 0x65) break;
	}
	(void)rep;
	d->npfx = i;
	d->opsz16 = o16;
	d->modrm_at = d->imm_at = 0;
	unsigned iz = o16 ? 2 : 4, b = p[i++], imm = 0, modrm = 0;
	d->map = 0;
	d->op = b;

	/* VEX (C4/C5) and EVEX (62): in 32-bit mode only when the next byte
	 * would be a register-form ModRM */
	if ((b == 0xc4 || b == 0xc5 || b == 0x62) && i < avail && (p[i] >> 6) == 3) {
		unsigned map = 1;
		if (b == 0xc5) i += 1;
		else if (b == 0xc4) { map = p[i] & 0x1f; i += 2; }
		else { map = p[i] & 3; i += 3; }
		if (i >= avail || map < 1 || map > 3) return 0;
		d->map = 4 + map;
		d->op = p[i++];
		modrm = !(map == 1 && d->op == 0x77);   /* vzeroupper, vzeroall */
		if (map == 3) imm = 1;
		else if (map == 1 && (d->op == 0xc2 || d->op == 0xc4 || d->op == 0xc5 || d->op == 0xc6
		                      || (d->op >= 0x70 && d->op <= 0x73))) imm = 1;
	} else if (b == 0x0f) {
		if (i >= avail) return 0;
		b = p[i++];
		d->op = b;
		if (b == 0x38 || b == 0x3a) {
			if (i >= avail) return 0;
			d->map = b == 0x38 ? 2 : 3;
			d->op = p[i++];
			modrm = 1;
			imm = d->map == 3;
		} else {
			d->map = 1;
			int m = x86_modrm_0f(b);
			if (m < 0) return 0;
			modrm = m;
			if (b >= 0x80 && b <= 0x8f) imm = iz;
			else if ((b >= 0x70 && b <= 0x73) || b == 0xa4 || b == 0xac || b == 0xba || b == 0x0f
			         || b == 0xc2 || (b >= 0xc4 && b <= 0xc6)) imm = 1;
		}
	} else {
		modrm = x86_modrm_1byte(b);
		switch (b) {
		case 0x04: case 0x0c: case 0x14: case 0x1c: case 0x24: case 0x2c: case 0x34: case 0x3c:
		case 0x6a: case 0x6b: case 0x80: case 0x82: case 0x83: case 0xa8: case 0xc0: case 0xc1:
		case 0xc6: case 0xcd: case 0xd4: case 0xd5: case 0xeb:
			imm = 1; break;
		case 0x05: case 0x0d: case 0x15: case 0x1d: case 0x25: case 0x2d: case 0x35: case 0x3d:
		case 0x68: case 0x69: case 0x81: case 0xa9: case 0xc7: case 0xe8: case 0xe9:
			imm = iz; break;
		case 0xc2: case 0xca: imm = 2; break;
		case 0xc8: imm = 3; break;
		case 0x9a: case 0xea: imm = iz + 2; break;
		case 0xa0: case 0xa1: case 0xa2: case 0xa3: imm = a16 ? 2 : 4; break;
		case 0xd6: case 0xf1: return 0; /* salc, int1: not in compiled code */
		default:
			if ((b >= 0x70 && b <= 0x7f) || (b >= 0xb0 && b <= 0xb7) || (b >= 0xe0 && b <= 0xe7)) imm = 1;
			else if (b >= 0xb8 && b <= 0xbf) imm = iz;
		}
	}
	if (modrm) {
		if (i >= avail) return 0;
		d->modrm_at = i;
		unsigned n = x86_modrm_len(p + i, avail - i, a16);
		if (!n) return 0;
		if (d->map == 0 && (b == 0xf6 || b == 0xf7) && ((p[i] >> 3) & 7) < 2) imm = b == 0xf6 ? 1 : iz;
		i += n;
	}
	if (imm) d->imm_at = i;
	i += imm;
	if (i > avail) return 0;
	return d->len = i;
}
#endif
