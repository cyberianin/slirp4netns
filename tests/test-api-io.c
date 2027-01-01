/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "api_io.h"

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(condition)                                              \
    do {                                                              \
        if (!(condition)) {                                           \
            fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, \
                    #condition);                                      \
            exit(1);                                                  \
        }                                                             \
    } while (0)

static void pair(int fd[2])
{
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
}

static void reap(pid_t pid)
{
    int status;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static int64_t now_ms(void)
{
    struct timespec ts;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void elapsed_bounded(int64_t start)
{
    int64_t elapsed = now_ms() - start;
    /* Deadline is 1 s; allow scheduler noise, never an indefinite wait. */
    CHECK(elapsed >= 800 && elapsed < 4000);
}

static volatile sig_atomic_t signal_seen;
static void handle_alarm(int sig)
{
    (void)sig;
    signal_seen = 1;
}

static void fragmented_and_eintr(void)
{
    int fd[2];
    uint8_t buf[4096];
    struct sigaction action = { .sa_handler = handle_alarm };
    struct itimerval timer = { .it_value = { .tv_usec = 20000 } };
    CHECK(sigemptyset(&action.sa_mask) == 0);
    CHECK(sigaction(SIGALRM, &action, NULL) == 0);
    pair(fd);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        close(fd[0]);
        CHECK(write(fd[1], "{\"execute\":", 11) == 11);
        usleep(100000);
        CHECK(write(fd[1], "\"list_hostfwd\"}", 15) == 15);
        CHECK(shutdown(fd[1], SHUT_WR) == 0);
        close(fd[1]);
        _exit(0);
    }
    close(fd[1]);
    CHECK(setitimer(ITIMER_REAL, &timer, NULL) == 0);
    CHECK(api_read_request(fd[0], buf, sizeof(buf)) == API_READ_OK);
    CHECK(signal_seen);
    CHECK(strcmp((const char *)buf, "{\"execute\":\"list_hostfwd\"}") == 0);
    close(fd[0]);
    reap(pid);
}

static void exact_bounds(void)
{
    int fd[2];
    uint8_t buf[4096], input[4096];
    memset(input, ' ', sizeof(input));
    input[0] = '{';
    input[1] = '}';
    for (size_t len = 4095; len <= 4096; ++len) {
        pair(fd);
        CHECK(write(fd[1], input, len) == (ssize_t)len);
        CHECK(shutdown(fd[1], SHUT_WR) == 0);
        enum api_read_result result = api_read_request(fd[0], buf, sizeof(buf));
        if (len == 4095) {
            CHECK(result == API_READ_OK);
            CHECK(memcmp(buf, input, len) == 0 && buf[len] == '\0');
        } else {
            CHECK(result == API_READ_TOO_LARGE);
        }
        close(fd[0]);
        close(fd[1]);
    }
    pair(fd);
    CHECK(write(fd[1], "{}\0{}", 5) == 5);
    CHECK(shutdown(fd[1], SHUT_WR) == 0);
    CHECK(api_read_request(fd[0], buf, sizeof(buf)) == API_READ_INVALID);
    close(fd[0]);
    close(fd[1]);

    pair(fd);
    CHECK(shutdown(fd[1], SHUT_WR) == 0);
    CHECK(api_read_request(fd[0], buf, sizeof(buf)) == API_READ_OK);
    CHECK(buf[0] == 0);
    close(fd[0]);
    close(fd[1]);
}

static void idle_and_progress_deadlines(void)
{
    int fd[2];
    uint8_t buf[4096];
    pair(fd);
    int64_t start = now_ms();
    CHECK(api_read_request(fd[0], buf, sizeof(buf)) == API_READ_TIMEOUT);
    elapsed_bounded(start);
    close(fd[0]);
    close(fd[1]);

    pair(fd);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        close(fd[0]);
        for (int i = 0; i < 12; ++i) {
            if (send(fd[1], " ", 1, MSG_NOSIGNAL) != 1) {
                break;
            }
            usleep(150000);
        }
        close(fd[1]);
        _exit(0);
    }
    close(fd[1]);
    start = now_ms();
    CHECK(api_read_request(fd[0], buf, sizeof(buf)) == API_READ_TIMEOUT);
    elapsed_bounded(start);
    close(fd[0]);
    reap(pid);
}

static void response_complete_and_bounded(void)
{
    int fd[2];
    int sndbuf = 1024;
    char data[256 * 1024];
    memset(data, 'a', sizeof(data));
    pair(fd);
    CHECK(setsockopt(fd[0], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
          0);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        close(fd[0]);
        size_t used = 0;
        char buf[4096];
        ssize_t len;
        while ((len = read(fd[1], buf, sizeof(buf))) > 0) {
            CHECK(memcmp(buf, data, (size_t)len) == 0);
            used += (size_t)len;
        }
        CHECK(len == 0 && used == sizeof(data));
        close(fd[1]);
        _exit(0);
    }
    close(fd[1]);
    CHECK(api_write_response(fd[0], data, sizeof(data)) == (int)sizeof(data));
    CHECK(shutdown(fd[0], SHUT_WR) == 0);
    close(fd[0]);
    reap(pid);

    pair(fd);
    CHECK(setsockopt(fd[0], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) ==
          0);
    int64_t start = now_ms();
    CHECK(api_write_response(fd[0], data, sizeof(data)) == -1 &&
          errno == ETIMEDOUT);
    elapsed_bounded(start);
    close(fd[0]);
    close(fd[1]);
}

int main(void)
{
    fragmented_and_eintr();
    exact_bounds();
    idle_and_progress_deadlines();
    response_complete_and_bounded();
    return 0;
}
