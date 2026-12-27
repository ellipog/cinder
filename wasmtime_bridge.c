#ifdef CINDER_WASMTIME_DLOPEN
#define _GNU_SOURCE /* dladdr */
#endif
#include <string.h>
#include <wasmtime.h>

// Keep Wasmtime's structs and tagged unions on the C side of the ABI.
//
// Built two ways:
// - plain, linked against libwasmtime, for the plugin worker (runner.calx):
//   ABI 1 and 2 calls, a fresh instance for each;
// - with CINDER_WASMTIME_DLOPEN, for the plugin host inside Discord
//   (native/host_wasm.calx): long-lived ABI 3 instances, with Wasmtime
//   opened only once a WebAssembly plugin is on.
//
// Status codes shared by every entry point:
// 0 ok, 1 invalid module, 2 cannot instantiate (imports or limits),
// 3 missing export or wrong signature, 4 out of fuel, 5 trap,
// 6 cannot configure Wasmtime, 7 the export reported failure,
// 8 text out of bounds or too long, 9 no exported memory,
// 10 past its deadline, 11 a host import refused the call,
// 12 Wasmtime isn't open.

#ifndef CINDER_WASMTIME_DLOPEN

typedef int32_t (*cinder_call)(wasmtime_context_t *ctx, wasmtime_instance_t *instance, void *data);

static int32_t trap_status(wasm_trap_t *trap) {
    wasmtime_trap_code_t code;
    bool exhausted = wasmtime_trap_code(trap, &code) && code == WASMTIME_TRAP_CODE_OUT_OF_FUEL;
    wasm_trap_delete(trap);
    return exhausted ? 4 : 5;
}

// Calls the function export `name` with `args`, expecting one result of `kind`.
static int32_t call_export(wasmtime_context_t *ctx, wasmtime_instance_t *instance,
                           const char *name, size_t name_len, const wasmtime_val_t *args,
                           size_t nargs, wasmtime_valkind_t kind, wasmtime_val_t *result) {
    wasmtime_extern_t item;
    if (!wasmtime_instance_export_get(ctx, instance, name, name_len, &item))
        return 3;
    if (item.kind != WASMTIME_EXTERN_FUNC) {
        wasmtime_extern_delete(&item);
        return 3;
    }
    wasm_trap_t *trap = NULL;
    wasmtime_error_t *error = wasmtime_func_call(ctx, &item.of.func, args, nargs, result, 1, &trap);
    wasmtime_extern_delete(&item);
    if (error) {
        wasmtime_error_delete(error);
        return 3;
    }
    if (trap)
        return trap_status(trap);
    bool valid = result->kind == kind;
    if (!valid)
        wasmtime_val_unroot(result);
    return valid ? 0 : 3;
}

// Compiles and instantiates the module in a fresh store, then runs `call`.
static int32_t run(const uint8_t *bytes, size_t len, int64_t memory_bytes, uint64_t fuel,
                   cinder_call call, void *data) {
    wasm_config_t *config = wasm_config_new();
    wasmtime_config_consume_fuel_set(config, true);
    wasmtime_config_wasm_threads_set(config, false);
    wasmtime_config_wasm_gc_set(config, false);
    // Avoid a multi-gigabyte virtual mapping in the bounded worker.
    wasmtime_config_memory_reservation_set(config, memory_bytes);
    wasmtime_config_memory_reservation_for_growth_set(config, 0);
    wasmtime_config_parallel_compilation_set(config, false);
    wasm_engine_t *engine = wasm_engine_new_with_config(config);
    if (!engine)
        return 6;

    wasmtime_module_t *module;
    wasmtime_error_t *error = wasmtime_module_new(engine, bytes, len, &module);
    if (error) {
        wasmtime_error_delete(error);
        wasm_engine_delete(engine);
        return 1;
    }

    wasmtime_store_t *store = wasmtime_store_new(engine, NULL, NULL);
    wasmtime_context_t *ctx = wasmtime_store_context(store);
    // The start function and exported function share one budget.
    wasmtime_store_limiter(store, memory_bytes, 4096, 1, 1, 1);
    error = wasmtime_context_set_fuel(ctx, fuel);
    int32_t status = 6;
    if (error) {
        wasmtime_error_delete(error);
    } else {
        wasmtime_instance_t instance;
        wasm_trap_t *trap = NULL;
        error = wasmtime_instance_new(ctx, module, NULL, 0, &instance, &trap);
        if (error) {
            wasmtime_error_delete(error);
            status = 2;
        } else if (trap) {
            status = trap_status(trap);
        } else {
            status = call(ctx, &instance, data);
        }
    }
    wasmtime_store_delete(store);
    wasmtime_module_delete(module);
    wasm_engine_delete(engine);
    return status;
}

