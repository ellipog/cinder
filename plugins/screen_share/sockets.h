#ifndef CINDER_SHARE_SOCKETS_H
#define CINDER_SHARE_SOCKETS_H

#include <stddef.h>
#include <stdint.h>

/* A listening socket at `path`, which must not exist yet. -1 on failure. */
int cinder_share_listen(const char *path);

/* Waits for a connection from this process, and refuses any other's. */
int cinder_share_accept(int fd);

int cinder_share_connect(const char *path, int abstract);

/* Reads what is waiting, with up to `max` descriptors that came along. 0 at
 * the connection's end and -1 on an error. */
int64_t cinder_share_recv(int fd, void *buf, size_t n, int32_t *fds, int32_t max, int32_t *got);

/* Writes all of `buf`, with the descriptors alongside its first byte. */
int cinder_share_send(int fd, const void *buf, size_t n, const int32_t *fds, int32_t count);

/* Waits up to `ms` (-1 for ever) for any of up to 64 descriptors to be
 * readable or closed, and says which are. */
int cinder_share_poll(const int32_t *fds, int32_t *ready, int32_t n, int32_t ms);

void cinder_share_close(int fd);

/* A connection to PipeWire's socket, for the engine to use as the portal's. */
int cinder_share_pipewire(void);

/* Where the library loaded at `base` keeps the `n` bytes of `text` in its
 * constants or code, or 0 (find.c). */
uint64_t cinder_share_find(uint64_t base, const char *text, size_t n);

/* The source the engine is about to open: kind 0 is a monitor, 1 a window.
 * It's taken once for each open, within 15 seconds, and -1 takes it back.
 * cinder_share_picked gives -1 when there is none. */
void cinder_share_pick(int32_t kind, uint64_t id);
int32_t cinder_share_picked(uint64_t *id);

#endif
