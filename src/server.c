#include "common.h"

#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/time.h>

#define INITIAL_CLIENTS 128

struct client {
    int fd;
    char inbuf[IO_BUF_SIZE];
    size_t in_used;
};

static volatile sig_atomic_t stop_requested = 0;
static char socket_path_global[sizeof(((struct sockaddr_un *)0)->sun_path)];

static void usage(const char *prog) {
    fprintf(stderr, "Usage: %s [-c config] [-l server.log]\n", prog);
}

static void on_signal(int signo) {
    (void)signo;
    stop_requested = 1;
}

static double now_seconds(void) {
    struct timeval tv;
    if (gettimeofday(&tv, NULL) < 0) {
        die("gettimeofday");
    }
    return (double)tv.tv_sec + (double)tv.tv_usec / 1000000.0;
}

static void log_printf(FILE *log, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(log, fmt, ap);
    va_end(ap);
    fflush(log);
}

static int set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static int create_server_socket(const char *config_path) {
    read_socket_path(config_path, socket_path_global, sizeof(socket_path_global));

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        die("socket");
    }

    if (set_nonblock(fd) < 0) {
        close(fd);
        die("fcntl");
    }

    struct sockaddr_un addr;
    fill_unix_addr(&addr, socket_path_global);

    unlink(socket_path_global);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        die("bind");
    }

    if (listen(fd, SOMAXCONN) < 0) {
        close(fd);
        unlink(socket_path_global);
        die("listen");
    }

    return fd;
}

static void remove_client(struct client *clients, size_t *count, size_t index, FILE *log) {
    log_printf(log, "DISCONNECT t=%.6f fd=%d\n", now_seconds(), clients[index].fd);
    close(clients[index].fd);
    if (index + 1 < *count) {
        clients[index] = clients[*count - 1];
    }
    (*count)--;
}

static void ensure_client_capacity(struct client **clients, size_t *capacity, size_t needed) {
    if (needed <= *capacity) {
        return;
    }

    size_t new_capacity = *capacity * 2;
    while (new_capacity < needed) {
        new_capacity *= 2;
    }

    struct client *new_clients = realloc(*clients, new_capacity * sizeof(**clients));
    if (new_clients == NULL) {
        die("realloc");
    }
    *clients = new_clients;
    *capacity = new_capacity;
}

static void accept_clients(int listen_fd, struct client **clients, size_t *count,
                           size_t *capacity, FILE *log) {
    for (;;) {
        int fd = accept(listen_fd, NULL, NULL);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return;
            }
            if (errno == EINTR) {
                continue;
            }
            die("accept");
        }

        if (set_nonblock(fd) < 0) {
            close(fd);
            die("fcntl");
        }

        ensure_client_capacity(clients, capacity, *count + 1);
        (*clients)[*count].fd = fd;
        (*clients)[*count].in_used = 0;
        (*count)++;

        log_printf(log, "CONNECT t=%.6f fd=%d brk=%p\n", now_seconds(), fd, sbrk(0));
    }
}

static int send_response(int fd, int64_t state) {
    char out[64];
    int len = snprintf(out, sizeof(out), "%lld\n", (long long)state);
    if (len < 0 || (size_t)len >= sizeof(out)) {
        return -1;
    }
    return write_all(fd, out, (size_t)len);
}

static int process_line(struct client *client, char *line, int64_t *state, FILE *log) {
    char original[IO_BUF_SIZE + 1];
    strncpy(original, line, sizeof(original) - 1);
    original[sizeof(original) - 1] = '\0';
    chomp(original);

    int ok = 0;
    long value = parse_number_line(line, &ok);
    if (!ok) {
        log_printf(log, "BAD t=%.6f fd=%d line=\"%s\"\n", now_seconds(), client->fd, original);
        return -1;
    }

    *state += value;
    log_printf(log, "REQ t=%.6f fd=%d line=\"%s\"\n", now_seconds(), client->fd, original);

    if (send_response(client->fd, *state) < 0) {
        return -1;
    }

    log_printf(log, "RSP t=%.6f fd=%d response=%lld\n",
               now_seconds(), client->fd, (long long)*state);
    return 0;
}

