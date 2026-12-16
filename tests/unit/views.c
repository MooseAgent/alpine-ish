/* Kernel views the layer makes up in iSH (ish_views.c): interfaces
 * through getifaddrs (netlink), if_nametoindex (ioctl), SIOCGIFCONF,
 * and /proc/loadavg, /proc/net/dev, /proc/self/statm. Prints only what
 * is the same on Linux and in iSH. */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static int has_line(const char *path, const char *word)
{
	char b[4096];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	int n = read(fd, b, sizeof b - 1);
	b[n > 0 ? n : 0] = 0;
	/* read again after seeking back, as procps does with a kept fd */
	int again = lseek(fd, 0, SEEK_SET) == 0 && read(fd, b, 1) == 1;
	int cx = fcntl(fd, F_GETFD) & FD_CLOEXEC;
	close(fd);
	return n > 0 && strstr(b, word) && again && cx;
}

int main(void)
{
	struct ifaddrs *ia, *p;
	int lo4 = 0, lo6 = 0, link = 0;
	if (getifaddrs(&ia) == 0) {
		for (p = ia; p; p = p->ifa_next) {
			if (strcmp(p->ifa_name, "lo") || !p->ifa_addr) continue;
			char a[64] = "";
			int f = p->ifa_addr->sa_family;
			if (f == AF_INET) inet_ntop(f, &((struct sockaddr_in *)p->ifa_addr)->sin_addr, a, sizeof a), lo4 |= !strcmp(a, "127.0.0.1");
			if (f == AF_INET6) inet_ntop(f, &((struct sockaddr_in6 *)p->ifa_addr)->sin6_addr, a, sizeof a), lo6 |= !strcmp(a, "::1");
			if (f == AF_PACKET) link = 1;
		}
		freeifaddrs(ia);
	}
	(void)lo6;   /* a Linux host may have no IPv6 */
	printf("getifaddrs lo %d %d\n", lo4, link);
	printf("if_nametoindex lo %d\n", if_nametoindex("lo") > 0);
	char name[IF_NAMESIZE] = "";
	printf("if_indextoname %s\n", if_indextoname(if_nametoindex("lo"), name) ? name : "-");
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	struct ifreq r[8];
	struct ifconf c = { sizeof r, { (char *)r } };
	int lo = 0;
	if (ioctl(s, SIOCGIFCONF, &c) == 0)
		for (unsigned i = 0; i < c.ifc_len / sizeof *r; i++) lo |= !strcmp(r[i].ifr_name, "lo");
	struct ifreq f = { 0 };
	strcpy(f.ifr_name, "lo");
	int up = ioctl(s, SIOCGIFFLAGS, &f) == 0 && (f.ifr_flags & IFF_UP) && (f.ifr_flags & IFF_LOOPBACK);
	printf("SIOCGIFCONF lo %d, SIOCGIFFLAGS lo up %d\n", lo, up);
	printf("/proc/loadavg %d\n", has_line("/proc/loadavg", "/"));
	printf("/proc/net/dev %d\n", has_line("/proc/net/dev", "lo:"));
	unsigned long size = 0, res = 0;
	FILE *m = fopen("/proc/self/statm", "r");
	if (m) fscanf(m, "%lu %lu", &size, &res), fclose(m);
	printf("/proc/self/statm %d\n", size > 0 && res > 0 && res <= size);
	return 0;
}
