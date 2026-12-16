/* Parts of the blob that replace libc facilities it cannot use: the
 * blob runs before (and inside) musl, so it calls no libc function. */
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
#include "ish_blob.h"

#define hidden __attribute__((visibility("hidden")))
hidden long __ish_raw(long, long, long, long, long, long, long);
extern hidden struct ish_blob_hdr __ish_hdr;

/* GCC may emit calls to these for struct copies and initialisers */
hidden void *memcpy(void *restrict d, const void *restrict s, size_t n)
{
	unsigned char *a = d;
	const unsigned char *b = s;
	while (n--) *a++ = *b++;
	return d;
}

hidden void *memset(void *d, int c, size_t n)
{
	unsigned char *a = d;
	while (n--) *a++ = (unsigned char)c;
	return d;
}

#define NR_getsockopt 365
#define NR_getsockname 367

/* iSH writes all the fds a message carries but reports the length of
 * the host's one-fd control message (24 bytes on a 64-bit host: 3 fds),
 * so a program saw only some of them (Python's forkserver: "Len is 3
 * but msg[0] is 8"). Report the length of the control message that was
 * written, within the buffer the program gave. */
static long fix_controllen(struct msghdr *m, socklen_t given, long r)
{
	struct cmsghdr *c = m->msg_control;
	if (r >= 0 && c && given >= sizeof *c && m->msg_controllen >= sizeof *c && m->msg_controllen < c->cmsg_len
	    && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
		socklen_t n = (c->cmsg_len + 3) & ~3u;
		if (n > given) n = given, m->msg_flags |= MSG_CTRUNC;
		m->msg_controllen = n;
	}
	return r;
}

/* recvmsg: patch-libc points libc's exported recvmsg symbol here.
 * iSH fails recvmsg with EINVAL when it cannot convert the sender address
 * of an unnamed AF_UNIX peer, after it has taken the data and any passed
 * fds. For connected AF_UNIX stream sockets (and seqpacket ones, which
 * the fixup turns into stream sockets) the peer address carries nothing,
 * so ask for none and report an empty one, as Linux does for unnamed
 * peers. Datagram sockets keep the address. Everything else goes straight
 * to musl's recvmsg, which keeps its cancellation and cmsg handling. */
long __ish_recvmsg(int fd, struct msghdr *m, int flags)
{
	long (*real)(int, struct msghdr *, int) =
		(long (*)(int, struct msghdr *, int))((char *)&__ish_hdr + __ish_hdr.recvmsg_rel);
	socklen_t given = m ? m->msg_controllen : 0;
	if (!m || !m->msg_name) return fix_controllen(m, given, real(fd, m, flags));
	struct { unsigned short family; char rest[126]; } ss;
	unsigned sl = sizeof ss;
	int type = 0;
	unsigned tl = sizeof type;
	if (__ish_raw(NR_getsockname, fd, (long)&ss, (long)&sl, 0, 0, 0) || sl < 2 || ss.family != AF_UNIX
	    || __ish_raw(NR_getsockopt, fd, SOL_SOCKET, SO_TYPE, (long)&type, (long)&tl, 0)
	    || type == SOCK_DGRAM)
		return fix_controllen(m, given, real(fd, m, flags));
	void *name = m->msg_name;
	m->msg_name = 0;
	long r = real(fd, m, flags);
	m->msg_name = name;
	if (r >= 0) m->msg_namelen = 0;
	return fix_controllen(m, given, r);
}

hidden void *memmove(void *d, const void *s, size_t n)
{
	unsigned char *a = d;
	const unsigned char *b = s;
	if (a < b) while (n--) *a++ = *b++;
	else { a += n; b += n; while (n--) *--a = *--b; }
	return d;
}

hidden void *memchr(const void *s, int c, size_t n)
{
	const unsigned char *a = s;
	for (; n; n--, a++) if (*a == (unsigned char)c) return (void *)a;
	return 0;
}

/* __clock_gettime64: patch-libc points libc's exported symbol here.
 * musl answers through iSH's vDSO, which only knows the clocks iSH's
 * clock_gettime supports and returns EINVAL for others (BOOTTIME, the
 * COARSE and RAW clocks, CPU-time clocks). The common case costs one
 * extra call; a rejected clock goes to the same emulation as a failed
 * clock_gettime64 syscall. Callers inside libc (time, gettimeofday) use
 * CLOCK_REALTIME and are not redirected. */
hidden long __ish_fix(long, long, long, long, long, long, long, long);
#define NR_clock_gettime64 403

static unsigned rejected; /* clock ids < 32 the vDSO refused once */

int __ish_clock_gettime(int clk, void *ts)
{
	int (*real)(int, void *) = (int (*)(int, void *))((char *)&__ish_hdr + __ish_hdr.cgt_rel);
	unsigned bit = (unsigned)clk < 32 ? 1u << clk : 0;
	if (!(rejected & bit)) {
		int r = real(clk, ts);
		if (r == 0) return 0;
		if (__ish_fix(-38, NR_clock_gettime64, clk, (long)ts, 0, 0, 0, 0) != 0) return r;
		/* success leaves errno as set by the failed attempt, which POSIX allows */
		rejected |= bit;
		return 0;
	}
	/* a clock the vDSO refused before: skip it (libuv reads
	 * CLOCK_MONOTONIC_COARSE in every loop iteration) */
	long k = __ish_fix(-38, NR_clock_gettime64, clk, (long)ts, 0, 0, 0, 0);
	return k == 0 ? 0 : real(clk, ts);
}
