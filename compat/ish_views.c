/* Kernel views iSH does not have, made up from what it does have.
 *
 * Networking is iOS's: iSH passes sockets through, and has no netlink,
 * no interface ioctls and no /proc/net. What apps want from these is the
 * list of interfaces and their addresses (getifaddrs, if_nametoindex,
 * ip addr, ifconfig, Node's os.networkInterfaces). The list here is "lo"
 * plus "eth0" holding the addresses iOS uses for outgoing traffic, found
 * with a UDP connect (which sends nothing). iOS does not tell the prefix
 * lengths; /24 and /64 are assumed.
 *
 * A NETLINK_ROUTE socket is the read end of a pipe whose write end is
 * closed: iSH fails every socket call and write() on it with EBADF, which
 * brings the call here, and poll() finds it readable. Link and address
 * dumps are answered, and route dumps with eth0's subnet and a default
 * route through it; other dumps are empty and other requests fail with
 * EOPNOTSUPP.
 *
 * /proc/loadavg and /proc/net/dev are missing, /proc/PID/statm is all
 * zeros, and the cpu line of /proc/stat has four of the ten fields
 * (psutil's cpu_times needs seven). Opening them gives a pipe with the
 * text; seeking such a pipe back to 0 (procps keeps the fd and does
 * that) refills it.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>
#define hidden __attribute__((visibility("hidden")))

hidden long __ish_raw(long, long, long, long, long, long, long);
#define R(n,a,b,c,d,e,f) __ish_raw(n,(long)(a),(long)(b),(long)(c),(long)(d),(long)(e),(long)(f))

#define NR_read        3
#define NR_write       4
#define NR_open        5
#define NR_close       6
#define NR_lseek       19
#define NR_getpid      20
#define NR_ioctl       54
#define NR_fcntl64     221
#define NR_sysinfo     116
#define NR_llseek      140
#define NR_fstat64     197
#define NR_openat      295
#define NR_dup3        330
#define NR_pipe2       331
#define NR_socket      359
#define NR_bind        361
#define NR_connect     362
#define NR_getsockopt  365
#define NR_setsockopt  366
#define NR_getsockname 367
#define NR_getpeername 368
#define NR_sendto      369
#define NR_sendmsg     370
#define NR_recvfrom    371
#define NR_recvmsg     372
#define NR_shutdown    373

#define O_CLOEXEC 02000000

/* ---- text output ---- */

struct out { char *p, *end; };

static void puts_(struct out *o, const char *s)
{
	while (*s && o->p < o->end) *o->p++ = *s++;
}

static void putu(struct out *o, unsigned long v, int width)
{
	char t[12];
	int n = 0;
	do t[n++] = '0' + v % 10; while (v /= 10);
	while (width-- > n && o->p < o->end) *o->p++ = ' ';
	while (n && o->p < o->end) *o->p++ = t[--n];
}

/* sysinfo's load (16.16 fixed point) as "1.23" */
static void putload(struct out *o, unsigned long v)
{
	v = (v * 100 + 32768) >> 16;
	putu(o, v / 100, 0);
	puts_(o, ".");
	putu(o, v / 10 % 10, 0);
	putu(o, v % 10, 0);
}

/* ---- interfaces ---- */

struct ifc {
	const char *name;
	int index, flags, mtu, type, has4, has6, p4, p6;
	unsigned char a4[4], a6[16];
};

#define IFF_UP 0x1
#define IFF_BROADCAST 0x2
#define IFF_LOOPBACK 0x8
#define IFF_RUNNING 0x40
#define IFF_MULTICAST 0x1000
#define IFF_LOWER_UP 0x10000   /* netlink only; the ioctls take 16 bits */

