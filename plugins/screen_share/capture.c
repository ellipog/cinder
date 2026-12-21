/*
 * A share: one window or monitor captured with ext-image-copy-capture into
 * the buffers of a PipeWire stream. Each share has its own thread, Wayland
 * connection and PipeWire connection, and everything below cinder_share_start
 * runs on that thread.
 *
 * The compositor tells the session its size. When that changes, the share
 * waits for the size to hold still, offers the stream's new format and goes
 * on with new buffers, so the stream always has the window's own size.
 */

#define _GNU_SOURCE

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

#include <pipewire/pipewire.h>
#include <spa/buffer/meta.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/dynamic.h>

#include "share.h"
#include "wl.h"

#define MS 1000000ull
/* How long a new size must hold still, and the longest a size that keeps
 * changing is waited for. */
#define SETTLE_NS (80 * MS)
#define SETTLE_MAX_NS (300 * MS)
/* A new session's first frame comes at once. Later ones wait for the source
 * to change, so a first frame of a new size that is this late gets a new
 * session. */
#define STALE_NS (150 * MS)
#define PLANES 4
#define MAX_MODS 64
#define MAX_FORMATS 6

#define FOURCC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define MOD_INVALID 0x00ffffffffffffffull
#define MOD_LINEAR 0ull

/* The formats a share can send, best first. wl_shm has its own numbers for
 * the first two. */
static const struct {
    uint32_t drm;
    uint32_t spa;
} FORMATS[MAX_FORMATS] = {
    {FOURCC('X', 'R', '2', '4'), SPA_VIDEO_FORMAT_BGRx},
    {FOURCC('A', 'R', '2', '4'), SPA_VIDEO_FORMAT_BGRA},
    {FOURCC('X', 'B', '2', '4'), SPA_VIDEO_FORMAT_RGBx},
    {FOURCC('A', 'B', '2', '4'), SPA_VIDEO_FORMAT_RGBA},
    {FOURCC('X', 'R', '3', '0'), SPA_VIDEO_FORMAT_xRGB_210LE},
    {FOURCC('X', 'B', '3', '0'), SPA_VIDEO_FORMAT_xBGR_210LE},
};

static uint32_t shm_to_drm(uint32_t f)
{
    return f == WL_SHM_FORMAT_XRGB8888 ? FORMATS[0].drm : f == WL_SHM_FORMAT_ARGB8888 ? FORMATS[1].drm : f;
}

static uint32_t drm_to_shm(uint32_t f)
{
    return f == FORMATS[0].drm ? WL_SHM_FORMAT_XRGB8888 : f == FORMATS[1].drm ? WL_SHM_FORMAT_ARGB8888 : f;
}

static int format_index(uint32_t drm)
{
    for (int i = 0; i < MAX_FORMATS; i++) {
        if (FORMATS[i].drm == drm)
            return i;
    }
    return -1;
}

/* libpipewire */

static struct {
    void (*init)(int *, char ***);
    void (*deinit)(void);
    struct pw_main_loop *(*main_loop_new)(const struct spa_dict *);
    struct pw_loop *(*main_loop_get_loop)(struct pw_main_loop *);
    int (*main_loop_run)(struct pw_main_loop *);
    int (*main_loop_quit)(struct pw_main_loop *);
    void (*main_loop_destroy)(struct pw_main_loop *);
    struct pw_context *(*context_new)(struct pw_loop *, struct pw_properties *, size_t);
    struct pw_core *(*context_connect)(struct pw_context *, struct pw_properties *, size_t);
    void (*context_destroy)(struct pw_context *);
    int (*core_disconnect)(struct pw_core *);
    struct pw_properties *(*properties_new_string)(const char *);
    struct pw_stream *(*stream_new)(struct pw_core *, const char *, struct pw_properties *);
    void (*stream_add_listener)(struct pw_stream *, struct spa_hook *, const struct pw_stream_events *, void *);
    int (*stream_connect)(struct pw_stream *, enum pw_direction, uint32_t, enum pw_stream_flags, const struct spa_pod **, uint32_t);
    void (*stream_destroy)(struct pw_stream *);
    int (*stream_update_params)(struct pw_stream *, const struct spa_pod **, uint32_t);
    uint32_t (*stream_get_node_id)(struct pw_stream *);
    struct pw_buffer *(*stream_dequeue_buffer)(struct pw_stream *);
    int (*stream_queue_buffer)(struct pw_stream *, struct pw_buffer *);
} P;

/* libgbm, whose header isn't needed for this little of it. */

struct gbm_device;
struct gbm_bo;
union gbm_bo_handle {
    void *ptr;
    int32_t s32;
    uint32_t u32;
    int64_t s64;
    uint64_t u64;
};
#define GBM_BO_USE_RENDERING (1u << 2)
#define GBM_BO_USE_LINEAR (1u << 4)

static struct {
    struct gbm_device *(*create_device)(int);
    void (*device_destroy)(struct gbm_device *);
    struct gbm_bo *(*bo_create)(struct gbm_device *, uint32_t, uint32_t, uint32_t, uint32_t);
    struct gbm_bo *(*bo_create_mods)(struct gbm_device *, uint32_t, uint32_t, uint32_t, const uint64_t *, unsigned, uint32_t);
    uint64_t (*bo_get_modifier)(struct gbm_bo *);
    int (*bo_get_plane_count)(struct gbm_bo *);
    int (*bo_get_fd_for_plane)(struct gbm_bo *, int);
    uint32_t (*bo_get_stride_for_plane)(struct gbm_bo *, int);
    uint32_t (*bo_get_offset)(struct gbm_bo *, int);
    void (*bo_destroy)(struct gbm_bo *);
} B;

static pthread_mutex_t load_lock = PTHREAD_MUTEX_INITIALIZER;
static int have_pipewire, have_gbm;

struct sym {
    const char *name;
    void **slot;
};

