/* Between processes: a process-shared semaphore posted by another
 * process (iSH never delivers that wakeup; the layer's shared futex waits
 * time out and look again), and eight fds passed in one message (iSH
 * reports a control length that covers three). */
#include <stdio.h>
#include <string.h>
#include <semaphore.h>
#include <signal.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>

int main(void)
{
	sem_t *s = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	sem_init(s, 1, 0);
	pid_t pid = fork();
	if (pid == 0) {
		alarm(10);   /* a lost wakeup fails the test instead of hanging */
		int ok = sem_wait(s) == 0;
		_exit(ok ? 0 : 1);
	}
	usleep(100000);
	sem_post(s);
	int st;
	waitpid(pid, &st, 0);
	printf("shared semaphore: %s\n", WIFEXITED(st) && WEXITSTATUS(st) == 0 ? "woken" : "lost");

	int sv[2], fds[8];
	socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	for (int i = 0; i < 8; i++) fds[i] = dup(1);
	char b = 8, cbuf[CMSG_SPACE(sizeof fds)];
	struct iovec iov = { &b, 1 };
	struct msghdr m = { 0, 0, &iov, 1, cbuf, sizeof cbuf, 0 };
	struct cmsghdr *c = CMSG_FIRSTHDR(&m);
	c->cmsg_level = SOL_SOCKET, c->cmsg_type = SCM_RIGHTS, c->cmsg_len = CMSG_LEN(sizeof fds);
	memcpy(CMSG_DATA(c), fds, sizeof fds);
	sendmsg(sv[0], &m, 0);
	char rbuf[256];
	struct msghdr r = { 0, 0, &iov, 1, rbuf, sizeof rbuf, 0 };
	recvmsg(sv[1], &r, 0);
	int n = 0;
	for (c = CMSG_FIRSTHDR(&r); c; c = CMSG_NXTHDR(&r, c))
		if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) n += (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
	printf("fds passed: %d of 8\n", n);
	return 0;
}
