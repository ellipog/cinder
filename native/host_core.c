/* The plugin bus's shared state. Calx has no global variables or atomics, and
 * the bus is reached from any of Phoenix's threads, so the few things every
 * thread shares live here:
 *
 * - the point table: each point's name and a bit per plugin slot that is
 *   subscribed to it, read without a lock, so `wants` costs one hash and a
 *   few atomic loads, or one load when nothing is subscribed at all;
 * - the address of the bus's Calx state, behind a reader-writer lock;
 * - which plugin slot the current thread runs, so a plugin's own worker
 *   never waits on itself;
 * - a monotonic clock.
 *
 * Plain C11 atomics, so it builds the same on Linux, macOS and Windows. */
#define _POSIX_C_SOURCE 200809L
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
static void relax(void) { SwitchToThread(); }
#else
#include <sched.h>
static void relax(void) { sched_yield(); }
#endif

#define POINTS 4096 /* a power of two */
#define WORDS 4     /* 256 plugin slots */
#define NAME_MAX_LEN 128

struct point {
    _Atomic(char *) name;
    _Atomic uint32_t len;
    _Atomic uint64_t mask[WORDS];
};

static struct point points[POINTS];
/* How many (point, slot) subscriptions there are, so `wants` with none at
 * all is one load. */
static _Atomic int64_t subscriptions;
static atomic_flag intern_lock = ATOMIC_FLAG_INIT;

static uint32_t hash(const uint8_t *name, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) h = (h ^ name[i]) * 16777619u;
    return h;
}

/* The point's index, or -1. Lock-free: a name is published once, after its
 * bytes, and never changes. */
static int32_t find(const uint8_t *name, size_t len) {
    if (len == 0 || len > NAME_MAX_LEN) return -1;
    uint32_t at = hash(name, len) & (POINTS - 1);
    for (uint32_t probe = 0; probe < POINTS; probe++) {
        struct point *p = &points[(at + probe) & (POINTS - 1)];
        char *have = atomic_load_explicit(&p->name, memory_order_acquire);
        if (!have) return -1;
        if (atomic_load_explicit(&p->len, memory_order_relaxed) == len && memcmp(have, name, len) == 0)
            return (int32_t)((at + probe) & (POINTS - 1));
    }
    return -1;
}

int32_t cinder_bus_find(const uint8_t *name, size_t len) { return find(name, len); }

/* The point's index, adding it if it's new, or -1 when the table is full. */
int32_t cinder_bus_intern(const uint8_t *name, size_t len) {
    int32_t found = find(name, len);
    if (found >= 0 || len == 0 || len > NAME_MAX_LEN) return found;
    while (atomic_flag_test_and_set_explicit(&intern_lock, memory_order_acquire)) relax();
    found = find(name, len);
    if (found < 0) {
        uint32_t at = hash(name, len) & (POINTS - 1);
        for (uint32_t probe = 0; probe < POINTS / 2; probe++) {
            struct point *p = &points[(at + probe) & (POINTS - 1)];
            if (atomic_load_explicit(&p->name, memory_order_relaxed)) continue;
            char *copy = malloc(len + 1);
            if (!copy) break;
            memcpy(copy, name, len);
            copy[len] = 0;
            atomic_store_explicit(&p->len, (uint32_t)len, memory_order_relaxed);
            atomic_store_explicit(&p->name, copy, memory_order_release);
            found = (int32_t)((at + probe) & (POINTS - 1));
            break;
        }
    }
    atomic_flag_clear_explicit(&intern_lock, memory_order_release);
    return found;
}

/* Whether any slot is subscribed to point `index`. */
int32_t cinder_bus_wanted(int32_t index) {
    if (index < 0 || index >= POINTS) return 0;
    if (atomic_load_explicit(&subscriptions, memory_order_relaxed) == 0) return 0;
    for (int w = 0; w < WORDS; w++)
        if (atomic_load_explicit(&points[index].mask[w], memory_order_relaxed)) return 1;
    return 0;
}

/* `wants` by name: one load when nothing is subscribed anywhere. */
int32_t cinder_bus_wants(const uint8_t *name, size_t len) {
    if (atomic_load_explicit(&subscriptions, memory_order_relaxed) == 0) return 0;
    return cinder_bus_wanted(find(name, len));
}

/* Word `word` of point `index`'s slot mask. */
uint64_t cinder_bus_mask(int32_t index, int32_t word) {
    if (index < 0 || index >= POINTS || word < 0 || word >= WORDS) return 0;
    return atomic_load_explicit(&points[index].mask[word], memory_order_acquire);
}

/* Subscribes (`on`) or unsubscribes `slot` at point `index`. Gives 1 if it
 * changed anything. */
