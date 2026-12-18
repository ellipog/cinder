/* Cinder's LD_PRELOAD entry. Calx has no library constructors, so this
 * starts the Calx runtime before Phoenix's main and takes Cinder back out of
 * LD_PRELOAD once it is inside Phoenix, so the processes Phoenix starts run
 * without it. Anything else it lands in, such as a launcher shell, is left alone.
 *
 * Phoenix restarts itself (after an update, or from "Restart Discord") by
 * starting its own executable, its `Discord` script or Discord's launcher.
 * Those starts get Cinder back in LD_PRELOAD, so a restarted Discord still
 * has Cinder. */
#include <stdint.h>
#ifdef _WIN32

typedef struct calx_panic calx_panic;
void calx_on_panic(void (*hook)(void *ctx, const calx_panic *panic), void *ctx);
void cinder_panic_hook(void *ctx, const calx_panic *panic); /* native/panic_rt.c */

__declspec(dllexport) void cinder_win_install_panic_hook(void) {
    calx_on_panic(cinder_panic_hook, 0);
}

/* Calx can't turn an integer address into a pointer, so it asks C. */
void *cinder_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }

#else
#define _GNU_SOURCE
#include <dlfcn.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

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
        } else if (len && n + len + 1 < sizeof kept) {
            if (n) kept[n++] = ':';
            memcpy(kept + n, p, len);
            n += len;
        }
        p = *end ? end + 1 : end;
    }
    kept[n] = 0;
    self[self_len] = 0;
    preload_entry[0] = 0;
    if (self_len) {
        if (n) snprintf(preload_entry, sizeof preload_entry, "LD_PRELOAD=%s:%s", self, kept);
        else snprintf(preload_entry, sizeof preload_entry, "LD_PRELOAD=%s", self);
    }
    if (n) setenv("LD_PRELOAD", kept, 1);
    else unsetenv("LD_PRELOAD");
}

/* Whether `path` starts Discord again: Phoenix itself, the `Discord` script
 * that starts it, or Discord's launcher, which a restart after an update can
 * go through. Cinder only starts inside Phoenix, so in the others it stays in
 * LD_PRELOAD and does nothing. Called after fork too, so no malloc. */
static int starts_discord(const char *path) {
    if (!path || !preload_entry[0]) return 0;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (strcmp(base, "discord-phoenix") == 0 || strcmp(base, "Discord") == 0 || strcmp(base, "discord") == 0)
        return 1;
    const char *launcher = getenv("DISCORD_LAUNCHER_PATH");
    return launcher && launcher[0] && strcmp(path, launcher) == 0;
}

/* `env` with LD_PRELOAD replaced by Cinder's entry, in `out` (room for `cap`). */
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
#ifdef __APPLE__
    char exe[4096];
    uint32_t size = sizeof exe;
    if (_NSGetExecutablePath(exe, &size) != 0) return;
    const char *base = strrchr(exe, '/');
    base = base ? base + 1 : exe;
    if (strcmp(base, "Discord") != 0 && strcmp(base, "discord-phoenix") != 0) return;
    calx_on_panic(cinder_panic_hook, 0);
    calx_init();
    cinder_native_start();
#else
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
#endif
}

/* Calx can't turn an integer address into a pointer, so it asks C. */
void *cinder_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }
#endif
