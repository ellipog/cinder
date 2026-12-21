/*
 * The Wayland connection: opening libwayland-client, binding what Hyprland
 * offers for capture, and finding a window by the address its IPC gives.
 */

#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "wl.h"

/* The toplevel mapping protocol can also take a wlr handle, which the plugin
 * never sends. The generated table only needs the name to exist. */
const struct wl_interface zwlr_foreign_toplevel_handle_v1_interface = {"zwlr_foreign_toplevel_handle_v1", 1, 0, NULL, 0, NULL};

struct wl_api W;
static pthread_mutex_t load_lock = PTHREAD_MUTEX_INITIALIZER;
static int loaded;

uint64_t cinder_now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

int cinder_wl_load(char *why, size_t len)
{
    static const struct {
        const char *name;
        void **slot;
    } syms[] = {
        {"wl_display_connect", (void **)&W.connect},
        {"wl_display_disconnect", (void **)&W.disconnect},
        {"wl_display_get_fd", (void **)&W.get_fd},
        {"wl_display_flush", (void **)&W.flush},
        {"wl_display_dispatch_pending", (void **)&W.dispatch_pending},
        {"wl_display_prepare_read", (void **)&W.prepare_read},
        {"wl_display_read_events", (void **)&W.read_events},
        {"wl_display_cancel_read", (void **)&W.cancel_read},
        {"wl_display_get_error", (void **)&W.get_error},
        {"wl_proxy_marshal_flags", (void **)&W.marshal_flags},
        {"wl_proxy_destroy", (void **)&W.proxy_destroy},
        {"wl_proxy_add_listener", (void **)&W.add_listener},
        {"wl_proxy_set_user_data", (void **)&W.set_user_data},
        {"wl_proxy_get_user_data", (void **)&W.get_user_data},
        {"wl_proxy_get_version", (void **)&W.get_version},
    };
    int ok = -1;
    pthread_mutex_lock(&load_lock);
    if (loaded) {
        ok = 0;
        goto out;
    }
    void *lib = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        snprintf(why, len, "libwayland-client can't be opened: %s", dlerror());
        goto out;
    }
    for (size_t i = 0; i < sizeof syms / sizeof *syms; i++) {
        void *p = dlsym(lib, syms[i].name);
        if (!p) {
            snprintf(why, len, "libwayland-client has no %s", syms[i].name);
            goto out;
        }
        *syms[i].slot = p;
    }
    loaded = 1;
    ok = 0;
out:
    pthread_mutex_unlock(&load_lock);
    return ok;
}

/* Windows */

static void on_address(void *data, struct hyprland_toplevel_window_mapping_handle_v1 *h, uint32_t hi, uint32_t lo)
{
    (void)h;
    struct wl_window *w = data;
    w->address = (uint64_t)hi << 32 | lo;
    w->mapped = 1;
}

static void on_address_failed(void *data, struct hyprland_toplevel_window_mapping_handle_v1 *h)
{
    (void)h;
    ((struct wl_window *)data)->mapped = 1;
}

static const struct hyprland_toplevel_window_mapping_handle_v1_listener mapping_events = {
    .window_address = on_address,
    .failed = on_address_failed,
};

static void on_text(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *text)
{
    (void)data, (void)h, (void)text;
}

static void on_nothing(void *data, struct ext_foreign_toplevel_handle_v1 *h)
{
    (void)data, (void)h;
}

static const struct ext_foreign_toplevel_handle_v1_listener window_events = {
    .closed = on_nothing,
    .done = on_nothing,
    .title = on_text,
    .app_id = on_text,
    .identifier = on_text,
};

static void on_window(void *data, struct ext_foreign_toplevel_list_v1 *list, struct ext_foreign_toplevel_handle_v1 *handle)
{
    (void)list;
    struct wl_link *l = data;
    struct wl_window *w = calloc(1, sizeof *w);
    if (!w) {
        ext_foreign_toplevel_handle_v1_destroy(handle);
        return;
    }
    w->link = l;
    w->handle = handle;
    w->next = l->windows;
    l->windows = w;
    ext_foreign_toplevel_handle_v1_add_listener(handle, &window_events, w);
}

static void on_list_finished(void *data, struct ext_foreign_toplevel_list_v1 *list)
{
    (void)data, (void)list;
}

static const struct ext_foreign_toplevel_list_v1_listener list_events = {
    .toplevel = on_window,
    .finished = on_list_finished,
};

/* Monitors */

static void on_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t w, int32_t h, int32_t s, const char *make, const char *model, int32_t t)
{
    (void)d, (void)o, (void)x, (void)y, (void)w, (void)h, (void)s, (void)make, (void)model, (void)t;
}

