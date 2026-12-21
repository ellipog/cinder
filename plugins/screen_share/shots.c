/*
 * Still pictures for the picker: every source is captured once into shared
 * memory, all at the same time over one connection, and scaled down.
 */

#define _GNU_SOURCE

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "share.h"
#include "wl.h"

/* 16384 x 16384, the largest picture worth reading back. */
#define MAX_PIXELS (16384ull * 16384ull)

/* How many sources are captured at a time, each into a buffer of its full
 * size. */
#define AT_ONCE 6

struct shoot {
    struct cinder_shot *shot;
    struct round *round;
    struct ext_image_capture_source_v1 *source;
    struct ext_image_copy_capture_session_v1 *session;
    struct ext_image_copy_capture_frame_v1 *frame;
    struct wl_buffer *buffer;
    /* What the session says, and what `map` was made for. */
    uint32_t w, h, format;
    uint32_t map_w, map_h;
    int has_format, tries, over;
    uint8_t *map;
    size_t size;
};

struct round {
    struct wl_link link;
    struct shoot *all;
    size_t n, next;
    int running, finished;
    uint32_t max_w, max_h;
};

static void unmap(struct shoot *s)
{
    if (s->buffer)
        wl_buffer_destroy(s->buffer);
    if (s->map)
        munmap(s->map, s->size);
    s->buffer = NULL;
    s->map = NULL;
}

static const struct ext_image_copy_capture_session_v1_listener session_events;

/* Starts the next sources, as many as may run now. */
static void start_more(struct round *r)
{
    while (r->running < AT_ONCE && r->next < r->n) {
        struct shoot *s = &r->all[r->next++];
        s->source = cinder_wl_source(&r->link, s->shot->address, s->shot->monitor);
        if (!s->source) {
            s->over = 1;
            continue;
        }
        r->running++;
        s->session = ext_image_copy_capture_manager_v1_create_session(r->link.capture, s->source, 0);
        ext_image_copy_capture_session_v1_add_listener(s->session, &session_events, s);
    }
    if (!r->running)
        r->finished = 1;
}

static void finish(struct shoot *s)
{
    if (s->over)
        return;
    s->over = 1;
    unmap(s);
    s->round->running--;
    start_more(s->round);
}

/* Which byte of a pixel holds red, green and blue. 10-bit formats aren't
 * read back. */
static int channels(uint32_t format, int at[3])
{
    switch (format) {
    case WL_SHM_FORMAT_XRGB8888:
    case WL_SHM_FORMAT_ARGB8888:
        at[0] = 2, at[1] = 1, at[2] = 0;
        return 1;
    case WL_SHM_FORMAT_XBGR8888:
    case WL_SHM_FORMAT_ABGR8888:
        at[0] = 0, at[1] = 1, at[2] = 2;
        return 1;
    }
    return 0;
}

/* Averages every block of source pixels that falls into one of the result's. */
static void scale(struct shoot *s)
{
    uint32_t w = s->map_w, h = s->map_h, max_w = s->round->max_w, max_h = s->round->max_h;
    if (w > max_w) {
        h = (uint32_t)((uint64_t)h * max_w / w);
        w = max_w;
    }
    if (h > max_h) {
        w = (uint32_t)((uint64_t)w * max_h / h);
        h = max_h;
    }
    w = w ? w : 1;
    h = h ? h : 1;
    int c[3];
    uint8_t *out = channels(s->format, c) ? malloc((size_t)w * h * 4) : NULL;
    if (!out)
        return;
    for (uint32_t y = 0; y < h; y++) {
        uint32_t y0 = (uint32_t)((uint64_t)y * s->map_h / h), y1 = (uint32_t)((uint64_t)(y + 1) * s->map_h / h);
        y1 = y1 > y0 ? y1 : y0 + 1;
        for (uint32_t x = 0; x < w; x++) {
            uint32_t x0 = (uint32_t)((uint64_t)x * s->map_w / w), x1 = (uint32_t)((uint64_t)(x + 1) * s->map_w / w);
            x1 = x1 > x0 ? x1 : x0 + 1;
            uint64_t r = 0, g = 0, b = 0;
            for (uint32_t sy = y0; sy < y1; sy++) {
                const uint8_t *p = s->map + ((size_t)sy * s->map_w + x0) * 4;
                for (uint32_t sx = x0; sx < x1; sx++, p += 4) {
                    r += p[c[0]];
                    g += p[c[1]];
                    b += p[c[2]];
                }
            }
            uint64_t n = (uint64_t)(x1 - x0) * (y1 - y0);
            uint8_t *o = out + ((size_t)y * w + x) * 4;
            o[0] = (uint8_t)(r / n);
            o[1] = (uint8_t)(g / n);
            o[2] = (uint8_t)(b / n);
            o[3] = 255;
        }
    }
    s->shot->w = w;
    s->shot->h = h;
    s->shot->pixels = out;
}

static void on_transform(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t transform)
{
    (void)f;
    (void)data, (void)transform;
}

static void on_damage(void *data, struct ext_image_copy_capture_frame_v1 *f, int32_t x, int32_t y, int32_t w, int32_t h)
{
    (void)data, (void)f, (void)x, (void)y, (void)w, (void)h;
}