/* the local address iOS picks to reach a public one, or 0 */
static int local_addr(int af, unsigned char *a)
{
	unsigned char sa[28] = { 0 };
	unsigned len = af == 2 ? 16 : 28;
	sa[0] = af;
	sa[3] = 53;
	if (af == 2) { sa[4] = 8, sa[5] = 8, sa[6] = 8, sa[7] = 8; }
	else { sa[8] = 0x20, sa[9] = 0x01, sa[10] = 0x48, sa[11] = 0x60, sa[23] = 0x88; }
	long s = R(NR_socket, af, 2 /* SOCK_DGRAM */ | O_CLOEXEC, 0, 0, 0, 0);
	if (s < 0) return 0;
	int ok = !R(NR_connect, s, sa, len, 0, 0, 0) && !R(NR_getsockname, s, sa, &len, 0, 0, 0);
	R(NR_close, s, 0, 0, 0, 0, 0);
	if (ok) memcpy(a, af == 2 ? sa + 4 : sa + 8, af == 2 ? 4 : 16);
	return ok;
}

static int list_ifs(struct ifc *v)
{
	memset(v, 0, 2 * sizeof *v);
	v[0].name = "lo", v[0].index = 1, v[0].mtu = 65536, v[0].type = 772 /* ARPHRD_LOOPBACK */;
	v[0].flags = IFF_UP | IFF_LOOPBACK | IFF_RUNNING | IFF_LOWER_UP;
	v[0].has4 = v[0].has6 = 1, v[0].p4 = 8, v[0].p6 = 128;
	v[0].a4[0] = 127, v[0].a4[3] = 1, v[0].a6[15] = 1;
	v[1].name = "eth0", v[1].index = 2, v[1].mtu = 1500, v[1].type = 1 /* ARPHRD_ETHER */;
	v[1].flags = IFF_UP | IFF_BROADCAST | IFF_RUNNING | IFF_MULTICAST | IFF_LOWER_UP;
	v[1].has4 = local_addr(2, v[1].a4) && v[1].a4[0] != 127, v[1].p4 = 24;
	v[1].has6 = local_addr(10, v[1].a6), v[1].p6 = 64;
	return v[1].has4 || v[1].has6 ? 2 : 1;
}

static void mask4(int p, unsigned char *m)
{
	for (int i = 0; i < 4; i++, p -= 8) m[i] = p >= 8 ? 255 : p > 0 ? (255 << (8 - p)) & 255 : 0;
}

/* ---- netlink ---- */

static struct nl { int fd, pid; unsigned len; unsigned char buf[2040]; } nls[4];
static struct vf { int fd, kind, pid; } vfs[8];   /* /proc pipes, below */

/* fd is new: drop what the tables say about an earlier fd of that number */
static void forget(long fd)
{
	for (int i = 0; i < 4; i++) if (nls[i].fd == fd) nls[i].fd = 0;
	for (int i = 0; i < 8; i++) if (vfs[i].fd == fd) vfs[i].fd = 0;
}

static int is_fifo(long fd)
{
	uint32_t st[24];   /* struct stat64: st_mode at 16 */
	return !R(NR_fstat64, fd, st, 0, 0, 0, 0) && (st[4] & 0170000) == 0010000;
}

static struct nl *nl_of(long fd)
{
	for (int i = 0; i < 4; i++)
		if (nls[i].fd == fd && fd > 0) return is_fifo(fd) ? &nls[i] : 0;
	return 0;
}

static unsigned char *attr(unsigned char *p, int type, const void *d, int n)
{
	uint16_t h[2] = { 4 + n, type };
	memcpy(p, h, 4);
	memcpy(p + 4, d, n);
	memset(p + 4 + n, 0, -n & 3);
	return p + 4 + ((n + 3) & ~3);
}

/* start a message of the given type at p (header filled in by end_msg) */
static unsigned char *end_msg(unsigned char *m, unsigned char *end, int type, int flags, uint32_t seq, int pid)
{
	uint32_t len = end - m;
	uint16_t tf[2] = { type, flags };
	memcpy(m, &len, 4), memcpy(m + 4, tf, 4), memcpy(m + 8, &seq, 4), memcpy(m + 12, &pid, 4);
	return end;
}

