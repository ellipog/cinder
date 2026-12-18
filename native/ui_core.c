/* Where the plugin UI keeps its state. Calx has no global variables yet
 * (std.memory.Global isn't in the installed nightly), and the state is
 * reached from Phoenix's main thread, from click handlers, from other
 * areas' hooks and from plugin worker threads, so its address lives here
 * behind a spin lock.
 *
 * The holder owns the state between take and give: take hands out the
 * address and marks it taken, give puts it back. The main thread only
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

/* The state's address, holding it, or 0 when there is none yet. Waits
 * while another thread holds it. */
uint64_t cinder_ui_take(void) {
    while (atomic_flag_test_and_set_explicit(&held, memory_order_acquire)) relax();
    uint64_t at = atomic_load_explicit(&state, memory_order_relaxed);
    if (at == 0) atomic_flag_clear_explicit(&held, memory_order_release);
    return at;
}

/* As cinder_ui_take, but gives 0 at once when another thread holds it. */
uint64_t cinder_ui_try_take(void) {
    if (atomic_flag_test_and_set_explicit(&held, memory_order_acquire)) return 0;
    uint64_t at = atomic_load_explicit(&state, memory_order_relaxed);
    if (at == 0) atomic_flag_clear_explicit(&held, memory_order_release);
    return at;
}

/* Puts the state back at `at` and lets the next holder in. */
void cinder_ui_give(uint64_t at) {
    atomic_store_explicit(&state, at, memory_order_relaxed);
    atomic_flag_clear_explicit(&held, memory_order_release);
}

/* Sets the state the first time, before anyone takes it. */
void cinder_ui_start(uint64_t at) {
    while (atomic_flag_test_and_set_explicit(&held, memory_order_acquire)) relax();
    atomic_store_explicit(&state, at, memory_order_relaxed);
    atomic_flag_clear_explicit(&held, memory_order_release);
}

/* Yields the current thread between short lock retries. */
void cinder_ui_relax(void) { relax(); }
