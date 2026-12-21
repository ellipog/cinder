/*
 * Unix sockets that carry file descriptors, for portal.calx: Calx's library
 * has no way to send or receive one. Also the source that was picked last,
 * which the media engine's threads leave here for the portal's.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "share.h"
#include "sockets.h"
#include "wl.h"

static socklen_t address(struct sockaddr_un *a, const char *path, int abstract)
{
    size_t n = strlen(path);
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
    if (n + 1 >= sizeof a->sun_path)
        return 0;
    memcpy(a->sun_path + (abstract ? 1 : 0), path, n);
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n + 1);
}

int cinder_share_listen(const char *path)
{
    struct sockaddr_un a;
    socklen_t len = address(&a, path, 0);
    int fd = len ? socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0) : -1;
    if (fd < 0)
        return -1;
    if (bind(fd, (struct sockaddr *)&a, len) < 0 || chmod(path, 0600) < 0 || listen(fd, 16) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int cinder_share_accept(int fd)
{
    for (;;) {
        int c = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
        if (c < 0) {
            if (errno == EINTR || errno == ECONNABORTED)
                continue;
            /* The process is out of descriptors or memory for now. The
             * engine's connection waits until there are some again. */
            if (errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM) {
                poll(NULL, 0, 100);
                continue;
            }
            return -1;
        }
        /* The messages go to the bus as Discord's own, so nobody else may
         * send any. */
        struct ucred who;
        socklen_t len = sizeof who;
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &who, &len) == 0 && who.pid == getpid())
            return c;
        close(c);
    }
}

int cinder_share_connect(const char *path, int abstract)
{
    struct sockaddr_un a;
    socklen_t len = address(&a, path, abstract);
    int fd = len ? socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0) : -1;
    if (fd < 0)
        return -1;
    /* An abstract name has a zero before it instead of after it, so both
     * kinds are one byte longer than the text. */
    if (connect(fd, (struct sockaddr *)&a, len) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int64_t cinder_share_recv(int fd, void *buf, size_t n, int32_t *fds, int32_t max, int32_t *got)
{
    union {
        struct cmsghdr align;
        char space[CMSG_SPACE(253 * sizeof(int))];
    } control;
    struct iovec iov = {.iov_base = buf, .iov_len = n};
    struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = control.space, .msg_controllen = sizeof control.space};
    ssize_t r;
    *got = 0;
    do
        r = recvmsg(fd, &m, MSG_CMSG_CLOEXEC);
    while (r < 0 && errno == EINTR);
    if (r < 0)
        return -1;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS)
            continue;
        size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (size_t i = 0; i < count; i++) {
            int one;
            memcpy(&one, CMSG_DATA(c) + i * sizeof(int), sizeof one);
            if (*got < max)
                fds[(*got)++] = one;
            else
                close(one);
        }
    }
    return r;
}

int cinder_share_send(int fd, const void *buf, size_t n, const int32_t *fds, int32_t count)
{
    const char *at = buf;
    union {
        struct cmsghdr align;
        char space[CMSG_SPACE(253 * sizeof(int))];
    } control;
    while (n) {
        struct iovec iov = {.iov_base = (void *)at, .iov_len = n};
        struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1};
        if (count > 0) {
            if (count > 253)
                return -1;
            memset(&control, 0, sizeof control);
            m.msg_control = control.space;
            m.msg_controllen = CMSG_SPACE((size_t)count * sizeof(int));
            struct cmsghdr *c = CMSG_FIRSTHDR(&m);
            c->cmsg_level = SOL_SOCKET;
            c->cmsg_type = SCM_RIGHTS;
            c->cmsg_len = CMSG_LEN((size_t)count * sizeof(int));
            memcpy(CMSG_DATA(c), fds, (size_t)count * sizeof(int));
        }
        ssize_t r = sendmsg(fd, &m, MSG_NOSIGNAL);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        /* The descriptors went with the first bytes. */
        count = 0;
        at += r;
        n -= (size_t)r;
    }
    return 0;
}

int cinder_share_poll(const int32_t *fds, int32_t *ready, int32_t n, int32_t ms)
{
    struct pollfd p[64];
    if (n > 64)
        n = 64;
    for (int32_t i = 0; i < n; i++)
        p[i] = (struct pollfd){.fd = fds[i], .events = POLLIN};
    int r;
    do
        r = poll(p, (nfds_t)n, ms);
    while (r < 0 && errno == EINTR);
    for (int32_t i = 0; i < n; i++)
        ready[i] = r > 0 && p[i].revents != 0;
    return r;
}

void cinder_share_close(int fd)
{
    close(fd);
}

int cinder_share_pipewire(void)
{
    const char *name = getenv("PIPEWIRE_REMOTE");
    const char *dir = getenv("PIPEWIRE_RUNTIME_DIR");
    char path[108];
    if (!name || !*name)
        name = "pipewire-0";
    if (*name == '/')
        return cinder_share_connect(name, 0);
    if (!dir || !*dir)
        dir = getenv("XDG_RUNTIME_DIR");
    if (!dir || snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path)
        return -1;
    return cinder_share_connect(path, 0);
}

/* The last pick, and how many of the engine's opens have yet to take one.
 * When two opens come before the first asks the portal, both get the source
 * that was picked last. */

static pthread_mutex_t pick_lock = PTHREAD_MUTEX_INITIALIZER;
static int pick_kind, pick_opens;
static uint64_t pick_id, pick_until;

void cinder_share_pick(int32_t kind, uint64_t id)
{
    pthread_mutex_lock(&pick_lock);
    uint64_t now = cinder_now_ns();
    pick_opens = kind < 0 ? 0 : now < pick_until ? pick_opens + 1 : 1;
    pick_kind = kind;
    pick_id = id;
    pick_until = now + 15000000000u;
    pthread_mutex_unlock(&pick_lock);
}

int32_t cinder_share_picked(uint64_t *id)
{
    pthread_mutex_lock(&pick_lock);
    int kind = -1;
    if (pick_opens > 0 && cinder_now_ns() < pick_until) {
        pick_opens--;
        kind = pick_kind;
    }
    *id = pick_id;
    pthread_mutex_unlock(&pick_lock);
    return kind;
}
