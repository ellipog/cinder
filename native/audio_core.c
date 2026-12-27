/* Shared state for voice and audio, and the audio frame tap. Calx has no
 * global variables or atomics yet, and audio runs on the sound server's
 * real-time threads, so this part is C:
 *
 * - cells: a few addresses of Calx values, each behind its own lock, for
 *   state that a plain `fn` has to reach (the recorder's queue);
 * - the tap: Discord's media engine (libdiscord_media_core.so) reads the
 *   microphone and plays sound through PipeWire's pw_stream, found with
 *   dlsym, or PulseAudio's pa_stream, imported. The tap patches those
 *   lookups and imports in the engine alone, so every buffer passes through
 *   `process`: the microphone before Discord's own processing, and what
 *   Discord plays after its mixing. Native plugins add filters with
 *   cinder_audio_add_filter; WebAssembly plugins get levels and a gain,
 *   since a 10 ms buffer can't wait on a plugin's queue.
 *
 * Nothing on the audio path locks or allocates. With no filter and no gain
 * the wrappers only measure the level and call through. */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static void relax(void) { SwitchToThread(); }
#else
#include <sched.h>
static void relax(void) { sched_yield(); }
#endif

#define CELLS 8

static _Atomic uint64_t cell_value[CELLS];
static atomic_flag cell_lock[CELLS] = {ATOMIC_FLAG_INIT, ATOMIC_FLAG_INIT, ATOMIC_FLAG_INIT, ATOMIC_FLAG_INIT,
                                       ATOMIC_FLAG_INIT, ATOMIC_FLAG_INIT, ATOMIC_FLAG_INIT, ATOMIC_FLAG_INIT};

/* Locks cell `i` and gives what it holds, 0 for nothing. The caller gives it
 * back with cinder_audio_cell_put on every path. */
uint64_t cinder_audio_cell_take(int32_t i) {
    if (i < 0 || i >= CELLS) return 0;
    while (atomic_flag_test_and_set_explicit(&cell_lock[i], memory_order_acquire)) relax();
    return atomic_load_explicit(&cell_value[i], memory_order_relaxed);
}

/* Stores `value` in cell `i` and unlocks it. */
void cinder_audio_cell_put(int32_t i, uint64_t value) {
    if (i < 0 || i >= CELLS) return;
    atomic_store_explicit(&cell_value[i], value, memory_order_relaxed);
    atomic_flag_clear_explicit(&cell_lock[i], memory_order_release);
}

/* An address as a pointer, which the installed Calx can't make itself. */
uint8_t *cinder_audio_ptr(uint64_t addr) { return (uint8_t *)(uintptr_t)addr; }

/* ---- Filters, gain and levels (every system) ---------------------------- */

/* The microphone, before Discord's noise suppression, echo cancellation
 * and gain; and what Discord plays, after it mixed every voice and sound. */
#define DIR_INPUT 0
#define DIR_OUTPUT 1
#define FILTERS 16

/* A native plugin's filter: changes `frames` interleaved float samples of
 * `channels` channels in place, -1 to 1. Runs on the sound server's
 * real-time thread: it must not lock, allocate or wait. */
typedef void (*cinder_audio_filter_fn)(void *ctx, int32_t direction, float *samples, uint32_t frames, uint32_t channels,
                                       uint32_t rate);

struct filter {
    _Atomic(cinder_audio_filter_fn) fn;
    _Atomic(void *) ctx;
};

static struct filter filters[2][FILTERS];
static _Atomic int32_t filter_count[2];
/* The built-in gain as float bits; 1.0 is none. */
static _Atomic uint32_t gain_bits[2] = {0x3f800000u, 0x3f800000u};
static _Atomic uint32_t level_bits[2];
static _Atomic uint64_t buffers_seen[2];
static _Atomic uint64_t frames_seen[2];

static float bits_float(uint32_t b) {
    float f;
    memcpy(&f, &b, 4);
    return f;
}

static uint32_t float_bits(float f) {
    uint32_t b;
    memcpy(&b, &f, 4);
    return b;
}

/* Holds a slot while its filter's context is stored, so the slot is
 * claimed before anything in it changes. Does nothing if it runs. */
static void claimed(void *ctx, int32_t direction, float *samples, uint32_t frames, uint32_t channels, uint32_t rate) {
    (void)ctx, (void)direction, (void)samples, (void)frames, (void)channels, (void)rate;
}

/* Adds a filter. Gives its slot, for cinder_audio_remove_filter, or -1. */
int32_t cinder_audio_add_filter(int32_t direction, cinder_audio_filter_fn fn, void *ctx) {
    if (direction < 0 || direction > 1 || !fn || fn == claimed) return -1;
    for (int32_t i = 0; i < FILTERS; i++) {
        cinder_audio_filter_fn none = 0;
        if (atomic_compare_exchange_strong(&filters[direction][i].fn, &none, claimed)) {
            atomic_store(&filters[direction][i].ctx, ctx);
            atomic_store(&filters[direction][i].fn, fn);
            atomic_fetch_add(&filter_count[direction], 1);
            return i;
        }
    }
    return -1;
}

/* Removes a filter. Its last call may still be running on the audio thread
 * for one buffer after this returns. */
void cinder_audio_remove_filter(int32_t direction, int32_t slot) {
    if (direction < 0 || direction > 1 || slot < 0 || slot >= FILTERS) return;
    cinder_audio_filter_fn was = atomic_load(&filters[direction][slot].fn);
    /* A slot being added isn't anyone's to remove yet. */
    if (!was || was == claimed) return;
    if (atomic_compare_exchange_strong(&filters[direction][slot].fn, &was, (cinder_audio_filter_fn)0))
        atomic_fetch_sub(&filter_count[direction], 1);
}

/* Sets the built-in gain, a factor: 1 for none, 2 for twice as loud. */
void cinder_audio_set_gain(int32_t direction, float factor) {
    if (direction < 0 || direction > 1 || !(factor >= 0.0f) || factor > 64.0f) return;
    atomic_store(&gain_bits[direction], float_bits(factor));
}

float cinder_audio_gain(int32_t direction) {
    if (direction < 0 || direction > 1) return 1.0f;
    return bits_float(atomic_load(&gain_bits[direction]));
}

/* The loudness of the last buffer, root mean square, 0 to 1. */
float cinder_audio_level(int32_t direction) {
    if (direction < 0 || direction > 1) return 0.0f;
    return bits_float(atomic_load_explicit(&level_bits[direction], memory_order_relaxed));
}

/* Buffers and frames the tap has seen in a direction. */
uint64_t cinder_audio_buffers(int32_t direction) {
    if (direction < 0 || direction > 1) return 0;
    return atomic_load_explicit(&buffers_seen[direction], memory_order_relaxed);
}

uint64_t cinder_audio_frames(int32_t direction) {
    if (direction < 0 || direction > 1) return 0;
    return atomic_load_explicit(&frames_seen[direction], memory_order_relaxed);
}

#define FMT_NONE 0
#define FMT_S16 1
#define FMT_F32 2
#define SCRATCH 16384

static _Thread_local float scratch[SCRATCH];

static int busy(int32_t direction) {
    return atomic_load_explicit(&filter_count[direction], memory_order_relaxed) > 0 ||
           atomic_load_explicit(&gain_bits[direction], memory_order_relaxed) != 0x3f800000u;
}

/* Runs `bytes` of interleaved sound through the gain and the filters, and
 * measures it. */
