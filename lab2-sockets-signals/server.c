#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

static volatile sig_atomic_t got_sighup;
static volatile sig_atomic_t stop;
static int sigpipe[2] = { -1, -1 };

static void on_signal(int sig)
{
	int saved = errno;
	unsigned char c = (unsigned char)sig;

	if (sig == SIGHUP)
		got_sighup = 1;
	else
		stop = 1;
	if (sigpipe[1] != -1)
		write(sigpipe[1], &c, 1);
	errno = saved;
}

int main(int argc, char **argv)
{
	struct sockaddr_in addr;
	socklen_t alen = sizeof(addr);
	struct sigaction sa;
	sigset_t block, oldmask;
	fd_set rfds;
	int port = 12345;
	int sfd, cfd = -1, maxfd, r, one = 1;
	int conns = 0;
	unsigned long long total = 0;
	char buf[4096];

	setvbuf(stdout, NULL, _IOLBF, 0);

	if (argc > 2) {
		fprintf(stderr, "использование: %s [ПОРТ]\n", argv[0]);
		return 1;
	}
	if (argc == 2)
		port = atoi(argv[1]);
	if (port < 0 || port > 65535) {
		fprintf(stderr, "некорректный порт: %s\n", argv[1]);
		return 1;
	}

	sfd = socket(AF_INET, SOCK_STREAM, 0);
	if (sfd < 0) {
		perror("socket");
		return 1;
	}
	setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons((unsigned short)port);
	if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("bind");
		return 1;
	}
	if (listen(sfd, 16) < 0) {
		perror("listen");
		return 1;
	}
	getsockname(sfd, (struct sockaddr *)&addr, &alen);
	printf("прослушивание: 0.0.0.0:%d\n", ntohs(addr.sin_port));

	if (pipe(sigpipe) < 0) {
		perror("pipe");
		return 1;
	}
	fcntl(sigpipe[0], F_SETFL, O_NONBLOCK);
	fcntl(sigpipe[1], F_SETFL, O_NONBLOCK);

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	sigemptyset(&block);
	sigaddset(&block, SIGHUP);
	sigaddset(&block, SIGINT);
	sigaddset(&block, SIGTERM);
	sigprocmask(SIG_BLOCK, &block, &oldmask);

	while (!stop) {
		int wait_cfd = cfd;

		FD_ZERO(&rfds);
		FD_SET(sfd, &rfds);
		FD_SET(sigpipe[0], &rfds);
		maxfd = sfd > sigpipe[0] ? sfd : sigpipe[0];
		if (wait_cfd != -1) {
			FD_SET(wait_cfd, &rfds);
			if (wait_cfd > maxfd)
				maxfd = wait_cfd;
		}

		r = pselect(maxfd + 1, &rfds, NULL, NULL, NULL, &oldmask);
		if (r < 0) {
			if (errno != EINTR) {
				perror("pselect");
				break;
			}
			continue;
		}

		if (FD_ISSET(sigpipe[0], &rfds)) {
			unsigned char tmp[64];
			while (read(sigpipe[0], tmp, sizeof(tmp)) > 0)
				;
			if (got_sighup) {
				printf("получен SIGHUP: сервер продолжает работу\n");
				got_sighup = 0;
			}
		}

		if (FD_ISSET(sfd, &rfds)) {
			struct sockaddr_in peer;
			socklen_t plen = sizeof(peer);
			char ip[INET_ADDRSTRLEN] = "?";
			int nfd = accept(sfd, (struct sockaddr *)&peer, &plen);

			if (nfd < 0) {
				if (errno != EINTR)
					perror("accept");
			} else {
				conns++;
				inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));
				if (cfd == -1) {
					cfd = nfd;
					printf("новое подключение %s: оставлено открытым (fd=%d)\n", ip, cfd);
				} else {
					printf("новое подключение %s: отклонено, уже открыт fd=%d\n", ip, cfd);
					close(nfd);
				}
			}
		}

		if (wait_cfd != -1 && FD_ISSET(wait_cfd, &rfds)) {
			ssize_t n = recv(wait_cfd, buf, sizeof(buf), 0);

			if (n > 0) {
				total += n;
				printf("получено %zd байт (всего %llu)\n", n, total);
			} else if (n == 0) {
				printf("соединение fd=%d закрыто клиентом\n", wait_cfd);
				close(wait_cfd);
				cfd = -1;
			} else if (errno != EINTR) {
				perror("recv");
				close(wait_cfd);
				cfd = -1;
			}
		}
	}

	if (cfd != -1)
		close(cfd);
	close(sfd);
	close(sigpipe[0]);
	close(sigpipe[1]);
	sigprocmask(SIG_SETMASK, &oldmask, NULL);

	printf("завершение: подключений принято %d, байт получено %llu\n", conns, total);
	return 0;
}