static unsigned char *put_link(unsigned char *p, const struct ifc *f, int flags, uint32_t seq, int pid)
{
	unsigned char *m = p, zero[6] = { 0 }, ones[6] = { 255, 255, 255, 255, 255, 255 };
	uint32_t info[4] = { (uint32_t)f->type << 16, f->index, f->flags, 0 };
	uint32_t mtu = f->mtu, qlen = 1000;
	unsigned char up = f->type == 1 ? 6 : 0;   /* IF_OPER_UP, lo: UNKNOWN */
	int nlen = 0;
	while (f->name[nlen]) nlen++;
	memcpy(p + 16, info, 16);
	p = attr(p + 32, 3 /* IFLA_IFNAME */, f->name, nlen + 1);
	p = attr(p, 4 /* IFLA_MTU */, &mtu, 4);
	p = attr(p, 13 /* IFLA_TXQLEN */, &qlen, 4);
	p = attr(p, 16 /* IFLA_OPERSTATE */, &up, 1);
	p = attr(p, 1 /* IFLA_ADDRESS */, zero, 6);
	p = attr(p, 2 /* IFLA_BROADCAST */, f->type == 1 ? ones : zero, 6);
	return end_msg(m, p, 16 /* RTM_NEWLINK */, flags, seq, pid);
}

static unsigned char *put_addr(unsigned char *p, const struct ifc *f, int af, int flags, uint32_t seq, int pid)
{
	unsigned char *m = p;
	int lo = f->type != 1, n = 0;
	unsigned char h[8] = { af, af == 2 ? f->p4 : f->p6, 0x80 /* IFA_F_PERMANENT */, lo ? 254 : 0 };
	memcpy(h + 4, &f->index, 4);
	memcpy(p + 16, h, 8);
	p += 24;
	if (af == 2) {
		unsigned char b[4];
		mask4(f->p4, b);
		for (int i = 0; i < 4; i++) b[i] = f->a4[i] | ~b[i];
		p = attr(p, 1 /* IFA_ADDRESS */, f->a4, 4);
		p = attr(p, 2 /* IFA_LOCAL */, f->a4, 4);
		if (!lo) p = attr(p, 4 /* IFA_BROADCAST */, b, 4);
		while (f->name[n]) n++;
		p = attr(p, 3 /* IFA_LABEL */, f->name, n + 1);
	} else {
		p = attr(p, 1 /* IFA_ADDRESS */, f->a6, 16);
	}
	return end_msg(m, p, 20 /* RTM_NEWADDR */, flags, seq, pid);
}

/* IPv4 routes of eth0: its subnet, and the default route through it
 * (iOS does not tell the gateway) */
static unsigned char *put_route(unsigned char *p, const struct ifc *f, int dflt, uint32_t seq, int pid)
{
	unsigned char *m = p, dst[4], rt[12] = { 2, dflt ? 0 : f->p4, 0, 0, 254 /* main */,
		dflt ? 3 /* boot */ : 2 /* kernel */, dflt ? 0 : 253 /* link */, 1 /* unicast */ };
	uint32_t table = 254, oif = f->index;
	mask4(f->p4, dst);
	for (int i = 0; i < 4; i++) dst[i] &= f->a4[i];
	memcpy(p + 16, rt, 12);
	p += 28;
	p = attr(p, 15 /* RTA_TABLE */, &table, 4);
	if (!dflt) p = attr(p, 1 /* RTA_DST */, dst, 4);
	if (!dflt) p = attr(p, 7 /* RTA_PREFSRC */, f->a4, 4);
	p = attr(p, 4 /* RTA_OIF */, &oif, 4);
	return end_msg(m, p, 24 /* RTM_NEWROUTE */, 2, seq, pid);
}