int32_t cinder_bus_set(int32_t index, int32_t slot, int32_t on) {
    if (index < 0 || index >= POINTS || slot < 0 || slot >= WORDS * 64) return 0;
    uint64_t bit = (uint64_t)1 << (slot & 63);
    _Atomic uint64_t *word = &points[index].mask[slot >> 6];
    uint64_t before = on ? atomic_fetch_or(word, bit) : atomic_fetch_and(word, ~bit);
    int changed = on ? !(before & bit) : !!(before & bit);
    if (changed) atomic_fetch_add(&subscriptions, on ? 1 : -1);
    return changed;
}

/* Unsubscribes `slot` from every point, when its plugin stops. */
void cinder_bus_clear(int32_t slot) {
    for (int32_t i = 0; i < POINTS; i++)
        if (atomic_load_explicit(&points[i].name, memory_order_relaxed)) cinder_bus_set(i, slot, 0);
}

/* The point at `index`'s name, for listing, or 0 bytes. */
size_t cinder_bus_name(int32_t index, uint8_t *out, size_t cap) {
    if (index < 0 || index >= POINTS) return 0;
    char *name = atomic_load_explicit(&points[index].name, memory_order_acquire);
    if (!name) return 0;
    size_t n = atomic_load_explicit(&points[index].len, memory_order_relaxed);
    if (n > cap) return 0;
    memcpy(out, name, n);
    return n;
}

/* Jobs waiting in each slot's queue, so a plugin that falls behind can't
 * make its queue grow without end. Gives the count after adding `delta`. */
static _Atomic int32_t pending[WORDS * 64];

int32_t cinder_bus_pending(int32_t slot, int32_t delta) {
    if (slot < 0 || slot >= WORDS * 64) return 0;
    return atomic_fetch_add(&pending[slot], delta) + delta;
}

/* How each plugin slot keeps to its time at filters and mount points, read
 * and changed by whichever thread runs a filter, without a lock: the bus
 * skips a plugin that keeps missing its time (it's "benched") until a set
 * time, then asks it again. */
struct health {
    _Atomic uint64_t benched_until; /* monotonic ns; 0 when not benched */
    _Atomic uint64_t busy_since;    /* when its worker began the job it's on; 0 when idle */
    _Atomic uint64_t noted;         /* when it was last told it was skipped */
    _Atomic uint64_t skipped;       /* events it was skipped at */
    _Atomic uint64_t benches;       /* times it was benched */
    _Atomic uint32_t misses;        /* misses in a row */
    _Atomic uint32_t level;         /* benches since it last answered in time */
};

static struct health health[WORDS * 64];

static struct health *health_of(int32_t slot) {
    return (slot >= 0 && slot < WORDS * 64) ? &health[slot] : NULL;
}

/* Forgets a slot's record, when a plugin starts or stops in it. */
void cinder_bus_health_reset(int32_t slot) {
    struct health *h = health_of(slot);
    if (!h) return;
    atomic_store(&h->benched_until, 0);
    atomic_store(&h->busy_since, 0);
    atomic_store(&h->noted, 0);
    atomic_store(&h->skipped, 0);
    atomic_store(&h->benches, 0);
    atomic_store(&h->misses, 0);
    atomic_store(&h->level, 0);
}

/* Whether the slot is benched at `now`. */
int32_t cinder_bus_benched(int32_t slot, uint64_t now) {
    struct health *h = health_of(slot);
    return h && atomic_load_explicit(&h->benched_until, memory_order_relaxed) > now;
}

/* The worker says it began a job at `since`, or is idle (0). */
void cinder_bus_working(int32_t slot, uint64_t since) {
    struct health *h = health_of(slot);
    if (h) atomic_store_explicit(&h->busy_since, since, memory_order_relaxed);
}

uint64_t cinder_bus_busy_since(int32_t slot) {
    struct health *h = health_of(slot);
    return h ? atomic_load_explicit(&h->busy_since, memory_order_relaxed) : 0;
}

/* Counts an event the slot was skipped at. */
void cinder_bus_skip(int32_t slot) {
    struct health *h = health_of(slot);
    if (h) atomic_fetch_add_explicit(&h->skipped, 1, memory_order_relaxed);
}

/* A miss at `now`. The `after`th in a row and each one after it bench the
 * slot, for `base_ns` doubled for each bench since it last answered in time,
 * at most `max_ns`. Gives how long it's benched for, or 0. Two threads
 * missing at once may both bench it; the later bench wins, which is fine. */
uint64_t cinder_bus_missed(int32_t slot, uint64_t now, uint32_t after, uint64_t base_ns, uint64_t max_ns) {
    struct health *h = health_of(slot);
    if (!h) return 0;
    uint32_t n = atomic_fetch_add(&h->misses, 1) + 1;
    if (n < after) return 0;
    uint32_t level = atomic_fetch_add(&h->level, 1);
    uint64_t len = level < 32 ? base_ns << level : max_ns;
    if (len > max_ns || len < base_ns) len = max_ns;
    atomic_store(&h->benched_until, now + len);
    atomic_fetch_add(&h->benches, 1);
    return len;
}

