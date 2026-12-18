/* The app area's shared state (native/app.calx). Hooks run on Discord's main
 * thread and capabilities on plugin threads, and Calx has no globals yet, so
 * the address of the area's Calx state sits here behind a spin lock. Nothing
 * holds the lock while it calls Discord or the bus, so it is never held
 * long. Plain C11 atomics, so it builds the same on every system. */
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
static _Atomic uint64_t cached_closure;
static atomic_flag busy = ATOMIC_FLAG_INIT;

void cinder_app_set(uint64_t at) {
    if (at == 0) atomic_store_explicit(&cached_closure, 0, memory_order_relaxed);
    atomic_store_explicit(&state, at, memory_order_release);
}

uint64_t cinder_app_closure(void) { return atomic_load_explicit(&cached_closure, memory_order_relaxed); }

void cinder_app_set_closure(uint64_t cl) { atomic_store_explicit(&cached_closure, cl, memory_order_relaxed); }

/* Takes the lock and gives the state's address, or 0 (and no lock) when the
 * area hasn't started. */
uint64_t cinder_app_lock(void) {
    if (atomic_load_explicit(&state, memory_order_acquire) == 0) {
        return 0;
    }
    while (atomic_flag_test_and_set_explicit(&busy, memory_order_acquire)) {
        relax();
    }
    /* Reset while this waited: no state, so no lock either. */
    uint64_t at = atomic_load_explicit(&state, memory_order_relaxed);
    if (at == 0) {
        atomic_flag_clear_explicit(&busy, memory_order_release);
    }
    return at;
}

void cinder_app_unlock(void) { atomic_flag_clear_explicit(&busy, memory_order_release); }

/* An address as a pointer, which Calx can't make without libcinder's
 * preload.c, which tests don't link. */
void *cinder_app_ptr(uint64_t at) { return (void *)(uintptr_t)at; }