static int open_all(const char *file, const struct sym *syms, size_t n, char *why, size_t len)
{
    void *lib = dlopen(file, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        snprintf(why, len, "%s can't be opened: %s", file, dlerror());
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        *syms[i].slot = dlsym(lib, syms[i].name);
        if (!*syms[i].slot) {
            snprintf(why, len, "%s has no %s", file, syms[i].name);
            return -1;
        }
    }
    return 0;
}

static int load(char *why, size_t len)
{
#define PW(field) {"pw_" #field, (void **)&P.field}
    static const struct sym pipewire[] = {
        PW(init), PW(deinit), PW(main_loop_new), PW(main_loop_get_loop), PW(main_loop_run),
        PW(main_loop_quit), PW(main_loop_destroy), PW(context_new), PW(context_connect),
        PW(context_destroy), PW(core_disconnect), PW(properties_new_string), PW(stream_new),
        PW(stream_add_listener), PW(stream_connect), PW(stream_destroy), PW(stream_update_params),
        PW(stream_get_node_id), PW(stream_dequeue_buffer), PW(stream_queue_buffer),
    };
#undef PW
    static const struct sym gbm[] = {
        {"gbm_create_device", (void **)&B.create_device},
        {"gbm_device_destroy", (void **)&B.device_destroy},
        {"gbm_bo_create", (void **)&B.bo_create},
        {"gbm_bo_create_with_modifiers2", (void **)&B.bo_create_mods},
        {"gbm_bo_get_modifier", (void **)&B.bo_get_modifier},
        {"gbm_bo_get_plane_count", (void **)&B.bo_get_plane_count},
        {"gbm_bo_get_fd_for_plane", (void **)&B.bo_get_fd_for_plane},
        {"gbm_bo_get_stride_for_plane", (void **)&B.bo_get_stride_for_plane},
        {"gbm_bo_get_offset", (void **)&B.bo_get_offset},
        {"gbm_bo_destroy", (void **)&B.bo_destroy},
    };
    int ok = 0;
    pthread_mutex_lock(&load_lock);
    if (!have_pipewire) {
        ok = open_all("libpipewire-0.3.so.0", pipewire, sizeof pipewire / sizeof *pipewire, why, len);
        have_pipewire = ok == 0;
    }
    if (!have_gbm) {
        /* Without gbm, frames go through shared memory. */
        char ignored[200];
        have_gbm = open_all("libgbm.so.1", gbm, sizeof gbm / sizeof *gbm, ignored, sizeof ignored) == 0;
    }
    pthread_mutex_unlock(&load_lock);
    return ok;
}

struct mods {
    size_t n;
    uint64_t v[MAX_MODS];
};

/* What the session says its buffers must be. */
struct limits {
    uint32_t w, h;
    int shm[MAX_FORMATS];
    struct mods dma[MAX_FORMATS];
    dev_t device;
};

struct buffer {
    struct buffer *next;
    struct pw_buffer *pw;
    struct wl_buffer *wl;
    struct gbm_bo *bo;
    uint32_t w, h;
    int planes;
    int fd[PLANES];
};

enum { STARTING, RUNNING, FAILED };

struct cinder_share {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int state;
    int ended_fd;
    uint32_t node;
    uint32_t shown_w, shown_h;
    char why[200];

    uint64_t address;
    char monitor[64];
    int has_monitor;
    /* The most frames a second to offer, and what the viewer took. */
    int max_fps, fps;
    int cursor, dma;

    struct pw_main_loop *main;
    struct pw_loop *loop;
    struct spa_source *io, *stop, *shoot_timer, *settle_timer, *stale_timer, *leave_timer;
    struct pw_context *context;
    struct pw_core *core;
    struct spa_hook core_hook, stream_hook;
    struct pw_stream *stream;

    struct wl_link link;
    struct ext_image_capture_source_v1 *source;
    struct ext_image_copy_capture_session_v1 *session;
    struct ext_image_copy_capture_frame_v1 *frame;
    struct limits next, now;
    int collecting;
    int known;

    int gbm_fd;
    struct gbm_device *gbm;

    struct spa_video_info_raw format;
    int has_format, is_dma, streaming, ended, no_buffers, viewed, leaving;
    uint64_t last_mod;
    int last_mod_format;
    struct buffer *buffers;
    struct pw_buffer *held;

    uint64_t next_shot, settle_since, seq;
    int fresh;
    int64_t pts;
    uint32_t transform;
    int n_damage;
    struct spa_region damage[16];
};

#define LOG(...) \
    do { \
        if (getenv("CINDER_SHARE_DEBUG")) { \
            fprintf(stderr, "[share %.3f] ", (double)cinder_now_ns() / 1e9); \
            fprintf(stderr, __VA_ARGS__); \
            fputc('\n', stderr); \
        } \
    } while (0)

static void shoot(struct cinder_share *s);

static void flush(struct cinder_share *s)
{
    if (s->link.display)
        W.flush(s->link.display);
}

static void arm(struct cinder_share *s, struct spa_source *timer, uint64_t ns)
{
    struct timespec t = {.tv_sec = (time_t)(ns / 1000000000u), .tv_nsec = (long)(ns % 1000000000u)};
    if (ns == 0)
        t.tv_nsec = 1;
    pw_loop_update_timer(s->loop, timer, &t, NULL, false);
}

static void disarm(struct cinder_share *s, struct spa_source *timer)
{
    pw_loop_update_timer(s->loop, timer, NULL, NULL, false);
}

static void publish(struct cinder_share *s, int state)
{
    pthread_mutex_lock(&s->lock);
    if (s->state == STARTING)
        s->state = state;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->lock);
}

/* The source or a connection is gone. The stream stays until it's stopped,
 * so the last picture does too. */
static void end(struct cinder_share *s, const char *reason)
{
    if (s->ended)
        return;
    s->ended = 1;
    LOG("ended: %s", reason);
    pthread_mutex_lock(&s->lock);
    if (!s->why[0])
        snprintf(s->why, sizeof s->why, "%s", reason);
    pthread_mutex_unlock(&s->lock);
    uint64_t one = 1;
    if (write(s->ended_fd, &one, sizeof one) < 0)
        LOG("the ended descriptor can't be written");
    publish(s, FAILED);
}

