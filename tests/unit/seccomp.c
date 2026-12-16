/* seccomp filters (OpenSSH's sshd-auth needs them). iSH has none;
 * compat/ish_seccomp.c enforces them for syscalls made through libc.
 * Output must match native Linux. */
#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define LD_NR BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr))
#define ARCH BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch))

static int install(struct sock_filter *f, unsigned short n)
{
	struct sock_fprog p = { n, f };
	return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p);
}

int main(void)
{
	setvbuf(stdout, 0, _IONBF, 0);
	/* a forked child keeps the parent clean for the next case */
	pid_t c = fork();
	if (!c) {
		struct sock_filter f[] = {
			ARCH,
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x40000003, 1, 0),
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
			LD_NR,
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getppid, 0, 1),
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getuid32, 0, 1),
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
			/* uname: fail with EACCES only when arg0 is 0 */
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_uname, 0, 3),
			BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0])),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 1),
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES),
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		};
		struct sock_filter bad[] = { BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 2), BPF_STMT(BPF_RET | BPF_K, 0) };
		printf("no nnp: %d\n", getuid() == 0 ? -1 : install(f, sizeof f / sizeof *f));
		printf("nnp: %d\n", prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0));
		printf("get nnp: %d\n", prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0));
		errno = 0;
		int k = install(bad, 2);
		printf("unaligned load: %d %d\n", k, errno);
		printf("install: %d\n", install(f, sizeof f / sizeof *f));
		printf("mode after: %d\n", prctl(PR_GET_SECCOMP));
		errno = 0;
		long r = syscall(SYS_getppid);
		printf("getppid: %ld %d\n", r, errno);
		printf("getpid ok: %d\n", getpid() > 0);
		errno = 0;
		r = syscall(SYS_uname, 0);
		printf("uname(0): %ld %d\n", r, errno);
		errno = 0;
		r = syscall(SYS_uname, 1);
		printf("uname(1): %ld %d\n", r, errno);
		/* a second filter: the stricter action wins */
		struct sock_filter g[] = {
			LD_NR,
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getppid, 0, 1),
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOTSUP),
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		};
		printf("second: %d\n", install(g, 4));
		errno = 0;
		r = syscall(SYS_getppid);
		printf("getppid: %ld %d\n", r, errno);
		fflush(stdout);
		getuid();
		printf("survived getuid\n");
		_exit(0);
	}
	int st;
	waitpid(c, &st, 0);
	printf("child: signaled %d sig %d\n", WIFSIGNALED(st), WIFSIGNALED(st) ? WTERMSIG(st) : 0);
	printf("parent unaffected: %d\n", getpid() > 0);
	printf("0 failures\n");
	return 0;
}
