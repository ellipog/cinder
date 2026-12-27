/* What the network hooks share across Phoenix's threads. Calx has no globals
 * or atomics, so the few things every thread needs live here:
 *
 * - a word of flags saying which network points have subscribers, so a hook
 *   with nothing to do costs one relaxed load;
 * - the set of gateway event types plugins subscribe to one by one
 *   (`gateway.receive.MESSAGE_DELETE`), checked straight on Phoenix's buffer;
 * - locks around the addresses of the Calx state (the session and the cache);
 * - the URL each response future was made for, so a response knows its URL;
 * - the session's token, which never goes into Calx values plugins can reach;
 * - messages held for `messages.outgoing`, with their tasks' wakers;
 * - time spent in each hook, for measuring;
 * - calls through Phoenix's function addresses.
 *
 * Addresses are passed as integers: Calx can't make a pointer from one.
 * Plain C11 atomics, so it builds the same on Linux, macOS and Windows. */
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static void relax(void) { SwitchToThread(); }
#else
#include <sched.h>
static void relax(void) { sched_yield(); }
#endif

#define AT(a) ((const uint8_t *)(uintptr_t)(a))

static _Atomic uint32_t flags;

uint32_t cinder_net_flags(void) { return atomic_load_explicit(&flags, memory_order_relaxed); }

void cinder_net_flag(uint32_t bit, int32_t on) {
    if (on)
        atomic_fetch_or_explicit(&flags, bit, memory_order_relaxed);
    else
        atomic_fetch_and_explicit(&flags, ~bit, memory_order_relaxed);
}

static atomic_flag spin_lock = ATOMIC_FLAG_INIT;

static void spin(void) {
    while (atomic_flag_test_and_set_explicit(&spin_lock, memory_order_acquire)) relax();
}

static void unspin(void) { atomic_flag_clear_explicit(&spin_lock, memory_order_release); }

static uint64_t hash(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h | 1; /* 0 marks a free entry */
}

/* Event types with subscribers of their own, stored in a power-of-two
 * open-addressed table so `cinder_net_event_wanted` probes in O(1) instead
 * of scanning all 256 slots on every gateway message. Deletions compact the
 * probe chain under `spin()` so lookups can stop at the first 0 entry. */
#define EVENTS 256
#define EVENTS_MASK (EVENTS - 1)
static _Atomic uint64_t events[EVENTS];
static _Atomic int32_t event_count;

/* Gives the number of event types subscribed to after the change. */
int32_t cinder_net_event(uint64_t name, size_t len, int32_t on) {
    uint64_t h = hash(AT(name), len);
    spin();
    uint32_t start = (uint32_t)(h & EVENTS_MASK);
    int32_t found = -1;
    int32_t free_at = -1;
    for (uint32_t p = 0; p < EVENTS; p++) {
        uint32_t idx = (start + p) & EVENTS_MASK;
        uint64_t v = atomic_load_explicit(&events[idx], memory_order_relaxed);
        if (v == h) {
            found = (int32_t)idx;
            break;
        }
        if (v == 0) {
            free_at = (int32_t)idx;
            break;
        }
    }
    if (on && found < 0 && free_at >= 0) {
        atomic_store_explicit(&events[free_at], h, memory_order_release);
        atomic_fetch_add_explicit(&event_count, 1, memory_order_release);
    } else if (!on && found >= 0) {
        /* Compact probe cluster via backward shift deletion (Knuth Algorithm R)
         * so lock-free readers never see a false hole. */
        uint32_t hole = (uint32_t)found;
        for (uint32_t step = 1; step < EVENTS; step++) {
            uint32_t cur = (hole + step) & EVENTS_MASK;
            uint64_t v = atomic_load_explicit(&events[cur], memory_order_relaxed);
            if (v == 0) break;
            uint32_t ideal = (uint32_t)(v & EVENTS_MASK);
            if (((cur - ideal) & EVENTS_MASK) >= ((cur - hole) & EVENTS_MASK)) {
                atomic_store_explicit(&events[hole], v, memory_order_release);
                hole = cur;
                step = 0;
            }
        }
        atomic_store_explicit(&events[hole], 0, memory_order_release);
        atomic_fetch_sub_explicit(&event_count, 1, memory_order_release);
    }
    int32_t n = atomic_load_explicit(&event_count, memory_order_relaxed);
    unspin();
    return n;
}