/* Formats */

static const struct spa_pod *format_pod(struct spa_pod_builder *b, struct cinder_share *s, int format, const uint64_t *mods, size_t n_mods, int fixed)
{
    struct spa_pod_frame f, c;
    spa_pod_builder_push_object(b, &f, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
    spa_pod_builder_add(b, SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video), 0);
    spa_pod_builder_add(b, SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw), 0);
    spa_pod_builder_add(b, SPA_FORMAT_VIDEO_format, SPA_POD_Id(FORMATS[format].spa), 0);
    if (n_mods && fixed) {
        spa_pod_builder_prop(b, SPA_FORMAT_VIDEO_modifier, SPA_POD_PROP_FLAG_MANDATORY);
        spa_pod_builder_long(b, (int64_t)mods[0]);
    } else if (n_mods) {
        spa_pod_builder_prop(b, SPA_FORMAT_VIDEO_modifier, SPA_POD_PROP_FLAG_MANDATORY | SPA_POD_PROP_FLAG_DONT_FIXATE);
        spa_pod_builder_push_choice(b, &c, SPA_CHOICE_Enum, 0);
        /* The first value is the default. */
        spa_pod_builder_long(b, (int64_t)mods[0]);
        for (size_t i = 0; i < n_mods; i++)
            spa_pod_builder_long(b, (int64_t)mods[i]);
        spa_pod_builder_pop(b, &c);
    }
    spa_pod_builder_add(b, SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&SPA_RECTANGLE(s->now.w, s->now.h)), 0);
    spa_pod_builder_add(b, SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&SPA_FRACTION(0, 1)), 0);
    spa_pod_builder_add(b, SPA_FORMAT_VIDEO_maxFramerate,
        SPA_POD_CHOICE_RANGE_Fraction(&SPA_FRACTION((uint32_t)s->max_fps, 1), &SPA_FRACTION(1, 1), &SPA_FRACTION((uint32_t)s->max_fps, 1)), 0);
    return spa_pod_builder_pop(b, &f);
}