struct accent {
    int32_t appearance;
    int32_t *color;
};

static int32_t call_accent(wasmtime_context_t *ctx, wasmtime_instance_t *instance, void *data) {
    struct accent *job = data;
    const char name[] = "cinder_v1_accent";
    wasmtime_val_t arg = {.kind = WASMTIME_I32, .of.i32 = job->appearance};
    wasmtime_val_t result;
    int32_t status = call_export(ctx, instance, name, sizeof(name) - 1, &arg, 1, WASMTIME_I32, &result);
    if (status == 0) {
        *job->color = result.of.i32;
        wasmtime_val_unroot(&result);
    }
    return status;
}

int32_t cinder_wasm(const uint8_t *bytes, size_t len, int64_t memory_bytes,
                    uint64_t fuel, int32_t appearance, int32_t *color) {
    struct accent job = {.appearance = appearance, .color = color};
    return run(bytes, len, memory_bytes, fuel, call_accent, &job);
}

struct text {
    const char *name;
    size_t name_len;
    int64_t id;
    int64_t extra;
    uint8_t *out;
    size_t out_cap;
    size_t *out_len;
};

// ABI 2: the export returns (address << 32) | length of UTF-8 text in its
// memory, or a negative number on failure.
static int32_t call_text(wasmtime_context_t *ctx, wasmtime_instance_t *instance, void *data) {
    struct text *job = data;
    wasmtime_val_t args[2] = {
        {.kind = WASMTIME_I64, .of.i64 = job->id},
        {.kind = WASMTIME_I64, .of.i64 = job->extra},
    };
    wasmtime_val_t result;
    int32_t status = call_export(ctx, instance, job->name, job->name_len, args, 2, WASMTIME_I64, &result);
    if (status != 0)
        return status;
    int64_t packed = result.of.i64;
    wasmtime_val_unroot(&result);
    if (packed < 0)
        return 7;
    uint64_t at = (uint64_t)packed >> 32;
    uint64_t n = (uint64_t)packed & 0xffffffffu;
    if (n > job->out_cap)
        return 8;

    const char name[] = "memory";
    wasmtime_extern_t item;
    if (!wasmtime_instance_export_get(ctx, instance, name, sizeof(name) - 1, &item))
        return 9;
    if (item.kind != WASMTIME_EXTERN_MEMORY) {
        wasmtime_extern_delete(&item);
        return 9;
    }
    const uint8_t *memory = wasmtime_memory_data(ctx, &item.of.memory);
    uint64_t size = wasmtime_memory_data_size(ctx, &item.of.memory);
    wasmtime_extern_delete(&item);
    if (at > size || n > size - at)
        return 8;
    if (n > 0)
        memcpy(job->out, memory + at, n);
    *job->out_len = n;
    return 0;
}

int32_t cinder_wasm_text(const uint8_t *bytes, size_t len, int64_t memory_bytes, uint64_t fuel,
                         const char *name, size_t name_len, int64_t id, int64_t extra,
                         uint8_t *out, size_t out_cap, size_t *out_len) {
    struct text job = {
        .name = name,
        .name_len = name_len,
        .id = id,
        .extra = extra,
        .out = out,
        .out_cap = out_cap,
        .out_len = out_len,
    };
    return run(bytes, len, memory_bytes, fuel, call_text, &job);
}

#endif /* !CINDER_WASMTIME_DLOPEN */

#ifdef CINDER_WASMTIME_DLOPEN
/* The plugin host's side: long-lived instances inside Discord. Wasmtime is
 * opened with dlopen the first time a WebAssembly plugin starts, so Discord
 * without one never loads it, and a missing libwasmtime only turns
 * WebAssembly plugins off. Every call goes through W(), the address dlsym
 * found. */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#endif

