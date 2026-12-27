/* Cinder's entry shim. Calx has no library constructors, so this starts the
 * Calx runtime before Phoenix's main on Linux (LD_PRELOAD) and macOS
 * (LC_LOAD_DYLIB), and provides cinder_ptr on every platform.
 *
 * On Linux, it also takes Cinder back out of LD_PRELOAD once inside Phoenix
 * and puts it back when Phoenix spawns or execs itself on restart. */
#define _GNU_SOURCE
#include <stdint.h>

#ifdef _WIN32

typedef struct calx_panic calx_panic;
void calx_on_panic(void (*hook)(void *ctx, const calx_panic *panic), void *ctx);
void cinder_panic_hook(void *ctx, const calx_panic *panic); /* native/panic_rt.c */

__declspec(dllexport) void cinder_win_install_panic_hook(void) {
    calx_on_panic(cinder_panic_hook, 0);
}

/* Calx can't turn an integer address into a pointer, so it asks C. */
__declspec(dllexport) void *cinder_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }

#elif defined(__APPLE__)

#include <mach-o/dyld.h>
#include <string.h>

void calx_init(void);
int cinder_native_start(void);
typedef struct calx_panic calx_panic;
void calx_on_panic(void (*hook)(void *ctx, const calx_panic *panic), void *ctx);
void cinder_panic_hook(void *ctx, const calx_panic *panic); /* native/panic_rt.c */

__attribute__((constructor)) static void cinder_preload(int argc, char **argv) {
    /* Phoenix runs its own program again as its crash handler. */
    if (argc > 0 && argv && argv[0] && strstr(argv[0], "Crash Handler")) return;
    char exe[4096];
    uint32_t size = sizeof exe;
    if (_NSGetExecutablePath(exe, &size) != 0) return;
    const char *base = strrchr(exe, '/');
    base = base ? base + 1 : exe;
    if (strcmp(base, "Discord") != 0 && strcmp(base, "discord-phoenix") != 0) return;
    calx_on_panic(cinder_panic_hook, 0);
    calx_init();
    cinder_native_start();
}

/* Calx can't turn an integer address into a pointer, so it asks C. */
void *cinder_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }

#else

#include <dlfcn.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void calx_init(void);
int cinder_native_start(void);
typedef struct calx_panic calx_panic;
void calx_on_panic(void (*hook)(void *ctx, const calx_panic *panic), void *ctx);
void cinder_panic_hook(void *ctx, const calx_panic *panic); /* native/panic_rt.c */

extern char **environ;

/* "LD_PRELOAD=<this library>[:<what else was preloaded>]", set while Phoenix starts. */
static char preload_entry[8192];

typedef int (*spawn_fn)(pid_t *, const char *, const posix_spawn_file_actions_t *,
                        const posix_spawnattr_t *, char *const[], char *const[]);
typedef int (*execvpe_fn)(const char *, char *const[], char *const[]);
typedef int (*execve_fn)(const char *, char *const[], char *const[]);

static int is_cinder(const char *entry, size_t len) {
    const char *name = "libcinder.so";
    size_t n = strlen(name);
    if (len < n || memcmp(entry + len - n, name, n) != 0) return 0;
    return len == n || entry[len - n - 1] == '/';
}

static void unpreload(void) {
    const char *list = getenv("LD_PRELOAD");
    if (!list) return;
    char kept[4096];
    char self[4096];
    size_t n = 0;
    size_t self_len = 0;
    for (const char *p = list; *p;) {
        const char *end = p;
        while (*end && *end != ':' && *end != ' ') end++;
        size_t len = (size_t)(end - p);
        if (len && is_cinder(p, len)) {
            if (len < sizeof self) {
                memcpy(self, p, len);
                self_len = len;
            }
        } else if (len) {
            if (n + len + 2 >= sizeof kept) return;
            if (n) kept[n++] = ':';
            memcpy(kept + n, p, len);
            n += len;
        }
        p = *end ? end + 1 : end;
    }
    kept[n] = 0;
    if (self_len) {
        self[self_len] = 0;
        if (n)
            snprintf(preload_entry, sizeof preload_entry, "LD_PRELOAD=%s:%s", self, kept);
        else
            snprintf(preload_entry, sizeof preload_entry, "LD_PRELOAD=%s", self);
    }
    if (n)
        setenv("LD_PRELOAD", kept, 1);
    else
        unsetenv("LD_PRELOAD");
}

