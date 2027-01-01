/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "unix_socket.h"

static void assert_regular(const char *path)
{
    char bytes[8] = { 0 };
    struct stat st;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    assert(fd >= 0);
    assert(fstat(fd, &st) == 0 && S_ISREG(st.st_mode));
    assert(read(fd, bytes, sizeof(bytes)) == 4);
    assert(memcmp(bytes, "keep", 4) == 0);
    assert(close(fd) == 0);
}

int main(void)
{
    char dir[] = "/tmp/slirp4netns-unix.XXXXXX";
    char path[128], longpath[256], linkpath[128];
    struct unix_socket_owner first = UNIX_SOCKET_OWNER_INIT;
    struct unix_socket_owner second = UNIX_SOCKET_OWNER_INIT;
    struct stat st, replacement;
    int fd, fd2, client, accepted;
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    assert(mkdtemp(dir) != NULL);
    assert(snprintf(path, sizeof(path), "%s/socket", dir) > 0);
    assert(snprintf(linkpath, sizeof(linkpath), "%s/link", dir) > 0);
    assert(snprintf(longpath, sizeof(longpath), "%s/%0100d", dir, 0) > 0);
    assert(strlen(longpath) >= sizeof(addr.sun_path));

    fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(fd >= 0 && write(fd, "keep", 4) == 4 && close(fd) == 0);
    assert(unix_socket_bindlisten(path, SOCK_STREAM, &first) < 0);
    assert_regular(path);
    assert(unix_socket_bindlisten(path, SOCK_SEQPACKET, &first) < 0);
    assert_regular(path);
    assert(unix_socket_bindlisten(path, SOCK_STREAM, NULL) < 0);
    assert_regular(path);

    assert(symlink(path, linkpath) == 0);
    assert(unix_socket_bindlisten(linkpath, SOCK_STREAM, &first) < 0);
    assert(lstat(linkpath, &st) == 0 && S_ISLNK(st.st_mode));
    assert_regular(path);
    assert(unlink(linkpath) == 0);

    fd = open(longpath, O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(fd >= 0 && write(fd, "keep", 4) == 4 && close(fd) == 0);
    assert(unix_socket_bindlisten(longpath, SOCK_STREAM, &first) < 0);
    assert(errno == ENAMETOOLONG);
    assert_regular(longpath);
    assert(unlink(longpath) == 0);
    assert(unlink(path) == 0);

    fd = unix_socket_bindlisten(path, SOCK_STREAM, &first);
    assert(fd >= 0);
    assert(lstat(path, &st) == 0 && S_ISSOCK(st.st_mode));
    assert(unix_socket_bindlisten(path, SOCK_STREAM, &second) < 0);
    assert(second.dirfd == -1 && second.inodefd == -1);
    assert(lstat(path, &replacement) == 0 && replacement.st_ino == st.st_ino);
    strcpy(addr.sun_path, path);
    client = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(client >= 0);
    assert(connect(client, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    accepted = accept(fd, NULL, NULL);
    assert(accepted >= 0);
    assert(close(accepted) == 0 && close(client) == 0);

    /* A replacement is made only inside our disposable test directory.
     * Cleanup cannot remove a different inode, even while the old socket
     * is still alive. The same applies to a sibling's BESS listener. */
    assert(unlink(path) == 0);
    fd2 = unix_socket_bindlisten(path, SOCK_SEQPACKET, &second);
    assert(fd2 >= 0);
    assert(lstat(path, &replacement) == 0 && S_ISSOCK(replacement.st_mode));
    assert(close(fd) == 0);
    unix_socket_cleanup(&first);
    assert(first.dirfd == -1 && first.inodefd == -1);
    assert(lstat(path, &st) == 0 && st.st_dev == replacement.st_dev &&
           st.st_ino == replacement.st_ino);
    assert(close(fd2) == 0);
    unix_socket_cleanup(&second);
    assert(lstat(path, &st) < 0 && errno == ENOENT);

    /* No directory or file capability is acquired in the sandbox route.
     * It leaves the socket for explicit operator cleanup, never replaces it. */
    fd = unix_socket_bindlisten(path, SOCK_STREAM, NULL);
    assert(fd >= 0 && close(fd) == 0);
    assert(unix_socket_bindlisten(path, SOCK_STREAM, &first) < 0);
    assert(lstat(path, &st) == 0 && S_ISSOCK(st.st_mode));
    assert(unlink(path) == 0);

    assert(chmod(dir, 0777) == 0);
    assert(unix_socket_bindlisten(path, SOCK_STREAM, &first) < 0 &&
           errno == EACCES);
    assert(lstat(path, &st) < 0 && errno == ENOENT);
    assert(chmod(dir, 0700) == 0);
    assert(rmdir(dir) == 0);
    return 0;
}