static struct gbm_bo *new_bo(struct cinder_share *s, int format, const uint64_t *mods, size_t n)
{
    uint64_t explicit[MAX_MODS];
    size_t m = 0;
    int implicit = 0, linear = 0;
    for (size_t i = 0; i < n; i++) {
        if (mods[i] == MOD_INVALID)
            implicit = 1;
        else if (m < MAX_MODS)
            explicit[m++] = mods[i];
        if (mods[i] == MOD_LINEAR)
            linear = 1;
    }
    struct gbm_bo *bo = NULL;
    if (m)
        bo = B.bo_create_mods(s->gbm, s->now.w, s->now.h, FORMATS[format].drm, explicit, (unsigned)m, GBM_BO_USE_RENDERING);
    if (!bo && implicit)
        bo = B.bo_create(s->gbm, s->now.w, s->now.h, FORMATS[format].drm, GBM_BO_USE_RENDERING);
    if (!bo && linear)
        bo = B.bo_create(s->gbm, s->now.w, s->now.h, FORMATS[format].drm, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
    return bo;
}

/* Fills `out` with every format the session can fill, best first: the
 * modifier that worked last, all modifiers, then shared memory. */
static uint32_t all_formats(struct cinder_share *s, struct spa_pod_builder *b, const struct spa_pod **out, uint32_t max)
{
    uint32_t n = 0;
    if (s->dma && s->gbm) {
        int f = s->last_mod_format;
        if (f >= 0 && s->now.dma[f].n) {
            struct gbm_bo *bo = new_bo(s, f, &s->last_mod, 1);
            if (bo) {
                B.bo_destroy(bo);
                out[n++] = format_pod(b, s, f, &s->last_mod, 1, 1);
            } else {
                s->last_mod_format = -1;
            }
        }
        for (f = 0; f < MAX_FORMATS && n < max; f++) {
            if (s->now.dma[f].n)
                out[n++] = format_pod(b, s, f, s->now.dma[f].v, s->now.dma[f].n, 0);
        }
    }
    for (int f = 0; f < MAX_FORMATS && n < max; f++) {
        if (s->now.shm[f])
            out[n++] = format_pod(b, s, f, NULL, 0, 0);
    }
    return n;
}

#define MAX_PARAMS (2 * MAX_FORMATS + 1)

static int offer(struct cinder_share *s, int connect)
{
    uint8_t space[4096];
    struct spa_pod_dynamic_builder b;
    const struct spa_pod *params[MAX_PARAMS];
    /* Growing the builder moves it, so the pods are found again by offset. */
    spa_pod_dynamic_builder_init(&b, space, sizeof space, 4096);
    uint32_t offsets[MAX_PARAMS];
    uint32_t n = all_formats(s, &b.b, params, MAX_PARAMS);
    uint32_t at = 0;
    for (uint32_t i = 0; i < n; i++) {
        offsets[i] = at;
        const struct spa_pod *p = SPA_PTROFF(b.b.data, at, const struct spa_pod);
        at += SPA_ROUND_UP_N(SPA_POD_SIZE(p), 8);
    }
    for (uint32_t i = 0; i < n; i++)
        params[i] = SPA_PTROFF(b.b.data, offsets[i], const struct spa_pod);
    int r;
    if (!n)
        r = -ENOTSUP;
    else if (connect)
        r = P.stream_connect(s->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, PW_STREAM_FLAG_DRIVER | PW_STREAM_FLAG_ALLOC_BUFFERS, params, n);
    else
        r = P.stream_update_params(s->stream, params, n);
    spa_pod_dynamic_builder_clean(&b);
    LOG("offered %ux%u, %u formats, last modifier %s: %d", s->now.w, s->now.h, n, s->last_mod_format >= 0 ? "known" : "unknown", r);
    pthread_mutex_lock(&s->lock);
    s->shown_w = s->now.w;
    s->shown_h = s->now.h;
    pthread_mutex_unlock(&s->lock);
    return r;
}

/* Buffers */

static struct buffer *new_buffer(struct cinder_share *s, int format)
{
    struct buffer *b = calloc(1, sizeof *b);
    if (!b)
        return NULL;
    b->w = s->now.w;
    b->h = s->now.h;
    for (int i = 0; i < PLANES; i++)
        b->fd[i] = -1;
    if (s->is_dma) {
        uint64_t mod = s->format.modifier;
        b->bo = new_bo(s, format, &mod, 1);
        if (!b->bo)
            goto fail;
        b->planes = B.bo_get_plane_count(b->bo);
        if (b->planes < 1 || b->planes > PLANES)
            goto fail;
        struct zwp_linux_buffer_params_v1 *p = zwp_linux_dmabuf_v1_create_params(s->link.dmabuf);
        for (int i = 0; i < b->planes; i++) {
            b->fd[i] = B.bo_get_fd_for_plane(b->bo, i);
            if (b->fd[i] < 0) {
                zwp_linux_buffer_params_v1_destroy(p);
                goto fail;
            }
            zwp_linux_buffer_params_v1_add(p, b->fd[i], (uint32_t)i, B.bo_get_offset(b->bo, i), B.bo_get_stride_for_plane(b->bo, i), (uint32_t)(mod >> 32), (uint32_t)mod);
        }
        b->wl = zwp_linux_buffer_params_v1_create_immed(p, (int32_t)b->w, (int32_t)b->h, FORMATS[format].drm, 0);
        zwp_linux_buffer_params_v1_destroy(p);
    } else {
        size_t size = (size_t)b->w * b->h * 4;
        b->planes = 1;
        b->fd[0] = memfd_create("cinder-share", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        if (b->fd[0] < 0 || size > INT32_MAX || ftruncate(b->fd[0], (off_t)size) < 0)
            goto fail;
        fcntl(b->fd[0], F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW);
        struct wl_shm_pool *pool = wl_shm_create_pool(s->link.shm, b->fd[0], (int32_t)size);
        b->wl = wl_shm_pool_create_buffer(pool, 0, (int32_t)b->w, (int32_t)b->h, (int32_t)(b->w * 4), drm_to_shm(FORMATS[format].drm));
        wl_shm_pool_destroy(pool);
    }
    if (!b->wl)
        goto fail;
    b->next = s->buffers;
    s->buffers = b;
    return b;
fail:
    for (int i = 0; i < PLANES; i++) {
        if (b->fd[i] >= 0)
            close(b->fd[i]);
    }
    if (b->bo)
        B.bo_destroy(b->bo);
    free(b);
    return NULL;
}

static void drop_buffer(struct cinder_share *s, struct buffer *b)
{
    for (struct buffer **at = &s->buffers; *at; at = &(*at)->next) {
        if (*at == b) {
            *at = b->next;
            break;
        }
    }
    wl_buffer_destroy(b->wl);
    for (int i = 0; i < b->planes; i++)
        close(b->fd[i]);
    if (b->bo)
        B.bo_destroy(b->bo);
    free(b);
}

static void drop_frame(struct cinder_share *s)
{
    if (s->frame)
        ext_image_copy_capture_frame_v1_destroy(s->frame);
    s->frame = NULL;
}

/* The session */

/* The limits being received, emptied when a new batch begins. */
static struct limits *batch(struct cinder_share *s)
{
    if (!s->collecting)
        memset(&s->next, 0, sizeof s->next);
    s->collecting = 1;
    return &s->next;
}

static void on_buffer_size(void *data, struct ext_image_copy_capture_session_v1 *x, uint32_t w, uint32_t h)
{
    (void)x;
    struct limits *l = batch(data);
    l->w = w;
    l->h = h;
}

static void on_shm_format(void *data, struct ext_image_copy_capture_session_v1 *x, uint32_t format)
{
    (void)x;
    struct limits *l = batch(data);
    int f = format_index(shm_to_drm(format));
    if (f >= 0)
        l->shm[f] = 1;
}

static void on_dmabuf_device(void *data, struct ext_image_copy_capture_session_v1 *x, struct wl_array *device)
{
    (void)x;
    struct limits *l = batch(data);
    if (device->size == sizeof(dev_t))
        memcpy(&l->device, device->data, sizeof(dev_t));
}

static void on_dmabuf_format(void *data, struct ext_image_copy_capture_session_v1 *x, uint32_t format, struct wl_array *mods)
{
    (void)x;
    struct limits *l = batch(data);
    int f = format_index(format);
    if (f < 0)
        return;
    struct mods *m = &l->dma[f];
    m->n = mods->size / sizeof(uint64_t);
    if (m->n > MAX_MODS)
        m->n = MAX_MODS;
    memcpy(m->v, mods->data, m->n * sizeof(uint64_t));
}

static void open_gbm(struct cinder_share *s)
{
    if (s->gbm || !have_gbm || !s->dma || !s->link.dmabuf || !s->now.device)
        return;
    char path[128];
    snprintf(path, sizeof path, "/sys/dev/char/%u:%u/device/drm", major(s->now.device), minor(s->now.device));
    DIR *d = opendir(path);
    if (!d)
        return;
    char node[64] = "";
    for (struct dirent *e; (e = readdir(d));) {
        if (strncmp(e->d_name, "renderD", 7) == 0)
            snprintf(node, sizeof node, "/dev/dri/%.40s", e->d_name);
    }
    closedir(d);
    if (!node[0])
        return;
    s->gbm_fd = open(node, O_RDWR | O_CLOEXEC);
    if (s->gbm_fd >= 0)
        s->gbm = B.create_device(s->gbm_fd);
    LOG("gbm on %s: %s", node, s->gbm ? "open" : "no");
}

static void on_limits(void *data, struct ext_image_copy_capture_session_v1 *x)
{
    (void)x;
    struct cinder_share *s = data;
    s->collecting = 0;
    if (!s->next.w || !s->next.h)
        return;
    int changed = memcmp(&s->next, &s->now, sizeof s->now) != 0;
    if (!s->known) {
        s->known = 1;
        memcpy(&s->now, &s->next, sizeof s->now);
        open_gbm(s);
        LOG("source is %ux%u", s->now.w, s->now.h);
        int r = offer(s, 1);
        if (r < 0)
            end(s, "the stream can't be opened");
        return;
    }
    if (!changed && !s->settle_since) {
        shoot(s);
        return;
    }
    /* `now` is what buffers are made for, so it only changes when the new
     * size is offered. */
    uint64_t t = cinder_now_ns();
    if (!s->settle_since)
        s->settle_since = t;
    uint64_t waited = t - s->settle_since;
    uint64_t left = waited >= SETTLE_MAX_NS ? 0 : SETTLE_MAX_NS - waited;
    arm(s, s->settle_timer, left < SETTLE_NS ? left : SETTLE_NS);
}

static void on_stopped(void *data, struct ext_image_copy_capture_session_v1 *x)
{
    (void)x;
    end(data, "the source closed");
}

static const struct ext_image_copy_capture_session_v1_listener session_events = {
    .buffer_size = on_buffer_size,
    .shm_format = on_shm_format,
    .dmabuf_device = on_dmabuf_device,
    .dmabuf_format = on_dmabuf_format,
    .done = on_limits,
    .stopped = on_stopped,
};

static void new_session(struct cinder_share *s)
{
    drop_frame(s);
    if (s->session)
        ext_image_copy_capture_session_v1_destroy(s->session);
    s->collecting = 0;
    s->session = ext_image_copy_capture_manager_v1_create_session(s->link.capture, s->source, s->cursor ? EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS : 0);
    ext_image_copy_capture_session_v1_add_listener(s->session, &session_events, s);
}

static void on_settle(void *data, uint64_t expirations)
{
    (void)expirations;
    struct cinder_share *s = data;
    s->settle_since = 0;
    if (s->ended || s->collecting || !s->next.w || !s->next.h)
        return;
    int changed = memcmp(&s->next, &s->now, sizeof s->now) != 0;
    if (changed || s->no_buffers) {
        s->no_buffers = 0;
        memcpy(&s->now, &s->next, sizeof s->now);
        drop_frame(s);
        if (offer(s, 0) < 0)
            end(s, "the stream can't take the new size");
    }
    shoot(s);
    flush(s);
}

/* Frames */

static void on_transform(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t transform)
{
    (void)f;
    ((struct cinder_share *)data)->transform = transform;
}

static void on_damage(void *data, struct ext_image_copy_capture_frame_v1 *f, int32_t x, int32_t y, int32_t w, int32_t h)
{
    (void)f;
    struct cinder_share *s = data;
    int max = (int)(sizeof s->damage / sizeof *s->damage);
    if (s->n_damage < max && w > 0 && h > 0)
        s->damage[s->n_damage] = SPA_REGION(x, y, (uint32_t)w, (uint32_t)h);
    /* Past the last slot the whole picture counts as changed. */
    s->n_damage++;
}

static void on_time(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t hi, uint32_t lo, uint32_t ns)
{
    (void)f;
    ((struct cinder_share *)data)->pts = (int64_t)(((uint64_t)hi << 32 | lo) * 1000000000u + ns);
}

static void on_ready(void *data, struct ext_image_copy_capture_frame_v1 *f)
{
    (void)f;
    struct cinder_share *s = data;
    drop_frame(s);
    disarm(s, s->stale_timer);
    struct pw_buffer *p = s->held;
    s->held = NULL;
    if (!p)
        return;
    struct buffer *b = p->user_data;
    struct spa_buffer *sb = p->buffer;
    struct spa_meta_header *h = spa_buffer_find_meta_data(sb, SPA_META_Header, sizeof *h);
    if (h) {
        h->pts = s->pts;
        h->flags = 0;
        h->seq = s->seq++;
        h->dts_offset = 0;
    }
    struct spa_meta_videotransform *t = spa_buffer_find_meta_data(sb, SPA_META_VideoTransform, sizeof *t);
    if (t)
        t->transform = s->transform;
    struct spa_meta *dm = spa_buffer_find_meta(sb, SPA_META_VideoDamage);
    if (dm) {
        struct spa_meta_region *r;
        int i = 0, slots = (int)(dm->size / sizeof *r);
        int whole = s->fresh || !s->n_damage || s->n_damage > slots || s->n_damage > (int)(sizeof s->damage / sizeof *s->damage);
        spa_meta_for_each(r, dm) {
            if (whole)
                r->region = i == 0 ? SPA_REGION(0, 0, b->w, b->h) : SPA_REGION(0, 0, 0, 0);
            else
                r->region = i < s->n_damage ? s->damage[i] : SPA_REGION(0, 0, 0, 0);
            i++;
        }
    }
    for (uint32_t i = 0; i < sb->n_datas; i++)
        sb->datas[i].chunk->flags = SPA_CHUNK_FLAG_NONE;
    s->fresh = 0;
    P.stream_queue_buffer(s->stream, p);
    uint64_t interval = 1000000000u / (uint64_t)s->fps, t_now = cinder_now_ns();
    s->next_shot = s->next_shot + interval > t_now ? s->next_shot + interval : t_now;
    shoot(s);
}

static void on_failed(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason)
{
    (void)f;
    struct cinder_share *s = data;
    drop_frame(s);
    LOG("frame failed: %u", reason);
    /* A changed size brings new limits, and a stopped session says so. */
    if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_UNKNOWN) {
        s->next_shot = cinder_now_ns() + 100 * MS;
        shoot(s);
    }
}

static const struct ext_image_copy_capture_frame_v1_listener frame_events = {
    .transform = on_transform,
    .damage = on_damage,
    .presentation_time = on_time,
    .ready = on_ready,
    .failed = on_failed,
};

/* Asks for the next frame, unless one is on its way, its time hasn't come or
 * the stream isn't ready for it. */
static void shoot(struct cinder_share *s)
{
    if (s->ended || s->frame || !s->streaming || !s->has_format || !s->session || s->collecting)
        return;
    if (s->settle_since || s->format.size.width != s->now.w || s->format.size.height != s->now.h)
        return;
    uint64_t t = cinder_now_ns();
    if (t < s->next_shot) {
        arm(s, s->shoot_timer, s->next_shot - t);
        return;
    }
    if (!s->held)
        s->held = P.stream_dequeue_buffer(s->stream);
    if (!s->held) {
        arm(s, s->shoot_timer, 2 * MS);
        return;
    }
    struct buffer *b = s->held->user_data;
    if (!b)
        return;
    s->n_damage = 0;
    s->transform = 0;
    s->pts = (int64_t)t;
    s->frame = ext_image_copy_capture_session_v1_create_frame(s->session);
    ext_image_copy_capture_frame_v1_add_listener(s->frame, &frame_events, s);
    ext_image_copy_capture_frame_v1_attach_buffer(s->frame, b->wl);
    ext_image_copy_capture_frame_v1_damage_buffer(s->frame, 0, 0, (int32_t)b->w, (int32_t)b->h);
    ext_image_copy_capture_frame_v1_capture(s->frame);
    if (s->fresh)
        arm(s, s->stale_timer, STALE_NS);
    flush(s);
}

static void on_shoot(void *data, uint64_t expirations)
{
    (void)expirations;
    shoot(data);
}

static void on_stale(void *data, uint64_t expirations)
{
    (void)expirations;
    struct cinder_share *s = data;
    if (!s->fresh || !s->frame || s->ended)
        return;
    LOG("the first frame of this size is late, starting a new session");
    new_session(s);
    flush(s);
}

/* The stream */

static void on_state(void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
    struct cinder_share *s = data;
    LOG("stream %d -> %d %s", old, state, error ? error : "");
    int was = s->streaming;
    s->streaming = state == PW_STREAM_STATE_STREAMING;
    if (state == PW_STREAM_STATE_ERROR) {
        end(s, error ? error : "the stream failed");
    } else if (state == PW_STREAM_STATE_PAUSED && !s->node) {
        pthread_mutex_lock(&s->lock);
        s->node = P.stream_get_node_id(s->stream);
        pthread_mutex_unlock(&s->lock);
        publish(s, RUNNING);
    }
    if (s->streaming && !was) {
        s->fresh = 1;
        s->next_shot = 0;
        shoot(s);
    } else if (!s->streaming) {
        drop_frame(s);
        flush(s);
        if (s->leaving)
            arm(s, s->leave_timer, 2000 * MS);
    }
}

static void on_param(void *data, uint32_t id, const struct spa_pod *param)
{
    struct cinder_share *s = data;
    if (id != SPA_PARAM_Format)
        return;
    drop_frame(s);
    s->viewed = param != NULL;
    if (!param) {
        LOG("no viewer");
        s->has_format = 0;
        if (s->leaving)
            P.main_loop_quit(s->main);
        return;
    }
    if (spa_format_video_raw_parse(param, &s->format) < 0)
        return;
    int f = -1;
    for (int i = 0; i < MAX_FORMATS; i++) {
        if (FORMATS[i].spa == s->format.format)
            f = i;
    }
    if (f < 0)
        return;
    if (s->format.max_framerate.num && s->format.max_framerate.denom) {
        int fps = (int)(s->format.max_framerate.num / s->format.max_framerate.denom);
        if (fps >= 1)
            s->fps = fps < s->max_fps ? fps : s->max_fps;
    }
    const struct spa_pod_prop *mod = spa_pod_find_prop(param, NULL, SPA_FORMAT_VIDEO_modifier);
    if (mod && (mod->flags & SPA_POD_PROP_FLAG_DONT_FIXATE)) {
        /* The consumer left the choice of modifier to the share. */
        s->has_format = 0;
        const uint64_t *values = SPA_POD_CHOICE_VALUES(&mod->value);
        uint32_t n = SPA_POD_CHOICE_N_VALUES(&mod->value);
        struct gbm_bo *bo = s->gbm ? new_bo(s, f, values, n) : NULL;
        if (bo) {
            uint64_t made = B.bo_get_modifier(bo);
            B.bo_destroy(bo);
            /* A driver without modifiers names one nobody offered. */
            s->last_mod = MOD_INVALID;
            for (uint32_t i = 0; i < n; i++) {
                if (values[i] == made)
                    s->last_mod = made;
            }
            s->last_mod_format = f;
        } else {
            LOG("no buffer has the modifiers asked for, using shared memory");
            s->dma = 0;
        }
        if (offer(s, 0) < 0)
            end(s, "the stream can't settle on a format");
        return;
    }
    s->has_format = 1;
    s->is_dma = mod != NULL;
    s->fresh = 1;
    LOG("format %ux%u %u, %s 0x%llx", s->format.size.width, s->format.size.height, s->format.format, s->is_dma ? "dmabuf" : "shared memory", (unsigned long long)s->format.modifier);

    int blocks = 1;
    int32_t stride = 0, size = 0;
    if (s->is_dma) {
        struct gbm_bo *bo = s->gbm ? new_bo(s, f, &s->format.modifier, 1) : NULL;
        if (!bo) {
            s->has_format = 0;
            s->dma = 0;
            if (offer(s, 0) < 0)
                end(s, "the stream can't settle on a format");
            return;
        }
        blocks = B.bo_get_plane_count(bo);
        B.bo_destroy(bo);
    } else {
        stride = (int32_t)(s->format.size.width * 4);
        size = stride * (int32_t)s->format.size.height;
    }
    uint8_t space[2048];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(space, sizeof space);
    const struct spa_pod *params[4];
    struct spa_pod_frame o;
    spa_pod_builder_push_object(&b, &o, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers);
    spa_pod_builder_add(&b,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
        SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(blocks),
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int(1 << (s->is_dma ? SPA_DATA_DmaBuf : SPA_DATA_MemFd)), 0);
    if (!s->is_dma) {
        spa_pod_builder_add(&b,
            SPA_PARAM_BUFFERS_size, SPA_POD_Int(size),
            SPA_PARAM_BUFFERS_stride, SPA_POD_Int(stride),
            SPA_PARAM_BUFFERS_align, SPA_POD_Int(16), 0);
    }
    params[0] = spa_pod_builder_pop(&b, &o);
    params[1] = spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
        SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header), SPA_PARAM_META_size, SPA_POD_Int(sizeof(struct spa_meta_header)));
    params[2] = spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
        SPA_PARAM_META_type, SPA_POD_Id(SPA_META_VideoTransform), SPA_PARAM_META_size, SPA_POD_Int(sizeof(struct spa_meta_videotransform)));
    params[3] = spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
        SPA_PARAM_META_type, SPA_POD_Id(SPA_META_VideoDamage),
        SPA_PARAM_META_size, SPA_POD_CHOICE_RANGE_Int(sizeof(struct spa_meta_region) * 4, sizeof(struct spa_meta_region), sizeof(struct spa_meta_region) * 16));
    P.stream_update_params(s->stream, params, 4);
    arm(s, s->shoot_timer, 0);
}

