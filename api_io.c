/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "api_io.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

/* The API remains synchronous, but a client cannot extend this deadline
 * by sending a slow stream of fragments. Read and write get one budget each. */
#define API_IO_TIMEOUT_MS 1000

static int64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return -1;
    }
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Return 1 when ready (including HUP/error so recv/send sees its result),
 * 0 on deadline, -1 on I/O failure. EINTR never resets the deadline. */
static int wait_io(int fd, short events, int64_t deadline)
{
    struct pollfd pfd = { .fd = fd, .events = events, .revents = 0 };
    while (1) {
        int64_t now = monotonic_ms();
        if (now < 0) {
            return -1;
        }
        if (now >= deadline) {
            errno = ETIMEDOUT;
            return 0;
        }
        int rc = poll(&pfd, 1, (int)(deadline - now));
        if (rc < 0 && errno == EINTR) {
            continue;
        }
        if (rc <= 0) {
            if (rc == 0) {
                errno = ETIMEDOUT;
            }
            return rc;
        }
        if (pfd.revents & POLLNVAL) {
            errno = EBADF;
            return -1;
        }
        /* Check the same absolute deadline after a wakeup too. */
        now = monotonic_ms();
        if (now < 0) {
            return -1;
        }
        if (now >= deadline) {
            errno = ETIMEDOUT;
            return 0;
        }
        /* The caller uses MSG_DONTWAIT; a readiness race cannot block. */
        return 1;
    }
}

enum api_read_result api_read_request(int fd, uint8_t *buf, size_t capacity)
{
    size_t used = 0;
    int64_t now = monotonic_ms();
    if (now < 0) {
        return API_READ_ERROR;
    }
    if (capacity < 2) {
        errno = EINVAL;
        return API_READ_ERROR;
    }
    int64_t deadline = now + API_IO_TIMEOUT_MS;
    while (1) {
        int ready = wait_io(fd, POLLIN, deadline);
        if (ready <= 0) {
            return ready == 0 ? API_READ_TIMEOUT : API_READ_ERROR;
        }
        ssize_t len = recv(fd, buf + used, capacity - used, MSG_DONTWAIT);
        if (len < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            return API_READ_ERROR;
        }
        if (len == 0) {
            /* Reject embedded NUL rather than passing only a prefix to JSON. */
            if (memchr(buf, '\0', used) != NULL) {
                return API_READ_INVALID;
            }
            buf[used] = '\0';
            return API_READ_OK;
        }
        used += (size_t)len;
        if (used == capacity) {
            return API_READ_TOO_LARGE;
        }
    }
}

int api_write_response(int fd, const char *buf, size_t len)
{
    size_t written = 0;
    int64_t now = monotonic_ms();
    if (now < 0) {
        return -1;
    }
    if (len > INT_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    int64_t deadline = now + API_IO_TIMEOUT_MS;
    while (written < len) {
        if (wait_io(fd, POLLOUT, deadline) <= 0) {
            return -1;
        }
        ssize_t sent =
            send(fd, buf + written, len - written, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            return -1;
        }
        if (sent == 0) {
            errno = EPIPE;
            return -1;
        }
        written += (size_t)sent;
    }
    return (int)written;
}