/* Whether the event type at `name` (Phoenix's own bytes) has subscribers. */
int32_t cinder_net_event_wanted(uint64_t name, size_t len) {
    if (atomic_load_explicit(&event_count, memory_order_acquire) == 0) return 0;
    uint64_t h = hash(AT(name), len);
    uint32_t start = (uint32_t)(h & EVENTS_MASK);
    for (uint32_t p = 0; p < EVENTS; p++) {
        uint64_t v = atomic_load_explicit(&events[(start + p) & EVENTS_MASK], memory_order_acquire);
        if (v == h) return 1;
        if (v == 0) return 0;
    }
    return 0;
}

/* A reader-writer lock per slot around the address of some Calx state:
 * 0 the session, 1 the state cache. Same scheme as the bus's. */
#define SLOTS 4
static _Atomic int64_t locks[SLOTS];
static uint64_t states[SLOTS];

uint64_t cinder_net_read(int32_t slot) {
    for (;;) {
        int64_t n = atomic_load_explicit(&locks[slot], memory_order_relaxed);
        if (n >= 0 && atomic_compare_exchange_weak_explicit(&locks[slot], &n, n + 1, memory_order_acquire, memory_order_relaxed))
            return states[slot];
        relax();
    }
}

void cinder_net_unread(int32_t slot) { atomic_fetch_sub_explicit(&locks[slot], 1, memory_order_release); }

/* Layout must never wait on a history page being ingested. */
uint64_t cinder_net_try_read(int32_t slot) {
    int64_t n = atomic_load_explicit(&locks[slot], memory_order_relaxed);
    if (n < 0 || !atomic_compare_exchange_strong_explicit(&locks[slot], &n, n + 1, memory_order_acquire, memory_order_relaxed))
        return 0;
    uint64_t at = states[slot];
    if (!at) cinder_net_unread(slot);
    return at;
}

uint64_t cinder_net_write(int32_t slot) {
    for (;;) {
        int64_t n = 0;
        if (atomic_compare_exchange_weak_explicit(&locks[slot], &n, -1, memory_order_acquire, memory_order_relaxed))
            return states[slot];
        relax();
    }
}

void cinder_net_unwrite(int32_t slot, uint64_t next) {
    states[slot] = next;
    atomic_store_explicit(&locks[slot], 0, memory_order_release);
}

/* Each response future's URL, noted on its first poll and taken when it's
 * ready. Futures that never finish are overwritten in turn. Keys live in a
 * separate 2 KiB array so key scans never touch the 512 KiB URL buffer. */
#define NOTES 256
#define NOTE_MAX 2048
struct note {
    uint32_t len;
    uint32_t method;
    char url[NOTE_MAX];
};
static uint64_t note_keys[NOTES];
static struct note notes[NOTES];
static uint32_t next_note;

void cinder_net_note(uint64_t key, uint64_t url, size_t len, uint32_t method) {
    if (len > NOTE_MAX || key == 0) return;
    spin();
    uint32_t at = NOTES;
    for (uint32_t i = 0; i < NOTES; i++) {
        if (note_keys[i] == key) {
            at = i;
            break;
        }
    }
    if (at == NOTES) at = next_note++ % NOTES;
    note_keys[at] = key;
    notes[at].len = (uint32_t)len;
    notes[at].method = method;
    memcpy(notes[at].url, AT(url), len);
    unspin();
}

/* Copies the URL noted for `key` into `out` (NOTE_MAX bytes) and forgets
 * it. Gives `len | method << 32`, or -1 when there's none. */
int64_t cinder_net_take(uint64_t key, uint64_t out) {
    if (key == 0) return -1;
    int64_t n = -1;
    spin();
    for (uint32_t i = 0; i < NOTES; i++) {
        if (note_keys[i] == key) {
            memcpy((void *)(uintptr_t)out, notes[i].url, notes[i].len);
            n = (int64_t)notes[i].len | ((int64_t)notes[i].method << 32);
            note_keys[i] = 0;
            break;
        }
    }
    unspin();
    return n;
}