static unsigned char *put_err(unsigned char *p, int err, const unsigned char *req, int pid)
{
	unsigned char *m = p;
	uint32_t seq;
	memcpy(&seq, req + 8, 4);
	memcpy(p + 16, &err, 4);
	memcpy(p + 20, req, 16);   /* the request's header */
	return end_msg(m, p + 36, 2 /* NLMSG_ERROR */, 0, seq, pid);
}

/* answer the requests in q[0..n) */
static void nl_request(struct nl *s, const unsigned char *q, unsigned n)
{
	struct ifc v[2];
	int nif = list_ifs(v);
	unsigned char *p = s->buf, *end = s->buf + sizeof s->buf - 160;
	while (n >= 16 && p < end) {
		uint32_t len, seq;
		uint16_t tf[2];
		memcpy(&len, q, 4), memcpy(tf, q + 4, 4), memcpy(&seq, q + 8, 4);
		if (len < 16 || len > n) break;
		int dump = (tf[1] & 0x300) == 0x300, multi = dump ? 2 /* NLM_F_MULTI */ : 0, found = 0;
		int af = len > 16 ? q[16] : 0;
		if (tf[0] == 18 /* RTM_GETLINK */) {
			int32_t idx = 0;
			const char *name = 0;
			if (len >= 24) memcpy(&idx, q + 20, 4);
			for (unsigned o = 32; o + 4 <= len; ) {   /* IFLA_IFNAME */
				uint16_t ah[2];
				memcpy(ah, q + o, 4);
				if (ah[0] < 4 || o + ah[0] > len) break;
				if (ah[1] == 3) name = (const char *)q + o + 4;
				o += (ah[0] + 3) & ~3;
			}
			for (int i = 0; i < nif && p < end; i++) {
				int k = 0;
				if (name) while (v[i].name[k] && v[i].name[k] == name[k]) k++;
				if (dump || idx == v[i].index || (name && !v[i].name[k] && !name[k]))
					p = put_link(p, &v[i], multi, seq, s->pid), found = 1;
			}
		} else if (tf[0] == 22 /* RTM_GETADDR */) {
			for (int i = 0; i < nif && p < end; i++) {
				if (v[i].has4 && af != 10) p = put_addr(p, &v[i], 2, multi, seq, s->pid);
				if (v[i].has6 && af != 2) p = put_addr(p, &v[i], 10, multi, seq, s->pid);
			}
			found = 1;
		} else if (tf[0] == 26 /* RTM_GETROUTE */ && dump) {
			if (nif > 1 && v[1].has4 && af != 10)
				p = put_route(p, &v[1], 1, seq, s->pid), p = put_route(p, &v[1], 0, seq, s->pid);
		} else if (!dump) {
			p = put_err(p, -EOPNOTSUPP, q, s->pid);
			found = 1;
		}
		if (dump) {
			int zero = 0;
			unsigned char *m = p;
			memcpy(p + 16, &zero, 4);
			p = end_msg(m, p + 20, 3 /* NLMSG_DONE */, multi, seq, s->pid);
		} else if (!found) {
			p = put_err(p, -ENODEV, q, s->pid);
		} else if (tf[1] & 4 /* NLM_F_ACK */) {
			p = put_err(p, 0, q, s->pid);
		}
		len = (len + 3) & ~3u;
		if (len >= n) break;
		q += len, n -= len;
	}
	s->len = p - s->buf;
}

struct iov { void *base; unsigned len; };
struct mhdr { void *name; unsigned namelen; struct iov *iov; unsigned iovlen; void *ctl; unsigned ctllen; int flags; };

static void nl_name(void *name, unsigned *len)
{
	uint32_t sa[3] = { 16 /* AF_NETLINK */, 0, 0 };
	if (name && len && *len >= 12) memcpy(name, sa, 12);
	if (len) *len = 12;
}

