#include "common.h"

#include <getopt.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [-c config] -i input_file -o delay_log [-d delay_seconds] [-s seed]\n",
            prog);
}

static double now_seconds(void) {
    struct timeval tv;
    if (gettimeofday(&tv, NULL) < 0) {
        die("gettimeofday");
    }
    return (double)tv.tv_sec + (double)tv.tv_usec / 1000000.0;
}

static void sleep_seconds(double seconds) {
    if (seconds <= 0.0) {
        return;
    }

    struct timespec ts;
    ts.tv_sec = (time_t)seconds;
    ts.tv_nsec = (long)((seconds - (double)ts.tv_sec) * 1000000000.0);

    while (nanosleep(&ts, &ts) < 0) {
        if (errno != EINTR) {
            die("nanosleep");
        }
    }
}

int main(int argc, char **argv) {
    const char *config_path = "config";
    const char *input_path = NULL;
    const char *delay_log_path = NULL;
    double delay_seconds = 0.0;
    unsigned int seed = (unsigned int)(time(NULL) ^ (unsigned int)getpid());
    int opt;

    while ((opt = getopt(argc, argv, "c:i:o:d:s:h")) != -1) {
        switch (opt) {
            case 'c':
                config_path = optarg;
                break;
            case 'i':
                input_path = optarg;
                break;
            case 'o':
                delay_log_path = optarg;
                break;
            case 'd':
                delay_seconds = strtod(optarg, NULL);
                if (delay_seconds < 0.0) {
                    die_msg("delay must be non-negative");
                }
                break;
            case 's':
                seed = (unsigned int)strtoul(optarg, NULL, 10);
                break;
            case 'h':
                usage(argv[0]);
                return EXIT_SUCCESS;
            default:
                usage(argv[0]);
                return EXIT_FAILURE;
        }
    }

    if (input_path == NULL || delay_log_path == NULL) {
        usage(argv[0]);
        return EXIT_FAILURE;
    }

    FILE *input = fopen(input_path, "rb");
    if (input == NULL) {
        die(input_path);
    }

    int fd = connect_to_server(config_path);
    int next_delay_after = (rand_r(&seed) % 255) + 1;
    int bytes_until_delay = next_delay_after;
    double total_delay = 0.0;
    double start = now_seconds();
    int responses = 0;
    int c;

    while ((c = fgetc(input)) != EOF) {
        char ch = (char)c;
        if (write_all(fd, &ch, 1) < 0) {
            fclose(input);
            close(fd);
            die("write");
        }

        bytes_until_delay--;
        if (bytes_until_delay == 0) {
            sleep_seconds(delay_seconds);
            total_delay += delay_seconds;
            next_delay_after = (rand_r(&seed) % 255) + 1;
            bytes_until_delay = next_delay_after;
        }

        if (ch == '\n') {
            char response[128];
            int n = read_line_fd(fd, response, sizeof(response));
            if (n < 0) {
                fclose(input);
                close(fd);
                die("read");
            }
            if (n == 0) {
                fclose(input);
                close(fd);
                die_msg("server closed connection");
            }
            responses++;
        }
    }

    if (ferror(input)) {
        fclose(input);
        close(fd);
        die("fgetc");
    }

    fclose(input);
    close(fd);

    FILE *out = fopen(delay_log_path, "w");
    if (out == NULL) {
        die(delay_log_path);
    }
    fprintf(out, "pid=%ld responses=%d total_delay=%.6f elapsed=%.6f\n",
            (long)getpid(), responses, total_delay, now_seconds() - start);
    fclose(out);

    return EXIT_SUCCESS;
}
