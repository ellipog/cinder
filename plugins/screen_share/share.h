/*
 * What the plugin's Calx calls. Everything here can be called from any
 * thread. What waits says how long, so keep it off Discord's main thread.
 */

#ifndef CINDER_SHARE_H
#define CINDER_SHARE_H

#include <stddef.h>
#include <stdint.h>

struct cinder_share;

/*
 * Starts capturing the window at `address`, or the monitor called `monitor`
 * when that isn't NULL, into a PipeWire stream of its own. Waits up to three
 * seconds for the stream's node. NULL when it can't, with the reason in
 * `why`.
 *
 * dma = 0 keeps the frames in shared memory.
 */
struct cinder_share *cinder_share_start(uint64_t address, const char *monitor, int fps, int cursor, int dma, char *why, size_t len);

/* Whether sources can be captured here. 0 with a reason in `why` when the
 * compositor lacks a protocol or PipeWire's library is missing. The plugin
 * asks once at start, on the main thread: it waits for the compositor's
 * answers, two seconds at most. */
int cinder_share_supported(char *why, size_t len);

/* The stream's node id, and the size its frames have now. */
uint32_t cinder_share_node(struct cinder_share *s);
void cinder_share_size(struct cinder_share *s, uint32_t *w, uint32_t *h);

/* A descriptor that polls readable once the source has gone away. It belongs
 * to the share. */
int cinder_share_ended_fd(struct cinder_share *s);

/* Stops capturing and returns at once. The share frees itself once nobody
 * views its stream any more, so nothing may use it or its descriptor after
 * this. */
void cinder_share_stop(struct cinder_share *s);

/* A still picture of a source, no larger than asked for. */
struct cinder_shot {
    uint64_t address;
    const char *monitor;
    uint32_t w, h;
    uint8_t *pixels; /* w * h * 4 bytes, R G B A. free() it. NULL when there is none. */
};

/*
 * Fills in as many of the shots as arrive within `timeout_ms`, each scaled
 * down to fit max_w by max_h. Returns how many did, or -1 with a reason.
 */
int cinder_share_shots(struct cinder_shot *shots, size_t n, uint32_t max_w, uint32_t max_h, int timeout_ms, char *why, size_t len);

/* The SVG at `path` drawn `size` by `size`, as size * size * 4 bytes R G B A.
 * free() it. NULL when it can't be drawn. */
uint8_t *cinder_share_svg(const char *path, uint32_t size);

/* Guards the apps found so far (apps.calx). */
void cinder_share_apps_lock(void);
void cinder_share_apps_unlock(void);

#endif
