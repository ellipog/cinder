/*
 * The plugin's own Wayland connection to Hyprland. libwayland-client is
 * opened with dlopen, so the generated protocol headers must see the
 * redirects below: include this file, never wayland-client.h.
 */

#ifndef CINDER_SHARE_WL_H
#define CINDER_SHARE_WL_H

#include <stddef.h>
#include <stdint.h>

#include <wayland-client-core.h>

struct wl_api {
    struct wl_display *(*connect)(const char *);
    void (*disconnect)(struct wl_display *);
    int (*get_fd)(struct wl_display *);
    int (*flush)(struct wl_display *);
    int (*dispatch_pending)(struct wl_display *);
    int (*prepare_read)(struct wl_display *);
    int (*read_events)(struct wl_display *);
    void (*cancel_read)(struct wl_display *);
    int (*get_error)(struct wl_display *);
    struct wl_proxy *(*marshal_flags)(struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t, uint32_t, ...);
    void (*proxy_destroy)(struct wl_proxy *);
    int (*add_listener)(struct wl_proxy *, void (**)(void), void *);
    void (*set_user_data)(struct wl_proxy *, void *);
    void *(*get_user_data)(struct wl_proxy *);
    uint32_t (*get_version)(struct wl_proxy *);
};

extern struct wl_api W;

#define wl_proxy_marshal_flags W.marshal_flags
#define wl_proxy_destroy W.proxy_destroy
#define wl_proxy_add_listener W.add_listener
#define wl_proxy_set_user_data W.set_user_data
#define wl_proxy_get_user_data W.get_user_data
#define wl_proxy_get_version W.get_version

#include <wayland-client-protocol.h>

#include "protocol/ext-foreign-toplevel-list-v1.h"
#include "protocol/ext-image-capture-source-v1.h"
#include "protocol/ext-image-copy-capture-v1.h"
#include "protocol/hyprland-toplevel-mapping-v1.h"
#include "protocol/linux-dmabuf-v1.h"

struct wl_link;

struct wl_window {
    struct wl_window *next;
    struct wl_link *link;
    struct ext_foreign_toplevel_handle_v1 *handle;
    struct hyprland_toplevel_window_mapping_handle_v1 *mapping;
    uint64_t address;
    int mapped;
};

struct wl_monitor {
    struct wl_monitor *next;
    struct wl_output *output;
    uint32_t global;
    char name[64];
};

struct wl_link {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_shm *shm;
    struct zwp_linux_dmabuf_v1 *dmabuf;
    struct ext_foreign_toplevel_list_v1 *list;
    struct ext_foreign_toplevel_image_capture_source_manager_v1 *window_sources;
    struct ext_output_image_capture_source_manager_v1 *monitor_sources;
    struct ext_image_copy_capture_manager_v1 *capture;
    struct hyprland_toplevel_mapping_manager_v1 *mapping;
    struct wl_window *windows;
    struct wl_monitor *monitors;
    int synced;
};

/* Opens libwayland-client once. 0 on success, otherwise `why` says what is
 * missing. */
int cinder_wl_load(char *why, size_t len);

/* Connects and learns every window and monitor. 0 on success. */
int cinder_wl_open(struct wl_link *l, char *why, size_t len);
void cinder_wl_close(struct wl_link *l);

/* Reads and handles events until `*until` is nonzero or `deadline` (from
 * cinder_now_ns) passes. 0 when `*until` was set, -1 on a timeout or a lost
 * connection. */
int cinder_wl_wait(struct wl_link *l, const int *until, uint64_t deadline);

/* Reads and handles what is waiting on the connection, without blocking.
 * -1 when the connection is lost. */
int cinder_wl_pump(struct wl_link *l);

/* A capture source for the window at `address`, or for the monitor called
 * `monitor` when that isn't NULL. NULL when there is none. */
struct ext_image_capture_source_v1 *cinder_wl_source(struct wl_link *l, uint64_t address, const char *monitor);

uint64_t cinder_now_ns(void);

#endif
