/* What libcinder does when its Calx panics. Calx doesn't unwind, so from the
 * first panic on every call into the library returns its on_panic value and
 * Cinder is off until Discord starts again. preload.c gives the runtime this
 * hook before calx_init; it runs on the thread that panicked, before the call
 * returns, and can't call back into Calx, so it is C.
 *
 * It says why in native.log, and keeps the start counted by the crash guard
 * in native/inject.calx, which keeps Cinder out of a build after two starts
 * that didn't settle: the guard's file is written back if the start was
 * already marked good, and cinder_start_good won't mark it after. */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

/* As calx_panic in the header calx build --staticlib writes. */
typedef struct calx_panic {
    const char *message;
    const char *location;
    const char *trace;
    const char *function;
    const char *context;
} calx_panic;

#define PATH_CAP 4096

static atomic_flag lock = ATOMIC_FLAG_INIT;
static char log_path[PATH_CAP];
static char guard_path[PATH_CAP];
static char guard_text[PATH_CAP];
static int panicked;
#if (defined(__linux__) && defined(__GLIBC__)) || defined(_WIN32)
static char guard_prev[PATH_CAP];
static int settled;
#endif
#ifdef _WIN32
static wchar_t log_wpath[PATH_CAP];

static int utf8_to_wide(const char *path, wchar_t *out, int cap) {
    if (!path || !path[0] || !out || cap <= 0) return 0;
    return MultiByteToWideChar(CP_UTF8, 0, path, -1, out, cap) > 0;
}

static FILE *open_path(const char *path, const char *mode) {
    wchar_t wpath[PATH_CAP];
    wchar_t wmode[8];
    if (!utf8_to_wide(path, wpath, PATH_CAP)) return NULL;
    if (!utf8_to_wide(mode, wmode, 8)) return NULL;
    return _wfopen(wpath, wmode);
}

static int remove_path(const char *path) {
    wchar_t wpath[PATH_CAP];
    if (!utf8_to_wide(path, wpath, PATH_CAP)) return -1;
    return _wremove(wpath);
}
#else
static FILE *open_path(const char *path, const char *mode) { return fopen(path, mode); }
static int remove_path(const char *path) { return remove(path); }
#endif

static void take(void) {
    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire)) {
    }
}

static void drop(void) { atomic_flag_clear_explicit(&lock, memory_order_release); }

#if (defined(__linux__) && defined(__GLIBC__)) || defined(_WIN32)
static int exit_hooked;

static void restore_guard_on_clean_exit(void) {
    take();
    if (!panicked && !settled && guard_path[0]) {
        if (guard_prev[0]) {
            FILE *g = open_path(guard_path, "w");
            if (g) {
                fputs(guard_prev, g);
                fclose(g);
            }
        } else {
            remove_path(guard_path);
        }
    }
    drop();
}
#endif

#if defined(__linux__) && defined(__GLIBC__)
static void cinder_on_exit(int status, void *arg) {
    (void)arg;
    if (status != 0) return;
    restore_guard_on_clean_exit();
}
#elif defined(_WIN32)
static void cinder_atexit(void) { restore_guard_on_clean_exit(); }

static LONG WINAPI cinder_win_crash_log(EXCEPTION_POINTERS *ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_STACK_OVERFLOW &&
        code != 0xC0000409u) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (code == EXCEPTION_STACK_OVERFLOW) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (!log_wpath[0]) return EXCEPTION_CONTINUE_SEARCH;
    FILE *f = _wfopen(log_wpath, L"a");
    if (!f) return EXCEPTION_CONTINUE_SEARCH;
#if defined(__x86_64__)
    uintptr_t rip = (uintptr_t)ep->ContextRecord->Rip;
    HMODULE mod = NULL;
    char mname[MAX_PATH] = "unknown";
    uintptr_t off = rip;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)rip, &mod) && mod) {
        GetModuleFileNameA(mod, mname, MAX_PATH);
        off = rip - (uintptr_t)mod;
    }
    fprintf(f, "win crash: code=0x%08lx rip=0x%llx (%s+0x%llx) rcx=0x%llx rdx=0x%llx r8=0x%llx r9=0x%llx rax=0x%llx rdi=0x%llx rsi=0x%llx r12=0x%llx r14=0x%llx rsp=0x%llx\n",
            (unsigned long)code, (unsigned long long)rip, mname, (unsigned long long)off,
            (unsigned long long)ep->ContextRecord->Rcx, (unsigned long long)ep->ContextRecord->Rdx,
            (unsigned long long)ep->ContextRecord->R8, (unsigned long long)ep->ContextRecord->R9,
            (unsigned long long)ep->ContextRecord->Rax, (unsigned long long)ep->ContextRecord->Rdi,
            (unsigned long long)ep->ContextRecord->Rsi, (unsigned long long)ep->ContextRecord->R12,
            (unsigned long long)ep->ContextRecord->R14, (unsigned long long)ep->ContextRecord->Rsp);