/* Whether a future has a note, without taking it. */
int32_t cinder_net_noted(uint64_t key) {
    if (key == 0) return 0;
    int32_t found = 0;
    spin();
    for (uint32_t i = 0; i < NOTES; i++) {
        if (note_keys[i] == key) {
            found = 1;
            break;
        }
    }
    unspin();
    return found;
}

/* The method each URL was last requested with, so a response can name it. */
#define METHODS 512
static _Atomic uint64_t method_keys[METHODS];
static _Atomic uint32_t method_values[METHODS];

void cinder_net_set_method(uint64_t url, size_t len, uint32_t method) {
    uint64_t h = hash(AT(url), len);
    uint32_t at = (uint32_t)(h % METHODS);
    atomic_store_explicit(&method_values[at], method, memory_order_relaxed);
    atomic_store_explicit(&method_keys[at], h, memory_order_release);
}

/* The method last set for `url`, or 255. */
uint32_t cinder_net_method(uint64_t url, size_t len) {
    uint64_t h = hash(AT(url), len);
    uint32_t at = (uint32_t)(h % METHODS);
    if (atomic_load_explicit(&method_keys[at], memory_order_acquire) != h) return 255;
    return atomic_load_explicit(&method_values[at], memory_order_relaxed);
}

/* The session's token. Kept here, apart from every Calx value, so no JSON a
 * plugin gets can be built from it by mistake. */
#define TOKEN_MAX 512
static char token[TOKEN_MAX];
static uint32_t token_len;

void cinder_net_set_token(uint64_t p, size_t n) {
    if (n == 0 || n > TOKEN_MAX) return;
    spin();
    memcpy(token, AT(p), n);
    token_len = (uint32_t)n;
    unspin();
}

/* Copies the token into `out` (TOKEN_MAX bytes) and gives its length. */
int64_t cinder_net_token(uint64_t out) {
    spin();
    uint32_t n = token_len;
    memcpy((void *)(uintptr_t)out, token, n);
    unspin();
    return n;
}

/* Where `needle` first occurs in the `n` bytes at `hay`, or -1. */
int64_t cinder_net_find(uint64_t hay, size_t n, uint64_t needle, size_t m) {
    const uint8_t *h = AT(hay), *w = AT(needle);
    if (m == 0 || m > n) return -1;
    const uint8_t *end = h + n - m + 1;
    for (const uint8_t *p = h; p < end; p++) {
        p = memchr(p, w[0], (size_t)(end - p));
        if (!p) return -1;
        if (memcmp(p, w, m) == 0) return p - h;
    }
    return -1;
}

/* A gateway payload Cinder hands Phoenix in place of its own: the two words
 * of a borrowed slice, a mark, then the bytes. Freed after the call. */
#define SWAP_MARK 0x63696e6465727377ull

uint64_t cinder_net_swap_new(uint64_t text, size_t len) {
    uint64_t *w = malloc(24 + len);
    if (!w) return 0;
    w[0] = (uint64_t)(uintptr_t)(w + 3);
    w[1] = len;
    w[2] = SWAP_MARK;
    memcpy(w + 3, AT(text), len);
    return (uint64_t)(uintptr_t)w;
}

/* Frees `p` if it's a payload from cinder_net_swap_new. */
int32_t cinder_net_swap_free(uint64_t p) {
    uint64_t *w = (uint64_t *)(uintptr_t)p;
    if (!w || w[0] != (uint64_t)(uintptr_t)(w + 3) || w[2] != SWAP_MARK) return 0;
    w[2] = 0;
    free(w);
    return 1;
}

/* Keeps a swapped payload alive for a while instead of freeing it when the
 * call returns: what Discord parsed from it may still point into it. The
 * oldest of the last SWAP_KEPT is freed to make room. */
#define SWAP_KEPT 8
static uint64_t kept[SWAP_KEPT];
static uint32_t next_kept;

void cinder_net_swap_keep(uint64_t p) {
    spin();
    uint64_t old = kept[next_kept % SWAP_KEPT];
    kept[next_kept % SWAP_KEPT] = p;
    next_kept++;
    unspin();
    if (old) cinder_net_swap_free(old);
}

