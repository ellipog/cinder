#define _GNU_SOURCE
#include "share.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* What the icons use of librsvg and Cairo, which are opened the first time an
 * SVG icon is drawn. Without them those windows show without an icon. */
struct rect {
    double x, y, w, h;
};

static struct {
    void *(*from_file)(const char *path, void **error);
    int (*render)(void *handle, void *cr, const struct rect *viewport, void **error);
    void (*unref)(void *object);
    void (*error_free)(void *error);
    void *(*surface)(int format, int w, int h);
    void *(*create)(void *surface);
    void (*destroy)(void *cr);
    void (*surface_destroy)(void *surface);
    void (*flush)(void *surface);
    unsigned char *(*data)(void *surface);
    int (*stride)(void *surface);
} svg;
static int svg_ready;
static pthread_once_t svg_once = PTHREAD_ONCE_INIT;

#define ARGB32 0

static void svg_open(void)
{
    void *rsvg = dlopen("librsvg-2.so.2", RTLD_NOW | RTLD_LOCAL);
    void *cairo = dlopen("libcairo.so.2", RTLD_NOW | RTLD_LOCAL);
    void *gobject = dlopen("libgobject-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    void *glib = dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!rsvg || !cairo || !gobject || !glib)
        return;
#define GET(lib, field, name) \
    if (!(*(void **)&svg.field = dlsym(lib, name))) \
        return
    GET(rsvg, from_file, "rsvg_handle_new_from_file");
    GET(rsvg, render, "rsvg_handle_render_document");
    GET(gobject, unref, "g_object_unref");
    GET(glib, error_free, "g_error_free");
    GET(cairo, surface, "cairo_image_surface_create");
    GET(cairo, create, "cairo_create");
    GET(cairo, destroy, "cairo_destroy");
    GET(cairo, surface_destroy, "cairo_surface_destroy");
    GET(cairo, flush, "cairo_surface_flush");
    GET(cairo, data, "cairo_image_surface_get_data");
    GET(cairo, stride, "cairo_image_surface_get_stride");
#undef GET
    svg_ready = 1;
}

/* Cairo's pixels are B, G, R, A in memory, with the colours already
 * multiplied by the alpha. */
static void unmultiply(const unsigned char *from, uint8_t *to)
{
    unsigned a = from[3];
    for (int c = 0; c < 3; c++)
        to[c] = a ? (uint8_t)((from[2 - c] * 255u + a / 2) / a) : 0;
    to[3] = (uint8_t)a;
}

uint8_t *cinder_share_svg(const char *path, uint32_t size)
{
    pthread_once(&svg_once, svg_open);
    if (!svg_ready || size == 0 || size > 1024)
        return NULL;
    void *error = NULL;
    void *handle = svg.from_file(path, &error);
    if (!handle) {
        if (error)
            svg.error_free(error);
        return NULL;
    }
    uint8_t *out = NULL;
    void *surface = svg.surface(ARGB32, (int)size, (int)size);
    void *cr = svg.create(surface);
    struct rect all = {0, 0, size, size};
    if (svg.render(handle, cr, &all, &error)) {
        svg.flush(surface);
        const unsigned char *pixels = svg.data(surface);
        int stride = svg.stride(surface);
        out = pixels ? malloc((size_t)size * size * 4) : NULL;
        for (uint32_t y = 0; out && y < size; y++)
            for (uint32_t x = 0; x < size; x++)
                unmultiply(pixels + (size_t)y * (size_t)stride + x * 4, out + ((size_t)y * size + x) * 4);
    } else if (error) {
        svg.error_free(error);
    }
    svg.destroy(cr);
    svg.surface_destroy(surface);
    svg.unref(handle);
    return out;
}

static pthread_mutex_t apps_lock = PTHREAD_MUTEX_INITIALIZER;

void cinder_share_apps_lock(void)
{
    pthread_mutex_lock(&apps_lock);
}

void cinder_share_apps_unlock(void)
{
    pthread_mutex_unlock(&apps_lock);
}
