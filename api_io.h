/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SLIRP4NETNS_API_IO_H
#define SLIRP4NETNS_API_IO_H

#include <stddef.h>
#include <stdint.h>

enum api_read_result {
    API_READ_OK,
    API_READ_TOO_LARGE,
    API_READ_TIMEOUT,
    API_READ_INVALID,
    API_READ_ERROR
};

/* One EOF-terminated message, capacity includes the terminating NUL. */
enum api_read_result api_read_request(int fd, uint8_t *buf, size_t capacity);

/* Complete response or -1; uses a separate absolute I/O deadline. */
int api_write_response(int fd, const char *buf, size_t len);

#endif