#define FUNCS(X)                                                                                   \
    X(wasm_config_new) X(wasmtime_config_epoch_interruption_set) X(wasmtime_config_consume_fuel_set) \
    X(wasmtime_config_wasm_threads_set) X(wasmtime_config_parallel_compilation_set)                 \
    X(wasm_engine_new_with_config) X(wasm_engine_delete) X(wasmtime_engine_increment_epoch)         \
    X(wasmtime_module_new) X(wasmtime_module_delete) X(wasmtime_module_serialize)                    \
    X(wasmtime_module_deserialize) X(wasm_byte_vec_delete) X(wasmtime_store_new)                     \
    X(wasmtime_store_context) X(wasmtime_store_limiter) X(wasmtime_store_delete)                     \
    X(wasmtime_context_set_epoch_deadline) X(wasmtime_context_get_data) X(wasmtime_caller_context)  \
    X(wasmtime_caller_export_get) X(wasmtime_memory_data) X(wasmtime_memory_data_size)               \
    X(wasmtime_linker_new) X(wasmtime_linker_define_func) X(wasmtime_linker_instantiate)             \
    X(wasmtime_linker_delete) X(wasmtime_instance_export_get) X(wasmtime_func_call)                  \
    X(wasmtime_extern_delete) X(wasmtime_val_unroot) X(wasm_trap_delete) X(wasmtime_trap_code)      \
    X(wasmtime_trap_new) X(wasmtime_error_delete) X(wasm_valtype_new) X(wasm_valtype_vec_new)       \
    X(wasm_functype_new) X(wasm_functype_delete)

#define DECLARE(f) static __typeof__(&f) p_##f;
FUNCS(DECLARE)
#define W(f) (*p_##f)

/* 0 not tried, 1 open, 2 failed. */
static _Atomic int32_t opened;
static atomic_flag open_lock = ATOMIC_FLAG_INIT;

#ifdef _WIN32
#define WASMTIME_FILE L"wasmtime.dll"

static int join_wasmtime_w(wchar_t *out, size_t cap, const wchar_t *path) {
    size_t n = wcslen(path);
    if (n >= cap) return 0;
    wmemcpy(out, path, n + 1);
    while (n > 0 && out[n - 1] != L'/' && out[n - 1] != L'\\') n--;
    const wchar_t *rest = L"build/" WASMTIME_FILE;
    size_t rlen = wcslen(rest);
    if (n + rlen + 1 > cap) return 0;
    wmemcpy(out + n, rest, rlen + 1);
    return 1;
}

static int file_exists_w(const wchar_t *path) {
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

/* Where an installed Cinder keeps Wasmtime: build/ in the folder cinder.dll
 * was loaded from, or next to CINDER_TOOL. */
static int beside_cinder_w(wchar_t *out, size_t cap) {
    HMODULE self = NULL;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)(void *)beside_cinder_w, &self)) {
        wchar_t buf[4096];
        DWORD n = GetModuleFileNameW(self, buf, 4096);
        if (n > 0 && n < 4096 && join_wasmtime_w(out, cap, buf) && file_exists_w(out))
            return 1;
    }
    const wchar_t *tool = _wgetenv(L"CINDER_TOOL");
    if (tool && tool[0] && join_wasmtime_w(out, cap, tool) && file_exists_w(out))
        return 1;
    return 0;
}
#else
#ifdef __APPLE__
#define WASMTIME_FILE "libwasmtime.dylib"
#else
#define WASMTIME_FILE "libwasmtime.so"
#endif

static int join_wasmtime(char *out, size_t cap, const char *path) {
    size_t n = strlen(path);
    if (n >= cap) return 0;
    memcpy(out, path, n + 1);
    while (n > 0 && out[n - 1] != '/' && out[n - 1] != '\\') n--;
    const char *rest = "build/" WASMTIME_FILE;
    if (n + strlen(rest) + 1 > cap) return 0;
    memcpy(out + n, rest, strlen(rest) + 1);
    return 1;
}

static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* Where an installed Cinder keeps Wasmtime: build/ in the folder libcinder
 * was loaded from, or next to CINDER_TOOL (needed on macOS where libcinder
 * is copied into Discord.app/Contents/Frameworks/). */
static int beside_cinder(char *out, size_t cap) {
    Dl_info info;
    if (dladdr((void *)beside_cinder, &info) && info.dli_fname && join_wasmtime(out, cap, info.dli_fname) &&
        file_exists(out))
        return 1;
    const char *tool = getenv("CINDER_TOOL");
    if (tool && tool[0] && join_wasmtime(out, cap, tool) && file_exists(out))
        return 1;
    return 0;
}
#endif

/* The interface version native/host_wasm.calx checks before it calls
 * anything else. Raise both together when a function here changes. */
int32_t cinder_wasm_version(void) { return 4; }

/* Opens libwasmtime at `path` (UTF-8, under 4 KiB), or with `len` 0 the one
 * beside libcinder, and finds its functions. Gives 0 once it's open, 12 if
 * it can't be. Safe from any thread; only the first call's path counts. */
