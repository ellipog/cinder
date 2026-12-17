// What native/theme.calx needs that today's Calx has no way to say: one
// process-wide pointer to the theme state, a lock around it, and atomic
// swap and add for the records font hooks read without the lock.

#include <stdatomic.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
static void relax(void) { SwitchToThread(); }
#else
#include <sched.h>
static void relax(void) { sched_yield(); }
#endif

static _Atomic uint64_t theme_state;
static atomic_flag theme_busy = ATOMIC_FLAG_INIT;

/* An address as a pointer, which Calx can't make. libcinder's cinder_ptr
 * is in preload.c, which tests don't link. */
void *cinder_theme_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }

/* discord.calx and dispatch.calx, which theme.calx imports, call that
 * cinder_ptr. This weak one lets tests link; in libcinder.so preload.c's
 * wins. */
#ifndef _WIN32
__attribute__((weak)) void *cinder_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }
#endif

void cinder_theme_set_state(uint64_t addr) { atomic_store(&theme_state, addr); }

uint64_t cinder_theme_state(void) { return atomic_load(&theme_state); }

void cinder_theme_lock(void) {
    while (atomic_flag_test_and_set_explicit(&theme_busy, memory_order_acquire)) {
        relax();
    }
}

void cinder_theme_unlock(void) { atomic_flag_clear_explicit(&theme_busy, memory_order_release); }

uint64_t cinder_theme_swap(uint64_t addr, uint64_t value) {
    return atomic_exchange((_Atomic uint64_t *)(uintptr_t)addr, value);
}

uint64_t cinder_theme_add(uint64_t addr, uint64_t value) {
    return atomic_fetch_add((_Atomic uint64_t *)(uintptr_t)addr, value);
}
