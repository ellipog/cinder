/* Checks libcinder's panic hook (native/panic_rt.c) on a real panic in a
 * Calx library (tests/panic_lib.calx), set up as preload.c does: the log
 * says why, a start already marked good is counted again by the crash
 * guard, and it isn't marked good after.
 *
 *     panic_host <empty folder> */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__) && defined(__GLIBC__)
#include <sys/wait.h>
#include <unistd.h>
#endif

typedef struct calx_panic calx_panic;
void calx_init(void);
void calx_on_panic(void (*hook)(void *ctx, const calx_panic *panic), void *ctx);
int32_t panic_lib_number(int32_t i);
void cinder_panic_hook(void *ctx, const calx_panic *panic);
void cinder_panic_log(const char *path);
void cinder_panic_guard(const char *path, const char *text);
void cinder_panic_guard_prev(const char *prev);
int cinder_start_good(void);

static int failed;

static void check(int passed, const char *what) {
    printf("%s  %s\n", passed ? "ok  " : "FAIL", what);
    if (!passed) failed = 1;
}

/* The file's text, or "" when there is none. */
static const char *slurp(const char *path, char *buf, size_t cap) {
    buf[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return buf;
    size_t n = fread(buf, 1, cap - 1, f);
    buf[n] = 0;
    fclose(f);
    return buf;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: panic_host <empty folder>\n");
        return 2;
    }
    char log[4096], guard[4096], text[8192];
    snprintf(log, sizeof log, "%s/native.log", argv[1]);
    snprintf(guard, sizeof guard, "%s/build.starts", argv[1]);
    const char *marked = "1\nrelease\n";

#if defined(__linux__) && defined(__GLIBC__)
    /* Clean exit(0) before Settled restores the previous guard state, while
     * non-zero exit keeps the incremented count. */
    {
        char g0[4096];
        snprintf(g0, sizeof g0, "%s/clean0.starts", argv[1]);
        FILE *f = fopen(g0, "w");
        if (!f) return 2;
        fputs("1\nrelease\n", f);
        fclose(f);
        pid_t p = fork();
        if (p == 0) {
            cinder_panic_guard_prev("");
            cinder_panic_guard(g0, "1\nrelease\n");
            exit(0);
        }
        int st = 0;
        waitpid(p, &st, 0);
        check(slurp(g0, text, sizeof text)[0] == 0, "clean exit(0) clears first start");

        snprintf(g0, sizeof g0, "%s/clean1.starts", argv[1]);
        f = fopen(g0, "w");
        if (!f) return 2;
        fputs("2\nrelease\n", f);
        fclose(f);
        p = fork();
        if (p == 0) {
            cinder_panic_guard_prev("1\nrelease\n");
            cinder_panic_guard(g0, "2\nrelease\n");
            exit(0);
        }
        waitpid(p, &st, 0);
        check(strcmp(slurp(g0, text, sizeof text), "1\nrelease\n") == 0, "clean exit(0) restores prior start count");

        snprintf(g0, sizeof g0, "%s/fail1.starts", argv[1]);
        f = fopen(g0, "w");
        if (!f) return 2;
        fputs("2\nrelease\n", f);
        fclose(f);
        p = fork();
        if (p == 0) {
            cinder_panic_guard_prev("1\nrelease\n");
            cinder_panic_guard(g0, "2\nrelease\n");
            exit(1);
        }
        waitpid(p, &st, 0);
        check(strcmp(slurp(g0, text, sizeof text), "2\nrelease\n") == 0, "non-zero exit keeps incremented start count");
    }
#endif

    FILE *g = fopen(guard, "w");
    if (!g) return 2;
    fputs(marked, g);
    fclose(g);

    calx_on_panic(cinder_panic_hook, 0);
    calx_init();
    cinder_panic_log(log);
    cinder_panic_guard(guard, marked);
    check(panic_lib_number(1) == 2, "runs before a panic");
    check(cinder_start_good() == 0 && slurp(guard, text, sizeof text)[0] == 0, "marks a start good");

    check(panic_lib_number(5) == -1, "returns on_panic after a panic");
    slurp(log, text, sizeof text);
    check(strstr(text, "cinder stopped: a panic in panic_lib_number: ") != 0, "says in the log where it panicked");
    check(strstr(text, "out of bounds") != 0 && strstr(text, "panic_lib.calx:") != 0, "says why and at which line");
    check(strcmp(slurp(guard, text, sizeof text), marked) == 0, "counts the start again");
    check(cinder_start_good() == 1 && strcmp(slurp(guard, text, sizeof text), marked) == 0,
          "doesn't mark it good after");
    return failed;
}
