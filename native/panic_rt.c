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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
#if defined(__linux__) && defined(__GLIBC__)
static char guard_prev[PATH_CAP];
static int settled;
#endif

static void take(void) {
    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire)) {
    }
}

static void drop(void) { atomic_flag_clear_explicit(&lock, memory_order_release); }

#if defined(__linux__) && defined(__GLIBC__)
static int exit_hooked;

static void cinder_on_exit(int status, void *arg) {
    (void)arg;
    if (status != 0) return;
    take();
    if (!panicked && !settled && guard_path[0]) {
        if (guard_prev[0]) {
            FILE *g = fopen(guard_path, "w");
            if (g) {
                fputs(guard_prev, g);
                fclose(g);
            }
        } else {
            remove(guard_path);
        }
    }
    drop();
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
    drop();
}

/* What the crash guard's file held before this start, so a clean exit
 * (status 0, no panic, e.g. a single-instance forwarder or quick quit) can
 * restore it instead of counting as a crash. */
void cinder_panic_guard_prev(const char *prev) {
#if defined(__linux__) && defined(__GLIBC__)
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
        FILE *g = fopen(guard_path, "w");
        if (g) {
            fputs(guard_text, g);
            fclose(g);
        }
    }
    memcpy(path, log_path, sizeof path);
    drop();
    FILE *f = path[0] ? fopen(path, "a") : 0;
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
    int rc = panicked ? 1 : guard_path[0] && remove(guard_path) == 0 ? 0 : -1;
#if defined(__linux__) && defined(__GLIBC__)
    if (rc == 0) settled = 1;
#endif
    drop();
    return rc;
}