static void on_add_buffer(void *data, struct pw_buffer *p)
{
    struct cinder_share *s = data;
    p->user_data = NULL;
    int f = -1;
    for (int i = 0; i < MAX_FORMATS; i++) {
        if (FORMATS[i].spa == s->format.format)
            f = i;
    }
    /* Buffers for a size that has already passed would be dropped again. */
    if (f < 0 || s->format.size.width != s->now.w || s->format.size.height != s->now.h)
        return;
    struct buffer *b = new_buffer(s, f);
    if (!b) {
        LOG("a buffer can't be made");
        if (s->is_dma) {
            /* Not from inside this callback, which is part of a negotiation. */
            s->dma = 0;
            s->no_buffers = 1;
            arm(s, s->settle_timer, 0);
        }
        return;
    }
    b->pw = p;
    p->user_data = b;
    struct spa_buffer *sb = p->buffer;
    for (uint32_t i = 0; i < sb->n_datas && i < (uint32_t)b->planes; i++) {
        struct spa_data *d = &sb->datas[i];
        uint32_t stride = b->bo ? B.bo_get_stride_for_plane(b->bo, (int)i) : b->w * 4;
        d->type = b->bo ? SPA_DATA_DmaBuf : SPA_DATA_MemFd;
        d->flags = SPA_DATA_FLAG_READWRITE | (b->bo ? 0 : SPA_DATA_FLAG_MAPPABLE);
        d->fd = b->fd[i];
        d->mapoffset = 0;
        d->maxsize = stride * b->h;
        d->data = NULL;
        d->chunk->offset = b->bo ? B.bo_get_offset(b->bo, (int)i) : 0;
        d->chunk->stride = (int32_t)stride;
        d->chunk->size = stride * b->h;
        d->chunk->flags = SPA_CHUNK_FLAG_NONE;
    }
    flush(s);
}