/* one datagram holds the whole reply */
static long nl_recv(struct nl *s, struct iov *iov, unsigned n, int flags, int *mflags)
{
	unsigned got = 0;
	if (!s->len) return -EAGAIN;
	for (unsigned i = 0; i < n && got < s->len; i++) {
		unsigned k = iov[i].len < s->len - got ? iov[i].len : s->len - got;
		memcpy(iov[i].base, s->buf + got, k);
		got += k;
	}
	if (mflags) *mflags = got < s->len ? 0x20 /* MSG_TRUNC */ : 0;
	long r = flags & 0x20 ? (long)s->len : (long)got;
	if (!(flags & 2 /* MSG_PEEK */)) s->len = 0;
	return r;
}

static long nl_call(struct nl *s, long nr, long a, long b, long c, long d, long e, long f)
{
	switch (nr) {
	case NR_bind: case NR_connect: case NR_setsockopt: case NR_shutdown:
		return 0;
	case NR_getsockname: {
		uint32_t sa[3] = { 16, s->pid, 0 };
		unsigned *len = (unsigned *)c;
		if (*len >= 12) memcpy((void *)b, sa, 12);
		*len = 12;
		return 0;
	}
	case NR_getpeername:
		nl_name((void *)b, (unsigned *)c);
		return 0;
	case NR_getsockopt: {
		int v = c == 3 /* SO_TYPE */ ? 3 : c == 39 /* SO_DOMAIN */ ? 16
		      : c == 7 || c == 8 /* SO_SNDBUF, SO_RCVBUF */ ? 212992 : 0;
		if (*(unsigned *)e >= 4) memcpy((void *)d, &v, 4), *(unsigned *)e = 4;
		return 0;
	}
	case NR_write:
	case NR_sendto:
		nl_request(s, (const unsigned char *)b, c);
		return c;
	case NR_sendmsg: {
		const struct mhdr *m = (const struct mhdr *)b;
		unsigned char q[1024];
		unsigned n = 0;
		for (unsigned i = 0; i < m->iovlen; i++) {
			unsigned k = m->iov[i].len < sizeof q - n ? m->iov[i].len : sizeof q - n;
			memcpy(q + n, m->iov[i].base, k);
			n += k;
		}
		nl_request(s, q, n);
		return n;
	}
	case NR_recvfrom: {
		struct iov v = { (void *)b, c };
		nl_name((void *)e, (unsigned *)f);
		return nl_recv(s, &v, 1, d, 0);
	}
	case NR_recvmsg: {
		struct mhdr *m = (struct mhdr *)b;
		if (m->name) nl_name(m->name, &m->namelen);
		m->ctllen = 0;
		return nl_recv(s, m->iov, m->iovlen, c, &m->flags);
	}
	}
	return -EOPNOTSUPP;
}

/* socket(AF_NETLINK, ..., NETLINK_ROUTE) that iSH refused */
static long nl_socket(long type)
{
	int p[2];
	long r = R(NR_pipe2, p, type & (O_CLOEXEC | 04000 /* O_NONBLOCK */), 0, 0, 0, 0);
	if (r < 0) return r;
	R(NR_close, p[1], 0, 0, 0, 0, 0);
	long fd = p[0];
	forget(fd);
	int i = 0;
	while (i < 3 && nls[i].fd > 0 && nl_of(nls[i].fd)) i++;
	nls[i].fd = fd, nls[i].pid = R(NR_getpid, 0, 0, 0, 0, 0, 0), nls[i].len = 0;
	return fd;
}

/* ---- interface ioctls ---- */