static void run_filters(int32_t direction, float *x, uint32_t frames, uint32_t channels, uint32_t rate) {
    float g = bits_float(atomic_load_explicit(&gain_bits[direction], memory_order_relaxed));
    uint32_t n = frames * channels;
    if (g != 1.0f)
        for (uint32_t i = 0; i < n; i++) x[i] *= g;
    if (atomic_load_explicit(&filter_count[direction], memory_order_relaxed) > 0) {
        for (int i = 0; i < FILTERS; i++) {
            cinder_audio_filter_fn fn = atomic_load_explicit(&filters[direction][i].fn, memory_order_acquire);
            if (!fn || fn == claimed) continue;
            void *ctx = atomic_load_explicit(&filters[direction][i].ctx, memory_order_acquire);
            /* The slot was removed and taken again while its context was
             * read: skip it this buffer rather than mix one filter's
             * function with another's context. */
            if (atomic_load_explicit(&filters[direction][i].fn, memory_order_acquire) != fn) continue;
            fn(ctx, direction, x, frames, channels, rate);
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        if (x[i] > 1.0f) x[i] = 1.0f;
        if (x[i] < -1.0f) x[i] = -1.0f;
    }
}

static void measure(int32_t direction, double sum, uint32_t n, uint32_t frames) {
    float rms = n ? (float)__builtin_sqrt(sum / n) : 0.0f;
    atomic_store_explicit(&level_bits[direction], float_bits(rms), memory_order_relaxed);
    atomic_fetch_add_explicit(&buffers_seen[direction], 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&frames_seen[direction], frames, memory_order_relaxed);
}

/* Processes one buffer in place, or only measures it when it can't be
 * written: memory the sound server mapped read-only would crash. */
static void process(int32_t direction, void *data, uint32_t bytes, int fmt, uint32_t channels, uint32_t rate,
                    int writable) {
    if (!data || !channels || fmt == FMT_NONE) return;
    int on = writable && busy(direction);
    double sum = 0;
    if (fmt == FMT_F32) {
        float *x = data;
        uint32_t n = bytes / 4;
        uint32_t frames = n / channels;
        if (on) run_filters(direction, x, frames, channels, rate);
        for (uint32_t i = 0; i < n; i++) sum += (double)x[i] * x[i];
        measure(direction, sum, n, frames);
    } else if (fmt == FMT_S16) {
        int16_t *s = data;
        uint32_t n = bytes / 2;
        uint32_t frames = n / channels;
        if (on && n <= SCRATCH) {
            for (uint32_t i = 0; i < n; i++) scratch[i] = s[i] / 32768.0f;
            run_filters(direction, scratch, frames, channels, rate);
            /* The same scale both ways, so a gain of 1 changes nothing. */
            for (uint32_t i = 0; i < n; i++) {
                float v = scratch[i] * 32768.0f;
                v = v >= 0 ? v + 0.5f : v - 0.5f;
                s[i] = v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : (int16_t)v;
            }
        }
        for (uint32_t i = 0; i < n; i++) sum += ((double)s[i] / 32768.0) * ((double)s[i] / 32768.0);
        measure(direction, sum, n, frames);
    }
}

/* Runs `samples` through a direction's chain, as the tap would: for tests
 * and for Cinder's own use. `fmt` is 1 for 16-bit and 2 for float. */
void cinder_audio_process(int32_t direction, void *data, uint32_t bytes, int32_t fmt, uint32_t channels, uint32_t rate) {
    if (direction < 0 || direction > 1) return;
    process(direction, data, bytes, fmt, channels, rate, 1);
}

/* ---- The tap (Linux) ----------------------------------------------------- */

#ifdef __linux__
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <stdlib.h>

#define BACKEND_PIPEWIRE 1
#define BACKEND_PULSE 2
#define STREAMS 64
#define COPY_BYTES 65536

/* A stream the engine opened, known once it connects. */
struct stream {
    _Atomic(void *) key;
    int32_t backend;
    int32_t direction;
    int32_t fmt;
    uint32_t channels;
    uint32_t rate;
    /* PulseAudio: what pa_stream_peek gave, copied so the server's
     * read-only memory isn't written; and the buffer pa_stream_begin_write
     * lent, which is written in place. */
    uint8_t *copy;
    const uint8_t *lent;
    size_t lent_bytes;
    _Atomic uint64_t buffers;
};

static struct stream streams[STREAMS];
/* Formats a PulseAudio stream was made with, until it connects. */
struct pending_format {
    _Atomic(void *) key;
    int32_t fmt;
    uint32_t channels;
    uint32_t rate;
};
static struct pending_format pending[STREAMS];
static atomic_flag streams_lock = ATOMIC_FLAG_INIT;

static struct stream *find_stream(void *key) {
    if (!key) return 0;
    for (int i = 0; i < STREAMS; i++)
        if (atomic_load_explicit(&streams[i].key, memory_order_acquire) == key) return &streams[i];
    return 0;
}

/* Registers a stream. Runs where the engine connects it, not on the audio
 * thread, so it may allocate. */
static void add_stream(void *key, int32_t backend, int32_t direction, int32_t fmt, uint32_t channels, uint32_t rate) {
    if (!key) return;
    while (atomic_flag_test_and_set_explicit(&streams_lock, memory_order_acquire)) relax();
    struct stream *s = find_stream(key);
    for (int i = 0; !s && i < STREAMS; i++)
        if (!atomic_load(&streams[i].key)) s = &streams[i];
    if (s) {
        atomic_store(&s->key, (void *)0);
        s->backend = backend;
        s->direction = direction;
        s->fmt = fmt;
        s->channels = channels;
        s->rate = rate;
        s->lent = 0;
        s->lent_bytes = 0;
        atomic_store(&s->buffers, 0);
        if (backend == BACKEND_PULSE && !s->copy) s->copy = malloc(COPY_BYTES);
        atomic_store_explicit(&s->key, key, memory_order_release);
    }
    atomic_flag_clear_explicit(&streams_lock, memory_order_release);
}

static void drop_stream(void *key) {
    struct stream *s = find_stream(key);
    if (s) atomic_store_explicit(&s->key, (void *)0, memory_order_release);
}

/* What the tap has seen, for `audio.streams`: one line per stream,
 * "backend direction format channels rate buffers". Gives the length. */
int32_t cinder_audio_streams(char *out, int32_t cap) {
    int32_t at = 0;
    if (cap > 0) out[0] = 0;
    for (int i = 0; i < STREAMS; i++) {
        struct stream *s = &streams[i];
        if (!atomic_load(&s->key)) continue;
        char line[96];
        int n = snprintf(line, sizeof line, "%s %s %s %u %u %llu\n", s->backend == BACKEND_PULSE ? "pulse" : "pipewire",
                         s->direction == DIR_INPUT ? "input" : "output",
                         s->fmt == FMT_S16 ? "s16" : s->fmt == FMT_F32 ? "f32" : "other", s->channels, s->rate,
                         (unsigned long long)atomic_load(&s->buffers));
        if (n <= 0 || at + n >= cap) break;
        memcpy(out + at, line, (size_t)n + 1);
        at += n;
    }
    return at;
}

/* -- PipeWire, found by the engine with dlsym -- */

struct spa_pod {
    uint32_t size;
    uint32_t type;
};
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

#define SPA_TYPE_Id 3
#define SPA_TYPE_Int 4
#define SPA_TYPE_Object 15
#define SPA_TYPE_Choice 19
#define SPA_TYPE_OBJECT_Format 0x40003
#define SPA_FORMAT_mediaType 1
#define SPA_FORMAT_AUDIO_format 0x10001
#define SPA_FORMAT_AUDIO_rate 0x10003
#define SPA_FORMAT_AUDIO_channels 0x10004
#define SPA_MEDIA_TYPE_audio 1
#define SPA_AUDIO_FORMAT_S16_LE 0x103
#define SPA_AUDIO_FORMAT_F32_LE 0x11b
#define SPA_AUDIO_FORMAT_S16P 0x202
#define SPA_AUDIO_FORMAT_F32P 0x206
#define SPA_DATA_FLAG_WRITABLE 2u

/* A property's value, or the default of a choice. */
static int pod_u32(const struct spa_pod *v, uint32_t *out) {
    const uint8_t *body = (const uint8_t *)(v + 1);
    uint32_t type = v->type;
    uint32_t size = v->size;
    if (type == SPA_TYPE_Choice) {
        if (size < 16) return 0;
        const struct spa_pod *child = (const struct spa_pod *)(body + 8);
        if (child->size < 4 || size < 16 + child->size) return 0;
        type = child->type;
        body = (const uint8_t *)(child + 1);
        size = child->size;
    }
    if ((type != SPA_TYPE_Id && type != SPA_TYPE_Int) || size < 4) return 0;
    memcpy(out, body, 4);
    return 1;
}

/* Reads an audio format from a stream's EnumFormat params. Gives 0 for
 * anything that isn't raw audio, such as a screen share's video. */
static int parse_format(const struct spa_pod **params, uint32_t n, int32_t *fmt, uint32_t *channels, uint32_t *rate) {
    for (uint32_t p = 0; params && p < n; p++) {
        const struct spa_pod *pod = params[p];
        if (!pod || pod->type != SPA_TYPE_Object || pod->size < 8) continue;
        const uint8_t *body = (const uint8_t *)(pod + 1);
        uint32_t object_type;
        memcpy(&object_type, body, 4);
        if (object_type != SPA_TYPE_OBJECT_Format) continue;
        uint32_t media = 0, format = 0, ch = 0, r = 0;
        uint32_t at = 8;
        while (at + 16 <= pod->size) {
            uint32_t key;
            memcpy(&key, body + at, 4);
            const struct spa_pod *value = (const struct spa_pod *)(body + at + 8);
            uint32_t vsize = value->size;
            if (at + 16 + vsize > pod->size) break;
            uint32_t got;
            if (pod_u32(value, &got)) {
                if (key == SPA_FORMAT_mediaType) media = got;
                if (key == SPA_FORMAT_AUDIO_format) format = got;
                if (key == SPA_FORMAT_AUDIO_channels) ch = got;
                if (key == SPA_FORMAT_AUDIO_rate) r = got;
            }
            at += 16 + ((vsize + 7) & ~7u);
        }
        if (media != SPA_MEDIA_TYPE_audio) return 0;
        *fmt = format == SPA_AUDIO_FORMAT_S16_LE || format == SPA_AUDIO_FORMAT_S16P   ? FMT_S16
               : format == SPA_AUDIO_FORMAT_F32_LE || format == SPA_AUDIO_FORMAT_F32P ? FMT_F32
                                                                                       : FMT_NONE;
        /* Planar buffers hold one channel each. */
        *channels = format == SPA_AUDIO_FORMAT_S16P || format == SPA_AUDIO_FORMAT_F32P ? 1 : (ch ? ch : 1);
        *rate = r ? r : 48000;
        return 1;
    }
    return 0;
}

typedef int (*pw_connect_fn)(void *, int, uint32_t, int, const struct spa_pod **, uint32_t);
typedef struct pw_buffer *(*pw_dequeue_fn)(void *);
typedef int (*pw_queue_fn)(void *, struct pw_buffer *);
typedef int (*pw_simple_fn)(void *);
typedef void (*pw_destroy_fn)(void *);

static _Atomic(pw_connect_fn) real_pw_connect;
static _Atomic(pw_dequeue_fn) real_pw_dequeue;
static _Atomic(pw_queue_fn) real_pw_queue;
static _Atomic(pw_simple_fn) real_pw_disconnect;
static _Atomic(pw_destroy_fn) real_pw_destroy;

static void pw_process(struct stream *s, struct pw_buffer *b) {
    if (!s || !b || !b->buffer) return;
    struct spa_buffer *sb = b->buffer;
    for (uint32_t i = 0; i < sb->n_datas && i < 8; i++) {
        struct spa_data *d = &sb->datas[i];
        if (!d->data || !d->chunk) continue;
        uint32_t off = d->chunk->offset % (d->maxsize ? d->maxsize : 1);
        uint32_t size = d->chunk->size;
        if (d->maxsize && off + size > d->maxsize) size = d->maxsize - off;
        process(s->direction, (uint8_t *)d->data + off, size, s->fmt, s->channels, s->rate,
                (d->flags & SPA_DATA_FLAG_WRITABLE) != 0);
    }
    atomic_fetch_add_explicit(&s->buffers, 1, memory_order_relaxed);
}

static int tap_pw_connect(void *stream, int direction, uint32_t target, int flags, const struct spa_pod **params,
                          uint32_t n) {
    int32_t fmt;
    uint32_t channels, rate;
    if (parse_format(params, n, &fmt, &channels, &rate))
        add_stream(stream, BACKEND_PIPEWIRE, direction == 0 ? DIR_INPUT : DIR_OUTPUT, fmt, channels, rate);
    return atomic_load(&real_pw_connect)(stream, direction, target, flags, params, n);
}

static struct pw_buffer *tap_pw_dequeue(void *stream) {
    struct pw_buffer *b = atomic_load_explicit(&real_pw_dequeue, memory_order_relaxed)(stream);
    struct stream *s = find_stream(stream);
    if (b && s && s->direction == DIR_INPUT) pw_process(s, b);
    return b;
}

static int tap_pw_queue(void *stream, struct pw_buffer *b) {
    struct stream *s = find_stream(stream);
    if (b && s && s->direction == DIR_OUTPUT) pw_process(s, b);
    return atomic_load_explicit(&real_pw_queue, memory_order_relaxed)(stream, b);
}

static int tap_pw_disconnect(void *stream) {
    drop_stream(stream);
    return atomic_load(&real_pw_disconnect)(stream);
}

static void tap_pw_destroy(void *stream) {
    drop_stream(stream);
    atomic_load(&real_pw_destroy)(stream);
}

/* -- PulseAudio, imported by the engine -- */

typedef void *(*pa_new_fn)(void *, const char *, const uint8_t *, const void *);
typedef void *(*pa_new_props_fn)(void *, const char *, const uint8_t *, const void *, void *);
typedef int (*pa_connect_record_fn)(void *, const char *, const void *, int);
typedef int (*pa_connect_playback_fn)(void *, const char *, const void *, int, const void *, void *);
typedef int (*pa_peek_fn)(void *, const void **, size_t *);
typedef int (*pa_begin_write_fn)(void *, void **, size_t *);
typedef int (*pa_write_fn)(void *, const void *, size_t, void (*)(void *), int64_t, int);
typedef int (*pa_disconnect_fn)(void *);

static _Atomic(pa_new_fn) real_pa_new;
static _Atomic(pa_new_props_fn) real_pa_new_props;
static _Atomic(pa_connect_record_fn) real_pa_connect_record;
static _Atomic(pa_connect_playback_fn) real_pa_connect_playback;
static _Atomic(pa_peek_fn) real_pa_peek;
static _Atomic(pa_begin_write_fn) real_pa_begin_write;
static _Atomic(pa_write_fn) real_pa_write;
static _Atomic(pa_disconnect_fn) real_pa_disconnect;

#define PA_SAMPLE_S16LE 3
#define PA_SAMPLE_FLOAT32LE 5

static void remember_spec(void *stream, const uint8_t *spec) {
    if (!stream || !spec) return;
    uint32_t format, rate;
    memcpy(&format, spec, 4);
    memcpy(&rate, spec + 4, 4);
    int32_t fmt = format == PA_SAMPLE_S16LE ? FMT_S16 : format == PA_SAMPLE_FLOAT32LE ? FMT_F32 : FMT_NONE;
    for (int i = 0; i < STREAMS; i++) {
        void *none = 0;
        if (atomic_load(&pending[i].key) == stream || atomic_compare_exchange_strong(&pending[i].key, &none, (void *)-1)) {
            pending[i].fmt = fmt;
            pending[i].channels = spec[8];
            pending[i].rate = rate;
            atomic_store(&pending[i].key, stream);
            return;
        }
    }
}

static void connect_pending(void *stream, int32_t direction) {
    for (int i = 0; i < STREAMS; i++) {
        if (atomic_load(&pending[i].key) == stream) {
            add_stream(stream, BACKEND_PULSE, direction, pending[i].fmt, pending[i].channels, pending[i].rate);
            atomic_store(&pending[i].key, (void *)0);
            return;
        }
    }
}

static void *tap_pa_new(void *c, const char *name, const uint8_t *spec, const void *map) {
    void *s = atomic_load(&real_pa_new)(c, name, spec, map);
    remember_spec(s, spec);
    return s;
}

static void *tap_pa_new_props(void *c, const char *name, const uint8_t *spec, const void *map, void *props) {
    void *s = atomic_load(&real_pa_new_props)(c, name, spec, map, props);
    remember_spec(s, spec);
    return s;
}

static int tap_pa_connect_record(void *s, const char *dev, const void *attr, int flags) {
    connect_pending(s, DIR_INPUT);
    return atomic_load(&real_pa_connect_record)(s, dev, attr, flags);
}

static int tap_pa_connect_playback(void *s, const char *dev, const void *attr, int flags, const void *volume,
                                   void *sync) {
    connect_pending(s, DIR_OUTPUT);
    return atomic_load(&real_pa_connect_playback)(s, dev, attr, flags, volume, sync);
}

static int tap_pa_peek(void *stream, const void **data, size_t *bytes) {
    int r = atomic_load_explicit(&real_pa_peek, memory_order_relaxed)(stream, data, bytes);
    struct stream *s = find_stream(stream);
    if (r != 0 || !s || s->direction != DIR_INPUT || !data || !*data || !bytes || !*bytes) return r;
    if (busy(DIR_INPUT) && s->copy && *bytes <= COPY_BYTES) {
        /* The server's memory may be mapped read-only: filter a copy, which
         * stays valid until pa_stream_drop as the original would. */
        memcpy(s->copy, *data, *bytes);
        process(DIR_INPUT, s->copy, (uint32_t)*bytes, s->fmt, s->channels, s->rate, 1);
        *data = s->copy;
    } else {
        process(DIR_INPUT, (void *)*data, (uint32_t)*bytes, s->fmt, s->channels, s->rate, 0);
    }
    atomic_fetch_add_explicit(&s->buffers, 1, memory_order_relaxed);
    return r;
}

static int tap_pa_begin_write(void *stream, void **data, size_t *bytes) {
    int r = atomic_load_explicit(&real_pa_begin_write, memory_order_relaxed)(stream, data, bytes);
    struct stream *s = find_stream(stream);
    if (r == 0 && s && data && bytes) {
        s->lent = *data;
        s->lent_bytes = *bytes;
    }
    return r;
}

static int tap_pa_write(void *stream, const void *data, size_t bytes, void (*free_cb)(void *), int64_t offset,
                        int seek) {
    pa_write_fn real = atomic_load_explicit(&real_pa_write, memory_order_relaxed);
    struct stream *s = find_stream(stream);
    if (!s || s->direction != DIR_OUTPUT || !data || !bytes) return real(stream, data, bytes, free_cb, offset, seek);
    const uint8_t *p = data;
    int lent = s->lent && p >= s->lent && p + bytes <= s->lent + s->lent_bytes;
    atomic_fetch_add_explicit(&s->buffers, 1, memory_order_relaxed);
    if (lent || !busy(DIR_OUTPUT)) {
        /* A buffer PulseAudio lent is written in place; the engine's own
         * memory is only measured. */
        if (lent) s->lent = 0;
        process(DIR_OUTPUT, (void *)data, (uint32_t)bytes, s->fmt, s->channels, s->rate, lent);
        return real(stream, data, bytes, free_cb, offset, seek);
    }
    uint8_t buf[16384];
    if (bytes > sizeof buf) {
        process(DIR_OUTPUT, (void *)data, (uint32_t)bytes, s->fmt, s->channels, s->rate, 0);
        return real(stream, data, bytes, free_cb, offset, seek);
    }
    memcpy(buf, data, bytes);
    process(DIR_OUTPUT, buf, (uint32_t)bytes, s->fmt, s->channels, s->rate, 1);
    /* With no free callback PulseAudio copies `buf` before returning. */
    int r = real(stream, buf, bytes, 0, offset, seek);
    if (free_cb) free_cb((void *)data);
    return r;
}

static int tap_pa_disconnect(void *stream) {
    drop_stream(stream);
    return atomic_load(&real_pa_disconnect)(stream);
}

/* -- Finding and patching imports -- */

typedef void *(*dlsym_fn)(void *, const char *);
static _Atomic(dlsym_fn) real_dlsym;
static char engine_name[128];
static _Atomic int32_t engine_patched;
static _Atomic int32_t patches_done;

struct named {
    const char *name;
    void *tap;
    void *real_slot;
};

#define REAL(x) ((void *)&(x))

static const struct named pipewire_names[] = {
    {"pw_stream_connect", (void *)tap_pw_connect, REAL(real_pw_connect)},
    {"pw_stream_dequeue_buffer", (void *)tap_pw_dequeue, REAL(real_pw_dequeue)},
    {"pw_stream_queue_buffer", (void *)tap_pw_queue, REAL(real_pw_queue)},
    {"pw_stream_disconnect", (void *)tap_pw_disconnect, REAL(real_pw_disconnect)},
    {"pw_stream_destroy", (void *)tap_pw_destroy, REAL(real_pw_destroy)},
};

static const struct named pulse_names[] = {
    {"pa_stream_new", (void *)tap_pa_new, REAL(real_pa_new)},
    {"pa_stream_new_with_proplist", (void *)tap_pa_new_props, REAL(real_pa_new_props)},
    {"pa_stream_connect_record", (void *)tap_pa_connect_record, REAL(real_pa_connect_record)},
    {"pa_stream_connect_playback", (void *)tap_pa_connect_playback, REAL(real_pa_connect_playback)},
    {"pa_stream_peek", (void *)tap_pa_peek, REAL(real_pa_peek)},
    {"pa_stream_begin_write", (void *)tap_pa_begin_write, REAL(real_pa_begin_write)},
    {"pa_stream_write", (void *)tap_pa_write, REAL(real_pa_write)},
    {"pa_stream_disconnect", (void *)tap_pa_disconnect, REAL(real_pa_disconnect)},
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* The engine's dlsym: hands out the tap's PipeWire functions in place of
 * the real ones, which it keeps. */
static void *tap_dlsym(void *handle, const char *name) {
    void *real = atomic_load(&real_dlsym)(handle, name);
    if (!real || !name || strncmp(name, "pw_stream_", 10) != 0) return real;
    for (size_t i = 0; i < COUNT(pipewire_names); i++) {
        if (strcmp(name, pipewire_names[i].name) == 0) {
            atomic_store((_Atomic(void *) *)pipewire_names[i].real_slot, real);
            return pipewire_names[i].tap;
        }
    }
    return real;
}

#if defined(__x86_64__)
#define R_JUMP_SLOT R_X86_64_JUMP_SLOT
#define R_GLOB_DAT R_X86_64_GLOB_DAT
#elif defined(__aarch64__)
#define R_JUMP_SLOT R_AARCH64_JUMP_SLOT
#define R_GLOB_DAT R_AARCH64_GLOB_DAT
#endif

typedef void *(*resolve_fn)(void *ctx, const char *name);

/* libcinder's one patch helper (native/native_plugins_rt.c): swaps each
 * {address, old, new} triple's word if it still holds `old`, under the lock
 * every patcher in libcinder shares, and gives each page its protection
 * back. Fills `results` with 0 swapped, 1 held something else, 2 failed. */
void cinder_native_patch_words(const uint64_t *words, size_t count, int32_t *results);

#define IMPORT_SLOTS 16

/* Points every import of `name` in the object at `base` to `to`. The
 * function the tap calls on goes in `real_slot` first, so a thread that sees
 * the new entry finds it: what a slot already holds, which may be a native
 * plugin's hook, or what `resolve` finds while the slots still point into
 * the object's own PLT for lazy binding. A slot holding another address
 * again is someone else's hook and keeps it. Gives how many it patched. */
static int patch_imports(ElfW(Addr) base, const ElfW(Phdr) *ph, int n_ph, const char *name, void *to, void *real_slot,
                         resolve_fn resolve, void *ctx) {
    const ElfW(Dyn) *dyn = 0;
    ElfW(Addr) lo = (ElfW(Addr))-1, hi = 0;
    for (int i = 0; i < n_ph; i++) {
        if (ph[i].p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn) *)(base + ph[i].p_vaddr);
        if (ph[i].p_type == PT_LOAD) {
            if (base + ph[i].p_vaddr < lo) lo = base + ph[i].p_vaddr;
            if (base + ph[i].p_vaddr + ph[i].p_memsz > hi) hi = base + ph[i].p_vaddr + ph[i].p_memsz;
        }
    }
    if (!dyn) return 0;
    const ElfW(Sym) *syms = 0;
    const char *strs = 0;
    const ElfW(Rela) *tables[2] = {0, 0};
    size_t sizes[2] = {0, 0};
    for (const ElfW(Dyn) *d = dyn; d->d_tag != DT_NULL; d++) {
        /* glibc rewrites these to addresses; other loaders leave offsets. */
        ElfW(Addr) p = d->d_un.d_ptr < base ? base + d->d_un.d_ptr : d->d_un.d_ptr;
        if (d->d_tag == DT_SYMTAB) syms = (const ElfW(Sym) *)p;
        if (d->d_tag == DT_STRTAB) strs = (const char *)p;
        if (d->d_tag == DT_JMPREL) tables[0] = (const ElfW(Rela) *)p;
        if (d->d_tag == DT_PLTRELSZ) sizes[0] = d->d_un.d_val;
        if (d->d_tag == DT_RELA) tables[1] = (const ElfW(Rela) *)p;
        if (d->d_tag == DT_RELASZ) sizes[1] = d->d_un.d_val;
    }
    if (!syms || !strs) return 0;
    void **slots[IMPORT_SLOTS];
    int n = 0;
    for (int t = 0; t < 2; t++) {
        if (!tables[t]) continue;
        for (size_t k = 0; k < sizes[t] / sizeof(ElfW(Rela)) && n < IMPORT_SLOTS; k++) {
            const ElfW(Rela) *r = &tables[t][k];
            uint32_t type = (uint32_t)ELF64_R_TYPE(r->r_info);
            if (type != R_JUMP_SLOT && type != R_GLOB_DAT) continue;
            const ElfW(Sym) *sym = &syms[ELF64_R_SYM(r->r_info)];
            if (strcmp(strs + sym->st_name, name) == 0) slots[n++] = (void **)(base + r->r_offset);
        }
    }
    void *resolved = n ? resolve(ctx, name) : 0;
    int patched = 0;
    /* A swap fails if a plugin hooks the slot after it was read: read again. */
    for (int round = 0; round < 3; round++) {
        void *now[IMPORT_SLOTS];
        void *real = 0;
        for (int i = 0; i < n; i++) {
            void *v = __atomic_load_n(slots[i], __ATOMIC_ACQUIRE);
            now[i] = v;
            int own = (ElfW(Addr))v >= lo && (ElfW(Addr))v < hi;
            if (v && v != to && !own && (!real || (real == resolved && v != resolved))) real = v;
        }
        if (!real) real = resolved;
        if (!real) return patched;
        uint64_t words[3 * IMPORT_SLOTS];
        int32_t results[IMPORT_SLOTS];
        size_t m = 0;
        for (int i = 0; i < n; i++) {
            void *v = now[i];
            int own = (ElfW(Addr))v >= lo && (ElfW(Addr))v < hi;
            if (!v || v == to || (v != real && v != resolved && !own)) continue;
            words[3 * m] = (uint64_t)(uintptr_t)slots[i];
            words[3 * m + 1] = (uint64_t)(uintptr_t)v;
            words[3 * m + 2] = (uint64_t)(uintptr_t)to;
            m++;
        }
        if (m == 0) return patched;
        atomic_store((_Atomic(void *) *)real_slot, real);
        cinder_native_patch_words(words, m, results);
        int again = 0;
        for (size_t j = 0; j < m; j++) {
            if (results[j] == 0) patched++;
            if (results[j] == 1) again = 1;
        }
        if (!again) break;
    }
    return patched;
}

/* Resolves `name` the way the object's own lookups would: from the object
 * and what it links against. */
static void *resolve_in(void *handle, const char *name) { return dlsym(handle, name); }

struct find {
    const char *name; /* a part of the object's path, or "" for the program */
    ElfW(Addr) base;
    const ElfW(Phdr) *ph;
    int n_ph;
    char path[512];
};

static int find_object(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    struct find *f = data;
    const char *path = info->dlpi_name ? info->dlpi_name : "";
    int match = f->name[0] ? strstr(path, f->name) != 0 : path[0] == 0;
    if (!match) return 0;
    f->base = info->dlpi_addr;
    f->ph = info->dlpi_phdr;
    f->n_ph = info->dlpi_phnum;
    strncpy(f->path, path, sizeof f->path - 1);
    return 1;
}

typedef void *(*dlopen_fn)(const char *, int);
static _Atomic(dlopen_fn) real_dlopen;
static atomic_flag patching = ATOMIC_FLAG_INIT;

/* Patches the engine: its dlsym, which finds PipeWire, and its PulseAudio
 * imports. Gives the number of imports patched, or -1 if it isn't loaded. */
static int patch_engine(void) {
    struct find f = {engine_name, 0, 0, 0, {0}};
    if (!engine_name[0] || !dl_iterate_phdr(find_object, &f)) return -1;
    /* The real dlopen: when the tap is linked into the program itself (in
     * tests), its own calls go through the patched entry. */
    dlopen_fn open = atomic_load(&real_dlopen);
    void *handle = (open ? open : dlopen)(f.path, RTLD_NOW | RTLD_NOLOAD);
    if (!handle) return -1;
    int n = patch_imports(f.base, f.ph, f.n_ph, "dlsym", (void *)tap_dlsym, REAL(real_dlsym), (resolve_fn)resolve_in, handle);
    for (size_t i = 0; i < COUNT(pulse_names); i++)
        n += patch_imports(f.base, f.ph, f.n_ph, pulse_names[i].name, pulse_names[i].tap, pulse_names[i].real_slot,
                           (resolve_fn)resolve_in, handle);
    dlclose(handle);
    atomic_store(&engine_patched, 1);
    atomic_fetch_add(&patches_done, n);
    return n;
}

/* The program's dlopen: patches the engine once it's loaded, before the
 * program can call into it. */
static void *tap_dlopen(const char *file, int mode) {
    void *h = atomic_load(&real_dlopen)(file, mode);
    if (h && file && engine_name[0] && strstr(file, engine_name) && !atomic_load(&engine_patched) &&
        !atomic_flag_test_and_set(&patching)) {
        patch_engine();
        atomic_flag_clear(&patching);
    }
    return h;
}

static void *resolve_global(void *ctx, const char *name) {
    (void)ctx;
    return dlsym(RTLD_DEFAULT, name);
}

/* Starts the tap for the engine library whose path contains `engine`: patches
 * it now if it's loaded, and the program's dlopen so it's patched once it
 * loads. Gives the imports patched so far, or -1 on failure. */
int32_t cinder_audio_tap_install(const char *engine) {
    if (!engine || !engine[0] || strlen(engine) >= sizeof engine_name) return -1;
    if (engine_name[0]) return atomic_load(&patches_done);
    strncpy(engine_name, engine, sizeof engine_name - 1);
    int n = patch_engine();
    if (n >= 0) return n;
    struct find f = {"", 0, 0, 0, {0}};
    if (!dl_iterate_phdr(find_object, &f)) return -1;
    int p = patch_imports(f.base, f.ph, f.n_ph, "dlopen", (void *)tap_dlopen, REAL(real_dlopen), resolve_global, 0);
    atomic_fetch_add(&patches_done, p);
    return p > 0 ? 0 : -1;
}

/* Whether the engine has been patched, and how many imports in all. */
int32_t cinder_audio_tap_state(void) {
    return atomic_load(&engine_patched) ? atomic_load(&patches_done) : -atomic_load(&patches_done) - 1;
}

#elif defined(__APPLE__)

/* ---- The tap (macOS) ------------------------------------------------------
 *
 * The engine plays and records with CoreAudio's audio units, imported. It
 * hands a unit a render callback, which fills each buffer to play, and calls
 * AudioUnitRender for each buffer the microphone has. The tap points those
 * imports in the engine alone at its own: the render callback becomes the
 * tap's, which calls the engine's and then runs the buffer through
 * `process`, and what AudioUnitRender gives goes through it before the
 * engine sees it. Sound Discord captures from other apps (an IOProc) isn't
 * touched. */
#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <stdlib.h>

#define UNITS 32
#define BUS_OUTPUT 0
#define BUS_INPUT 1

/* The sound format of one direction, in one word so the audio thread reads
 * all of it at once: fmt, whether each channel has its own buffer, channels
 * and rate. */
static uint64_t pack_format(const AudioStreamBasicDescription *d) {
    int fmt = FMT_NONE;
    if (d->mFormatID == kAudioFormatLinearPCM && !(d->mFormatFlags & kAudioFormatFlagIsBigEndian)) {
        if ((d->mFormatFlags & kAudioFormatFlagIsFloat) && d->mBitsPerChannel == 32) fmt = FMT_F32;
        if ((d->mFormatFlags & kAudioFormatFlagIsSignedInteger) && d->mBitsPerChannel == 16) fmt = FMT_S16;
    }
    uint64_t apart = (d->mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
    return 1ull << 63 | (uint64_t)fmt << 56 | apart << 48 | (uint64_t)(d->mChannelsPerFrame & 0xFFFF) << 32 |
           (uint32_t)d->mSampleRate;
}
static int format_fmt(uint64_t f) { return (int)(f >> 56 & 0x7F); }
static uint32_t format_channels(uint64_t f) { return (uint32_t)(f >> 32 & 0xFFFF); }

/* An audio unit the engine set up. Slots are never given to another unit
 * while the engine could still be called through them: they're static, and
 * a unit's callbacks have stopped before it's disposed of. */
struct unit {
    _Atomic(void *) key;
    /* The engine's callback and its context, together: the audio thread may
     * read them while they change. A replaced pair is never freed. */
    _Atomic(AURenderCallbackStruct *) render;
    /* What it plays, then what it records. */
    _Atomic uint64_t format[2];
    _Atomic uint64_t buffers[2];
};
static struct unit units[UNITS];
static atomic_flag units_lock = ATOMIC_FLAG_INIT;

typedef OSStatus (*set_property_fn)(AudioUnit, AudioUnitPropertyID, AudioUnitScope, AudioUnitElement, const void *, UInt32);
typedef OSStatus (*get_property_fn)(AudioUnit, AudioUnitPropertyID, AudioUnitScope, AudioUnitElement, void *, UInt32 *);
typedef OSStatus (*unit_fn)(AudioUnit);
typedef OSStatus (*render_fn)(AudioUnit, AudioUnitRenderActionFlags *, const AudioTimeStamp *, UInt32, UInt32, AudioBufferList *);
static _Atomic(set_property_fn) real_set_property;
static _Atomic(unit_fn) real_initialize;
static _Atomic(unit_fn) real_dispose;
static _Atomic(render_fn) real_render;

static struct unit *find_unit(void *key) {
    if (!key) return 0;
    for (int i = 0; i < UNITS; i++)
        if (atomic_load_explicit(&units[i].key, memory_order_acquire) == key) return &units[i];
    return 0;
}

/* The unit's slot, taken if it has none. Runs where the engine sets it up,
 * not on the audio thread. */
static struct unit *unit_for(void *key) {
    struct unit *u = find_unit(key);
    if (u || !key) return u;
    while (atomic_flag_test_and_set_explicit(&units_lock, memory_order_acquire)) relax();
    for (int i = 0; !u && i < UNITS; i++) {
        if (atomic_load(&units[i].key)) continue;
        u = &units[i];
        atomic_store(&u->render, (AURenderCallbackStruct *)0);
        for (int d = 0; d < 2; d++) {
            atomic_store(&u->format[d], 0);
            atomic_store(&u->buffers[d], 0);
        }
        atomic_store_explicit(&u->key, key, memory_order_release);
    }
    atomic_flag_clear_explicit(&units_lock, memory_order_release);
    return u;
}

/* Runs a buffer list through a direction. Channels in buffers of their own
 * are put side by side for the filters, and back. */
static void process_list(struct unit *u, int32_t direction, AudioBufferList *list, UInt32 frames) {
    uint64_t f = atomic_load_explicit(&u->format[direction == DIR_INPUT], memory_order_relaxed);
    uint32_t channels = format_channels(f), rate = (uint32_t)f, n = list->mNumberBuffers;
    int fmt = format_fmt(f);
    if (fmt == FMT_NONE || !n) return;
    if (n == 1) {
        AudioBuffer *b = &list->mBuffers[0];
        process(direction, b->mData, b->mDataByteSize, fmt, b->mNumberChannels ? b->mNumberChannels : channels, rate, 1);
    } else if (fmt == FMT_F32 && (uint64_t)n * frames <= SCRATCH) {
        for (uint32_t c = 0; c < n; c++)
            if (!list->mBuffers[c].mData || list->mBuffers[c].mDataByteSize < frames * 4) return;
        for (uint32_t c = 0; c < n; c++)
            for (uint32_t i = 0; i < frames; i++) scratch[i * n + c] = ((float *)list->mBuffers[c].mData)[i];
        process(direction, scratch, frames * n * 4, FMT_F32, n, rate, 1);
        if (busy(direction))
            for (uint32_t c = 0; c < n; c++)
                for (uint32_t i = 0; i < frames; i++) ((float *)list->mBuffers[c].mData)[i] = scratch[i * n + c];
    } else {
        return;
    }
    atomic_fetch_add_explicit(&u->buffers[direction == DIR_INPUT], 1, memory_order_relaxed);
}

static OSStatus tap_play(void *ctx, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *at, UInt32 bus, UInt32 frames,
                         AudioBufferList *list) {
    struct unit *u = ctx;
    AURenderCallbackStruct *render = atomic_load_explicit(&u->render, memory_order_acquire);
    if (!render) return noErr;
    OSStatus r = render->inputProc(render->inputProcRefCon, flags, at, bus, frames, list);
    if (r != noErr || !list) return r;
    process_list(u, DIR_OUTPUT, list, frames);
    /* A filter may have made sound where the engine had none. */
    if (flags && busy(DIR_OUTPUT)) *flags &= ~(AudioUnitRenderActionFlags)kAudioUnitRenderAction_OutputIsSilence;
    return r;
}

static OSStatus tap_render(AudioUnit unit, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *at, UInt32 bus,
                           UInt32 frames, AudioBufferList *list) {
    OSStatus r = atomic_load_explicit(&real_render, memory_order_relaxed)(unit, flags, at, bus, frames, list);
    struct unit *u = r == noErr && bus == BUS_INPUT && list ? find_unit(unit) : 0;
    if (u) process_list(u, DIR_INPUT, list, frames);
    return r;
}

static OSStatus tap_set_property(AudioUnit unit, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement bus,
                                 const void *data, UInt32 size) {
    set_property_fn real = atomic_load(&real_set_property);
    if (id == kAudioUnitProperty_SetRenderCallback && bus == BUS_OUTPUT && data && size >= sizeof(AURenderCallbackStruct)) {
        const AURenderCallbackStruct *cb = data;
        struct unit *u = cb->inputProc ? unit_for(unit) : 0;
        AURenderCallbackStruct *theirs = u ? malloc(sizeof *theirs) : 0;
        if (theirs) {
            AURenderCallbackStruct ours = {tap_play, u};
            *theirs = *cb;
            AURenderCallbackStruct *was = atomic_exchange(&u->render, theirs);
            OSStatus r = real(unit, id, scope, bus, &ours, sizeof ours);
            if (r != noErr) atomic_store(&u->render, was);
            return r;
        }
    }
    OSStatus r = real(unit, id, scope, bus, data, size);
    if (r == noErr && id == kAudioUnitProperty_StreamFormat && data && size >= sizeof(AudioStreamBasicDescription)) {
        /* What the engine gives the output bus, and takes from the input's. */
        int input = bus == BUS_INPUT && scope == kAudioUnitScope_Output;
        struct unit *u = input || (bus == BUS_OUTPUT && scope == kAudioUnitScope_Input) ? unit_for(unit) : 0;
        if (u) atomic_store(&u->format[input], pack_format(data));
    }
    return r;
}

/* The formats are final once a unit is set up: read the ones the engine
 * left as they were. */
static OSStatus tap_initialize(AudioUnit unit) {
    OSStatus r = atomic_load(&real_initialize)(unit);
    struct unit *u = find_unit(unit);
    get_property_fn get = (get_property_fn)dlsym(RTLD_DEFAULT, "AudioUnitGetProperty");
    for (int d = 0; r == noErr && u && get && d < 2; d++) {
        AudioStreamBasicDescription f = {0};
        UInt32 size = sizeof f;
        if (get(unit, kAudioUnitProperty_StreamFormat, d ? kAudioUnitScope_Output : kAudioUnitScope_Input,
                d ? BUS_INPUT : BUS_OUTPUT, &f, &size) == noErr && f.mSampleRate > 0)
            atomic_store(&u->format[d], pack_format(&f));
    }
    return r;
}

static OSStatus tap_dispose(AudioUnit unit) {
    OSStatus r = atomic_load(&real_dispose)(unit);
    struct unit *u = find_unit(unit);
    if (u) atomic_store_explicit(&u->key, (void *)0, memory_order_release);
    return r;
}

/* What the tap has seen, as on Linux. */
int32_t cinder_audio_streams(char *out, int32_t cap) {
    int32_t at = 0;
    if (cap > 0) out[0] = 0;
    for (int i = 0; i < UNITS; i++) {
        struct unit *u = &units[i];
        if (!atomic_load(&u->key)) continue;
        for (int d = 0; d < 2; d++) {
            uint64_t f = atomic_load(&u->format[d]), n = atomic_load(&u->buffers[d]);
            if (!f || !n) continue;
            char line[96];
            int len = snprintf(line, sizeof line, "coreaudio %s %s %u %u %llu\n", d ? "input" : "output",
                               format_fmt(f) == FMT_S16 ? "s16" : format_fmt(f) == FMT_F32 ? "f32" : "other",
                               format_channels(f), (uint32_t)f, (unsigned long long)n);
            if (len <= 0 || at + len >= cap) return at;
            memcpy(out + at, line, (size_t)len + 1);
            at += len;
        }
    }
    return at;
}

/* -- Finding and patching the engine's imports -- */

void cinder_native_patch_words(const uint64_t *words, size_t count, int32_t *results);

static const struct {
    const char *name;
    void *tap;
    void *real_slot;
} unit_names[] = {
    {"_AudioUnitSetProperty", (void *)tap_set_property, (void *)&real_set_property},
    {"_AudioUnitInitialize", (void *)tap_initialize, (void *)&real_initialize},
    {"_AudioComponentInstanceDispose", (void *)tap_dispose, (void *)&real_dispose},
    {"_AudioUnitRender", (void *)tap_render, (void *)&real_render},
};
#define NAMES (sizeof unit_names / sizeof unit_names[0])

static char engine_name[128];
static _Atomic int32_t engine_patched;
static _Atomic int32_t patches_done;

/* Points the audio unit functions the image imports at the tap. Each import
 * is a pointer in a section the symbol table names, and the real function is
 * what the pointer already holds. Gives how many it patched. */
static int patch_image(const struct mach_header_64 *mh, intptr_t slide) {
    const struct load_command *lc = (const void *)(mh + 1);
    const struct segment_command_64 *linkedit = 0;
    const struct symtab_command *symtab = 0;
    const struct dysymtab_command *dysymtab = 0;
    for (uint32_t i = 0; i < mh->ncmds; i++, lc = (const void *)((const char *)lc + lc->cmdsize)) {
        if (lc->cmd == LC_SEGMENT_64 && strcmp(((const struct segment_command_64 *)lc)->segname, SEG_LINKEDIT) == 0)
            linkedit = (const void *)lc;
        if (lc->cmd == LC_SYMTAB) symtab = (const void *)lc;
        if (lc->cmd == LC_DYSYMTAB) dysymtab = (const void *)lc;
    }
    if (!linkedit || !symtab || !dysymtab) return 0;
    const char *file = (const char *)(linkedit->vmaddr + slide - linkedit->fileoff);
    const struct nlist_64 *syms = (const void *)(file + symtab->symoff);
    const char *strs = file + symtab->stroff;
    const uint32_t *indirect = (const void *)(file + dysymtab->indirectsymoff);
    int patched = 0;
    lc = (const void *)(mh + 1);
    for (uint32_t i = 0; i < mh->ncmds; i++, lc = (const void *)((const char *)lc + lc->cmdsize)) {
        if (lc->cmd != LC_SEGMENT_64) continue;
        const struct segment_command_64 *seg = (const void *)lc;
        const struct section_64 *sect = (const void *)(seg + 1);
        for (uint32_t s = 0; s < seg->nsects; s++) {
            uint32_t type = sect[s].flags & SECTION_TYPE;
            if (type != S_NON_LAZY_SYMBOL_POINTERS && type != S_LAZY_SYMBOL_POINTERS) continue;
            void **slots = (void **)(sect[s].addr + slide);
            for (uint64_t k = 0; k < sect[s].size / 8 && sect[s].reserved1 + k < dysymtab->nindirectsyms; k++) {
                uint32_t sym = indirect[sect[s].reserved1 + k];
                if (sym & (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS) || sym >= symtab->nsyms) continue;
                const char *name = strs + syms[sym].n_un.n_strx;
                for (size_t t = 0; t < NAMES; t++) {
                    if (strcmp(name, unit_names[t].name) != 0) continue;
                    void *was = __atomic_load_n(&slots[k], __ATOMIC_ACQUIRE);
                    if (!was || was == unit_names[t].tap) continue;
                    atomic_store((_Atomic(void *) *)unit_names[t].real_slot, was);
                    uint64_t words[3] = {(uint64_t)(uintptr_t)&slots[k], (uint64_t)(uintptr_t)was,
                                         (uint64_t)(uintptr_t)unit_names[t].tap};
                    int32_t result = 2;
                    cinder_native_patch_words(words, 1, &result);
                    if (result == 0) patched++;
                }
            }
        }
    }
    return patched;
}

/* dyld calls this for every image loaded, now and later, once its imports
 * are bound and before anything in it runs. */
static void image_added(const struct mach_header *mh, intptr_t slide) {
    Dl_info info;
    if (atomic_load(&engine_patched) || mh->magic != MH_MAGIC_64 || !dladdr(mh, &info) || !info.dli_fname) return;
    const char *slash = strrchr(info.dli_fname, '/');
    if (!strstr(slash ? slash : info.dli_fname, engine_name)) return;
    atomic_store(&patches_done, patch_image((const struct mach_header_64 *)mh, slide));
    atomic_store(&engine_patched, 1);
}

/* Starts the tap for the engine library whose name contains `engine`. Gives
 * the imports patched so far, 0 while it isn't loaded, or -1 on failure. */
int32_t cinder_audio_tap_install(const char *engine) {
    if (!engine || !engine[0] || strlen(engine) >= sizeof engine_name) return -1;
    if (!engine_name[0]) {
        strncpy(engine_name, engine, sizeof engine_name - 1);
        _dyld_register_func_for_add_image(image_added);
    }
    int32_t n = atomic_load(&patches_done);
    return atomic_load(&engine_patched) && n == 0 ? -1 : n;
}

/* Whether the engine has been patched, and how many imports in all. */
int32_t cinder_audio_tap_state(void) {
    return atomic_load(&engine_patched) ? atomic_load(&patches_done) : -atomic_load(&patches_done) - 1;
}

#elif defined(_WIN32)

/* ---- The tap (Windows / WASAPI) -------------------------------------------
 *
 * Discord's media engine (discord_media_core.dll) opens WASAPI audio clients
 * through ole32!CoCreateInstance (CLSID_MMDeviceEnumerator -> IMMDevice ->
 * IAudioClient) or mmdevapi!ActivateAudioInterfaceAsync (IAudioClient).
 * We patch those IAT imports in the engine DLL (and LoadLibrary* in the host
 * process if the engine isn't loaded yet), then hook the COM vtable slots
 * down to IAudioRenderClient::{GetBuffer,ReleaseBuffer} (output) and
 * IAudioCaptureClient::{GetBuffer,ReleaseBuffer} (input).
 *
 * Nothing on the audio thread locks or allocates. Capture buffers are copied
 * into a pre-allocated per-stream buffer when filters/gain are active so
 * read-only shared buffers are never written in place. */
#include <stdlib.h>

void cinder_native_patch_words(const uint64_t *words, size_t count, int32_t *results);

#define STREAMS 64
#define COPY_BYTES 65536
#define AUDCLNT_BUFFERFLAGS_SILENT 0x2u
#define WAVE_FMT_PCM 1u
#define WAVE_FMT_IEEE_FLOAT 3u
#define WAVE_FMT_EXTENSIBLE 0xFFFEu

struct wave_fmt {
    uint16_t format_tag;
    uint16_t channels;
    uint32_t samples_per_sec;
    uint32_t avg_bytes_per_sec;
    uint16_t block_align;
    uint16_t bits_per_sample;
    uint16_t cb_size;
};

struct wave_fmt_ext {
    struct wave_fmt fmt;
    uint16_t valid_bits;
    uint32_t channel_mask;
    GUID sub_format;
};

static const GUID kCLSID_MMDeviceEnumerator = {
    0xBCDE0395u, 0xE52Fu, 0x467Cu, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID kIID_IAudioClient = {
    0x1CB9AD4Cu, 0xDBFAu, 0x4C32u, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID kIID_IAudioClient2 = {
    0x726778CDu, 0xF60Au, 0x4EDAu, {0x82, 0xDE, 0xE4, 0x76, 0x10, 0xCD, 0x78, 0xAA}};
static const GUID kIID_IAudioClient3 = {
    0x7ED4EE07u, 0x8E67u, 0x4CD4u, {0x8C, 0x1A, 0x2B, 0x7A, 0x59, 0x87, 0xAD, 0x42}};
static const GUID kIID_IAudioRenderClient = {
    0xF294ACFCu, 0x3146u, 0x4483u, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};
static const GUID kIID_IAudioCaptureClient = {
    0xC8ADBD64u, 0xE71Eu, 0x48A0u, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
static const GUID kSubFormat_PCM = {
    0x00000001u, 0x0000u, 0x0010u, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
static const GUID kSubFormat_IEEE_FLOAT = {
    0x00000003u, 0x0000u, 0x0010u, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};

static int guid_eq(const GUID *a, const GUID *b) { return a && b && memcmp(a, b, sizeof(GUID)) == 0; }

static int is_audio_client_iid(const GUID *iid) {
    return guid_eq(iid, &kIID_IAudioClient) || guid_eq(iid, &kIID_IAudioClient2) || guid_eq(iid, &kIID_IAudioClient3);
}

static void parse_wave_format(const void *p, int32_t *fmt, uint32_t *channels, uint32_t *rate, uint32_t *block_align) {
    *fmt = FMT_NONE;
    *channels = 0;
    *rate = 0;
    *block_align = 0;
    if (!p) return;
    const struct wave_fmt *w = (const struct wave_fmt *)p;
    *channels = w->channels;
    *rate = w->samples_per_sec;
    *block_align = w->block_align;
    if (w->format_tag == WAVE_FMT_PCM && w->bits_per_sample == 16) {
        *fmt = FMT_S16;
    } else if (w->format_tag == WAVE_FMT_IEEE_FLOAT && w->bits_per_sample == 32) {
        *fmt = FMT_F32;
    } else if (w->format_tag == WAVE_FMT_EXTENSIBLE && w->cb_size >= 22) {
        const struct wave_fmt_ext *e = (const struct wave_fmt_ext *)p;
        if (guid_eq(&e->sub_format, &kSubFormat_PCM) && w->bits_per_sample == 16)
            *fmt = FMT_S16;
        else if (guid_eq(&e->sub_format, &kSubFormat_IEEE_FLOAT) && w->bits_per_sample == 32)
            *fmt = FMT_F32;
    }
    if (*block_align == 0 && *channels > 0) *block_align = *channels * (*fmt == FMT_F32 ? 4u : *fmt == FMT_S16 ? 2u : 0u);
}

struct client_fmt {
    _Atomic(void *) client;
    int32_t fmt;
    uint32_t channels;
    uint32_t rate;
    uint32_t block_align;
};

struct stream {
    _Atomic(void *) key;
    int32_t direction;
    int32_t fmt;
    uint32_t channels;
    uint32_t rate;
    uint32_t block_align;
    uint8_t *copy;
    uint8_t *render_buf;
    uint32_t render_frames;
    _Atomic uint64_t buffers;
};

static struct client_fmt client_fmts[STREAMS];
static uint32_t client_fmt_next;
static struct stream streams[STREAMS];
static atomic_flag streams_lock = ATOMIC_FLAG_INIT;

static void remember_client_fmt(void *client, const void *wave_fmt) {
    if (!client || !wave_fmt) return;
    int32_t fmt;
    uint32_t ch, rate, align;
    parse_wave_format(wave_fmt, &fmt, &ch, &rate, &align);
    while (atomic_flag_test_and_set_explicit(&streams_lock, memory_order_acquire)) relax();
    struct client_fmt *slot = NULL;
    for (int i = 0; i < STREAMS; i++) {
        if (atomic_load(&client_fmts[i].client) == client) {
            slot = &client_fmts[i];
            break;
        }
        if (!slot && !atomic_load(&client_fmts[i].client)) slot = &client_fmts[i];
    }
    if (!slot) {
        slot = &client_fmts[client_fmt_next % STREAMS];
        client_fmt_next = (client_fmt_next + 1u) % STREAMS;
    }
    atomic_store_explicit(&slot->client, (void *)0, memory_order_release);
    slot->fmt = fmt;
    slot->channels = ch;
    slot->rate = rate;
    slot->block_align = align;
    atomic_store_explicit(&slot->client, client, memory_order_release);
    atomic_flag_clear_explicit(&streams_lock, memory_order_release);
}

static void drop_client_fmt(void *client) {
    if (!client) return;
    while (atomic_flag_test_and_set_explicit(&streams_lock, memory_order_acquire)) relax();
    for (int i = 0; i < STREAMS; i++) {
        if (atomic_load(&client_fmts[i].client) == client) {
            atomic_store_explicit(&client_fmts[i].client, (void *)0, memory_order_release);
            break;
        }
    }
    atomic_flag_clear_explicit(&streams_lock, memory_order_release);
}

static int lookup_client_fmt(void *client, int32_t *fmt, uint32_t *ch, uint32_t *rate, uint32_t *align) {
    for (int i = 0; i < STREAMS; i++) {
        if (atomic_load_explicit(&client_fmts[i].client, memory_order_acquire) == client) {
            *fmt = client_fmts[i].fmt;
            *ch = client_fmts[i].channels;
            *rate = client_fmts[i].rate;
            *align = client_fmts[i].block_align;
            return 1;
        }
    }
    return 0;
}

static struct stream *find_stream(void *key) {
    if (!key) return NULL;
    for (int i = 0; i < STREAMS; i++)
        if (atomic_load_explicit(&streams[i].key, memory_order_acquire) == key) return &streams[i];
    return NULL;
}

static void add_stream(void *key, int32_t direction, int32_t fmt, uint32_t ch, uint32_t rate, uint32_t align) {
    if (!key) return;
    while (atomic_flag_test_and_set_explicit(&streams_lock, memory_order_acquire)) relax();
    struct stream *s = find_stream(key);
    for (int i = 0; !s && i < STREAMS; i++)
        if (!atomic_load(&streams[i].key)) s = &streams[i];
    if (s) {
        atomic_store(&s->key, (void *)0);
        s->direction = direction;
        s->fmt = fmt;
        s->channels = ch;
        s->rate = rate;
        s->block_align = align;
        s->render_buf = NULL;
        s->render_frames = 0;
        atomic_store(&s->buffers, 0);
        if (direction == DIR_INPUT && !s->copy) s->copy = (uint8_t *)malloc(COPY_BYTES);
        atomic_store_explicit(&s->key, key, memory_order_release);
    }
    atomic_flag_clear_explicit(&streams_lock, memory_order_release);
}

static void drop_stream(void *key) {
    struct stream *s = find_stream(key);
    if (s) atomic_store_explicit(&s->key, (void *)0, memory_order_release);
}

int32_t cinder_audio_streams(char *out, int32_t cap) {
    int32_t at = 0;
    if (cap > 0) out[0] = 0;
    for (int i = 0; i < STREAMS; i++) {
        struct stream *s = &streams[i];
        if (!atomic_load(&s->key)) continue;
        char line[96];
        int n = snprintf(line, sizeof line, "wasapi %s %s %u %u %llu\n", s->direction == DIR_INPUT ? "input" : "output",
                         s->fmt == FMT_S16 ? "s16" : s->fmt == FMT_F32 ? "f32" : "other", s->channels, s->rate,
                         (unsigned long long)atomic_load(&s->buffers));
        if (n <= 0 || at + n >= cap) break;
        memcpy(out + at, line, (size_t)n + 1);
        at += n;
    }
    return at;
}

/* Patches one COM vtable slot in place via cinder_native_patch_words. Stores
 * the original target in *real_slot once; skips patching if another class's
 * vtable holds a different implementation. */
static void hook_vtable_slot(void *obj, size_t slot, void *tap, _Atomic(void *) *real_slot) {
    if (!obj) return;
    void **vtbl = *(void ***)obj;
    if (!vtbl) return;
    void *was = __atomic_load_n(&vtbl[slot], __ATOMIC_ACQUIRE);
    if (!was || was == tap) return;
    void *expected = NULL;
    if (!atomic_compare_exchange_strong(real_slot, &expected, was) && expected != was) return;
    uint64_t words[3] = {(uint64_t)(uintptr_t)&vtbl[slot], (uint64_t)(uintptr_t)was, (uint64_t)(uintptr_t)tap};
    int32_t result = 2;
    cinder_native_patch_words(words, 1, &result);
}

/* -- COM method hooks -- */

typedef ULONG(STDMETHODCALLTYPE *release_fn)(void *);
typedef HRESULT(STDMETHODCALLTYPE *render_get_buf_fn)(void *, UINT32, BYTE **);
typedef HRESULT(STDMETHODCALLTYPE *render_rel_buf_fn)(void *, UINT32, DWORD);
typedef HRESULT(STDMETHODCALLTYPE *capture_get_buf_fn)(void *, BYTE **, UINT32 *, DWORD *, UINT64 *, UINT64 *);
typedef HRESULT(STDMETHODCALLTYPE *capture_rel_buf_fn)(void *, UINT32);
typedef HRESULT(STDMETHODCALLTYPE *client_init_fn)(void *, int, DWORD, int64_t, int64_t, const void *, const GUID *);
typedef HRESULT(STDMETHODCALLTYPE *client_get_svc_fn)(void *, const GUID *, void **);
typedef HRESULT(STDMETHODCALLTYPE *device_activate_fn)(void *, const GUID *, DWORD, void *, void **);
typedef HRESULT(STDMETHODCALLTYPE *coll_item_fn)(void *, UINT, void **);
typedef HRESULT(STDMETHODCALLTYPE *enum_endpoints_fn)(void *, int, DWORD, void **);
typedef HRESULT(STDMETHODCALLTYPE *enum_default_fn)(void *, int, int, void **);
typedef HRESULT(STDMETHODCALLTYPE *enum_get_dev_fn)(void *, LPCWSTR, void **);
typedef HRESULT(STDMETHODCALLTYPE *async_result_fn)(void *, HRESULT *, void **);

static _Atomic(void *) real_render_release;
static _Atomic(void *) real_render_get_buf;
static _Atomic(void *) real_render_rel_buf;
static _Atomic(void *) real_capture_release;
static _Atomic(void *) real_capture_get_buf;
static _Atomic(void *) real_capture_rel_buf;
static _Atomic(void *) real_client_release;
static _Atomic(void *) real_client_init;
static _Atomic(void *) real_client_get_svc;
static _Atomic(void *) real_device_activate;
static _Atomic(void *) real_coll_item;
static _Atomic(void *) real_enum_endpoints;
static _Atomic(void *) real_enum_default;
static _Atomic(void *) real_enum_get_dev;
static _Atomic(void *) real_async_result;

static ULONG STDMETHODCALLTYPE tap_render_release(void *self) {
    release_fn real = (release_fn)atomic_load_explicit(&real_render_release, memory_order_acquire);
    ULONG rc = real(self);
    if (rc == 0) drop_stream(self);
    return rc;
}

static HRESULT STDMETHODCALLTYPE tap_render_get_buf(void *self, UINT32 frames, BYTE **data) {
    render_get_buf_fn real = (render_get_buf_fn)atomic_load_explicit(&real_render_get_buf, memory_order_relaxed);
    HRESULT hr = real(self, frames, data);
    if (SUCCEEDED(hr) && data && *data) {
        struct stream *s = find_stream(self);
        if (s) {
            s->render_buf = *data;
            s->render_frames = frames;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE tap_render_rel_buf(void *self, UINT32 frames, DWORD flags) {
    struct stream *s = find_stream(self);
    if (s) {
        uint8_t *buf = s->render_buf;
        s->render_buf = NULL;
        s->render_frames = 0;
        if (buf && frames > 0 && !(flags & AUDCLNT_BUFFERFLAGS_SILENT) && s->block_align > 0) {
            process(DIR_OUTPUT, buf, frames * s->block_align, s->fmt, s->channels, s->rate, 1);
            atomic_fetch_add_explicit(&s->buffers, 1, memory_order_relaxed);
        }
    }
    render_rel_buf_fn real = (render_rel_buf_fn)atomic_load_explicit(&real_render_rel_buf, memory_order_relaxed);
    return real(self, frames, flags);
}

static ULONG STDMETHODCALLTYPE tap_capture_release(void *self) {
    release_fn real = (release_fn)atomic_load_explicit(&real_capture_release, memory_order_acquire);
    ULONG rc = real(self);
    if (rc == 0) drop_stream(self);
    return rc;
}

static HRESULT STDMETHODCALLTYPE tap_capture_get_buf(void *self, BYTE **data, UINT32 *frames, DWORD *flags,
                                                     UINT64 *dev_pos, UINT64 *qpc_pos) {
    capture_get_buf_fn real = (capture_get_buf_fn)atomic_load_explicit(&real_capture_get_buf, memory_order_relaxed);
    HRESULT hr = real(self, data, frames, flags, dev_pos, qpc_pos);
    if (SUCCEEDED(hr) && data && *data && frames && *frames > 0) {
        struct stream *s = find_stream(self);
        if (s && s->block_align > 0) {
            int silent = flags && (*flags & AUDCLNT_BUFFERFLAGS_SILENT);
            uint32_t bytes = *frames * s->block_align;
            if (!silent && bytes > 0) {
                if (busy(DIR_INPUT) && s->copy && bytes <= COPY_BYTES) {
                    memcpy(s->copy, *data, bytes);
                    process(DIR_INPUT, s->copy, bytes, s->fmt, s->channels, s->rate, 1);
                    *data = s->copy;
                } else {
                    process(DIR_INPUT, *data, bytes, s->fmt, s->channels, s->rate, 0);
                }
            }
            atomic_fetch_add_explicit(&s->buffers, 1, memory_order_relaxed);
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE tap_capture_rel_buf(void *self, UINT32 frames) {
    capture_rel_buf_fn real = (capture_rel_buf_fn)atomic_load_explicit(&real_capture_rel_buf, memory_order_relaxed);
    return real(self, frames);
}

static HRESULT STDMETHODCALLTYPE tap_client_init(void *self, int share_mode, DWORD stream_flags, int64_t buf_dur,
                                                 int64_t periodicity, const void *fmt, const GUID *session_guid) {
    client_init_fn real = (client_init_fn)atomic_load_explicit(&real_client_init, memory_order_acquire);
    HRESULT hr = real(self, share_mode, stream_flags, buf_dur, periodicity, fmt, session_guid);
    if (SUCCEEDED(hr) && fmt) remember_client_fmt(self, fmt);
    return hr;
}

static HRESULT STDMETHODCALLTYPE tap_client_get_svc(void *self, const GUID *riid, void **ppv) {
    client_get_svc_fn real = (client_get_svc_fn)atomic_load_explicit(&real_client_get_svc, memory_order_acquire);
    HRESULT hr = real(self, riid, ppv);
    if (SUCCEEDED(hr) && ppv && *ppv && riid) {
        int32_t fmt = FMT_NONE;
        uint32_t ch = 0, rate = 0, align = 0;
        lookup_client_fmt(self, &fmt, &ch, &rate, &align);
        if (guid_eq(riid, &kIID_IAudioRenderClient)) {
            add_stream(*ppv, DIR_OUTPUT, fmt, ch, rate, align);
            hook_vtable_slot(*ppv, 2, (void *)tap_render_release, &real_render_release);
            hook_vtable_slot(*ppv, 3, (void *)tap_render_get_buf, &real_render_get_buf);
            hook_vtable_slot(*ppv, 4, (void *)tap_render_rel_buf, &real_render_rel_buf);
        } else if (guid_eq(riid, &kIID_IAudioCaptureClient)) {
            add_stream(*ppv, DIR_INPUT, fmt, ch, rate, align);
            hook_vtable_slot(*ppv, 2, (void *)tap_capture_release, &real_capture_release);
            hook_vtable_slot(*ppv, 3, (void *)tap_capture_get_buf, &real_capture_get_buf);
            hook_vtable_slot(*ppv, 4, (void *)tap_capture_rel_buf, &real_capture_rel_buf);
        }
    }
    return hr;
}

static ULONG STDMETHODCALLTYPE tap_client_release(void *self) {
    release_fn real = (release_fn)atomic_load_explicit(&real_client_release, memory_order_acquire);
    ULONG rc = real(self);
    if (rc == 0) drop_client_fmt(self);
    return rc;
}

static void hook_audio_client(void *client) {
    hook_vtable_slot(client, 2, (void *)tap_client_release, &real_client_release);
    hook_vtable_slot(client, 3, (void *)tap_client_init, &real_client_init);
    hook_vtable_slot(client, 14, (void *)tap_client_get_svc, &real_client_get_svc);
}

static HRESULT STDMETHODCALLTYPE tap_device_activate(void *self, const GUID *iid, DWORD cls_ctx, void *params,
                                                     void **out) {
    device_activate_fn real = (device_activate_fn)atomic_load_explicit(&real_device_activate, memory_order_acquire);
    HRESULT hr = real(self, iid, cls_ctx, params, out);
    if (SUCCEEDED(hr) && out && *out && is_audio_client_iid(iid)) hook_audio_client(*out);
    return hr;
}

static HRESULT STDMETHODCALLTYPE tap_coll_item(void *self, UINT idx, void **dev) {
    coll_item_fn real = (coll_item_fn)atomic_load_explicit(&real_coll_item, memory_order_acquire);
    HRESULT hr = real(self, idx, dev);
    if (SUCCEEDED(hr) && dev && *dev) hook_vtable_slot(*dev, 3, (void *)tap_device_activate, &real_device_activate);
    return hr;
}

static HRESULT STDMETHODCALLTYPE tap_enum_endpoints(void *self, int flow, DWORD mask, void **coll) {
    enum_endpoints_fn real = (enum_endpoints_fn)atomic_load_explicit(&real_enum_endpoints, memory_order_acquire);
    HRESULT hr = real(self, flow, mask, coll);
    if (SUCCEEDED(hr) && coll && *coll) hook_vtable_slot(*coll, 4, (void *)tap_coll_item, &real_coll_item);
    return hr;
}

static HRESULT STDMETHODCALLTYPE tap_enum_default(void *self, int flow, int role, void **dev) {
    enum_default_fn real = (enum_default_fn)atomic_load_explicit(&real_enum_default, memory_order_acquire);
    HRESULT hr = real(self, flow, role, dev);
    if (SUCCEEDED(hr) && dev && *dev) hook_vtable_slot(*dev, 3, (void *)tap_device_activate, &real_device_activate);
    return hr;
}

static HRESULT STDMETHODCALLTYPE tap_enum_get_dev(void *self, LPCWSTR id, void **dev) {
    enum_get_dev_fn real = (enum_get_dev_fn)atomic_load_explicit(&real_enum_get_dev, memory_order_acquire);
    HRESULT hr = real(self, id, dev);
    if (SUCCEEDED(hr) && dev && *dev) hook_vtable_slot(*dev, 3, (void *)tap_device_activate, &real_device_activate);
    return hr;
}

static HRESULT STDMETHODCALLTYPE tap_async_result(void *self, HRESULT *act_hr, void **iface) {
    async_result_fn real = (async_result_fn)atomic_load_explicit(&real_async_result, memory_order_acquire);
    HRESULT hr = real(self, act_hr, iface);
    if (SUCCEEDED(hr) && act_hr && SUCCEEDED(*act_hr) && iface && *iface) hook_audio_client(*iface);
    return hr;
}

typedef HRESULT(WINAPI *co_create_fn)(const GUID *, void *, DWORD, const GUID *, void **);
typedef HRESULT(WINAPI *activate_async_fn)(LPCWSTR, const GUID *, void *, void *, void **);
typedef HMODULE(WINAPI *load_lib_w_fn)(LPCWSTR);
typedef HMODULE(WINAPI *load_lib_ex_w_fn)(LPCWSTR, HANDLE, DWORD);
typedef HMODULE(WINAPI *load_lib_a_fn)(LPCSTR);
typedef HMODULE(WINAPI *load_lib_ex_a_fn)(LPCSTR, HANDLE, DWORD);

static _Atomic(void *) real_co_create;
static _Atomic(void *) real_activate_async;
static _Atomic(void *) real_load_lib_w;
static _Atomic(void *) real_load_lib_ex_w;
static _Atomic(void *) real_load_lib_a;
static _Atomic(void *) real_load_lib_ex_a;

static char engine_name[128];
static _Atomic int32_t engine_patched;
static _Atomic int32_t patches_done;
static atomic_flag patching = ATOMIC_FLAG_INIT;

static HRESULT WINAPI tap_co_create(const GUID *rclsid, void *outer, DWORD cls_ctx, const GUID *riid, void **ppv) {
    co_create_fn real = (co_create_fn)atomic_load_explicit(&real_co_create, memory_order_acquire);
    HRESULT hr = real(rclsid, outer, cls_ctx, riid, ppv);
    if (SUCCEEDED(hr) && ppv && *ppv && guid_eq(rclsid, &kCLSID_MMDeviceEnumerator)) {
        hook_vtable_slot(*ppv, 3, (void *)tap_enum_endpoints, &real_enum_endpoints);
        hook_vtable_slot(*ppv, 4, (void *)tap_enum_default, &real_enum_default);
        hook_vtable_slot(*ppv, 5, (void *)tap_enum_get_dev, &real_enum_get_dev);
    }
    return hr;
}

static HRESULT WINAPI tap_activate_async(LPCWSTR dev_path, const GUID *riid, void *params, void *handler, void **op) {
    activate_async_fn real = (activate_async_fn)atomic_load_explicit(&real_activate_async, memory_order_acquire);
    HRESULT hr = real(dev_path, riid, params, handler, op);
    if (SUCCEEDED(hr) && op && *op && is_audio_client_iid(riid))
        hook_vtable_slot(*op, 3, (void *)tap_async_result, &real_async_result);
    return hr;
}

/* -- Finding and patching PE IAT imports -- */

static int str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return 0;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen) {
            unsigned char a = (unsigned char)p[i];
            unsigned char b = (unsigned char)needle[i];
            if (!a) return 0;
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
            if (a != b) break;
            i++;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static int matches_engine_name(const char *path) {
    if (!path || !engine_name[0]) return 0;
    if (str_contains_ci(path, engine_name)) return 1;
    if (strncmp(engine_name, "lib", 3) == 0 && engine_name[3] && str_contains_ci(path, engine_name + 3)) return 1;
    return 0;
}

static int patch_pe_iat(HMODULE mod, const char *func_name, void *tap, _Atomic(void *) *real_slot) {
    if (!mod) return 0;
    uint8_t *base = (uint8_t *)mod;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    const IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir->VirtualAddress || !dir->Size) return 0;
    const IMAGE_IMPORT_DESCRIPTOR *imp = (const IMAGE_IMPORT_DESCRIPTOR *)(base + dir->VirtualAddress);
    int patched = 0;
    for (; imp->Name != 0; imp++) {
        if (!imp->OriginalFirstThunk || !imp->FirstThunk) continue;
        const IMAGE_THUNK_DATA *ilt = (const IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk);
        IMAGE_THUNK_DATA *iat = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; ilt->u1.AddressOfData != 0; ilt++, iat++) {
            if (IMAGE_SNAP_BY_ORDINAL(ilt->u1.Ordinal)) continue;
            const IMAGE_IMPORT_BY_NAME *by_name = (const IMAGE_IMPORT_BY_NAME *)(base + ilt->u1.AddressOfData);
            if (strcmp((const char *)by_name->Name, func_name) != 0) continue;
            void *was = __atomic_load_n((void **)&iat->u1.Function, __ATOMIC_ACQUIRE);
            if (!was || was == tap) continue;
            atomic_store(real_slot, was);
            uint64_t words[3] = {(uint64_t)(uintptr_t)&iat->u1.Function, (uint64_t)(uintptr_t)was,
                                 (uint64_t)(uintptr_t)tap};
            int32_t result = 2;
            cinder_native_patch_words(words, 1, &result);
            if (result == 0) patched++;
        }
    }
    return patched;
}

static int patch_engine_module(HMODULE mod) {
    if (!mod || ((uintptr_t)mod & 3) != 0) return -1;
    int n = 0;
    n += patch_pe_iat(mod, "CoCreateInstance", (void *)tap_co_create, &real_co_create);
    n += patch_pe_iat(mod, "ActivateAudioInterfaceAsync", (void *)tap_activate_async, &real_activate_async);
    if (n > 0) {
        atomic_store(&engine_patched, 1);
        atomic_fetch_add(&patches_done, n);
    }
    return n;
}

static HMODULE find_engine_module(void) {
    typedef BOOL(WINAPI * enum_mods_fn)(HANDLE, HMODULE *, DWORD, LPDWORD);
    enum_mods_fn enum_mods = NULL;
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (k32) enum_mods = (enum_mods_fn)(void *)GetProcAddress(k32, "K32EnumProcessModules");
    if (!enum_mods) {
        HMODULE psapi = LoadLibraryW(L"psapi.dll");
        if (psapi) enum_mods = (enum_mods_fn)(void *)GetProcAddress(psapi, "EnumProcessModules");
    }
    if (!enum_mods) return NULL;
    HMODULE mods[1024];
    DWORD needed = 0;
    if (!enum_mods(GetCurrentProcess(), mods, sizeof mods, &needed)) return NULL;
    DWORD count = needed / sizeof(HMODULE);
    if (count > 1024) count = 1024;
    wchar_t wpath[1024];
    char u8path[1024];
    for (DWORD i = 0; i < count; i++) {
        DWORD wlen = GetModuleFileNameW(mods[i], wpath, 1024);
        if (wlen == 0 || wlen >= 1024) continue;
        int n = WideCharToMultiByte(CP_UTF8, 0, wpath, (int)wlen, u8path, (int)sizeof u8path - 1, NULL, NULL);
        if (n <= 0) continue;
        u8path[n] = 0;
        if (matches_engine_name(u8path)) return mods[i];
    }
    return NULL;
}

static void maybe_patch_loaded_w(HMODULE h, LPCWSTR path, DWORD flags) {
    if (!h || ((uintptr_t)h & 3) != 0 || (flags & 0x62u) != 0 || !path || atomic_load(&engine_patched)) return;
    char u8[1024];
    int n = WideCharToMultiByte(CP_UTF8, 0, path, -1, u8, (int)sizeof u8, NULL, NULL);
    if (n <= 0 || !matches_engine_name(u8)) return;
    if (!atomic_flag_test_and_set(&patching)) {
        if (!atomic_load(&engine_patched)) patch_engine_module(h);
        atomic_flag_clear(&patching);
    }
}

static void maybe_patch_loaded_a(HMODULE h, LPCSTR path, DWORD flags) {
    if (!h || ((uintptr_t)h & 3) != 0 || (flags & 0x62u) != 0 || !path || atomic_load(&engine_patched) ||
        !matches_engine_name(path))
        return;
    if (!atomic_flag_test_and_set(&patching)) {
        if (!atomic_load(&engine_patched)) patch_engine_module(h);
        atomic_flag_clear(&patching);
    }
}

static HMODULE WINAPI tap_load_lib_w(LPCWSTR path) {
    load_lib_w_fn real = (load_lib_w_fn)atomic_load_explicit(&real_load_lib_w, memory_order_acquire);
    HMODULE h = real(path);
    maybe_patch_loaded_w(h, path, 0);
    return h;
}

static HMODULE WINAPI tap_load_lib_ex_w(LPCWSTR path, HANDLE file, DWORD flags) {
    load_lib_ex_w_fn real = (load_lib_ex_w_fn)atomic_load_explicit(&real_load_lib_ex_w, memory_order_acquire);
    HMODULE h = real(path, file, flags);
    maybe_patch_loaded_w(h, path, flags);
    return h;
}

static HMODULE WINAPI tap_load_lib_a(LPCSTR path) {
    load_lib_a_fn real = (load_lib_a_fn)atomic_load_explicit(&real_load_lib_a, memory_order_acquire);
    HMODULE h = real(path);
    maybe_patch_loaded_a(h, path, 0);
    return h;
}

static HMODULE WINAPI tap_load_lib_ex_a(LPCSTR path, HANDLE file, DWORD flags) {
    load_lib_ex_a_fn real = (load_lib_ex_a_fn)atomic_load_explicit(&real_load_lib_ex_a, memory_order_acquire);
    HMODULE h = real(path, file, flags);
    maybe_patch_loaded_a(h, path, flags);
    return h;
}

int32_t cinder_audio_tap_install(const char *engine) {
    if (!engine || !engine[0] || strlen(engine) >= sizeof engine_name) return -1;
    if (engine_name[0]) return atomic_load(&patches_done);
    strncpy(engine_name, engine, sizeof engine_name - 1);
    HMODULE mod = find_engine_module();
    if (mod) return patch_engine_module(mod);
    HMODULE exe = GetModuleHandleW(NULL);
    if (!exe) return -1;
    int p = 0;
    p += patch_pe_iat(exe, "LoadLibraryW", (void *)tap_load_lib_w, &real_load_lib_w);
    p += patch_pe_iat(exe, "LoadLibraryExW", (void *)tap_load_lib_ex_w, &real_load_lib_ex_w);
    p += patch_pe_iat(exe, "LoadLibraryA", (void *)tap_load_lib_a, &real_load_lib_a);
    p += patch_pe_iat(exe, "LoadLibraryExA", (void *)tap_load_lib_ex_a, &real_load_lib_ex_a);
    atomic_fetch_add(&patches_done, p);
    return p > 0 ? 0 : -1;
}

int32_t cinder_audio_tap_state(void) {
    return atomic_load(&engine_patched) ? atomic_load(&patches_done) : -atomic_load(&patches_done) - 1;
}

#else

int32_t cinder_audio_tap_install(const char *engine) {
    (void)engine;
    return -1;
}

int32_t cinder_audio_tap_state(void) { return -1; }

int32_t cinder_audio_streams(char *out, int32_t cap) {
    if (cap > 0) out[0] = 0;
    return 0;
}

#endif
