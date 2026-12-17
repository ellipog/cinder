/* Stands in for libpipewire and libpulse in tests/audio_tap.calx: streams
 * that hand out one buffer and keep what's written to them. Nothing here
 * talks to a sound server. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define BYTES 4096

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
    void *user_data;
    uint64_t size;
    uint64_t requested;
    uint64_t time;
};

/* What the next capture gives, and what playback last got. */
static uint8_t input[BYTES];
static uint32_t input_bytes;
static uint8_t played[BYTES];
static uint32_t played_bytes;
static uint32_t data_flags = 3;
static int freed;

void fake_set_input(const void *data, uint32_t bytes) {
    if (bytes > BYTES) bytes = BYTES;
    memcpy(input, data, bytes);
    input_bytes = bytes;
}

uint32_t fake_played(void *out) {
    memcpy(out, played, played_bytes);
    return played_bytes;
}

/* SPA_DATA_FLAG_READABLE 1, WRITABLE 2. */
void fake_set_data_flags(uint32_t flags) { data_flags = flags; }

int fake_freed(void) { return freed; }

/* -- PipeWire -- */

struct pw_fake {
    int direction;
    struct pw_buffer pw;
    struct spa_buffer sb;
    struct spa_data d;
    struct spa_chunk c;
    uint8_t mem[BYTES];
};

void *pw_stream_new(void *core, const char *name, void *props) {
    (void)core, (void)name, (void)props;
    struct pw_fake *s = calloc(1, sizeof *s);
    s->pw.buffer = &s->sb;
    s->sb.n_datas = 1;
    s->sb.datas = &s->d;
    s->d.maxsize = BYTES;
    s->d.data = s->mem;
    s->d.chunk = &s->c;
    return s;
}

int pw_stream_connect(void *stream, int direction, uint32_t target, int flags, const void **params, uint32_t n) {
    (void)target, (void)flags, (void)params, (void)n;
    ((struct pw_fake *)stream)->direction = direction;
    return 0;
}

struct pw_buffer *pw_stream_dequeue_buffer(void *stream) {
    struct pw_fake *s = stream;
    s->d.flags = data_flags;
    if (s->direction == 0) {
        memcpy(s->mem, input, input_bytes);
        s->c.offset = 0;
        s->c.size = input_bytes;
    }
    return &s->pw;
}

int pw_stream_queue_buffer(void *stream, struct pw_buffer *b) {
    struct pw_fake *s = stream;
    if (s->direction == 1 && b == &s->pw) {
        played_bytes = s->c.size;
        memcpy(played, s->mem + s->c.offset, played_bytes);
    }
    return 0;
}

int pw_stream_disconnect(void *stream) {
    (void)stream;
    return 0;
}

void pw_stream_destroy(void *stream) { free(stream); }

/* -- PulseAudio -- */

struct pa_fake {
    uint8_t spec[12];
    uint8_t *page;
    uint8_t lend[BYTES];
};

static void *pa_make(const void *spec) {
    struct pa_fake *s = calloc(1, sizeof *s);
    memcpy(s->spec, spec, 12);
    /* Captured sound comes in memory the program can't write, as the
     * server's shared memory may be. */
    s->page = mmap(0, BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return s;
}

void *pa_stream_new(void *c, const char *name, const void *spec, const void *map) {
    (void)c, (void)name, (void)map;
    return pa_make(spec);
}

void *pa_stream_new_with_proplist(void *c, const char *name, const void *spec, const void *map, void *props) {
    (void)c, (void)name, (void)map, (void)props;
    return pa_make(spec);
}

int pa_stream_connect_record(void *s, const char *dev, const void *attr, int flags) {
    (void)s, (void)dev, (void)attr, (void)flags;
    return 0;
}

int pa_stream_connect_playback(void *s, const char *dev, const void *attr, int flags, const void *volume, void *sync) {
    (void)s, (void)dev, (void)attr, (void)flags, (void)volume, (void)sync;
    return 0;
}

int pa_stream_peek(void *stream, const void **data, size_t *bytes) {
    struct pa_fake *s = stream;
    mprotect(s->page, BYTES, PROT_READ | PROT_WRITE);
    memcpy(s->page, input, input_bytes);
    mprotect(s->page, BYTES, PROT_READ);
    *data = s->page;
    *bytes = input_bytes;
    return 0;
}

int pa_stream_drop(void *s) {
    (void)s;
    return 0;
}

int pa_stream_begin_write(void *stream, void **data, size_t *bytes) {
    struct pa_fake *s = stream;
    *data = s->lend;
    if (*bytes == (size_t)-1 || *bytes > BYTES) *bytes = BYTES;
    return 0;
}

/* Copies at once, so a free callback runs before it returns. */
int pa_stream_write(void *s, const void *data, size_t bytes, void (*free_cb)(void *), int64_t offset, int seek) {
    (void)s, (void)offset, (void)seek;
    if (bytes > BYTES) bytes = BYTES;
    memcpy(played, data, bytes);
    played_bytes = (uint32_t)bytes;
    if (free_cb) free_cb((void *)data);
    return 0;
}

int pa_stream_disconnect(void *stream) {
    struct pa_fake *s = stream;
    munmap(s->page, BYTES);
    free(s);
    return 0;
}

/* A native plugin's filter: turns the sound upside down and counts calls. */
void fake_invert(void *ctx, int32_t direction, float *x, uint32_t frames, uint32_t channels, uint32_t rate) {
    (void)direction, (void)rate;
    for (uint32_t i = 0; i < frames * channels; i++) x[i] = -x[i];
    (*(int *)ctx)++;
}

/* The filter's context: how often it ran. */
int fake_invert_count;

int fake_invert_calls(void) { return fake_invert_count; }

/* A second filter's context, for checking each filter gets its own. */
int fake_other_count;

int fake_other_calls(void) { return fake_other_count; }

void fake_free(void *p) {
    freed++;
    free(p);
}