static void on_time(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t hi, uint32_t lo, uint32_t ns)
{
    (void)data, (void)f, (void)hi, (void)lo, (void)ns;
}

static void on_ready(void *data, struct ext_image_copy_capture_frame_v1 *f)
{
    (void)f;
    struct shoot *s = data;
    scale(s);
    finish(s);
}

static void on_failed(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason)
{
    struct shoot *s = data;
    ext_image_copy_capture_frame_v1_destroy(f);
    s->frame = NULL;
    /* A window that changed size meanwhile sends its new limits, and those
     * start the next try. */
    if (reason != EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS || s->tries >= 4)
        finish(s);
}

static const struct ext_image_copy_capture_frame_v1_listener frame_events = {
    .transform = on_transform,
    .damage = on_damage,
    .presentation_time = on_time,
    .ready = on_ready,
    .failed = on_failed,
};

static void on_buffer_size(void *data, struct ext_image_copy_capture_session_v1 *x, uint32_t w, uint32_t h)
{
    (void)x;
    struct shoot *s = data;
    s->w = w;
    s->h = h;
}

static void on_shm_format(void *data, struct ext_image_copy_capture_session_v1 *x, uint32_t format)
{
    (void)x;
    struct shoot *s = data;
    int c[3];
    if (!s->has_format && channels(format, c)) {
        s->format = format;
        s->has_format = 1;
    }
}

static void on_device(void *data, struct ext_image_copy_capture_session_v1 *x, struct wl_array *device)
{
    (void)data, (void)x, (void)device;
}

static void on_dmabuf(void *data, struct ext_image_copy_capture_session_v1 *x, uint32_t format, struct wl_array *mods)
{
    (void)data, (void)x, (void)format, (void)mods;
}

static void on_limits(void *data, struct ext_image_copy_capture_session_v1 *x)
{
    struct shoot *s = data;
    if (s->over || s->tries >= 4)
        return;
    s->tries++;
    if (s->frame)
        ext_image_copy_capture_frame_v1_destroy(s->frame);
    s->frame = NULL;
    unmap(s);
    if (!s->has_format || !s->w || !s->h || (uint64_t)s->w * s->h > MAX_PIXELS) {
        finish(s);
        return;
    }
    s->size = (size_t)s->w * s->h * 4;
    int fd = memfd_create("cinder-shot", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)s->size) < 0) {
        if (fd >= 0)
            close(fd);
        finish(s);
        return;
    }
    void *map = mmap(NULL, s->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        close(fd);
        finish(s);
        return;
    }
    s->map = map;
    s->map_w = s->w;
    s->map_h = s->h;
    struct wl_shm_pool *pool = wl_shm_create_pool(s->round->link.shm, fd, (int32_t)s->size);
    s->buffer = wl_shm_pool_create_buffer(pool, 0, (int32_t)s->w, (int32_t)s->h, (int32_t)(s->w * 4), s->format);
    wl_shm_pool_destroy(pool);
    close(fd);
    s->frame = ext_image_copy_capture_session_v1_create_frame(x);
    ext_image_copy_capture_frame_v1_add_listener(s->frame, &frame_events, s);
    ext_image_copy_capture_frame_v1_attach_buffer(s->frame, s->buffer);
    ext_image_copy_capture_frame_v1_damage_buffer(s->frame, 0, 0, (int32_t)s->w, (int32_t)s->h);
    ext_image_copy_capture_frame_v1_capture(s->frame);
}

static void on_stopped(void *data, struct ext_image_copy_capture_session_v1 *x)
{
    (void)x;
    finish(data);
}

static const struct ext_image_copy_capture_session_v1_listener session_events = {
    .buffer_size = on_buffer_size,
    .shm_format = on_shm_format,
    .dmabuf_device = on_device,
    .dmabuf_format = on_dmabuf,
    .done = on_limits,
    .stopped = on_stopped,
};

int cinder_share_shots(struct cinder_shot *shots, size_t n, uint32_t max_w, uint32_t max_h, int timeout_ms, char *why, size_t len)
{
    struct round r = {.n = n, .max_w = max_w, .max_h = max_h};
    for (size_t i = 0; i < n; i++) {
        shots[i].w = shots[i].h = 0;
        shots[i].pixels = NULL;
    }
    if (!n || !max_w || !max_h)
        return 0;
    r.all = calloc(n, sizeof *r.all);
    if (!r.all) {
        snprintf(why, len, "out of memory");
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        r.all[i].shot = &shots[i];
        r.all[i].round = &r;
    }
    uint64_t deadline = cinder_now_ns() + (uint64_t)timeout_ms * 1000000u;
    if (cinder_wl_open(&r.link, why, len) < 0) {
        free(r.all);
        return -1;
    }
    start_more(&r);
    if (!r.finished)
        cinder_wl_wait(&r.link, &r.finished, deadline);
    int got = 0;
    for (size_t i = 0; i < n; i++) {
        struct shoot *s = &r.all[i];
        if (s->frame)
            ext_image_copy_capture_frame_v1_destroy(s->frame);
        if (s->session)
            ext_image_copy_capture_session_v1_destroy(s->session);
        if (s->source)
            ext_image_capture_source_v1_destroy(s->source);
        unmap(s);
        if (shots[i].pixels)
            got++;
    }
    cinder_wl_close(&r.link);
    free(r.all);
    return got;
}
