/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "unix_socket.h"

static bool same_inode(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

/* Do not unlink in a directory in which an unrelated user may replace
 * entries. A sticky directory owned by us or root is also acceptable.
 * This is not a defense against a concurrent process of the same UID. */
static bool trusted_directory(const struct stat *st)
{
    return S_ISDIR(st->st_mode) &&
           (st->st_uid == geteuid() || st->st_uid == 0) &&
           (!(st->st_mode & (S_IWGRP | S_IWOTH)) || (st->st_mode & S_ISVTX));
}

static void owner_close(struct unix_socket_owner *owner)
{
    if (owner == NULL)
        return;
    if (owner->inodefd >= 0)
        close(owner->inodefd);
    if (owner->dirfd >= 0)
        close(owner->dirfd);
    owner->inodefd = -1;
    owner->dirfd = -1;
}

void unix_socket_cleanup(struct unix_socket_owner *owner)
{
    struct stat dir, owned, current;
    int saved = errno;
    if (owner != NULL && owner->dirfd >= 0 && owner->inodefd >= 0 &&
        fstat(owner->dirfd, &dir) == 0 && trusted_directory(&dir) &&
        fstat(owner->inodefd, &owned) == 0 && S_ISSOCK(owned.st_mode) &&
        fstatat(owner->dirfd, owner->name, &current, AT_SYMLINK_NOFOLLOW) ==
            0 &&
        S_ISSOCK(current.st_mode) && same_inode(&owned, &current)) {
        /* No atomic compare-and-unlink syscall exists. The directory
         * ownership requirement excludes unrelated users; operators must
         * not race this cleanup with another process of the same UID. */
        unlinkat(owner->dirfd, owner->name, 0);
    }
    owner_close(owner);
    errno = saved;
}

int unix_socket_bindlisten(const char *path, int type,
                           struct unix_socket_owner *owner)
{
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    char parent[sizeof(addr.sun_path)];
    struct stat dir, actual, owned, named;
    const char *name;
    size_t path_len;
    int fd = -1, saved;
    if (path == NULL || path[0] == '\0') {
        errno = EINVAL;
        return -1;
    }
    path_len = strlen(path);
    if (path_len >= sizeof(addr.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (owner != NULL) {
        name = strrchr(path, '/');
        if (name == NULL) {
            strcpy(parent, ".");
            name = path;
        } else {
            size_t len = name == path ? 1 : (size_t)(name - path);
            memcpy(parent, path, len);
            parent[len] = '\0';
            name++;
        }
        if (*name == '\0' || strcmp(name, ".") == 0 ||
            strcmp(name, "..") == 0) {
            errno = EINVAL;
            return -1;
        }
        owner->dirfd = open(parent, O_PATH | O_DIRECTORY | O_CLOEXEC);
        if (owner->dirfd < 0)
            goto fail;
        if (fstat(owner->dirfd, &dir) < 0)
            goto fail;
        if (!trusted_directory(&dir)) {
            errno = EACCES;
            goto fail;
        }
        memcpy(owner->name, name, path_len - (size_t)(name - path) + 1);
        if (fstatat(owner->dirfd, owner->name, &named, AT_SYMLINK_NOFOLLOW) ==
            0) {
            errno = EADDRINUSE;
            goto fail;
        }
        if (errno != ENOENT)
            goto fail;
    }
    fd = socket(AF_UNIX, type, 0);
    if (fd < 0)
        goto fail;
    memcpy(addr.sun_path, path, path_len + 1);
    /* bind itself refuses every existing pathname, including stale sockets. */
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
        goto fail;
    if (owner != NULL) {
        int inodefd;
        /* If the parent path moved or the socket cannot be proven to be
         * the named socket in that directory, leave it alone on failure. */
        if (stat(parent, &actual) < 0 || !same_inode(&dir, &actual)) {
            errno = EAGAIN;
            goto fail;
        }
        inodefd =
            openat(owner->dirfd, owner->name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
        if (inodefd < 0)
            goto fail;
        if (fstat(inodefd, &owned) < 0 || !S_ISSOCK(owned.st_mode) ||
            owned.st_uid != geteuid() || lstat(path, &named) < 0 ||
            !same_inode(&owned, &named)) {
            close(inodefd);
            errno = EAGAIN;
            goto fail;
        }
        owner->inodefd = inodefd;
    }
    if (listen(fd, 0) < 0)
        goto fail;
    return fd;
fail:
    saved = errno;
    if (fd >= 0)
        close(fd);
    unix_socket_cleanup(owner);
    errno = saved;
    return -1;
}
