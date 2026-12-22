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

/* Calls a Rust method that writes its result to `out`: its first argument on
 * x86-64, and x8 on ARM64. */
void cinder_theme_into(uint64_t f, uint64_t out, uint64_t a, uint64_t b) {
#if defined(__aarch64__)
    register uint64_t x8 __asm__("x8") = out;
    register uint64_t x0 __asm__("x0") = a;
    register uint64_t x1 __asm__("x1") = b;
    register uint64_t x16 __asm__("x16") = f;
    __asm__ volatile("blr x16"
                     : "+r"(x0), "+r"(x1), "+r"(x8), "+r"(x16)
                     :
                     : "x2", "x3", "x4", "x5", "x6", "x7", "x9", "x10", "x11", "x12", "x13", "x14",
                       "x15", "x17", "x30", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16",
                       "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27",
                       "v28", "v29", "v30", "v31", "memory", "cc");
#else
    ((uint64_t(*)(uint64_t, uint64_t, uint64_t))(uintptr_t)f)(out, a, b);
#endif
}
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