static int ends_with(const char *s, const char *tail) {
    size_t n = strlen(s), m = strlen(tail);
    return n >= m && memcmp(s + n - m, tail, m) == 0;
}

static int starts_discord(const char *path) {
    if (!path || !preload_entry[0]) return 0;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (strcmp(base, "discord-phoenix") == 0) return 1;
    if (strcmp(base, "Discord") == 0) return 1;
    if (strcmp(base, "discord") == 0) return 1;
    return ends_with(path, "/Discord") || ends_with(path, "/discord-phoenix") || ends_with(path, "/discord");
}

/* Copies `env` into `out` with `preload_entry` in place of any LD_PRELOAD. */
static int with_cinder(char *const env[], char **out, size_t cap) {
    size_t n = 0;
    for (size_t i = 0; env && env[i]; i++) {
        if (strncmp(env[i], "LD_PRELOAD=", 11) == 0) continue;
        if (n + 2 >= cap) return 0;
        out[n++] = env[i];
    }
    out[n++] = preload_entry;
    out[n] = 0;
    return 1;
}

static size_t count(char *const env[]) {
    size_t n = 0;
    while (env && env[n]) n++;
    return n;
}

static int spawn_with_cinder(const char *name, pid_t *pid, const char *file,
                             const posix_spawn_file_actions_t *actions,
                             const posix_spawnattr_t *attr, char *const argv[], char *const envp[]) {
    spawn_fn real = (spawn_fn)dlsym(RTLD_NEXT, name);
    if (!real) return 38; /* ENOSYS */
    if (!starts_discord(file)) return real(pid, file, actions, attr, argv, envp);
    size_t cap = count(envp) + 2;
    char **env = malloc(cap * sizeof *env);
    if (!env || !with_cinder(envp, env, cap)) {
        free(env);
        return real(pid, file, actions, attr, argv, envp);
    }
    int status = real(pid, file, actions, attr, argv, env);
    free(env);
    return status;
}

int posix_spawnp(pid_t *pid, const char *file, const posix_spawn_file_actions_t *actions,
                 const posix_spawnattr_t *attr, char *const argv[], char *const envp[]) {
    return spawn_with_cinder("posix_spawnp", pid, file, actions, attr, argv, envp);
}

int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                const posix_spawnattr_t *attr, char *const argv[], char *const envp[]) {
    return spawn_with_cinder("posix_spawn", pid, path, actions, attr, argv, envp);
}

/* These run in a forked child, where malloc isn't safe, so they resolve the
 * real functions at load time and build the environment in static storage. */
static execvpe_fn real_execvpe;
static execve_fn real_execve;
static char *exec_env[4096];

int execvp(const char *file, char *const argv[]) {
    if (starts_discord(file) && real_execvpe && with_cinder(environ, exec_env, 4096))
        return real_execvpe(file, argv, exec_env);
    return real_execvpe ? real_execvpe(file, argv, environ) : -1;
}

int execve(const char *path, char *const argv[], char *const envp[]) {
    if (starts_discord(path) && real_execve && with_cinder(envp, exec_env, 4096))
        return real_execve(path, argv, exec_env);
    return real_execve ? real_execve(path, argv, envp) : -1;
}

__attribute__((constructor)) static void cinder_preload(void) {
    real_execvpe = (execvpe_fn)dlsym(RTLD_NEXT, "execvpe");
    real_execve = (execve_fn)dlsym(RTLD_NEXT, "execve");
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) return;
    exe[n] = 0;
    const char *base = strrchr(exe, '/');
    base = base ? base + 1 : exe;
    if (strcmp(base, "discord-phoenix") != 0) return;
    unpreload();
    calx_on_panic(cinder_panic_hook, 0);
    calx_init();
    cinder_native_start();
}

/* Calx can't turn an integer address into a pointer, so it asks C. */
void *cinder_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }
#endif
