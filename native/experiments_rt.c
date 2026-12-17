/* Where the experiments page keeps its state, and Phoenix's client.
 * Calx has no global variables yet (std.memory.Global isn't in the
 * installed nightly). The state is reached from Phoenix's main thread,
 * from a hook and from plugin worker threads, so its address lives here
 * behind a spin lock, as native/ui_core.c keeps the plugin UI's.
 *
 * The holder owns the state between take and give. The main thread only
 * ever tries, so a frame never waits on a worker. Plain C11 atomics, so it
 * builds the same on Linux, macOS and Windows. */
#include <stdatomic.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
static void relax(void) { SwitchToThread(); }
#else
#include <sched.h>
static void relax(void) { sched_yield(); }
#endif

static _Atomic uint64_t state;
static atomic_flag held = ATOMIC_FLAG_INIT;
static _Atomic uint64_t client;

/* The state's address, holding it, or 0 when there is none yet. Waits
 * while another thread holds it. */
uint64_t cinder_experiments_take(void) {
    while (atomic_flag_test_and_set_explicit(&held, memory_order_acquire)) relax();
    uint64_t at = atomic_load_explicit(&state, memory_order_relaxed);
    if (at == 0) atomic_flag_clear_explicit(&held, memory_order_release);
    return at;
}

/* As cinder_experiments_take, but gives 0 at once when another thread
 * holds it. */
uint64_t cinder_experiments_try_take(void) {
    if (atomic_flag_test_and_set_explicit(&held, memory_order_acquire)) return 0;
    uint64_t at = atomic_load_explicit(&state, memory_order_relaxed);
    if (at == 0) atomic_flag_clear_explicit(&held, memory_order_release);
    return at;
}

/* Whether there is a state at all: false when experiments didn't start. */
int cinder_experiments_started(void) {
    return atomic_load_explicit(&state, memory_order_relaxed) != 0;
}

/* Puts the state back at `at` and lets the next holder in. Also sets it
 * the first time, before anyone takes it. */
void cinder_experiments_give(uint64_t at) {
    atomic_store_explicit(&state, at, memory_order_relaxed);
    atomic_flag_clear_explicit(&held, memory_order_release);
}

/* Phoenix handed its client to a hooked function: `inner` is the client's
 * `Arc` pointer, its strong count first. A new one gets one more strong
 * count, as Arc::clone does, so it is never freed under Cinder. One that
 * is replaced keeps that count: one client at most per login. */
void cinder_experiments_take_client(uint64_t inner) {
    if (inner == 0 || (inner & 7) != 0 || atomic_load(&client) == inner) return;
    atomic_fetch_add_explicit((_Atomic uint64_t *)(uintptr_t)inner, 1, memory_order_relaxed);
    atomic_store(&client, inner);
}

/* The client as Phoenix's ops take it, a `&Arc<Inner>`: the address of a
 * word holding the pointer. 0 before Phoenix handed one over. */
uint64_t cinder_experiments_client(void) {
    return atomic_load(&client) == 0 ? 0 : (uint64_t)(uintptr_t)&client;
}

/* An address as a pointer, which Calx can't make by itself; here so the
 * module's tests link without libcinder.so's preload.c. */
void *cinder_experiments_ptr(uint64_t at) { return (void *)(uintptr_t)at; }