static void on_remove_buffer(void *data, struct pw_buffer *p)
{
    struct cinder_share *s = data;
    if (s->held == p) {
        drop_frame(s);
        s->held = NULL;
    }
    if (p->user_data)
        drop_buffer(s, p->user_data);
    p->user_data = NULL;
    flush(s);
}

static void on_process(void *data)
{
    shoot(data);
}

static const struct pw_stream_events stream_events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_state,
    .param_changed = on_param,
    .add_buffer = on_add_buffer,
    .remove_buffer = on_remove_buffer,
    .process = on_process,
};

static void on_core_error(void *data, uint32_t id, int seq, int res, const char *message)
{
    (void)seq;
    LOG("pipewire error on %u: %d %s", id, res, message);
    if (id == PW_ID_CORE && res == -EPIPE)
        end(data, "PipeWire closed the connection");
}

static const struct pw_core_events core_events = {
    PW_VERSION_CORE_EVENTS,
    .error = on_core_error,
};

/* The thread */

static void on_wayland(void *data, int fd, uint32_t mask)
{
    (void)fd;
    struct cinder_share *s = data;
    if (cinder_wl_pump(&s->link) < 0 || (mask & (SPA_IO_ERR | SPA_IO_HUP))) {
        LOG("wayland error %d", W.get_error(s->link.display));
        /* Asking for no events isn't enough: a closed connection is always
         * reported. */
        pw_loop_destroy_source(s->loop, s->io);
        s->io = NULL;
        end(s, "the compositor closed the connection");
    }
}

