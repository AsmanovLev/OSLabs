#define _POSIX_C_SOURCE 200809L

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
#include <sys/types.h>
#include <unistd.h>

#define BACKLOG 16
#define BUFFER_SIZE 4096

static volatile sig_atomic_t was_sighup;
static volatile sig_atomic_t stopping;
static int signal_pipe[2] = { -1, -1 };

static void signal_handler(int signo)
{
	int saved_errno = errno;
	unsigned char byte = (unsigned char)signo;
	ssize_t written;

	if (signo == SIGHUP)
		was_sighup = 1;
	else
		stopping = 1;

	if (signal_pipe[1] != -1) {
		written = write(signal_pipe[1], &byte, 1);
		(void)written;
	}
	errno = saved_errno;
}

static int parse_port(const char *s, int *port)
{
	char *end;
	long v;

	errno = 0;
	v = strtol(s, &end, 10);
	if (errno != 0 || *s == '\0' || *end != '\0' || v < 0 || v > 65535)
		return -1;
	*port = (int)v;
	return 0;
}

static int make_server_socket(int port, int *actual_port)
{
	struct sockaddr_in address;
	socklen_t length = sizeof(address);
	int server_fd;
	int one = 1;

	server_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (server_fd == -1) {
		perror("socket");
		return -1;
	}
	if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) == -1) {
		perror("setsockopt(SO_REUSEADDR)");
		close(server_fd);
		return -1;
	}

	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_ANY);
	address.sin_port = htons((unsigned short)port);

	if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) == -1) {
		perror("bind");
		close(server_fd);
		return -1;
	}
	if (listen(server_fd, BACKLOG) == -1) {
		perror("listen");
		close(server_fd);
		return -1;
	}
	if (getsockname(server_fd, (struct sockaddr *)&address, &length) == -1) {
		perror("getsockname");
		close(server_fd);
		return -1;
	}
	*actual_port = ntohs(address.sin_port);
	return server_fd;
}

static void peer_name(int fd, char *buf, size_t size)
{
	struct sockaddr_in peer;
	socklen_t length = sizeof(peer);
	char ip[INET_ADDRSTRLEN] = "?";

	if (getpeername(fd, (struct sockaddr *)&peer, &length) == 0)
		inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));
	snprintf(buf, size, "%s:%u", ip, ntohs(peer.sin_port));
}

static void drain_signal_pipe(void)
{
	unsigned char buf[64];

	while (read(signal_pipe[0], buf, sizeof(buf)) > 0)
		;
}

int main(int argc, char **argv)
{
	struct sigaction action;
	sigset_t blocked_mask, original_mask;
	int port = 12345;
	int actual_port = 0;
	int server_fd;
	int client_fd = -1;
	unsigned long long total_bytes = 0;
	unsigned long connections = 0;

	if (argc > 2) {
		fprintf(stderr, "использование: %s [ПОРТ]\n", argv[0]);
		return EXIT_FAILURE;
	}
	if (argc == 2 && parse_port(argv[1], &port) == -1) {
		fprintf(stderr, "некорректный порт: %s\n", argv[1]);
		return EXIT_FAILURE;
	}

	setvbuf(stdout, NULL, _IOLBF, 0);

	if (pipe(signal_pipe) == -1) {
		perror("pipe");
		return EXIT_FAILURE;
	}

	fcntl(signal_pipe[0], F_SETFL, O_NONBLOCK);
	fcntl(signal_pipe[1], F_SETFL, O_NONBLOCK);

	server_fd = make_server_socket(port, &actual_port);
	if (server_fd == -1) {
		close(signal_pipe[0]);
		close(signal_pipe[1]);
		return EXIT_FAILURE;
	}
	printf("прослушивание: 0.0.0.0:%d\n", actual_port);

	memset(&action, 0, sizeof(action));
	action.sa_handler = signal_handler;
	sigemptyset(&action.sa_mask);
	action.sa_flags = 0;
	if (sigaction(SIGHUP, &action, NULL) == -1 ||
	    sigaction(SIGINT, &action, NULL) == -1 ||
	    sigaction(SIGTERM, &action, NULL) == -1) {
		perror("sigaction");
		close(server_fd);
		close(signal_pipe[0]);
		close(signal_pipe[1]);
		return EXIT_FAILURE;
	}

	sigemptyset(&blocked_mask);
	sigaddset(&blocked_mask, SIGHUP);
	sigaddset(&blocked_mask, SIGINT);
	sigaddset(&blocked_mask, SIGTERM);
	if (sigprocmask(SIG_BLOCK, &blocked_mask, &original_mask) == -1) {
		perror("sigprocmask");
		close(server_fd);
		close(signal_pipe[0]);
		close(signal_pipe[1]);
		return EXIT_FAILURE;
	}

	while (!stopping) {
		fd_set read_fds;
		int max_fd = signal_pipe[0];
		int ready;

		FD_ZERO(&read_fds);
		FD_SET(server_fd, &read_fds);
		FD_SET(signal_pipe[0], &read_fds);
		if (server_fd > max_fd)
			max_fd = server_fd;
		if (client_fd != -1) {
			FD_SET(client_fd, &read_fds);
			if (client_fd > max_fd)
				max_fd = client_fd;
		}

		ready = pselect(max_fd + 1, &read_fds, NULL, NULL, NULL, &original_mask);
		if (ready == -1) {
			if (errno == EINTR)
				continue;
			perror("pselect");
			break;
		}

		if (FD_ISSET(signal_pipe[0], &read_fds)) {
			drain_signal_pipe();
			if (was_sighup) {
				printf("получен SIGHUP: сервер продолжает работу\n");
				was_sighup = 0;
			}
		}

		if (FD_ISSET(server_fd, &read_fds)) {
			char peer[64];
			int new_fd = accept(server_fd, NULL, NULL);

			if (new_fd == -1) {
				if (errno != EINTR)
					perror("accept");
			} else {
				connections++;
				peer_name(new_fd, peer, sizeof(peer));
				if (client_fd == -1) {
					client_fd = new_fd;
					printf("новое подключение %s: оставлено открытым (fd=%d)\n",
					       peer, client_fd);
				} else {
					printf("новое подключение %s: отклонено, уже открыт fd=%d\n",
					       peer, client_fd);
					close(new_fd);
				}
			}
		}

		if (client_fd != -1 && FD_ISSET(client_fd, &read_fds)) {
			char buffer[BUFFER_SIZE];
			ssize_t received = recv(client_fd, buffer, sizeof(buffer), 0);

			if (received > 0) {
				total_bytes += (unsigned long long)received;
				printf("получено %zd байт (всего %llu)\n", received,
				       total_bytes);
			} else if (received == 0) {
				printf("соединение fd=%d закрыто клиентом\n", client_fd);
				close(client_fd);
				client_fd = -1;
			} else if (errno != EINTR) {
				perror("recv");
				close(client_fd);
				client_fd = -1;
			}
		}
	}

	if (client_fd != -1)
		close(client_fd);
	close(server_fd);
	close(signal_pipe[0]);
	close(signal_pipe[1]);
	sigprocmask(SIG_SETMASK, &original_mask, NULL);

	printf("завершение: подключений принято %lu, байт получено %llu\n", connections,
	       total_bytes);
	return EXIT_SUCCESS;
}
