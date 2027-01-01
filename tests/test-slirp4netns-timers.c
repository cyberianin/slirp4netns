/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Test the internal callbacks without a TAP, namespace or live network. */
#include "../slirp4netns.c"
#include <assert.h>

struct fixture {
    struct libslirp_data data;
    void *first;
    void *next;
    void *rearm;
    void *added;
    unsigned first_calls, next_calls, rearm_calls, added_calls;
};

static void added_cb(void *opaque)
{
    struct fixture *f = opaque;
    f->added_calls++;
    libslirp_timer_free(f->added, &f->data);
}

static void first_cb(void *opaque)
{
    struct fixture *f = opaque;
    f->first_calls++;
    libslirp_timer_free(f->first, &f->data);
    libslirp_timer_free(f->next, &f->data);
    f->added = libslirp_timer_new(added_cb, f, &f->data);
    libslirp_timer_mod(f->added, 0, &f->data);
}

static void next_cb(void *opaque)
{
    struct fixture *f = opaque;
    f->next_calls++;
}

static void rearm_cb(void *opaque)
{
    struct fixture *f = opaque;
    f->rearm_calls++;
    libslirp_timer_mod(f->rearm, INT64_MAX, &f->data);
}

int main(void)
{
    struct fixture f = { 0 };
    f.first = libslirp_timer_new(first_cb, &f, &f.data);
    f.next = libslirp_timer_new(next_cb, &f, &f.data);
    f.rearm = libslirp_timer_new(rearm_cb, &f, &f.data);
    libslirp_timer_mod(f.first, 0, &f.data);
    libslirp_timer_mod(f.next, 0, &f.data);
    libslirp_timer_mod(f.rearm, 0, &f.data);

    check_ra_timeout(&f.data);
    assert(f.first_calls == 1 && f.next_calls == 0);
    assert(f.rearm_calls == 1 && f.added_calls == 0);
    assert(g_slist_length(f.data.timers) == 2);

    check_ra_timeout(&f.data);
    assert(f.first_calls == 1 && f.next_calls == 0);
    assert(f.rearm_calls == 1 && f.added_calls == 1);
    assert(g_slist_length(f.data.timers) == 1);

    // A very distant but finite timer must not turn into an infinite wait.
    uint32_t timeout = UINT32_MAX;
    update_ra_timeout(&timeout, &f.data);
    assert(timeout == G_MAXINT);
    assert(poll_timeout_msec(UINT32_MAX) == -1);
    assert(poll_timeout_msec((uint32_t)G_MAXINT + 1) == G_MAXINT);
    assert(poll_timeout_msec(0) == 0);

    libslirp_timer_free(f.rearm, &f.data);
    assert(f.data.timers == NULL);
    timeout = UINT32_MAX;
    update_ra_timeout(&timeout, &f.data);
    assert(timeout == UINT32_MAX);
    return 0;
}