static long if_ioctl(unsigned long cmd, unsigned char *r)
{
	struct ifc v[2];
	int n = list_ifs(v), i;
	if (cmd == 0x8912) {   /* SIOCGIFCONF: struct ifconf { int len; char *buf; } */
		int *len = (int *)r, used = 0;
		unsigned char *buf = *(unsigned char **)(r + 4);
		for (i = 0; i < n; i++) {
			if (!v[i].has4) continue;
			if (buf) {
				if (used + 32 > *len) break;
				unsigned char *e = buf + used;
				memset(e, 0, 32);
				for (int k = 0; v[i].name[k]; k++) e[k] = v[i].name[k];
				e[16] = 2, memcpy(e + 20, v[i].a4, 4);
			}
			used += 32;
		}
		*len = used;
		return 0;
	}
	if (cmd == 0x8910) {   /* SIOCGIFNAME: by ifr_ifindex */
		int idx;
		memcpy(&idx, r + 16, 4);
		for (i = 0; i < n && v[i].index != idx; i++) ;
		if (i == n) return -ENODEV;
		memset(r, 0, 16);
		for (int k = 0; v[i].name[k]; k++) r[k] = v[i].name[k];
		return 0;
	}
	for (i = 0; i < n; i++) {
		int k = 0;
		while (k < 15 && v[i].name[k] && v[i].name[k] == r[k]) k++;
		if (!v[i].name[k] && !r[k]) break;
	}
	if (i == n) return -ENODEV;
	struct ifc *f = &v[i];
	unsigned char *u = r + 16;
	switch (cmd) {
	case 0x8913: memset(u, 0, 2); memcpy(u, &f->flags, 2); return 0;      /* SIOCGIFFLAGS */
	case 0x8933: memcpy(u, &f->index, 4); return 0;                       /* SIOCGIFINDEX */
	case 0x8921: memcpy(u, &f->mtu, 4); return 0;                         /* SIOCGIFMTU */
	case 0x891d: memset(u, 0, 4); return 0;                               /* SIOCGIFMETRIC */
	case 0x8942: { int q = 1000; memcpy(u, &q, 4); return 0; }            /* SIOCGIFTXQLEN */
	case 0x8927:                                                          /* SIOCGIFHWADDR */
		memset(u, 0, 16);
		memcpy(u, &f->type, 2);
		return 0;
	case 0x8915: case 0x8917: case 0x8919: case 0x891b: {                 /* ADDR, DSTADDR, BRDADDR, NETMASK */
		if (!f->has4) return -EADDRNOTAVAIL;
		unsigned char a[4], m[4];
		mask4(f->p4, m);
		for (int k = 0; k < 4; k++)
			a[k] = cmd == 0x891b ? m[k] : cmd == 0x8919 ? (f->a4[k] | ~m[k]) & 255 : f->a4[k];
		memset(u, 0, 16);
		u[0] = 2;
		memcpy(u + 4, a, 4);
		return 0;
	}
	}
	return -ENOTTY;
}

/* ---- /proc files ---- */

enum { V_LOADAVG = 1, V_NETDEV, V_STATM, V_STAT };

static unsigned long hexv(const char **pp, const char *end)
{
	unsigned long v = 0;
	const char *p = *pp;
	for (; p < end; p++) {
		int c = *p, d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
		if (d < 0) break;
		v = v * 16 + d;
	}
	*pp = p;
	return v;
}

/* statm from /proc/PID/maps: iSH reports zeros. Resident is taken as
 * every accessible mapping (iSH does not track residency). */
static void statm(struct out *o, int pid)
{
	char path[32], buf[2048];
	struct out q = { path, path + sizeof path - 1 };
	puts_(&q, "/proc/");
	if (pid) putu(&q, pid, 0); else puts_(&q, "self");
	puts_(&q, "/maps");
	*q.p = 0;
	unsigned long size = 0, res = 0, text = 0, data = 0, shared = 0;
	long fd = R(NR_open, path, O_CLOEXEC, 0, 0, 0, 0), got, keep = 0;
	while (fd >= 0 && (got = R(NR_read, fd, buf + keep, sizeof buf - keep, 0, 0, 0)) > 0) {
		const char *p = buf, *end = buf + keep + got, *nl;
		while ((nl = memchr(p, '\n', end - p))) {
			unsigned long s = hexv(&p, nl), e = (p < nl && *p == '-') ? (p++, hexv(&p, nl)) : s, pg = (e - s) >> 12;
			if (p + 5 < nl) {
				int r = p[1] == 'r', w = p[2] == 'w', x = p[3] == 'x';
				const char *f = memchr(p, '/', nl - p);
				size += pg;
				if (r || w || x) res += pg;
				if (x) text += pg;
				else if (w && !f) data += pg;
				if (f && !w) shared += pg;
			}
			p = nl + 1;
		}
		keep = end - p;
		memmove(buf, p, keep);
		if (keep == sizeof buf) keep = 0;
	}
	if (fd >= 0) R(NR_close, fd, 0, 0, 0, 0, 0);
	putu(o, size, 0), puts_(o, " "), putu(o, res, 0), puts_(o, " "), putu(o, shared, 0), puts_(o, " ");
	putu(o, text, 0), puts_(o, " 0 "), putu(o, data, 0), puts_(o, " 0\n");
}

