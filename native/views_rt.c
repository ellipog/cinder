/* The parts of Cinder's views hooks that Calx can't do itself: one global
 * word for bus callbacks, which get no state pointer; a lock around the
 * hook manager; a change counter the main thread polls; and memory for
 * stubs. Swapping slots in Phoenix's read-only GOT and vtables goes through
 * libcinder's one patch helper (native/native_plugins_rt.c). */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#endif
#endif

static _Atomic uint64_t views_state;
static _Atomic uint64_t views_version;

#ifdef _WIN32
static INIT_ONCE views_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION views_mutex;
static BOOL CALLBACK init_views_mutex(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&views_mutex);
    return TRUE;
}
void cinder_views_lock(void) {
    InitOnceExecuteOnce(&views_once, init_views_mutex, NULL, NULL);
    EnterCriticalSection(&views_mutex);
}
void cinder_views_unlock(void) { LeaveCriticalSection(&views_mutex); }
#else
static pthread_mutex_t views_mutex = PTHREAD_MUTEX_INITIALIZER;
void cinder_views_lock(void) { pthread_mutex_lock(&views_mutex); }
void cinder_views_unlock(void) { pthread_mutex_unlock(&views_mutex); }
#endif

void cinder_views_set(uint64_t addr) { atomic_store_explicit(&views_state, addr, memory_order_seq_cst); }
uint64_t cinder_views_get(void) { return atomic_load_explicit(&views_state, memory_order_seq_cst); }

/* Bumped after each change is queued for the main thread, which drains the
 * queue only when the count moved: one load per hook call otherwise. */
void cinder_views_bump(void) { atomic_fetch_add_explicit(&views_version, 1, memory_order_seq_cst); }
uint64_t cinder_views_version(void) { return atomic_load_explicit(&views_version, memory_order_acquire); }

void *cinder_views_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }

/* preload.c's cinder_ptr wins in libcinder; this weak copy lets the
   views module's tests link without it. */
#ifndef _WIN32
__attribute__((weak))
void *cinder_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }
#endif

uint64_t cinder_views_load(uint64_t addr) {
    return __atomic_load_n((const uint64_t *)(uintptr_t)addr, __ATOMIC_ACQUIRE);
}

/* Fresh read-write memory for stubs, and making it executable once they're
 * written. Stubs are never freed: a thread may still be inside one. */
uint64_t cinder_views_code(uint64_t size) {
#ifdef _WIN32
    void *p = VirtualAlloc(NULL, (SIZE_T)size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    return p ? (uint64_t)(uintptr_t)p : 0;
#else
    void *p = mmap(0, (size_t)size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? 0 : (uint64_t)(uintptr_t)p;
#endif
}

#ifdef _WIN32
typedef struct {
    uintptr_t Offset;
    uintptr_t Flags;
} cinder_cfg_target_t;

typedef BOOL(WINAPI *cinder_set_cfg_fn)(HANDLE, PVOID, SIZE_T, ULONG, cinder_cfg_target_t *);

static void cinder_views_cfg_allow(uint64_t addr, uint64_t size) {
    HMODULE kb = GetModuleHandleA("kernelbase.dll");
    if (!kb) return;
    cinder_set_cfg_fn fn = (cinder_set_cfg_fn)(void *)GetProcAddress(kb, "SetProcessValidCallTargets");
    if (!fn) return;
    size_t count = (size_t)(size / 16);
    if (count == 0) return;
    cinder_cfg_target_t *info = (cinder_cfg_target_t *)HeapAlloc(GetProcessHeap(), 0, count * sizeof(*info));
    if (!info) return;
    for (size_t i = 0; i < count; i++) {
        info[i].Offset = i * 16;
        info[i].Flags = 1; /* CFG_CALL_TARGET_VALID */
    }
    fn(GetCurrentProcess(), (void *)(uintptr_t)addr, (SIZE_T)size, (ULONG)count, info);
    HeapFree(GetProcessHeap(), 0, info);
}
#endif

int cinder_views_seal(uint64_t addr, uint64_t size) {
#ifdef _WIN32
    DWORD old = 0;
    if (!VirtualProtect((void *)(uintptr_t)addr, (SIZE_T)size, PAGE_EXECUTE_READ, &old)) return -1;
    FlushInstructionCache(GetCurrentProcess(), (void *)(uintptr_t)addr, (SIZE_T)size);
    cinder_views_cfg_allow(addr, size);
    return 0;
#else
    if (mprotect((void *)(uintptr_t)addr, (size_t)size, PROT_READ | PROT_EXEC) != 0) return -1;
#ifdef __APPLE__
    sys_icache_invalidate((void *)(uintptr_t)addr, (size_t)size);
#elif defined(__aarch64__)
    __builtin___clear_cache((char *)(uintptr_t)addr, (char *)(uintptr_t)(addr + size));
#endif
    return 0;
#endif
}

uint64_t cinder_views_now_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)((now.QuadPart / freq.QuadPart) * 1000000000ll + ((now.QuadPart % freq.QuadPart) * 1000000000ll) / freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}
