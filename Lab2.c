#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>

#define PORT     5000
#define BACKLOG  8
#define BUF_SIZE 4096

static volatile sig_atomic_t got_sighup = 0;
static volatile sig_atomic_t got_stop   = 0;

static void signal_handler(int sig) {
    if (sig == SIGHUP)
        got_sighup = 1;
    else
        got_stop = 1;
}

static int create_listener(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        exit(EXIT_FAILURE);
    }

    int yes = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) < 0) {
        perror("setsockopt(SO_REUSEADDR)");
        exit(EXIT_FAILURE);
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(PORT);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        exit(EXIT_FAILURE);
    }
    if (listen(fd, BACKLOG) < 0) {
        perror("listen");
        exit(EXIT_FAILURE);
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("fcntl(O_NONBLOCK)");
        exit(EXIT_FAILURE);
    }
    return fd;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);

    sigset_t blocked, orig_mask;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGHUP);
    sigaddset(&blocked, SIGTERM);
    sigaddset(&blocked, SIGINT);
    if (sigprocmask(SIG_BLOCK, &blocked, &orig_mask) < 0) {
        perror("sigprocmask");
        return EXIT_FAILURE;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    int sigs[] = { SIGHUP, SIGTERM, SIGINT };
    for (size_t i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++) {
        if (sigaction(sigs[i], &sa, NULL) < 0) {
            perror("sigaction");
            return EXIT_FAILURE;
        }
    }

    int listen_fd = create_listener();
    int client_fd = -1;

    printf("Сервер запущен: порт %d, PID %d\n", PORT, (int)getpid());

    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(listen_fd, &rfds);
        int maxfd = listen_fd;
        if (client_fd >= 0) {
            FD_SET(client_fd, &rfds);
            if (client_fd > maxfd)
                maxfd = client_fd;
        }

        int ready = pselect(maxfd + 1, &rfds, NULL, NULL, NULL, &orig_mask);

        if (ready < 0 && errno != EINTR) {
            perror("pselect");
            break;
        }

        if (got_sighup) {
            got_sighup = 0;
            printf("Получен сигнал SIGHUP\n");
        }
        if (got_stop) {
            printf("Получен сигнал завершения, останавливаемся\n");
            break;
        }

        if (ready < 0)
            continue;

        if (client_fd >= 0 && FD_ISSET(client_fd, &rfds)) {
            char buf[BUF_SIZE];
            ssize_t n = read(client_fd, buf, sizeof(buf));
            if (n > 0) {
                printf("От клиента (fd=%d) получено байт: %zd\n", client_fd, n);
            } else {
                if (n == 0)
                    printf("Клиент (fd=%d) закрыл соединение\n", client_fd);
                else
                    printf("Ошибка чтения от клиента (fd=%d): %s\n",
                           client_fd, strerror(errno));
                close(client_fd);
                client_fd = -1;
            }
        }

        if (FD_ISSET(listen_fd, &rfds)) {
            int fd = accept(listen_fd, NULL, NULL);
            if (fd < 0) {
                if (errno != EAGAIN && errno != EWOULDBLOCK && errno != ECONNABORTED)
                    perror("accept");
            } else if (client_fd < 0) {
                client_fd = fd;
                printf("Новое соединение принято и оставлено (fd=%d)\n", fd);
            } else {
                printf("Новое соединение (fd=%d) отклонено: уже есть клиент (fd=%d)\n",
                       fd, client_fd);
                close(fd);
            }
        }
    }

    if (client_fd >= 0)
        close(client_fd);
    close(listen_fd);
    printf("Сервер остановлен\n");
    return EXIT_SUCCESS;
}