int32_t cinder_wasm_open(const uint8_t *path, size_t len) {
    int32_t state = atomic_load(&opened);
    if (state) return state == 1 ? 0 : 12;
    while (atomic_flag_test_and_set(&open_lock)) {
    }
    if (!atomic_load(&opened)) {
#ifdef _WIN32
        wchar_t file[4096];
        int ok = len < 4096 - 32;
        if (ok && len) {
            int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)path, (int)len, file, 4095);
            ok = wn > 0;
            if (ok) file[wn] = 0;
        } else if (ok) {
            ok = beside_cinder_w(file, 4096);
        }
        HMODULE lib = ok ? LoadLibraryW(file) : NULL;
#define FIND(f) p_##f = (__typeof__(p_##f))(void *)GetProcAddress(lib, #f); ok = ok && p_##f;
#else
        char file[4096];
        int ok = len < sizeof file - 32;
        if (ok && len) {
            memcpy(file, path, len);
            file[len] = 0;
        } else if (ok) {
            ok = beside_cinder(file, sizeof file);
        }
        void *lib = ok ? dlopen(file, RTLD_NOW | RTLD_LOCAL) : NULL;
#define FIND(f) p_##f = (__typeof__(p_##f))dlsym(lib, #f); ok = ok && p_##f;
#endif
        ok = ok && lib;
        if (lib) {
            FUNCS(FIND)
        }
        atomic_store(&opened, ok ? 1 : 2);
    }
    atomic_flag_clear(&open_lock);
    return atomic_load(&opened) == 1 ? 0 : 12;
}

struct engine {
    wasm_engine_t *engine;
    /* Shared linker with all ABI 3 host imports defined once. */
    wasmtime_linker_t *linker;
    /* Counts epoch ticks as Wasmtime's own epoch does, since the C API can't
     * read that one. */
    _Atomic uint64_t ticks;
    /* Idle-aware ticker synchronization: zero wakeups when no Wasm runs. */
    _Atomic int32_t active_calls;
    _Atomic int32_t sleeping;
    _Atomic int32_t stop;
#ifdef _WIN32
    CRITICAL_SECTION wake_mu;
    CONDITION_VARIABLE wake_cv;
#else
    pthread_mutex_t wake_mu;
    pthread_cond_t wake_cv;
#endif
};

static void engine_wake(struct engine *e) {
#ifdef _WIN32
    EnterCriticalSection(&e->wake_mu);
    WakeAllConditionVariable(&e->wake_cv);
    LeaveCriticalSection(&e->wake_mu);
#else
    pthread_mutex_lock(&e->wake_mu);
    pthread_cond_broadcast(&e->wake_cv);
    pthread_mutex_unlock(&e->wake_mu);
#endif
}

static inline void engine_enter(struct engine *e) {
    atomic_fetch_add_explicit(&e->active_calls, 1, memory_order_acq_rel);
    if (atomic_load_explicit(&e->sleeping, memory_order_acquire) != 0)
        engine_wake(e);
}

static inline void engine_leave(struct engine *e) {
    atomic_fetch_sub_explicit(&e->active_calls, 1, memory_order_release);
}

static wasm_valtype_vec_t kinds(const char *spec);
static wasm_trap_t *host_import(void *env, wasmtime_caller_t *caller, const wasmtime_val_t *args, size_t nargs,
                                wasmtime_val_t *results, size_t nresults);

/* Forward-declared table used to build the shared linker in cinder_wasm_engine. */
struct import {
    const char *name;
    const char *params;
    char result;
};

static const struct import imports[] = {
    {"input", "ii", 'i'},         {"reply", "ii", 'i'},       {"subscribe", "ii", 'i'},
    {"unsubscribe", "ii", 'i'},   {"emit", "iiii", 'i'},      {"call", "iiii", 'I'},
    {"result", "i", 'i'},         {"log", "iii", 'i'},        {"storage_get", "ii", 'I'},
    {"storage_set", "iiii", 'i'}, {"storage_delete", "ii", 'i'}, {"timer", "Ii", 'I'},
    {"cancel", "I", 'i'},         {"now_ms", "", 'I'},        {"random", "ii", 'i'},
    {"state_get", "i", 'I'},      {"state_set", "iI", 'i'},   {"provide", "ii", 'i'},
    {"monotonic_ns", "", 'I'},
};
#define IMPORTS (sizeof imports / sizeof imports[0])

/* An engine whose code checks an epoch deadline, or 0. One serves every
 * plugin: engines, linkers and modules are shared between threads, stores aren't. */