static void on_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh)
{
    (void)d, (void)o, (void)flags, (void)w, (void)h, (void)refresh;
}

static void on_output_done(void *d, struct wl_output *o)
{
    (void)d, (void)o;
}

static void on_scale(void *d, struct wl_output *o, int32_t scale)
{
    (void)d, (void)o, (void)scale;
}

static void on_output_name(void *d, struct wl_output *o, const char *name)
{
    (void)o;
    struct wl_monitor *m = d;
    snprintf(m->name, sizeof m->name, "%s", name);
}

static void on_description(void *d, struct wl_output *o, const char *text)
{
    (void)d, (void)o, (void)text;
}

static const struct wl_output_listener output_events = {
    .geometry = on_geometry,
    .mode = on_mode,
    .done = on_output_done,
    .scale = on_scale,
    .name = on_output_name,
    .description = on_description,
};

/* Globals */

static uint32_t at_most(uint32_t offered, uint32_t wanted)
{
    return offered < wanted ? offered : wanted;
}

static void on_global(void *data, struct wl_registry *r, uint32_t name, const char *interface, uint32_t version)
{
    struct wl_link *l = data;
#define IS(i) (strcmp(interface, i.name) == 0)
    if (IS(wl_shm_interface) && !l->shm) {
        l->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    } else if (IS(wl_output_interface) && version >= 4) {
        struct wl_monitor *m = calloc(1, sizeof *m);
        if (!m)
            return;
        m->output = wl_registry_bind(r, name, &wl_output_interface, 4);
        m->global = name;
        m->next = l->monitors;
        l->monitors = m;
        wl_output_add_listener(m->output, &output_events, m);
    } else if (IS(zwp_linux_dmabuf_v1_interface) && version >= 3 && !l->dmabuf) {
        /* Version 4 stops the format events, which the plugin doesn't use. */
        l->dmabuf = wl_registry_bind(r, name, &zwp_linux_dmabuf_v1_interface, at_most(version, 4));
    } else if (IS(ext_foreign_toplevel_list_v1_interface) && !l->list) {
        l->list = wl_registry_bind(r, name, &ext_foreign_toplevel_list_v1_interface, 1);
        ext_foreign_toplevel_list_v1_add_listener(l->list, &list_events, l);
    } else if (IS(ext_foreign_toplevel_image_capture_source_manager_v1_interface) && !l->window_sources) {
        l->window_sources = wl_registry_bind(r, name, &ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1);
    } else if (IS(ext_output_image_capture_source_manager_v1_interface) && !l->monitor_sources) {
        l->monitor_sources = wl_registry_bind(r, name, &ext_output_image_capture_source_manager_v1_interface, 1);
    } else if (IS(ext_image_copy_capture_manager_v1_interface) && !l->capture) {
        l->capture = wl_registry_bind(r, name, &ext_image_copy_capture_manager_v1_interface, 1);
    } else if (IS(hyprland_toplevel_mapping_manager_v1_interface) && !l->mapping) {
        l->mapping = wl_registry_bind(r, name, &hyprland_toplevel_mapping_manager_v1_interface, 1);
    }
#undef IS
}

static void on_global_gone(void *data, struct wl_registry *r, uint32_t name)
{
    (void)data, (void)r, (void)name;
}

static const struct wl_registry_listener registry_events = {
    .global = on_global,
    .global_remove = on_global_gone,
};

static void on_sync(void *data, struct wl_callback *cb, uint32_t serial)
{
    (void)cb, (void)serial;
    *(int *)data = 1;
}

static const struct wl_callback_listener sync_events = {.done = on_sync};

int cinder_wl_pump(struct wl_link *l)
{
    while (W.prepare_read(l->display) != 0) {
        if (W.dispatch_pending(l->display) < 0)
            return -1;
    }
    if (W.flush(l->display) < 0 && errno != EAGAIN) {
        W.cancel_read(l->display);
        return -1;
    }
    struct pollfd p = {.fd = W.get_fd(l->display), .events = POLLIN};
    if (poll(&p, 1, 0) > 0) {
        if (W.read_events(l->display) < 0)
            return -1;
    } else {
        W.cancel_read(l->display);
    }
    if (W.dispatch_pending(l->display) < 0)
        return -1;
    if (W.flush(l->display) < 0 && errno != EAGAIN)
        return -1;
    return W.get_error(l->display) ? -1 : 0;
}