/* When a video source disappears, the session manager gives its viewer
 * another one, which could be a camera or a screen nobody picked. So a share
 * that is still being viewed stops capturing and keeps its stream until the
 * viewer has gone. */
static void on_stop(void *data, uint64_t count)
{
    (void)count;
    struct cinder_share *s = data;
    LOG("stopping, %s", s->viewed ? "still viewed" : "not viewed");
    s->leaving = 1;
    s->ended = 1;
    drop_frame(s);
    flush(s);
    if (!s->viewed)
        P.main_loop_quit(s->main);
    else if (!s->streaming)
        arm(s, s->leave_timer, 2000 * MS);
}

static void on_leave(void *data, uint64_t expirations)
{
    (void)expirations;
    struct cinder_share *s = data;
    if (!s->streaming)
        P.main_loop_quit(s->main);
}

static void close_all(struct cinder_share *s)
{
    if (s->stream) {
        spa_hook_remove(&s->stream_hook);
        drop_frame(s);
        P.stream_destroy(s->stream);
    }
    while (s->buffers)
        drop_buffer(s, s->buffers);
    if (s->core) {
        spa_hook_remove(&s->core_hook);
        P.core_disconnect(s->core);
    }
    if (s->context)
        P.context_destroy(s->context);
    if (s->session)
        ext_image_copy_capture_session_v1_destroy(s->session);
    if (s->source)
        ext_image_capture_source_v1_destroy(s->source);
    cinder_wl_close(&s->link);
    if (s->gbm)
        B.device_destroy(s->gbm);
    if (s->gbm_fd >= 0)
        close(s->gbm_fd);
}