/* An answer in time. Gives 1 if the slot had been benched since its last
 * answer in time: it's back. */
int32_t cinder_bus_kept(int32_t slot) {
    struct health *h = health_of(slot);
    if (!h) return 0;
    if (atomic_load_explicit(&h->misses, memory_order_relaxed)) atomic_store(&h->misses, 0);
    if (!atomic_load_explicit(&h->level, memory_order_relaxed)) return 0;
    if (!atomic_exchange(&h->level, 0)) return 0;
    atomic_store(&h->benched_until, 0);
    return 1;
}

/* Whether the slot may be told again that it was skipped: once per `every`
 * ns. The thread that gets 1 tells it. */
int32_t cinder_bus_note_due(int32_t slot, uint64_t now, uint64_t every) {
    struct health *h = health_of(slot);
    if (!h) return 0;
    uint64_t last = atomic_load(&h->noted);
    if (last && now - last < every) return 0;
    return atomic_compare_exchange_strong(&h->noted, &last, now);
}

/* One of the slot's numbers, for reports: 0 benched until, 1 busy since,
 * 2 skipped, 3 benches, 4 misses in a row, 5 level. */
uint64_t cinder_bus_health(int32_t slot, int32_t field) {
    struct health *h = health_of(slot);
    if (!h) return 0;
    switch (field) {
    case 0: return atomic_load(&h->benched_until);
    case 1: return atomic_load(&h->busy_since);
    case 2: return atomic_load(&h->skipped);
    case 3: return atomic_load(&h->benches);
    case 4: return atomic_load(&h->misses);
    case 5: return atomic_load(&h->level);
    default: return 0;
    }
}

int32_t cinder_bus_points(void) { return POINTS; }
int32_t cinder_bus_slots(void) { return WORDS * 64; }

/* The bus's Calx state: a box address, behind a reader-writer spin lock.
 * Readers only copy out what they need, so it's held for microseconds.
 * `lock` is -1 while written, else the number of readers. */
static _Atomic int64_t lock;
static uint64_t state;

uint64_t cinder_bus_read(void) {
    for (;;) {
        int64_t n = atomic_load_explicit(&lock, memory_order_relaxed);
        if (n >= 0 && atomic_compare_exchange_weak_explicit(&lock, &n, n + 1, memory_order_acquire, memory_order_relaxed))
            return state;
        relax();
    }
}

void cinder_bus_unread(void) { atomic_fetch_sub_explicit(&lock, 1, memory_order_release); }

uint64_t cinder_bus_write(void) {
    for (;;) {
        int64_t n = 0;
        if (atomic_compare_exchange_weak_explicit(&lock, &n, -1, memory_order_acquire, memory_order_relaxed))
            return state;
        relax();
    }
}

void cinder_bus_unwrite(uint64_t next) {
    state = next;
    atomic_store_explicit(&lock, 0, memory_order_release);
}

/* The plugin slot the current thread works for, or -1. */
static _Thread_local int32_t current_slot = -1;

void cinder_bus_set_current(int32_t slot) { current_slot = slot; }
int32_t cinder_bus_current(void) { return current_slot; }

/* Takes (enter 1) and gives back (enter 0) the lock bus.watch's notices are
 * made under, so each watcher sees them in the order the bus changed. A
 * thread that holds it can take it again. */
static atomic_flag notice_lock = ATOMIC_FLAG_INIT;
static _Thread_local int32_t notice_depth;

void cinder_bus_notice(int32_t enter) {
    if (enter) {
        if (notice_depth++ == 0)
            while (atomic_flag_test_and_set_explicit(&notice_lock, memory_order_acquire)) relax();
    } else if (notice_depth > 0 && --notice_depth == 0) {
        atomic_flag_clear_explicit(&notice_lock, memory_order_release);
    }
}

/* Nanoseconds on a clock that never goes back. */
uint64_t cinder_host_now_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    uint64_t q = (uint64_t)c.QuadPart;
    uint64_t fq = (uint64_t)f.QuadPart;
    return (q / fq) * 1000000000ULL + ((q % fq) * 1000000000ULL) / fq;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
#endif
}

/* Calx turns an address C gave it into a pointer through C. */
void *cinder_host_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }

/* A few addresses the plugin host keeps for code that has no other way to
 * reach them, such as dev mode's watcher callback, a plain function. */
static _Atomic uint64_t host_cells[8];
uint64_t cinder_host_cell(int32_t i) { return (i >= 0 && i < 8) ? atomic_load(&host_cells[i]) : 0; }
void cinder_host_set_cell(int32_t i, uint64_t v) { if (i >= 0 && i < 8) atomic_store(&host_cells[i], v); }