uint64_t cinder_wasm_engine(void) {
    if (atomic_load(&opened) != 1) return 0;
    wasm_config_t *config = W(wasm_config_new)();
    if (!config) return 0;
    W(wasmtime_config_epoch_interruption_set)(config, true);
    W(wasmtime_config_consume_fuel_set)(config, false);
    W(wasmtime_config_wasm_threads_set)(config, false);
    W(wasmtime_config_parallel_compilation_set)(config, true);
    wasm_engine_t *engine = W(wasm_engine_new_with_config)(config);
    if (!engine) return 0;
    wasmtime_linker_t *linker = W(wasmtime_linker_new)(engine);
    if (!linker) {
        W(wasm_engine_delete)(engine);
        return 0;
    }
    for (size_t i = 0; i < IMPORTS; i++) {
        wasm_valtype_vec_t params = kinds(imports[i].params);
        char result[2] = {imports[i].result, 0};
        wasm_valtype_vec_t results = kinds(result);
        wasm_functype_t *type = W(wasm_functype_new)(&params, &results);
        wasmtime_error_t *error = W(wasmtime_linker_define_func)(linker, "cinder", 6, imports[i].name,
                                                                 strlen(imports[i].name), type, host_import,
                                                                 (void *)(intptr_t)i, NULL);
        W(wasm_functype_delete)(type);
        if (error) {
            W(wasmtime_error_delete)(error);
            W(wasmtime_linker_delete)(linker);
            W(wasm_engine_delete)(engine);
            return 0;
        }
    }
    struct engine *e = calloc(1, sizeof *e);
    if (!e) {
        W(wasmtime_linker_delete)(linker);
        W(wasm_engine_delete)(engine);
        return 0;
    }
    e->engine = engine;
    e->linker = linker;
#ifdef _WIN32
    InitializeCriticalSection(&e->wake_mu);
    InitializeConditionVariable(&e->wake_cv);
#else
    pthread_mutex_init(&e->wake_mu, NULL);
    pthread_cond_init(&e->wake_cv, NULL);
#endif
    return (uint64_t)(uintptr_t)e;
}

/* Whether any plugin call or instantiation is currently executing on `engine`. */
int32_t cinder_wasm_ticker_active(uint64_t engine) {
    struct engine *e = (struct engine *)(uintptr_t)engine;
    return e && atomic_load_explicit(&e->active_calls, memory_order_acquire) > 0 ? 1 : 0;
}

/* Blocks until a Wasm call begins or cinder_wasm_ticker_stop is called.
 * Returns 1 when work is active, 0 when stopping. */
int32_t cinder_wasm_ticker_wait(uint64_t engine) {
    struct engine *e = (struct engine *)(uintptr_t)engine;
    if (!e) return 0;
#ifdef _WIN32
    EnterCriticalSection(&e->wake_mu);
    atomic_store_explicit(&e->sleeping, 1, memory_order_release);
    while (!atomic_load_explicit(&e->stop, memory_order_acquire) &&
           atomic_load_explicit(&e->active_calls, memory_order_acquire) == 0) {
        SleepConditionVariableCS(&e->wake_cv, &e->wake_mu, INFINITE);
    }
    atomic_store_explicit(&e->sleeping, 0, memory_order_release);
    int32_t alive = !atomic_load_explicit(&e->stop, memory_order_acquire);
    LeaveCriticalSection(&e->wake_mu);
    return alive;
#else
    pthread_mutex_lock(&e->wake_mu);
    atomic_store_explicit(&e->sleeping, 1, memory_order_release);
    while (!atomic_load_explicit(&e->stop, memory_order_acquire) &&
           atomic_load_explicit(&e->active_calls, memory_order_acquire) == 0) {
        pthread_cond_wait(&e->wake_cv, &e->wake_mu);
    }
    atomic_store_explicit(&e->sleeping, 0, memory_order_release);
    int32_t alive = !atomic_load_explicit(&e->stop, memory_order_acquire);
    pthread_mutex_unlock(&e->wake_mu);
    return alive;
#endif
}

/* Wakes a sleeping ticker so it can exit cleanly. */
void cinder_wasm_ticker_stop(uint64_t engine) {
    struct engine *e = (struct engine *)(uintptr_t)engine;
    if (!e) return;
    atomic_store_explicit(&e->stop, 1, memory_order_release);
    engine_wake(e);
}

/* One epoch tick. The host's ticker thread calls it every millisecond. */
void cinder_wasm_tick(uint64_t engine) {
    struct engine *e = (struct engine *)(uintptr_t)engine;
    if (!e) return;
    W(wasmtime_engine_increment_epoch)(e->engine);
    atomic_fetch_add(&e->ticks, 1);
}