static void release(struct cinder_share *s)
{
    if (s->stop)
        pw_loop_destroy_source(s->loop, s->stop);
    if (s->main)
        P.main_loop_destroy(s->main);
    P.deinit();
    if (s->ended_fd >= 0)
        close(s->ended_fd);
    pthread_cond_destroy(&s->cond);
    pthread_mutex_destroy(&s->lock);
    free(s);
}

static void *run(void *data)
{
    struct cinder_share *s = data;
    pthread_setname_np(pthread_self(), "cinder-share");
    char why[200] = "";
    if (cinder_wl_open(&s->link, why, sizeof why) < 0) {
        end(s, why);
        goto wait;
    }
    s->source = cinder_wl_source(&s->link, s->address, s->has_monitor ? s->monitor : NULL);
    if (!s->source) {
        end(s, s->has_monitor ? "there is no such monitor" : "there is no such window");
        goto wait;
    }
    s->context = P.context_new(s->loop, NULL, 0);
    s->core = s->context ? P.context_connect(s->context, NULL, 0) : NULL;
    if (!s->core) {
        end(s, "PipeWire doesn't answer");
        goto wait;
    }
    pw_core_add_listener(s->core, &s->core_hook, &core_events, s);
    char name[64];
    snprintf(name, sizeof name, "cinder-share-%d-%llx", (int)getpid(), (unsigned long long)(uintptr_t)s);
    s->stream = P.stream_new(s->core, name, P.properties_new_string("media.class=Video/Source media.role=Screen node.description=\"Cinder screen share\""));
    if (!s->stream) {
        spa_hook_remove(&s->core_hook);
        P.core_disconnect(s->core);
        s->core = NULL;
        end(s, "PipeWire has no stream to give");
        goto wait;
    }
    P.stream_add_listener(s->stream, &s->stream_hook, &stream_events, s);
    s->shoot_timer = pw_loop_add_timer(s->loop, on_shoot, s);
    s->settle_timer = pw_loop_add_timer(s->loop, on_settle, s);
    s->stale_timer = pw_loop_add_timer(s->loop, on_stale, s);
    s->leave_timer = pw_loop_add_timer(s->loop, on_leave, s);
    new_session(s);
    flush(s);
    s->io = pw_loop_add_io(s->loop, W.get_fd(s->link.display), SPA_IO_IN | SPA_IO_ERR | SPA_IO_HUP, false, on_wayland, s);
wait:
    P.main_loop_run(s->main);
    if (s->io)
        pw_loop_destroy_source(s->loop, s->io);
    close_all(s);
    if (s->shoot_timer) {
        pw_loop_destroy_source(s->loop, s->shoot_timer);
        pw_loop_destroy_source(s->loop, s->settle_timer);
        pw_loop_destroy_source(s->loop, s->stale_timer);
        pw_loop_destroy_source(s->loop, s->leave_timer);
    }
    release(s);
    return NULL;
}

struct cinder_share *cinder_share_start(uint64_t address, const char *monitor, int fps, int cursor, int dma, char *why, size_t len)
{
    if (load(why, len) < 0)
        return NULL;
    struct cinder_share *s = calloc(1, sizeof *s);
    if (!s) {
        snprintf(why, len, "out of memory");
        return NULL;
    }
    s->address = address;
    if (monitor) {
        s->has_monitor = 1;
        snprintf(s->monitor, sizeof s->monitor, "%s", monitor);
    }
    s->max_fps = s->fps = fps < 1 ? 60 : fps;
    s->cursor = cursor;
    s->dma = dma;
    s->gbm_fd = -1;
    s->last_mod_format = -1;
    s->ended_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    pthread_mutex_init(&s->lock, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&s->cond, &attr);
    pthread_condattr_destroy(&attr);

    P.init(NULL, NULL);
    s->main = P.main_loop_new(NULL);
    s->loop = s->main ? P.main_loop_get_loop(s->main) : NULL;
    s->stop = s->loop ? pw_loop_add_event(s->loop, on_stop, s) : NULL;
    if (s->ended_fd < 0 || !s->stop || pthread_create(&s->thread, NULL, run, s) != 0) {
        snprintf(why, len, "the capture thread can't start");
        release(s);
        return NULL;
    }
    pthread_detach(s->thread);
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    until.tv_sec += 3;
    pthread_mutex_lock(&s->lock);
    int r = 0;
    while (s->state == STARTING && r == 0)
        r = pthread_cond_timedwait(&s->cond, &s->lock, &until);
    int state = s->state;
    if (state != RUNNING)
        snprintf(why, len, "%s", s->why[0] ? s->why : "the stream didn't start in time");
    pthread_mutex_unlock(&s->lock);
    if (state != RUNNING) {
        cinder_share_stop(s);
        return NULL;
    }
    return s;
}

uint32_t cinder_share_node(struct cinder_share *s)
{
    pthread_mutex_lock(&s->lock);
    uint32_t node = s->node;
    pthread_mutex_unlock(&s->lock);
    return node;
}

void cinder_share_size(struct cinder_share *s, uint32_t *w, uint32_t *h)
{
    pthread_mutex_lock(&s->lock);
    *w = s->shown_w;
    *h = s->shown_h;
    pthread_mutex_unlock(&s->lock);
}

int cinder_share_ended_fd(struct cinder_share *s)
{
    return s->ended_fd;
}

void cinder_share_stop(struct cinder_share *s)
{
    if (s)
        pw_loop_signal_event(s->loop, s->stop);
}

int cinder_share_supported(char *why, size_t len)
{
    struct wl_link link;
    if (load(why, len) < 0 || cinder_wl_open(&link, why, len) < 0)
        return 0;
    cinder_wl_close(&link);
    return 1;
}