/* Frees every kept payload. For tests. */
void cinder_net_swap_clear(void) {
    for (uint32_t i = 0; i < SWAP_KEPT; i++) {
        spin();
        uint64_t old = kept[i];
        kept[i] = 0;
        unspin();
        if (old) cinder_net_swap_free(old);
    }
}

/* Feeds waiting for the state cache's worker, so a stuck worker can't make
 * the queue grow without end. */
static _Atomic int64_t pending;

int64_t cinder_net_pending(int64_t delta) {
    return atomic_fetch_add_explicit(&pending, delta, memory_order_relaxed) + delta;
}

/* Time spent in each hook while measuring: calls and nanoseconds. */
#define TIMERS 16
static _Atomic uint64_t timer_calls[TIMERS];
static _Atomic uint64_t timer_ns[TIMERS];

void cinder_net_time(int32_t which, uint64_t ns) {
    if (which < 0 || which >= TIMERS) return;
    atomic_fetch_add_explicit(&timer_calls[which], 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&timer_ns[which], ns, memory_order_relaxed);
}

uint64_t cinder_net_timer(int32_t which, int32_t ns) {
    if (which < 0 || which >= TIMERS) return 0;
    return atomic_load_explicit(ns ? &timer_ns[which] : &timer_calls[which], memory_order_relaxed);
}

/* Calls into Phoenix: Rust's allocator shims take and give plain integers. */
uint64_t cinder_net_call2(uint64_t f, uint64_t a, uint64_t b) {
    return ((uint64_t (*)(uint64_t, uint64_t))(uintptr_t)f)(a, b);
}

uint64_t cinder_net_call3(uint64_t f, uint64_t a, uint64_t b, uint64_t c) {
    return ((uint64_t (*)(uint64_t, uint64_t, uint64_t))(uintptr_t)f)(a, b, c);
}

/* For unit tests, which have no Phoenix: an allocator with Rust's shims'
 * signatures, and a bytes shared vtable whose drop frees what Cinder's
 * Bytes hold the way bytes' release_shared does. */
static _Atomic int64_t fake_live;

static uint64_t fake_alloc(uint64_t size, uint64_t align) {
    (void)align;
    atomic_fetch_add(&fake_live, 1);
    return (uint64_t)(uintptr_t)malloc(size ? size : 1);
}

static void fake_dealloc(uint64_t ptr, uint64_t size, uint64_t align) {
    (void)size;
    (void)align;
    atomic_fetch_sub(&fake_live, 1);
    free((void *)(uintptr_t)ptr);
}

static void fake_drop(uint64_t *data, uint64_t ptr, uint64_t len) {
    (void)ptr;
    (void)len;
    uint64_t *shared = (uint64_t *)(uintptr_t)*data;
    if (--shared[2] == 0) {
        fake_dealloc(shared[0], shared[1], 1);
        fake_dealloc((uint64_t)(uintptr_t)shared, 24, 8);
    }
}

static void *fake_vtable[5] = {0, 0, 0, 0, (void *)fake_drop};

uint64_t cinder_net_fake_alloc(void) { return (uint64_t)(uintptr_t)fake_alloc; }
uint64_t cinder_net_fake_dealloc(void) { return (uint64_t)(uintptr_t)fake_dealloc; }
uint64_t cinder_net_fake_vtable(void) { return (uint64_t)(uintptr_t)fake_vtable; }
int64_t cinder_net_fake_live(void) { return atomic_load(&fake_live); }

static void holds_reset(void);

/* Forgets everything above and the holds below. For tests, which can share
 * a process. */
void cinder_net_reset(void) {
    atomic_store(&flags, 0);
    for (int32_t i = 0; i < EVENTS; i++) atomic_store(&events[i], 0);
    atomic_store(&event_count, 0);
    for (uint32_t i = 0; i < NOTES; i++) note_keys[i] = 0;
    for (uint32_t i = 0; i < METHODS; i++) atomic_store(&method_keys[i], 0);
    memset(token, 0, sizeof token);
    token_len = 0;
    for (int32_t i = 0; i < TIMERS; i++) {
        atomic_store(&timer_calls[i], 0);
        atomic_store(&timer_ns[i], 0);
    }
    cinder_net_swap_clear();
    atomic_store(&pending, 0);
    holds_reset();
}