int cinder_wl_wait(struct wl_link *l, const int *until, uint64_t deadline)
{
    for (;;) {
        if (cinder_wl_pump(l) < 0)
            return -1;
        if (*until)
            return 0;
        uint64_t now = cinder_now_ns();
        if (now >= deadline)
            return -1;
        uint64_t left = (deadline - now) / 1000000u + 1;
        struct pollfd p = {.fd = W.get_fd(l->display), .events = POLLIN};
        if (poll(&p, 1, left > 1000 ? 1000 : (int)left) < 0 && errno != EINTR)
            return -1;
    }
}

static int sync_with(struct wl_link *l, uint64_t deadline)
{
    l->synced = 0;
    struct wl_callback *cb = wl_display_sync(l->display);
    wl_callback_add_listener(cb, &sync_events, &l->synced);
    int r = cinder_wl_wait(l, &l->synced, deadline);
    wl_callback_destroy(cb);
    return r;
}

int cinder_wl_open(struct wl_link *l, char *why, size_t len)
{
    memset(l, 0, sizeof *l);
    if (cinder_wl_load(why, len) < 0)
        return -1;
    l->display = W.connect(NULL);
    if (!l->display) {
        snprintf(why, len, "no Wayland compositor answers");
        return -1;
    }
    uint64_t deadline = cinder_now_ns() + 2000000000u;
    l->registry = wl_display_get_registry(l->display);
    wl_registry_add_listener(l->registry, &registry_events, l);
    /* One round for the globals, one for the windows and monitor names, one
     * for the windows' addresses. */
    if (sync_with(l, deadline) < 0 || sync_with(l, deadline) < 0)
        goto lost;
    if (!l->shm || !l->capture || !l->monitor_sources) {
        snprintf(why, len, "the compositor has no ext-image-copy-capture");
        cinder_wl_close(l);
        return -1;
    }
    if (!l->list || !l->window_sources || !l->mapping) {
        snprintf(why, len, "this version of Hyprland can't capture single windows");
        cinder_wl_close(l);
        return -1;
    }
    for (struct wl_window *w = l->windows; w; w = w->next) {
        w->mapping = hyprland_toplevel_mapping_manager_v1_get_window_for_toplevel(l->mapping, w->handle);
        hyprland_toplevel_window_mapping_handle_v1_add_listener(w->mapping, &mapping_events, w);
    }
    if (sync_with(l, deadline) < 0)
        goto lost;
    return 0;
lost:
    snprintf(why, len, "the compositor stopped answering");
    cinder_wl_close(l);
    return -1;
}

void cinder_wl_close(struct wl_link *l)
{
    if (!l->display)
        return;
    while (l->windows) {
        struct wl_window *w = l->windows;
        l->windows = w->next;
        if (w->mapping)
            hyprland_toplevel_window_mapping_handle_v1_destroy(w->mapping);
        ext_foreign_toplevel_handle_v1_destroy(w->handle);
        free(w);
    }
    while (l->monitors) {
        struct wl_monitor *m = l->monitors;
        l->monitors = m->next;
        wl_output_release(m->output);
        free(m);
    }
    if (l->mapping)
        hyprland_toplevel_mapping_manager_v1_destroy(l->mapping);
    if (l->capture)
        ext_image_copy_capture_manager_v1_destroy(l->capture);
    if (l->window_sources)
        ext_foreign_toplevel_image_capture_source_manager_v1_destroy(l->window_sources);
    if (l->monitor_sources)
        ext_output_image_capture_source_manager_v1_destroy(l->monitor_sources);
    if (l->list)
        ext_foreign_toplevel_list_v1_destroy(l->list);
    if (l->dmabuf)
        zwp_linux_dmabuf_v1_destroy(l->dmabuf);
    if (l->shm)
        wl_shm_destroy(l->shm);
    if (l->registry)
        wl_registry_destroy(l->registry);
    W.flush(l->display);
    W.disconnect(l->display);
    memset(l, 0, sizeof *l);
}

struct ext_image_capture_source_v1 *cinder_wl_source(struct wl_link *l, uint64_t address, const char *monitor)
{
    if (monitor) {
        for (struct wl_monitor *m = l->monitors; m; m = m->next) {
            if (strcmp(m->name, monitor) == 0)
                return ext_output_image_capture_source_manager_v1_create_source(l->monitor_sources, m->output);
        }
        return NULL;
    }
    if (!address || !l->window_sources)
        return NULL;
    for (struct wl_window *w = l->windows; w; w = w->next) {
        if (w->address == address)
            return ext_foreign_toplevel_image_capture_source_manager_v1_create_source(l->window_sources, w->handle);
    }
    return NULL;
}