static int process_buffer(struct client *client, int64_t *state, FILE *log) {
    size_t start = 0;

    for (size_t i = 0; i < client->in_used; i++) {
        if (client->inbuf[i] != '\n') {
            continue;
        }

        size_t len = i - start + 1;
        char line[IO_BUF_SIZE + 1];
        memcpy(line, client->inbuf + start, len);
        line[len] = '\0';

        if (process_line(client, line, state, log) < 0) {
            return -1;
        }

        start = i + 1;
    }

    if (start > 0) {
        memmove(client->inbuf, client->inbuf + start, client->in_used - start);
        client->in_used -= start;
    }

    if (client->in_used >= IO_BUF_SIZE) {
        log_printf(log, "BAD t=%.6f fd=%d reason=input_line_too_long\n",
                   now_seconds(), client->fd);
        return -1;
    }

    return 0;
}

static int read_from_client(struct client *client, int64_t *state, FILE *log) {
    for (;;) {
        if (client->in_used >= sizeof(client->inbuf)) {
            return -1;
        }

        ssize_t n = read(client->fd, client->inbuf + client->in_used,
                         sizeof(client->inbuf) - client->in_used);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return process_buffer(client, state, log);
            }
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }

        client->in_used += (size_t)n;
        if (process_buffer(client, state, log) < 0) {
            return -1;
        }
    }
}

int main(int argc, char **argv) {
    const char *config_path = "config";
    const char *log_path = "server.log";
    int opt;

    while ((opt = getopt(argc, argv, "c:l:h")) != -1) {
        switch (opt) {
            case 'c':
                config_path = optarg;
                break;
            case 'l':
                log_path = optarg;
                break;
            case 'h':
                usage(argv[0]);
                return EXIT_SUCCESS;
            default:
                usage(argv[0]);
                return EXIT_FAILURE;
        }
    }

    FILE *log = fopen(log_path, "a");
    if (log == NULL) {
        die(log_path);
    }
    setvbuf(log, NULL, _IOLBF, 0);

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    int listen_fd = create_server_socket(config_path);
    log_printf(log, "START t=%.6f socket=%s\n", now_seconds(), socket_path_global);

    size_t capacity = INITIAL_CLIENTS;
    size_t count = 0;
    struct client *clients = calloc(capacity, sizeof(*clients));
    if (clients == NULL) {
        die("calloc");
    }

    int64_t state = 0;

    while (!stop_requested) {
        struct pollfd *fds = calloc(count + 1, sizeof(*fds));
        if (fds == NULL) {
            die("calloc");
        }

        fds[0].fd = listen_fd;
        fds[0].events = POLLIN;
        for (size_t i = 0; i < count; i++) {
            fds[i + 1].fd = clients[i].fd;
            fds[i + 1].events = POLLIN;
        }

        int ready = poll(fds, count + 1, 1000);
        if (ready < 0) {
            free(fds);
            if (errno == EINTR) {
                continue;
            }
            die("poll");
        }
        if (ready == 0) {
            free(fds);
            continue;
        }

        for (size_t i = 0; i < count;) {
            short revents = fds[i + 1].revents;
            if (revents & (POLLERR | POLLHUP | POLLNVAL)) {
                remove_client(clients, &count, i, log);
                i++;
                continue;
            }
            if (revents & POLLIN) {
                if (read_from_client(&clients[i], &state, log) < 0) {
                    remove_client(clients, &count, i, log);
                    i++;
                    continue;
                }
            }
            i++;
        }

        if (fds[0].revents & POLLIN) {
            accept_clients(listen_fd, &clients, &count, &capacity, log);
        }

        free(fds);
    }

    for (size_t i = 0; i < count; i++) {
        close(clients[i].fd);
    }
    free(clients);
    close(listen_fd);
    unlink(socket_path_global);
    log_printf(log, "STOP t=%.6f state=%lld\n", now_seconds(), (long long)state);
    fclose(log);
    return EXIT_SUCCESS;
}