/* Bytes' drop, through the vtable a Bytes holds: drop(&data, ptr, len). */
void cinder_net_bytes_drop(uint64_t bytes) {
    uint64_t *b = (uint64_t *)(uintptr_t)bytes;
    void **vtable = (void **)(uintptr_t)b[0];
    if (!vtable) return;
    ((void (*)(uint64_t *, uint64_t, uint64_t))vtable[4])(&b[3], b[1], b[2]);
}

/* Held requests (`messages.outgoing`, docs/plugins/network.md). A message
 * this client sends waits at the request seam's first poll while plugins
 * look at it on a Cinder thread: the seam answers Pending and keeps a clone
 * of the task's waker here. The thread stores the plugins' answer and wakes
 * the task, and the next poll takes the answer and sends the request.
 *
 * A Waker is (vtable, data). Its vtable is (clone, wake, wake_by_ref, drop),
 * each called with data, and clone gives the new (vtable, data) in rax:rdx.
 * That is Rust's own ABI on x86-64 Linux, which is where the seam is hooked;
 * elsewhere nothing is held. */
#define HOLDS 16
/* A hold nobody answered by then lets its request go unchanged. */
#define HOLD_WAIT_NS 30000000000ull
/* An answered hold whose request never polled again is freed after this. */
#define HOLD_STALE_NS 120000000000ull

enum { HOLD_FREE, HOLD_WAITING, HOLD_ANSWERED };

struct waker {
    uint64_t vtable, data;
};

struct hold {
    uint64_t key;    /* the request future's address */
    uint64_t check;  /* hash of the body it was held with */
    uint64_t ticket; /* what `cinder_net_hold_answer` finds it by */
    uint64_t since;
    struct waker waker;
    int32_t state;
    int32_t verdict; /* 0 keep, 1 replace, 2 drop */
    uint8_t *body;
    size_t len;
};

static struct hold holds[HOLDS];
static uint64_t next_ticket;
static atomic_flag hold_lock = ATOMIC_FLAG_INIT;

static void hold_spin(void) {
    while (atomic_flag_test_and_set_explicit(&hold_lock, memory_order_acquire)) relax();
}

static void hold_unspin(void) { atomic_flag_clear_explicit(&hold_lock, memory_order_release); }

static struct waker waker_clone(uint64_t cx) {
    struct waker none = {0, 0};
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
    /* Rust's `RawWakerVTable::clone` is `extern "Rust"`, which on Win64 takes
     * `data` in `rcx` and returns the 16-byte `RawWaker` pair in `rax:rdx`
     * (not via Win64 C's hidden `sret` pointer). */
    if (!cx) return none;
    const uint64_t *w = (const uint64_t *)(uintptr_t) * (const uint64_t *)(uintptr_t)cx;
    if (!w || !w[0]) return none;
    const uint64_t *vt = (const uint64_t *)(uintptr_t)w[0];
    uint64_t a = vt[0], b = 0, c = w[1];
    __asm__ volatile(
        "push %%rbx\n\t"
        "mov %%rsp, %%rbx\n\t"
        "and $-16, %%rsp\n\t"
        "sub $32, %%rsp\n\t"
        "call *%%rax\n\t"
        "mov %%rbx, %%rsp\n\t"
        "pop %%rbx\n\t"
        : "+a"(a), "=d"(b), "+c"(c)
        :
        : "r8", "r9", "r10", "r11", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "memory", "cc");
    struct waker out = {a, b};
    return out;
#elif defined(__x86_64__) || defined(__aarch64__) || defined(_M_X64) || defined(_M_ARM64)
    if (!cx) return none;
    const uint64_t *w = (const uint64_t *)(uintptr_t) * (const uint64_t *)(uintptr_t)cx;
    if (!w || !w[0]) return none;
    const uint64_t *vt = (const uint64_t *)(uintptr_t)w[0];
    return ((struct waker (*)(uint64_t))(uintptr_t)vt[0])(w[1]);
#else
    (void)cx;
    return none;
#endif
}