uint64_t cinder_wasm_ticks(uint64_t engine) {
    struct engine *e = (struct engine *)(uintptr_t)engine;
    return e ? atomic_load(&e->ticks) : 0;
}

/* Compiles `bytes`, or with `compiled` set reads what cinder_wasm_serialize
 * wrote for this same Wasmtime. Gives the module or 0 with *status set. */
uint64_t cinder_wasm_compile(uint64_t engine, const uint8_t *bytes, size_t len, int32_t compiled, int32_t *status) {
    struct engine *e = (struct engine *)(uintptr_t)engine;
    *status = 12;
    if (!e) return 0;
    wasmtime_module_t *module = NULL;
    wasmtime_error_t *error = compiled ? W(wasmtime_module_deserialize)(e->engine, bytes, len, &module)
                                       : W(wasmtime_module_new)(e->engine, bytes, len, &module);
    if (error) {
        W(wasmtime_error_delete)(error);
        *status = 1;
        return 0;
    }
    *status = 0;
    return (uint64_t)(uintptr_t)module;
}

/* The module compiled for this machine, for a cache. Gives its length and
 * puts a malloc'd copy in *out, or gives 0. */
size_t cinder_wasm_serialize(uint64_t module, uint8_t **out) {
    wasm_byte_vec_t bytes;
    *out = NULL;
    wasmtime_error_t *error = W(wasmtime_module_serialize)((wasmtime_module_t *)(uintptr_t)module, &bytes);
    if (error) {
        W(wasmtime_error_delete)(error);
        return 0;
    }
    size_t n = bytes.size;
    *out = malloc(n ? n : 1);
    if (*out) memcpy(*out, bytes.data, n);
    W(wasm_byte_vec_delete)(&bytes);
    return *out ? n : 0;
}

void cinder_wasm_bytes_free(uint8_t *bytes) { free(bytes); }

void cinder_wasm_module_drop(uint64_t module) {
    if (module) W(wasmtime_module_delete)((wasmtime_module_t *)(uintptr_t)module);
}

/* What every host import calls, in native/host.calx: `op` is the import's
 * index in `imports`, `args` its arguments, and `memory` the plugin's linear
 * memory, `size` bytes, which stays put during the call. Setting *refuse
 * traps the plugin, for a pointer outside its memory and the like. */
extern int64_t cinder_wasm_import(uint64_t ctx, int32_t op, const int64_t *args, size_t nargs, uint64_t memory,
                                  uint64_t size, int32_t *refuse);

/* Cached standard ABI 3 exports, looked up once at instantiation. */
#define CACHED_EXPORTS 5
static const char *const cached_names[CACHED_EXPORTS] = {
    "cinder_init", "cinder_event", "cinder_filter", "cinder_ui", "cinder_capability",
};
static const size_t cached_lens[CACHED_EXPORTS] = {11, 12, 13, 9, 17};

static int cached_slot(const uint8_t *name, size_t len) {
    for (int i = 0; i < CACHED_EXPORTS; i++) {
        if (len == cached_lens[i] && memcmp(name, cached_names[i], len) == 0)
            return i;
    }
    return -1;
}

struct instance {
    struct engine *engine;
    wasmtime_store_t *store;
    wasmtime_instance_t instance;
    uint64_t host_ctx;
    /* The tick the running call must end by, or 0 between calls. */
    uint64_t deadline;
    int32_t refused;
    /* Cached exported linear memory and standard ABI 3 entry points. */
    int32_t has_memory;
    wasmtime_memory_t memory;
    uint8_t cached_present[CACHED_EXPORTS];
    wasmtime_func_t cached_funcs[CACHED_EXPORTS];
};

