/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SLIRP4NETNS_UNIX_SOCKET_H
#define SLIRP4NETNS_UNIX_SOCKET_H

#include <sys/un.h>

/* Directory and inode descriptors are owned only outside the sandbox.
 * The inode descriptor prevents reuse of an unlinked inode while tracked. */
struct unix_socket_owner {
    int dirfd;
    int inodefd;
    char name[sizeof(((struct sockaddr_un *)0)->sun_path)];
};

#define UNIX_SOCKET_OWNER_INIT { .dirfd = -1, .inodefd = -1 }

/* No existing pathname is ever removed on bind. NULL owner means no
 * filesystem capability is retained (required when entering the sandbox). */
int unix_socket_bindlisten(const char *path, int type,
                           struct unix_socket_owner *owner);
void unix_socket_cleanup(struct unix_socket_owner *owner);

#endif