#else
    fprintf(f, "win crash: code=0x%08lx addr=0x%p\n", (unsigned long)code, ep->ExceptionRecord->ExceptionAddress);
#endif
    fflush(f);
    fclose(f);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

/* A path cut short would name another file, so one too long is dropped. */
static void keep(char *to, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n >= PATH_CAP) n = 0;
    if (n) memcpy(to, s, n);
    to[n] = 0;
}

/* Where the hook says why: Cinder's native.log. */
void cinder_panic_log(const char *path) {
    take();
    keep(log_path, path);
#ifdef _WIN32
    if (!utf8_to_wide(log_path, log_wpath, PATH_CAP)) {
        log_wpath[0] = 0;
    }
    static int crash_hooked = 0;
    if (!crash_hooked && log_wpath[0]) {
        crash_hooked = 1;
        SetUnhandledExceptionFilter(cinder_win_crash_log);
    }
#endif
    drop();
}

/* What the crash guard's file held before this start, so a clean exit
 * (status 0, no panic, e.g. a single-instance forwarder or quick quit) can
 * restore it instead of counting as a crash. */
void cinder_panic_guard_prev(const char *prev) {
#if (defined(__linux__) && defined(__GLIBC__)) || defined(_WIN32)
    take();
    keep(guard_prev, prev);
    drop();
#else
    (void)prev;
#endif
}

/* The crash guard's file and what this start wrote in it. */
void cinder_panic_guard(const char *path, const char *text) {
    take();
    keep(guard_path, path);
    keep(guard_text, text);
#if defined(__linux__) && defined(__GLIBC__)
    settled = 0;
    if (!exit_hooked && guard_path[0]) {
        exit_hooked = 1;
        on_exit(cinder_on_exit, 0);
    }
#elif defined(_WIN32)
    settled = 0;
    if (!exit_hooked && guard_path[0]) {
        exit_hooked = 1;
        atexit(cinder_atexit);
    }
#endif
    drop();
}

static void tell(FILE *f, const calx_panic *p) {
    fprintf(f, "cinder stopped: a panic in %s: %s, at %s\n", p->function ? p->function : "a thread of Cinder's",
            p->message ? p->message : "?", p->location ? p->location : "?");
    const char *more[] = {p->context, p->trace};
    for (int i = 0; i < 2; i++) {
        if (!more[i] || !more[i][0]) continue;
        size_t n = strlen(more[i]);
        fputs(more[i], f);
        if (more[i][n - 1] != '\n') fputc('\n', f);
    }
}

void cinder_panic_hook(void *ctx, const calx_panic *p) {
    (void)ctx;
    if (!p) return;
    char path[PATH_CAP];
    take();
    panicked = 1;
    if (guard_path[0]) {
        FILE *g = open_path(guard_path, "w");
        if (g) {
            fputs(guard_text, g);
            fclose(g);
        }
    }
    memcpy(path, log_path, sizeof path);
    drop();
    FILE *f = path[0] ? open_path(path, "a") : 0;
    if (f) {
        tell(f, p);
        fclose(f);
    }
    tell(stderr, p);
}

/* Marks this start good by removing the guard's file, unless Cinder has
 * panicked. Gives 0 when marked, 1 after a panic, -1 if the file can't be
 * removed. */
int cinder_start_good(void) {
    take();
    int rc = panicked ? 1 : guard_path[0] && remove_path(guard_path) == 0 ? 0 : -1;
#if (defined(__linux__) && defined(__GLIBC__)) || defined(_WIN32)
    if (rc == 0) settled = 1;
#endif
    drop();
    return rc;
}
