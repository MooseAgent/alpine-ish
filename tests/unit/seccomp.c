/* no_new_privs and seccomp filters must be accepted (OpenSSH's sshd-auth
 * exits otherwise). iSH has neither; the layer accepts both and enforces
 * nothing, so this filter allows everything. Output must match native. */
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(void)
{
	struct sock_filter allow[] = { BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW) };
	struct sock_fprog p = { 1, allow };
	printf("set nnp: %d\n", prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0));
	printf("get nnp: %d\n", prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0));
	printf("prctl filter: %d\n", prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p));
	printf("seccomp filter: %ld\n", syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &p));
	printf("still runs: %d\n", getpid() > 0);
	printf("0 failures\n");
	return 0;
}
