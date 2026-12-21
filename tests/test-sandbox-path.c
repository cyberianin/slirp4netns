/* SPDX-License-Identifier: GPL-2.0-or-later */
#define syscall test_syscall
#define realpath test_realpath
#define fopen test_fopen
#define mount test_mount
#include "../sandbox.c"
#undef syscall
#undef realpath
#undef fopen
#undef mount
#include <assert.h>

static int syscall_error;
static int mount_calls;
static unsigned long child_flags;
static const char *mountinfo;

long test_syscall(long number, ...)
{
    (void)number;
    errno = syscall_error;
    return -1;
}

char *test_realpath(const char *path, char *resolved)
{
    (void)resolved;
    if (strcmp(path, "/target") == 0)
        return strdup(path);
    errno = ENOENT;
    return NULL;
}

FILE *test_fopen(const char *path, const char *mode)
{
    FILE *file;
    assert(strcmp(path, "/proc/self/mountinfo") == 0);
    assert(strcmp(mode, "re") == 0);
    file = tmpfile();
    assert(file && fputs(mountinfo, file) >= 0);
    rewind(file);
    return file;
}

int test_mount(const char *source, const char *target, const char *filesystem,
               unsigned long flags, const void *data)
{
    (void)source;
    (void)filesystem;
    (void)data;
    mount_calls++;
    if (strcmp(target, "/target/sub") == 0)
        child_flags = flags;
    return 0;
}

int main(void)
{
    assert(path_in_directory("/etc", "/etc"));
    assert(path_in_directory("/etc/resolv.conf", "/etc"));
    assert(path_in_directory("/run/resolv.conf", "/run"));
    assert(!path_in_directory("/etc-backup/resolv.conf", "/etc"));
    assert(!path_in_directory("/run2/resolv.conf", "/run"));
    assert(!path_in_directory("/etc", "/run"));
    mountinfo = "1 0 0:1 / /target rw - tmpfs tmpfs rw\n"
                "2 1 0:2 / /target rw - tmpfs tmpfs rw\n";
    assert(make_mount_readonly_legacy("/target") == -1);
    assert(errno == EBUSY && mount_calls == 0);
    mountinfo = "1 0 0:1 / /target rw - tmpfs tmpfs rw\n"
                "2 1 0:2 / /target/sub rw,nosuid,nodev,noexec - tmpfs tmpfs rw\n";
    assert(make_mount_readonly_legacy("/target") == 0);
    assert(mount_calls == 2);
    assert((child_flags & (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC)) ==
           (MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC));
    mountinfo = "1 0 0:1 / /target ro - tmpfs tmpfs rw\n"
                "2 1 0:2 / /target/sub rw - tmpfs tmpfs rw\n";
    assert(verify_mount_readonly("/target") == -1 && errno == EROFS);
    mountinfo = "1 0 0:1 / /target ro - tmpfs tmpfs rw\n"
                "2 1 0:2 / /target/sub ro - tmpfs tmpfs rw\n";
    assert(verify_mount_readonly("/target") == 0);
#ifdef __NR_mount_setattr
    syscall_error = EPERM;
    assert(make_mount_readonly_recursive("/nonexistent-sandbox-test") == -1);
    assert(errno == EPERM);
    syscall_error = EINVAL;
    assert(make_mount_readonly_recursive("/nonexistent-sandbox-test") == -1);
    assert(errno == EINVAL);
    syscall_error = ENOSYS;
    assert(make_mount_readonly_recursive("/nonexistent-sandbox-test") == -1);
    assert(errno == ENOENT);
#endif
    return 0;
}
