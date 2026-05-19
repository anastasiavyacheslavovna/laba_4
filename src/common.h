#ifndef LABA4_COMMON_H
#define LABA4_COMMON_H

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define MAX_SOCKET_PATH 107
#define MAX_LINE_LEN 10
#define IO_BUF_SIZE 4096

static inline void die(const char *message) {
    perror(message);
    exit(EXIT_FAILURE);
}

static inline void die_msg(const char *message) {
    fprintf(stderr, "%s\n", message);
    exit(EXIT_FAILURE);
}

static inline void chomp(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) {
        s[--n] = '\0';
    }
}

static inline void read_socket_path(const char *config_path, char *socket_path, size_t size) {
    FILE *f = fopen(config_path, "r");
    if (f == NULL) {
        die(config_path);
    }

    if (fgets(socket_path, (int)size, f) == NULL) {
        fclose(f);
        die_msg("config is empty");
    }
    fclose(f);

    chomp(socket_path);
    if (socket_path[0] == '\0') {
        die_msg("socket path in config is empty");
    }
    if (strlen(socket_path) > MAX_SOCKET_PATH) {
        die_msg("socket path is too long for UNIX domain socket");
    }
}

static inline void fill_unix_addr(struct sockaddr_un *addr, const char *socket_path) {
    size_t len = strlen(socket_path);
    if (len >= sizeof(addr->sun_path)) {
        die_msg("socket path is too long for UNIX domain socket");
    }

    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    memcpy(addr->sun_path, socket_path, len + 1);
}

static inline int connect_to_server(const char *config_path) {
    char socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    read_socket_path(config_path, socket_path, sizeof(socket_path));

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        die("socket");
    }

    struct sockaddr_un addr;
    fill_unix_addr(&addr, socket_path);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        die("connect");
    }

    return fd;
}

static inline int write_all(int fd, const char *buf, size_t len) {
    size_t written = 0;
    while (written < len) {
        ssize_t n = write(fd, buf + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        written += (size_t)n;
    }
    return 0;
}

static inline int read_line_fd(int fd, char *buf, size_t size) {
    size_t used = 0;
    while (used + 1 < size) {
        char c;
        ssize_t n = read(fd, &c, 1);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            if (used == 0) {
                return 0;
            }
            break;
        }
        buf[used++] = c;
        if (c == '\n') {
            break;
        }
    }
    buf[used] = '\0';
    return (int)used;
}

static inline long parse_number_line(const char *line, int *ok) {
    char tmp[64];
    size_t n = strlen(line);
    if (n >= sizeof(tmp)) {
        *ok = 0;
        return 0;
    }
    memcpy(tmp, line, n + 1);
    chomp(tmp);

    if (tmp[0] == '\0' || strlen(tmp) > MAX_LINE_LEN) {
        *ok = 0;
        return 0;
    }

    char *end = NULL;
    errno = 0;
    long value = strtol(tmp, &end, 10);
    if (errno != 0 || end == tmp) {
        *ok = 0;
        return 0;
    }
    while (*end != '\0') {
        if (!isspace((unsigned char)*end)) {
            *ok = 0;
            return 0;
        }
        end++;
    }

    *ok = 1;
    return value;
}

#endif