/* /proc/stat with each cpu line padded with zeros to ten fields */
static void pstat(struct out *o)
{
	char buf[2048];
	long fd = R(NR_open, "/proc/stat", O_CLOEXEC, 0, 0, 0, 0), n = 0, got;
	while (fd >= 0 && n < (long)sizeof buf && (got = R(NR_read, fd, buf + n, sizeof buf - n, 0, 0, 0)) > 0) n += got;
	if (fd >= 0) R(NR_close, fd, 0, 0, 0, 0, 0);
	for (const char *p = buf, *end = buf + (n > 0 ? n : 0), *nl; p < end; p = nl + 1) {
		if (!(nl = memchr(p, '\n', end - p))) nl = end;
		int fields = -1, cpu = nl - p > 3 && p[0] == 'c' && p[1] == 'p' && p[2] == 'u';
		for (const char *q = p; q < nl; q++)
			if (*q != ' ' && (q == p || q[-1] == ' ')) fields++;
		while (p < nl && o->p < o->end) *o->p++ = *p++;
		while (cpu && fields++ < 10) puts_(o, " 0");
		puts_(o, "\n");
	}
}

static void fill(struct out *o, int kind, int pid)
{
	if (kind == V_STAT) {
		pstat(o);
	} else if (kind == V_LOADAVG) {
		uint32_t si[16];   /* struct sysinfo (i386) */
		R(NR_sysinfo, si, 0, 0, 0, 0, 0);
		putload(o, si[1]), puts_(o, " "), putload(o, si[2]), puts_(o, " "), putload(o, si[3]);
		puts_(o, " 1/"), putu(o, si[10] & 0xffff, 0), puts_(o, " ");
		putu(o, R(NR_getpid, 0, 0, 0, 0, 0, 0), 0), puts_(o, "\n");
	} else if (kind == V_NETDEV) {
		struct ifc v[2];
		int n = list_ifs(v);
		puts_(o, "Inter-|   Receive                                                |  Transmit\n"
		         " face |bytes    packets errs drop fifo frame compressed multicast|"
		         "bytes    packets errs drop fifo colls carrier compressed\n");
		for (int i = 0; i < n; i++) {
			int k = 0;
			while (v[i].name[k]) k++;
			while (k++ < 6) puts_(o, " ");
			puts_(o, v[i].name), puts_(o, ":");   /* no counters: iOS does not give them */
			for (int c = 0; c < 16; c++) puts_(o, "       0");
			puts_(o, "\n");
		}
	} else {
		statm(o, pid);
	}
}

/* fd reading text of the given kind; replaces fd old if >= 0 */
static long vfile(int kind, int pid, int flags, long old)
{
	char text[2048];
	struct out o = { text, text + sizeof text };
	int p[2];
	fill(&o, kind, pid);
	if (R(NR_pipe2, p, flags & O_CLOEXEC, 0, 0, 0, 0)) return -ENOMEM;
	R(NR_write, p[1], text, o.p - text, 0, 0, 0);
	R(NR_close, p[1], 0, 0, 0, 0, 0);
	if (old < 0) forget(p[0]);
	if (old >= 0) {
		/* dup3 keeps close-on-exec as the old fd had it */
		long cx = R(NR_fcntl64, old, 1 /* F_GETFD */, 0, 0, 0, 0);
		R(NR_dup3, p[0], old, cx > 0 ? O_CLOEXEC : 0, 0, 0, 0);
		R(NR_close, p[0], 0, 0, 0, 0, 0);
		p[0] = old;
	}
	int i = 0;
	while (i < 7 && vfs[i].fd && vfs[i].fd != p[0]) i++;   /* else the last slot */
	vfs[i].fd = p[0], vfs[i].kind = kind, vfs[i].pid = pid;
	return p[0];
}