/* Calls the waker's wake (1) or drop (3), either of which uses it up. */
static void waker_end(struct waker w, int32_t which) {
    if (!w.vtable) return;
    const uint64_t *vt = (const uint64_t *)(uintptr_t)w.vtable;
    ((void (*)(uint64_t))(uintptr_t)vt[which])(w.data);
}

static void hold_free(struct hold *h, struct waker *drop) {
    *drop = h->waker;
    free(h->body);
    memset(h, 0, sizeof *h);
}

/* Where the request future `key` is, holding a body that hashes to `check`:
 * HOLD_FREE when it isn't held, HOLD_WAITING while plugins look at it (its
 * waker is then the one `cx` has), or HOLD_ANSWERED. A hold of an earlier
 * request at the same address, or one that waited too long, is let go. */
int32_t cinder_net_hold_state(uint64_t key, uint64_t body, size_t len, uint64_t cx, uint64_t now) {
    uint64_t check = hash(AT(body), len);
    int32_t out = HOLD_FREE;
    struct waker old = {0, 0};
    struct waker fresh = waker_clone(cx);
    hold_spin();
    for (int32_t i = 0; i < HOLDS; i++) {
        struct hold *h = &holds[i];
        if (h->key != key || h->state == HOLD_FREE) continue;
        if (h->check != check) {
            hold_free(h, &old);
            break;
        }
        if (h->state == HOLD_WAITING && now - h->since > HOLD_WAIT_NS) {
            h->state = HOLD_ANSWERED;
            h->verdict = 0;
        }
        out = h->state;
        if (out == HOLD_WAITING) {
            old = h->waker;
            h->waker = fresh;
            fresh.vtable = 0;
        }
        break;
    }
    hold_unspin();
    waker_end(old, 3);
    waker_end(fresh, 3);
    return out;
}

/* Holds the request future `key`: gives the hold's ticket for
 * `cinder_net_hold_answer`, or 0 when it can't be held (all holds taken,
 * or no waker), and then the request goes unchanged. */
uint64_t cinder_net_hold_start(uint64_t key, uint64_t body, size_t len, uint64_t cx, uint64_t now) {
    struct waker w = waker_clone(cx);
    if (!w.vtable) return 0;
    struct waker old = {0, 0};
    uint64_t ticket = 0;
    hold_spin();
    for (int32_t i = 0; i < HOLDS && !ticket; i++) {
        struct hold *h = &holds[i];
        if (h->state == HOLD_ANSWERED && now - h->since > HOLD_STALE_NS) hold_free(h, &old);
        if (h->state == HOLD_FREE) {
            h->key = key;
            h->check = hash(AT(body), len);
            h->ticket = ticket = ++next_ticket;
            h->since = now;
            h->waker = w;
            h->state = HOLD_WAITING;
        }
    }
    hold_unspin();
    waker_end(old, 3);
    if (!ticket) waker_end(w, 3);
    return ticket;
}

/* The plugins' answer for hold `ticket`: `verdict` 0 to send the request as
 * it was, 1 to send `body` (`len` bytes) in its place, 2 to cancel it.
 * Wakes the request's task. Gives 0, or -1 when the hold is gone. */
int32_t cinder_net_hold_answer(uint64_t ticket, int32_t verdict, uint64_t body, size_t len) {
    uint8_t *copy = NULL;
    if (verdict == 1) {
        copy = malloc(len ? len : 1);
        if (!copy) verdict = 0;
        else memcpy(copy, AT(body), len);
    }
    struct waker w = {0, 0};
    int32_t out = -1;
    hold_spin();
    for (int32_t i = 0; i < HOLDS && ticket; i++) {
        struct hold *h = &holds[i];
        if (h->ticket != ticket || h->state != HOLD_WAITING) continue;
        h->state = HOLD_ANSWERED;
        h->verdict = verdict;
        h->body = copy;
        h->len = copy ? len : 0;
        copy = NULL;
        w = h->waker;
        h->waker.vtable = 0;
        out = 0;
        break;
    }
    hold_unspin();
    free(copy);
    waker_end(w, 1);
    return out;
}

/* The answer of the request future `key`'s hold: the verdict << 32 | the
 * body's length. -1 when it has none. */