static wasm_trap_t *host_import(void *env, wasmtime_caller_t *caller, const wasmtime_val_t *args, size_t nargs,
                                wasmtime_val_t *results, size_t nresults) {
    int32_t op = (int32_t)(intptr_t)env;
    wasmtime_context_t *ctx = W(wasmtime_caller_context)(caller);
    struct instance *in = W(wasmtime_context_get_data)(ctx);
    uint64_t base = 0, size = 0;
    if (in->has_memory) {
        base = (uint64_t)(uintptr_t)W(wasmtime_memory_data)(ctx, &in->memory);
        size = (uint64_t)W(wasmtime_memory_data_size)(ctx, &in->memory);
    } else {
        wasmtime_extern_t item;
        if (W(wasmtime_caller_export_get)(caller, "memory", 6, &item)) {
            if (item.kind == WASMTIME_EXTERN_MEMORY) {
                base = (uint64_t)(uintptr_t)W(wasmtime_memory_data)(ctx, &item.of.memory);
                size = (uint64_t)W(wasmtime_memory_data_size)(ctx, &item.of.memory);
            }
            W(wasmtime_extern_delete)(&item);
        }
    }
    int64_t values[8] = {0};
    for (size_t i = 0; i < nargs && i < 8; i++)
        values[i] = args[i].kind == WASMTIME_I32 ? (int64_t)args[i].of.i32 : args[i].of.i64;
    uint64_t entered = atomic_load(&in->engine->ticks);
    int32_t refuse = 0;
    int64_t out = cinder_wasm_import(in->host_ctx, op, values, nargs, base, size, &refuse);
    /* Time the host spends, say on a network request, doesn't count against
     * the plugin's deadline: it measures the plugin's own code. Only imports
     * that span two ticks or more give time back, so a loop of quick imports,
     * which often straddle one tick, can't stretch its deadline. */
    uint64_t now = atomic_load(&in->engine->ticks);
    if (in->deadline && now > entered + 1) {
        in->deadline += now - entered;
        W(wasmtime_context_set_epoch_deadline)(ctx, in->deadline > now ? in->deadline - now : 1);
    }
    if (refuse) {
        in->refused = 1;
        return W(wasmtime_trap_new)("cinder: the host refused a call", 31);
    }
    if (nresults == 1) {
        if (imports[op].result == 'i') {
            results[0].kind = WASMTIME_I32;
            results[0].of.i32 = (int32_t)out;
        } else {
            results[0].kind = WASMTIME_I64;
            results[0].of.i64 = out;
        }
    }
    return NULL;
}

static wasm_valtype_vec_t kinds(const char *spec) {
    wasm_valtype_t *types[8];
    size_t n = 0;
    for (; spec[n] && n < 8; n++) types[n] = W(wasm_valtype_new)(spec[n] == 'i' ? WASM_I32 : WASM_I64);
    wasm_valtype_vec_t vec;
    W(wasm_valtype_vec_new)(&vec, n, types);
    return vec;
}

static int32_t trap_kind(struct instance *in, wasm_trap_t *trap) {
    wasmtime_trap_code_t code;
    bool known = W(wasmtime_trap_code)(trap, &code);
    W(wasm_trap_delete)(trap);
    if (in->refused) return 11;
    if (known && code == WASMTIME_TRAP_CODE_INTERRUPT) return 10;
    return 5;
}

void cinder_wasm_drop(uint64_t instance) {
    struct instance *in = (struct instance *)(uintptr_t)instance;
    if (!in) return;
    if (in->store) W(wasmtime_store_delete)(in->store);
    free(in);
}

/* Instantiates `module` with ABI 3's imports, at most `memory_bytes` of
 * linear memory, and its start function given `ticks`. Host imports get
 * `ctx`. Gives the instance or 0 with *status set. */
uint64_t cinder_wasm_instantiate(uint64_t engine, uint64_t module, int64_t memory_bytes, uint64_t ticks,
                                 uint64_t ctx, int32_t *status) {
    struct engine *e = (struct engine *)(uintptr_t)engine;
    *status = 12;
    if (!e || !module) return 0;
    struct instance *in = calloc(1, sizeof *in);
    if (!in) return 0;
    in->engine = e;
    in->host_ctx = ctx;
    in->store = W(wasmtime_store_new)(e->engine, in, NULL);
    *status = 2;
    if (!in->store) {
        cinder_wasm_drop((uint64_t)(uintptr_t)in);
        return 0;
    }
    W(wasmtime_store_limiter)(in->store, memory_bytes, 65536, 1, 1, 1);
    wasmtime_context_t *context = W(wasmtime_store_context)(in->store);
    engine_enter(e);
    in->deadline = atomic_load(&e->ticks) + ticks;
    W(wasmtime_context_set_epoch_deadline)(context, ticks);
    wasm_trap_t *trap = NULL;
    wasmtime_error_t *error = W(wasmtime_linker_instantiate)(e->linker, context,
                                                            (wasmtime_module_t *)(uintptr_t)module, &in->instance, &trap);
    in->deadline = 0;
    engine_leave(e);
    if (error) {
        W(wasmtime_error_delete)(error);
        cinder_wasm_drop((uint64_t)(uintptr_t)in);
        return 0;
    }
    if (trap) {
        *status = trap_kind(in, trap);
        cinder_wasm_drop((uint64_t)(uintptr_t)in);
        return 0;
    }
    /* Cache exported linear memory and standard ABI 3 exports once. */
    wasmtime_extern_t item;
    if (W(wasmtime_instance_export_get)(context, &in->instance, "memory", 6, &item)) {
        if (item.kind == WASMTIME_EXTERN_MEMORY) {
            in->memory = item.of.memory;
            in->has_memory = 1;
        }
        W(wasmtime_extern_delete)(&item);
    }
    for (int i = 0; i < CACHED_EXPORTS; i++) {
        if (W(wasmtime_instance_export_get)(context, &in->instance, cached_names[i], cached_lens[i], &item)) {
            if (item.kind == WASMTIME_EXTERN_FUNC) {
                in->cached_funcs[i] = item.of.func;
                in->cached_present[i] = 1;
            }
            W(wasmtime_extern_delete)(&item);
        }
    }
    *status = 0;
    return (uint64_t)(uintptr_t)in;
}