static int prefix(const char *s, const char *p)
{
	while (*p && *s == *p) s++, p++;
	return !*p;
}

/* r: the result of the real open */
static long proc_open(long r, const char *path, int flags)
{
	if ((flags & 3) || !prefix(path, "/proc/")) return r;
	path += 6;
	if (r == -ENOENT && prefix(path, "loadavg") && !path[7]) return vfile(V_LOADAVG, 0, flags, -1);
	if (r == -ENOENT && prefix(path, "net/dev") && !path[7]) return vfile(V_NETDEV, 0, flags, -1);
	if (r < 0) return r;
	if (prefix(path, "stat") && !path[4]) {
		/* only if iSH gives fewer than ten fields */
		char b[64];
		long n = R(NR_read, r, b, sizeof b, 0, 0, 0), sp = 0;
		for (long i = 0; i < n && b[i] != '\n'; i++) sp += b[i] == ' ' && i && b[i - 1] != ' ';
		if (n > 3 && b[0] == 'c' && sp < 10) {
			R(NR_close, r, 0, 0, 0, 0, 0);
			return vfile(V_STAT, 0, flags, -1);
		}
		R(NR_lseek, r, 0, 0, 0, 0, 0);
		return r;
	}
	int pid = 0;
	if (prefix(path, "self/")) path += 5;
	else {
		while (*path >= '0' && *path <= '9') pid = pid * 10 + *path++ - '0';
		if (!pid || *path++ != '/') return r;
	}
	if (!prefix(path, "statm") || path[5]) return r;
	/* only if iSH left it all zeros */
	char z[2];
	if (R(NR_read, r, z, 2, 0, 0, 0) != 2 || z[0] != '0' || z[1] != ' ') {
		R(NR_lseek, r, 0, 0, 0, 0, 0);
		return r;
	}
	return vfile(V_STATM, pid, flags, r);
}

/* ---- entry from __ish_fix ---- */

/* Called for a failed call of one of these numbers, and for every open
 * and openat (r is the real result then). */
hidden long __ish_views(long r, long nr, long a, long b, long c, long d, long e, long f)
{
	struct nl *s;
	switch (nr) {
	case NR_open:
		return proc_open(r, (const char *)a, b);
	case NR_openat:
		return proc_open(r, (const char *)b, c);
	case NR_socket:
		if (a == 16 /* AF_NETLINK */ && c == 0 /* NETLINK_ROUTE */ && ((b & 0xf) == 3 || (b & 0xf) == 2))
			return nl_socket(b);
		return r;
	case NR_ioctl:
		if (r == -ENOTTY && b >= 0x8910 && b <= 0x8942) return if_ioctl(b, (unsigned char *)c);
		return r;
	case NR_lseek: case NR_llseek:
		/* back to 0 on one of our pipes: refill it */
		if (r == -ESPIPE && !b && !c && (nr == NR_lseek || !e))   /* offset 0, SEEK_SET */
			for (int i = 0; i < 8; i++)
				if (vfs[i].fd == a && vfs[i].fd) {
					vfile(vfs[i].kind, vfs[i].pid, 0, a);
					if (nr == NR_llseek) memset((void *)d, 0, 8);
					return 0;
				}
		return r;
	}
	if (r == -EBADF && (s = nl_of(a))) return nl_call(s, nr, a, b, c, d, e, f);
	return r;
}