int64_t cinder_net_hold_answered(uint64_t key) {
    int64_t out = -1;
    hold_spin();
    for (int32_t i = 0; i < HOLDS; i++) {
        struct hold *h = &holds[i];
        if (h->key == key && h->state == HOLD_ANSWERED) {
            out = ((int64_t)h->verdict << 32) | (int64_t)h->len;
            break;
        }
    }
    hold_unspin();
    return out;
}

/* Copies the answered body of `key`'s hold to `out` (`cinder_net_hold_answered`
 * gave its length) and lets the hold go. */
void cinder_net_hold_take(uint64_t key, uint64_t out) {
    struct waker old = {0, 0};
    hold_spin();
    for (int32_t i = 0; i < HOLDS; i++) {
        struct hold *h = &holds[i];
        if (h->key == key && h->state == HOLD_ANSWERED) {
            if (out && h->body) memcpy((void *)(uintptr_t)out, h->body, h->len);
            hold_free(h, &old);
            break;
        }
    }
    hold_unspin();
    waker_end(old, 3);
}

/* Lets every hold go without waking anyone. For tests. */
static void holds_reset(void) {
    for (int32_t i = 0; i < HOLDS; i++) {
        struct waker old = {0, 0};
        hold_spin();
        if (holds[i].state != HOLD_FREE) hold_free(&holds[i], &old);
        hold_unspin();
        waker_end(old, 3);
    }
}

/* Holds that are waiting or answered. For tests. */
int32_t cinder_net_holds(void) {
    int32_t n = 0;
    hold_spin();
    for (int32_t i = 0; i < HOLDS; i++) n += holds[i].state != HOLD_FREE;
    hold_unspin();
    return n;
}

/* For unit tests: a waker that counts its clones, wakes and drops. */
static _Atomic int64_t fake_wakes, fake_wakers;

#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
static void fake_waker_clone(void);
#else
static struct waker fake_waker_clone(uint64_t data);
#endif
static void fake_waker_wake(uint64_t data) {
    (void)data;
    atomic_fetch_add(&fake_wakes, 1);
    atomic_fetch_sub(&fake_wakers, 1);
}
static void fake_waker_by_ref(uint64_t data) {
    (void)data;
    atomic_fetch_add(&fake_wakes, 1);
}
static void fake_waker_drop(uint64_t data) {
    (void)data;
    atomic_fetch_sub(&fake_wakers, 1);
}
static void *fake_waker_vtable[4] = {(void *)fake_waker_clone, (void *)fake_waker_wake, (void *)fake_waker_by_ref,
                                     (void *)fake_waker_drop};
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
static void fake_waker_count_inc(void) { atomic_fetch_add(&fake_wakers, 1); }
static __attribute__((naked)) void fake_waker_clone(void) {
    __asm__ volatile(
        "push %%rbx\n\t"
        "sub $32, %%rsp\n\t"
        "mov %%rcx, %%rbx\n\t"
        "call %P0\n\t"
        "lea %P1(%%rip), %%rax\n\t"
        "mov %%rbx, %%rdx\n\t"
        "add $32, %%rsp\n\t"
        "pop %%rbx\n\t"
        "ret\n\t"
        :
        : "i"(fake_waker_count_inc), "i"(fake_waker_vtable));
}
#else
static struct waker fake_waker_clone(uint64_t data) {
    atomic_fetch_add(&fake_wakers, 1);
    struct waker w = {(uint64_t)(uintptr_t)fake_waker_vtable, data};
    return w;
}
#endif
static uint64_t fake_waker[2] = {0, 7};
static uint64_t fake_context[1];

/* A Context whose waker is the fake one. */
uint64_t cinder_net_fake_context(void) {
    fake_waker[0] = (uint64_t)(uintptr_t)fake_waker_vtable;
    fake_context[0] = (uint64_t)(uintptr_t)fake_waker;
    return (uint64_t)(uintptr_t)fake_context;
}

/* The fake waker's wakes (0) or its clones still alive (1). */
int64_t cinder_net_fake_wakes(int32_t which) { return atomic_load(which ? &fake_wakers : &fake_wakes); }
