#include "common.h"

#include <getopt.h>

static void usage(const char *prog) {
    fprintf(stderr, "Usage: %s [-c config]\n", prog);
}

int main(int argc, char **argv) {
    const char *config_path = "config";
    int opt;

    while ((opt = getopt(argc, argv, "c:h")) != -1) {
        switch (opt) {
            case 'c':
                config_path = optarg;
                break;
            case 'h':
                usage(argv[0]);
                return EXIT_SUCCESS;
            default:
                usage(argv[0]);
                return EXIT_FAILURE;
        }
    }

    int fd = connect_to_server(config_path);
    char line[128];
    char response[128];

    while (fgets(line, sizeof(line), stdin) != NULL) {
        if (write_all(fd, line, strlen(line)) < 0) {
            close(fd);
            die("write");
        }

        int n = read_line_fd(fd, response, sizeof(response));
        if (n < 0) {
            close(fd);
            die("read");
        }
        if (n == 0) {
            close(fd);
            die_msg("server closed connection");
        }
        fputs(response, stdout);
        fflush(stdout);
    }

    close(fd);
    return EXIT_SUCCESS;
}
