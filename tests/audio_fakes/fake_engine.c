/* Stands in for Discord's media engine in tests/audio_tap.calx. Like the
 * real one, it imports PulseAudio and finds PipeWire with dlsym, so the
 * tap's patching of both runs as it would in Discord. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void *pa_stream_new(void *, const char *, const void *, const void *);
void *pa_stream_new_with_proplist(void *, const char *, const void *, const void *, void *);
int pa_stream_connect_record(void *, const char *, const void *, int);
int pa_stream_connect_playback(void *, const char *, const void *, int, const void *, void *);
int pa_stream_peek(void *, const void **, size_t *);
int pa_stream_drop(void *);
int pa_stream_begin_write(void *, void **, size_t *);
int pa_stream_write(void *, const void *, size_t, void (*)(void *), int64_t, int);
int pa_stream_disconnect(void *);
void fake_set_input(const void *, uint32_t);
uint32_t fake_played(void *);
void fake_free(void *);

struct spa_chunk {
    uint32_t offset;
    uint32_t size;
    int32_t stride;
    int32_t flags;
};
struct spa_data {
    uint32_t type;
    uint32_t flags;
    int64_t fd;
    uint32_t mapoffset;
    uint32_t maxsize;
    void *data;
    struct spa_chunk *chunk;
};
struct spa_buffer {
    uint32_t n_metas;
    uint32_t n_datas;
    void *metas;
    struct spa_data *datas;
};
struct pw_buffer {
    struct spa_buffer *buffer;
};

/* A Format object pod as pw_stream_connect takes it. The sample format is
 * an enum choice, as the real engine offers it. */
static void format_pod(uint32_t *w, uint32_t media, uint32_t format, uint32_t channels) {
    uint32_t n = 2;
    w[n++] = 0x40003; /* SPA_TYPE_OBJECT_Format */
    w[n++] = 3;       /* SPA_PARAM_EnumFormat */
    uint32_t ids[][2] = {{1, media}, {2, 1}};
    for (int i = 0; i < 2; i++) {
        uint32_t prop[] = {ids[i][0], 0, 4, 3, ids[i][1], 0};
        memcpy(w + n, prop, sizeof prop);
        n += 6;
    }
    uint32_t choice[] = {0x10001, 0, 24, 19, 1, 0, 4, 3, format, 0x11b};
    memcpy(w + n, choice, sizeof choice);
    n += 10;
    uint32_t ints[][2] = {{0x10003, 48000}, {0x10004, channels}};
    for (int i = 0; i < 2; i++) {
        uint32_t prop[] = {ints[i][0], 0, 4, 4, ints[i][1], 0};
        memcpy(w + n, prop, sizeof prop);
        n += 6;
    }
    w[0] = (n - 2) * 4;
    w[1] = 15; /* SPA_TYPE_Object */
}

typedef void *(*new_fn)(void *, const char *, void *);
typedef int (*connect_fn)(void *, int, uint32_t, int, const void **, uint32_t);
typedef struct pw_buffer *(*dequeue_fn)(void *);
typedef int (*queue_fn)(void *, struct pw_buffer *);
typedef int (*disconnect_fn)(void *);
typedef void (*destroy_fn)(void *);

/* Runs one buffer through a PipeWire stream. Capture (direction 0) gives
 * what the engine read; playback (1) what the server got. */
int engine_pw(int direction, uint32_t media, uint32_t format, uint32_t channels, const void *in, uint32_t bytes,
              void *out) {
    void *lib = dlopen("libfake_sound.so", RTLD_NOW);
    if (!lib) return -1;
    new_fn make = (new_fn)dlsym(lib, "pw_stream_new");
    connect_fn connect = (connect_fn)dlsym(lib, "pw_stream_connect");
    dequeue_fn dequeue = (dequeue_fn)dlsym(lib, "pw_stream_dequeue_buffer");
    queue_fn queue = (queue_fn)dlsym(lib, "pw_stream_queue_buffer");
    disconnect_fn disconnect = (disconnect_fn)dlsym(lib, "pw_stream_disconnect");
    destroy_fn destroy = (destroy_fn)dlsym(lib, "pw_stream_destroy");
    uint32_t pod[64];
    format_pod(pod, media, format, channels);
    const void *params[] = {pod};
    void *s = make(0, "engine", 0);
    connect(s, direction, 0xffffffffu, 0, params, 1);
    int got;
    if (direction == 0) {
        fake_set_input(in, bytes);
        struct pw_buffer *b = dequeue(s);
        struct spa_data *d = &b->buffer->datas[0];
        memcpy(out, (uint8_t *)d->data + d->chunk->offset, d->chunk->size);
        got = (int)d->chunk->size;
        queue(s, b);
    } else {
        struct pw_buffer *b = dequeue(s);
        struct spa_data *d = &b->buffer->datas[0];
        memcpy(d->data, in, bytes);
        d->chunk->offset = 0;
        d->chunk->size = bytes;
        queue(s, b);
        got = (int)fake_played(out);
    }
    disconnect(s);
    destroy(s);
    dlclose(lib);
    return got;
}

/* The same through a PulseAudio stream. Playback writes into the buffer
 * pa_stream_begin_write lends when `lend` is set, or else from the engine's
 * own memory with a free callback. */
int engine_pa(int direction, uint32_t format, uint32_t channels, const void *in, uint32_t bytes, void *out, int lend) {
    uint8_t spec[12] = {0};
    uint32_t rate = 48000;
    memcpy(spec, &format, 4);
    memcpy(spec + 4, &rate, 4);
    spec[8] = (uint8_t)channels;
    int got;
    if (direction == 0) {
        void *s = pa_stream_new(0, "engine", spec, 0);
        pa_stream_connect_record(s, 0, 0, 0);
        fake_set_input(in, bytes);
        const void *data;
        size_t n;
        pa_stream_peek(s, &data, &n);
        memcpy(out, data, n);
        got = (int)n;
        pa_stream_drop(s);
        pa_stream_disconnect(s);
    } else {
        void *s = pa_stream_new_with_proplist(0, "engine", spec, 0, 0);
        pa_stream_connect_playback(s, 0, 0, 0, 0, 0);
        if (lend) {
            void *p;
            size_t n = (size_t)-1;
            pa_stream_begin_write(s, &p, &n);
            memcpy(p, in, bytes);
            pa_stream_write(s, p, bytes, 0, 0, 0);
        } else {
            void *p = malloc(bytes);
            memcpy(p, in, bytes);
            pa_stream_write(s, p, bytes, fake_free, 0, 0);
        }
        got = (int)fake_played(out);
        pa_stream_disconnect(s);
    }
    return got;
}