/* Whether the instance exports a function called `name`. */
int32_t cinder_wasm_has(uint64_t instance, const uint8_t *name, size_t len) {
    struct instance *in = (struct instance *)(uintptr_t)instance;
    if (!in) return 0;
    int slot = cached_slot(name, len);
    if (slot >= 0) return in->cached_present[slot];
    wasmtime_extern_t item;
    wasmtime_context_t *context = W(wasmtime_store_context)(in->store);
    if (!W(wasmtime_instance_export_get)(context, &in->instance, (const char *)name, len, &item)) return 0;
    int is_func = item.kind == WASMTIME_EXTERN_FUNC;
    W(wasmtime_extern_delete)(&item);
    return is_func;
}

/* Calls export `name` with `nargs` arguments of the kinds `params` gives (i,
 * I), expecting a result of kind `result` (i, I, or 0 for none), within
 * `ticks` epoch ticks of the plugin's own time. */
int32_t cinder_wasm_call(uint64_t instance, const uint8_t *name, size_t len, const uint8_t *params,
                         const int64_t *args, size_t nargs, uint8_t result, uint64_t ticks, int64_t *out) {
    struct instance *in = (struct instance *)(uintptr_t)instance;
    if (!in || nargs > 8) return 12;
    wasmtime_context_t *context = W(wasmtime_store_context)(in->store);
    wasmtime_func_t fn;
    int slot = cached_slot(name, len);
    if (slot >= 0) {
        if (!in->cached_present[slot]) return 3;
        fn = in->cached_funcs[slot];
    } else {
        wasmtime_extern_t item;
        if (!W(wasmtime_instance_export_get)(context, &in->instance, (const char *)name, len, &item)) return 3;
        if (item.kind != WASMTIME_EXTERN_FUNC) {
            W(wasmtime_extern_delete)(&item);
            return 3;
        }
        fn = item.of.func;
        W(wasmtime_extern_delete)(&item);
    }
    wasmtime_val_t values[8];
    for (size_t i = 0; i < nargs; i++) {
        if (params[i] == 'i') {
            values[i].kind = WASMTIME_I32;
            values[i].of.i32 = (int32_t)args[i];
        } else {
            values[i].kind = WASMTIME_I64;
            values[i].of.i64 = args[i];
        }
    }
    wasmtime_val_t ret;
    size_t nret = result ? 1 : 0;
    in->refused = 0;
    engine_enter(in->engine);
    in->deadline = atomic_load(&in->engine->ticks) + ticks;
    W(wasmtime_context_set_epoch_deadline)(context, ticks);
    wasm_trap_t *trap = NULL;
    wasmtime_error_t *error = W(wasmtime_func_call)(context, &fn, values, nargs, &ret, nret, &trap);
    in->deadline = 0;
    engine_leave(in->engine);
    if (error) {
        W(wasmtime_error_delete)(error);
        /* Wasmtime gives a trap an import made as an error, not a trap. */
        return in->refused ? 11 : 3;
    }
    if (trap) return trap_kind(in, trap);
    if (nret) {
        wasmtime_valkind_t want = result == 'i' ? WASMTIME_I32 : WASMTIME_I64;
        if (ret.kind != want) {
            W(wasmtime_val_unroot)(&ret);
            return 3;
        }
        *out = ret.kind == WASMTIME_I32 ? (int64_t)ret.of.i32 : ret.of.i64;
    }
    return 0;
}
#endif /* CINDER_WASMTIME_DLOPEN */
