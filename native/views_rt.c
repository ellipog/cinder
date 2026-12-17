/* The parts of Cinder's views hooks that Calx can't do itself: one global
 * word for bus callbacks, which get no state pointer; a lock around the
 * hook manager; a change counter the main thread polls; and memory for
 * stubs. Swapping slots in Phoenix's read-only GOT and vtables goes through
 * libcinder's one patch helper (native/native_plugins_rt.c).
 *
 * Built into libcinder.so (Linux). */
#define _GNU_SOURCE
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>

static volatile unsigned long views_state;
static volatile unsigned long views_version;
static pthread_mutex_t views_mutex = PTHREAD_MUTEX_INITIALIZER;

void cinder_views_set(unsigned long addr) { __atomic_store_n(&views_state, addr, __ATOMIC_SEQ_CST); }
unsigned long cinder_views_get(void) { return __atomic_load_n(&views_state, __ATOMIC_SEQ_CST); }

void cinder_views_lock(void) { pthread_mutex_lock(&views_mutex); }
void cinder_views_unlock(void) { pthread_mutex_unlock(&views_mutex); }

/* Bumped after each change is queued for the main thread, which drains the
 * queue only when the count moved: one load per hook call otherwise. */
void cinder_views_bump(void) { __atomic_add_fetch(&views_version, 1, __ATOMIC_SEQ_CST); }
unsigned long cinder_views_version(void) { return __atomic_load_n(&views_version, __ATOMIC_ACQUIRE); }

void *cinder_views_ptr(unsigned long addr) { return (void *)addr; }

/* preload.c's cinder_ptr wins in libcinder.so; this weak copy lets the
   views module's tests link without it. */
__attribute__((weak)) void *cinder_ptr(unsigned long addr) { return (void *)addr; }

unsigned long cinder_views_load(unsigned long addr) {
    return __atomic_load_n((unsigned long *)addr, __ATOMIC_ACQUIRE);
}

/* Fresh read-write memory for stubs, and making it executable once they're
 * written. Stubs are never freed: a thread may still be inside one. */
unsigned long cinder_views_code(unsigned long size) {
    void *p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? 0 : (unsigned long)p;
}

int cinder_views_seal(unsigned long addr, unsigned long size) {
    return mprotect((void *)addr, size, PROT_READ | PROT_EXEC);
}

unsigned long cinder_views_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long)ts.tv_sec * 1000000000ul + (unsigned long)ts.tv_nsec;
}
