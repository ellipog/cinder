/* The parts of Cinder's native plugin host that Calx can't do itself:
 * a call through saved registers, an atomic compare-and-swap, one global
 * word for callbacks that get no state pointer, and a crash handler, which
 * must be async-signal-safe. Also the one way libcinder patches code or a
 * read-only slot while Discord runs (cinder_native_patch, at the bottom).
 *
 * Built into libcinder.so only (Linux). Other systems get the stubs until
 * their libcinder exists. */
#define _GNU_SOURCE
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define CINDER_EXPORT __declspec(dllexport)
#else
#define CINDER_EXPORT
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#if defined(__x86_64__) && defined(__linux__)
#include <ucontext.h>
#endif
#include <unistd.h>
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#endif

/* The manager's address, for bus providers, which Calx calls with no
 * pointer of ours. */
static volatile uint64_t native_state;

/* An address as a pointer, which Calx can't make (libcinder's cinder_ptr
 * lives in preload.c, which tests don't link). */
CINDER_EXPORT void *cinder_native_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }

void cinder_native_set_state(uint64_t addr) { native_state = addr; }
uint64_t cinder_native_state(void) { return native_state; }

uint64_t cinder_native_cas(uint64_t addr, uint64_t old, uint64_t new_value) {
    uint64_t expected = old;
    __atomic_compare_exchange_n((uint64_t *)(uintptr_t)addr, &expected, new_value, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

void cinder_native_store(uint64_t addr, uint64_t value) {
    __atomic_store_n((uint64_t *)(uintptr_t)addr, value, __ATOMIC_SEQ_CST);
}

uint64_t cinder_native_invoke(uint64_t fn, uint64_t ctx, uint64_t nstack);

/* The addresses plugins get in their API table: Calx can't take the address
 * of a C function. */
void cinder_native_fns(uint64_t *out) {
    out[0] = (uint64_t)(uintptr_t)cinder_native_invoke;
    out[1] = (uint64_t)(uintptr_t)cinder_native_cas;
}

#if defined(__x86_64__) && defined(__linux__)
/* cinder_native_invoke(fn, ctx, nstack): calls `fn` with the argument
 * registers in `ctx` (native/hook.calx's layout: words 0..5 rdi rsi rdx rcx
 * r8 r9, 6..21 xmm0..xmm7) and `nstack` stack words copied from the address
 * in word 28, then stores rax, rdx, xmm0 and xmm1 in words 22..27. */
__asm__(
    ".text\n"
    ".globl cinder_native_invoke\n"
    ".type cinder_native_invoke,@function\n"
    "cinder_native_invoke:\n"
    "    push %rbp\n"
    "    mov %rsp, %rbp\n"
    "    push %rbx\n"
    "    push %r12\n"
    "    push %r13\n"
    "    push %r14\n"
    "    mov %rdi, %r12\n"
    "    mov %rsi, %rbx\n"
    "    mov %rdx, %r13\n"
    "    test $1, %r13\n"
    "    jz 1f\n"
    "    sub $8, %rsp\n"
    "1:  mov 0xe0(%rbx), %r14\n"
    "    mov %r13, %rcx\n"
    "2:  test %rcx, %rcx\n"
    "    jz 3f\n"
    "    dec %rcx\n"
    "    pushq (%r14,%rcx,8)\n"
    "    jmp 2b\n"
    "3:  movdqu 0x30(%rbx), %xmm0\n"
    "    movdqu 0x40(%rbx), %xmm1\n"
    "    movdqu 0x50(%rbx), %xmm2\n"
    "    movdqu 0x60(%rbx), %xmm3\n"
    "    movdqu 0x70(%rbx), %xmm4\n"
    "    movdqu 0x80(%rbx), %xmm5\n"
    "    movdqu 0x90(%rbx), %xmm6\n"
    "    movdqu 0xa0(%rbx), %xmm7\n"
    "    mov 0x00(%rbx), %rdi\n"
    "    mov 0x08(%rbx), %rsi\n"
    "    mov 0x10(%rbx), %rdx\n"
    "    mov 0x18(%rbx), %rcx\n"
    "    mov 0x20(%rbx), %r8\n"
    "    mov 0x28(%rbx), %r9\n"
    "    mov $8, %eax\n"
    "    call *%r12\n"
    "    mov %rax, 0xb0(%rbx)\n"
    "    mov %rdx, 0xb8(%rbx)\n"
    "    movdqu %xmm0, 0xc0(%rbx)\n"
    "    movdqu %xmm1, 0xd0(%rbx)\n"
    "    lea -32(%rbp), %rsp\n"
    "    pop %r14\n"
    "    pop %r13\n"
    "    pop %r12\n"
    "    pop %rbx\n"
    "    pop %rbp\n"
    "    ret\n"
    ".size cinder_native_invoke, .-cinder_native_invoke\n");

/* Crash attribution: the address ranges of loaded native plugins, and the
 * folder where a crash in one leaves `NAME.crashed` for the next start. */
#define MAX_RANGES 64
#define NAME_MAX_LEN 40
static struct {
    unsigned long lo, hi;
    char name[NAME_MAX_LEN];
} ranges[MAX_RANGES];
static volatile int range_count;
static char guard_dir[1024];
static size_t guard_dir_len;
static struct sigaction previous[32];
static const int fatal[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP};

void cinder_native_guard_add(unsigned long lo, unsigned long hi, const char *name, size_t len) {
    int n = range_count;
    if (n >= MAX_RANGES || len == 0 || len >= NAME_MAX_LEN) return;
    ranges[n].lo = lo;
    ranges[n].hi = hi;
    memcpy(ranges[n].name, name, len);
    ranges[n].name[len] = 0;
    __atomic_store_n(&range_count, n + 1, __ATOMIC_RELEASE);
}

static int find_range(unsigned long pc) {
    int n = __atomic_load_n(&range_count, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (pc >= ranges[i].lo && pc < ranges[i].hi) return i;
    return -1;
}

static void note_crash(int who) {
    char path[1200];
    size_t n = strlen(ranges[who].name);
    if (guard_dir_len + n + 10 >= sizeof path) return;
    memcpy(path, guard_dir, guard_dir_len);
    path[guard_dir_len] = '/';
    memcpy(path + guard_dir_len + 1, ranges[who].name, n);
    memcpy(path + guard_dir_len + 1 + n, ".crashed", 9);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd >= 0) {
        ssize_t w = write(fd, "1\n", 2);
        (void)w;
        close(fd);
    }
}

static void on_fault(int sig, siginfo_t *info, void *context) {
    ucontext_t *uc = context;
    unsigned long pc = (unsigned long)uc->uc_mcontext.gregs[REG_RIP];
    unsigned long sp = (unsigned long)uc->uc_mcontext.gregs[REG_RSP];
    int who = find_range(pc);
    /* A fault inside libc or Discord called from a plugin: look a short way
     * up the live stack for a return address into one, unless this is a
     * stack overflow, whose stack can't be read. */
    unsigned long fault = (unsigned long)info->si_addr;
    int overflow = fault + 65536 > sp && fault < sp + 65536;
    for (int k = 0; who < 0 && !overflow && k < 256; k++) who = find_range(((unsigned long *)sp)[k]);
    if (who >= 0) note_crash(who);
    sigaction(sig, &previous[sig], NULL);
    /* A signal sent rather than caused by an instruction doesn't come back. */
    if (info->si_code <= 0) raise(sig);
}

/* Installs the handler in front of whatever handles these signals now,
 * which it hands each fault to after noting it. Only once: a second
 * install would save itself as the previous handler and loop. */
int cinder_native_guard_install(const char *dir, size_t len) {
    static volatile int installed;
    if (len == 0 || len >= sizeof guard_dir) return -1;
    if (__sync_lock_test_and_set(&installed, 1)) return 0;
    memcpy(guard_dir, dir, len);
    guard_dir[len] = 0;
    guard_dir_len = len;
    for (size_t i = 0; i < sizeof fatal / sizeof fatal[0]; i++) {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = on_fault;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        if (sigaction(fatal[i], &sa, &previous[fatal[i]]) != 0) return -1;
    }
    return 0;
}
#elif defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
/* Win64 cinder_native_invoke(fn, ctx, nstack): calls `fn` with rcx, rdx, r8,
 * r9 from ctx[0..3], xmm0..xmm3 from ctx[6..13], `nstack` stack words copied
 * from ctx[28] above the 32-byte shadow space, and stores rax, rdx, xmm0 and
 * xmm1 in ctx[22..27]. */
__asm__(
    ".text\n"
    ".globl cinder_native_invoke\n"
    "cinder_native_invoke:\n"
    "    push %rbp\n"
    "    mov %rsp, %rbp\n"
    "    push %rbx\n"
    "    push %r12\n"
    "    push %r13\n"
    "    push %r14\n"
    "    mov %rcx, %r12\n"
    "    mov %rdx, %rbx\n"
    "    mov %r8, %r13\n"
    "    test $1, %r13\n"
    "    jz 1f\n"
    "    sub $8, %rsp\n"
    "1:  mov 0xe0(%rbx), %r14\n"
    "    mov %r13, %rcx\n"
    "2:  test %rcx, %rcx\n"
    "    jz 3f\n"
    "    dec %rcx\n"
    "    pushq (%r14,%rcx,8)\n"
    "    jmp 2b\n"
    "3:  sub $32, %rsp\n"
    "    movdqu 0x30(%rbx), %xmm0\n"
    "    movdqu 0x40(%rbx), %xmm1\n"
    "    movdqu 0x50(%rbx), %xmm2\n"
    "    movdqu 0x60(%rbx), %xmm3\n"
    "    mov 0x00(%rbx), %rcx\n"
    "    mov 0x08(%rbx), %rdx\n"
    "    mov 0x10(%rbx), %r8\n"
    "    mov 0x18(%rbx), %r9\n"
    "    call *%r12\n"
    "    mov %rax, 0xb0(%rbx)\n"
    "    mov %rdx, 0xb8(%rbx)\n"
    "    movdqu %xmm0, 0xc0(%rbx)\n"
    "    movdqu %xmm1, 0xd0(%rbx)\n"
    "    lea -32(%rbp), %rsp\n"
    "    pop %r14\n"
    "    pop %r13\n"
    "    pop %r12\n"
    "    pop %rbx\n"
    "    pop %rbp\n"
    "    ret\n");

#define MAX_RANGES 64
#define NAME_MAX_LEN 40
static struct {
    uint64_t lo, hi;
    char name[NAME_MAX_LEN];
} ranges[MAX_RANGES];
static volatile int range_count;
static char guard_dir[1024];
static size_t guard_dir_len;

void cinder_native_guard_add(uint64_t lo, uint64_t hi, const char *name, size_t len) {
    int n = range_count;
    if (n >= MAX_RANGES || len == 0 || len >= NAME_MAX_LEN) return;
    ranges[n].lo = lo;
    ranges[n].hi = hi;
    memcpy(ranges[n].name, name, len);
    ranges[n].name[len] = 0;
    __atomic_store_n(&range_count, n + 1, __ATOMIC_RELEASE);
}

static int find_range(uint64_t pc) {
    int n = __atomic_load_n(&range_count, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (pc >= ranges[i].lo && pc < ranges[i].hi) return i;
    return -1;
}

static void note_crash(int who) {
    char path[1200];
    wchar_t wpath[1200];
    size_t n = strlen(ranges[who].name);
    if (guard_dir_len + n + 10 >= sizeof path) return;
    memcpy(path, guard_dir, guard_dir_len);
    path[guard_dir_len] = '\\';
    memcpy(path + guard_dir_len + 1, ranges[who].name, n);
    memcpy(path + guard_dir_len + 1 + n, ".crashed", 9);
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1200) <= 0) return;
    HANDLE h = CreateFileW(wpath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        WriteFile(h, "1\n", 2, &wrote, NULL);
        CloseHandle(h);
    }
}

static int is_fatal_exception(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_FLT_DIVIDE_BY_ZERO:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_STACK_OVERFLOW:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
        return 1;
    default:
        return 0;
    }
}

static LONG CALLBACK on_veh(EXCEPTION_POINTERS *ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (!is_fatal_exception(code)) return EXCEPTION_CONTINUE_SEARCH;
    uint64_t pc = ep->ContextRecord->Rip;
    uint64_t sp = ep->ContextRecord->Rsp;
    int who = find_range(pc);
    int overflow = code == EXCEPTION_STACK_OVERFLOW;
    if (!overflow && code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        uint64_t fault = ep->ExceptionRecord->ExceptionInformation[1];
        if (fault + 65536 > sp && fault < sp + 65536) overflow = 1;
    }
    if (who < 0 && !overflow && sp != 0) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery((void *)(uintptr_t)sp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT) {
            uint64_t region_end = (uint64_t)(uintptr_t)mbi.BaseAddress + (uint64_t)mbi.RegionSize;
            for (int k = 0; who < 0 && k < 256 && sp + (uint64_t)k * 8 + 8 <= region_end; k++)
                who = find_range(((const uint64_t *)(uintptr_t)sp)[k]);
        }
    }
    if (who >= 0) note_crash(who);
    return EXCEPTION_CONTINUE_SEARCH;
}

int cinder_native_guard_install(const char *dir, size_t len) {
    static volatile int installed;
    if (len == 0 || len >= sizeof guard_dir) return -1;
    if (__sync_lock_test_and_set(&installed, 1)) return 0;
    memcpy(guard_dir, dir, len);
    guard_dir[len] = 0;
    guard_dir_len = len;
    return AddVectoredExceptionHandler(1, on_veh) ? 0 : -1;
}
#else
uint64_t cinder_native_invoke(uint64_t fn, uint64_t ctx, uint64_t nstack) {
    (void)fn;
    (void)ctx;
    (void)nstack;
    return 0;
}
void cinder_native_guard_add(uint64_t lo, uint64_t hi, const char *name, size_t len) {
    (void)lo;
    (void)hi;
    (void)name;
    (void)len;
}
int cinder_native_guard_install(const char *dir, size_t len) {
    (void)dir;
    (void)len;
    return -1;
}
#endif

/* Enumerates loaded modules on Windows: fills `bases[0..n]` with module base
 * addresses and writes `n` NUL-terminated UTF-8 paths back-to-back into
 * `paths` (up to `paths_cap` bytes). Gives `n`, or 0 on non-Windows. */
int32_t cinder_native_enum_modules(uint64_t *bases, char *paths, size_t paths_cap, int32_t max_mods) {
#ifdef _WIN32
    if (!bases || !paths || paths_cap == 0 || max_mods <= 0) return 0;
    typedef BOOL(WINAPI * enum_mods_fn)(HANDLE, HMODULE *, DWORD, LPDWORD);
    enum_mods_fn enum_mods = NULL;
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (k32) enum_mods = (enum_mods_fn)(void *)GetProcAddress(k32, "K32EnumProcessModules");
    if (!enum_mods) {
        HMODULE psapi = LoadLibraryW(L"psapi.dll");
        if (psapi) enum_mods = (enum_mods_fn)(void *)GetProcAddress(psapi, "EnumProcessModules");
    }
    if (!enum_mods) return 0;
    HMODULE mods[1024];
    DWORD needed = 0;
    if (!enum_mods(GetCurrentProcess(), mods, sizeof mods, &needed)) return 0;
    int32_t total = (int32_t)(needed / sizeof(HMODULE));
    if (total > 1024) total = 1024;
    if (total > max_mods) total = max_mods;
    int32_t count = 0;
    size_t pos = 0;
    wchar_t wbuf[1024];
    for (int32_t i = 0; i < total; i++) {
        DWORD wlen = GetModuleFileNameW(mods[i], wbuf, 1024);
        if (wlen == 0 || wlen >= 1024) continue;
        int u8len = WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)wlen, NULL, 0, NULL, NULL);
        if (u8len <= 0 || pos + (size_t)u8len + 1 > paths_cap) break;
        WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)wlen, paths + pos, u8len, NULL, NULL);
        paths[pos + (size_t)u8len] = 0;
        bases[count++] = (uint64_t)(uintptr_t)mods[i];
        pos += (size_t)u8len + 1;
    }
    return count;
#else
    (void)bases;
    (void)paths;
    (void)paths_cap;
    (void)max_mods;
    return 0;
#endif
}

/* ---- Code patches -------------------------------------------------------
 * Every patch libcinder makes while Discord runs goes through here: native
 * plugins' hooks and sdk_native's patch_code, video's call site, views'
 * slots and the audio tap's imports. One lock covers each page's protection
 * change, the write and putting the protection back, so one patcher can't
 * make a page read-only under another's write, or read a protection another
 * has just made writable and leave it so. */

/* The most one patch writes: at most two pages, each given back its own
 * protection. */
#define PATCH_MAX 4096

#if defined(__x86_64__) || defined(__aarch64__) || defined(_M_X64) || defined(_M_ARM64)
static volatile int patch_lock;

static void relax(void) {
#ifdef _WIN32
    SwitchToThread();
#else
    sched_yield();
#endif
}

static void flush_icache(uint64_t addr, size_t n) {
#ifdef _WIN32
    FlushInstructionCache(GetCurrentProcess(), (void *)(uintptr_t)addr, n);
#elif defined(__APPLE__)
    sys_icache_invalidate((void *)(uintptr_t)addr, n);
#elif defined(__aarch64__)
    __builtin___clear_cache((char *)(uintptr_t)addr, (char *)(uintptr_t)(addr + n));
#else
    (void)addr;
    (void)n;
#endif
}

#if defined(__x86_64__)
static int cas16(uint64_t at, uint64_t *expect, const uint64_t *value) {
    unsigned char ok;
    __asm__ __volatile__("lock cmpxchg16b %1\n\tsete %0"
                         : "=q"(ok), "+m"(*(volatile uint64_t(*)[2])at), "+a"(expect[0]), "+d"(expect[1])
                         : "b"(value[0]), "c"(value[1])
                         : "memory", "cc");
    return ok;
}
#endif

/* Swaps `n` writable bytes at `addr` from `old` (NULL: whatever is there)
 * to `now`, in code other threads may be running: one aligned 4-, 8- or
 * 16-byte compare-and-swap when the bytes sit inside one, so no thread runs
 * half a patch; byte by byte otherwise. Gives 0 when swapped, 1 when the
 * bytes there weren't `old`. */
static int swap_bytes(uint64_t addr, const unsigned char *old, const unsigned char *now, size_t n) {
    uint64_t block = (addr & 3) + n <= 4 ? 4 : (addr & 7) + n <= 8 ? 8 : 0;
#if defined(__x86_64__)
    if (block == 0 && (addr & 15) + n <= 16) block = 16;
#endif
    if (block == 0) {
        if (old && memcmp((void *)(uintptr_t)addr, old, n) != 0) return 1;
        memcpy((void *)(uintptr_t)addr, now, n);
        return 0;
    }
    uint64_t at = addr & ~(block - 1), k = addr - at;
    /* Retried while only bytes beside the patch change under it. */
    for (int tries = 0; tries < 1000; tries++) {
        uint64_t seen[2] = {0, 0}, next[2] = {0, 0};
        memcpy(seen, (void *)(uintptr_t)at, (size_t)block);
        if (old && memcmp((unsigned char *)seen + k, old, n) != 0) return 1;
        memcpy(next, seen, (size_t)block);
        memcpy((unsigned char *)next + k, now, n);
        int swapped = 0;
        if (block == 4) {
            uint32_t s32, n32;
            memcpy(&s32, seen, 4);
            memcpy(&n32, next, 4);
            swapped = __atomic_compare_exchange_n((uint32_t *)(uintptr_t)at, &s32, n32, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        } else if (block == 8) {
            swapped = __atomic_compare_exchange_n((uint64_t *)(uintptr_t)at, &seen[0], next[0], 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        }
#if defined(__x86_64__)
        else {
            swapped = cas16(at, seen, next);
        }
#endif
        if (swapped) return 0;
    }
    return 1;
}

#if defined(__linux__)
/* The mapping maps_prot read last. Only good while the lock is held, since
 * nothing else of libcinder's changes a protection then: each hold starts
 * without it. */
static uint64_t known_lo, known_hi;
static int known_prot = -1;

static void forget_maps(void) { known_prot = -1; }

struct maps {
    int fd;
    size_t len, pos;
    char buf[4096];
};

static int maps_char(struct maps *m) {
    if (m->pos == m->len) {
        ssize_t got;
        do got = read(m->fd, m->buf, sizeof m->buf);
        while (got < 0 && errno == EINTR);
        if (got <= 0) return -1;
        m->len = (size_t)got;
        m->pos = 0;
    }
    return (unsigned char)m->buf[m->pos++];
}

/* A hex number ending at `end`. -1 at the end of the file. */
static int maps_hex(struct maps *m, int end, uint64_t *out) {
    uint64_t v = 0;
    for (int c = maps_char(m); c != end; c = maps_char(m)) {
        if (c < 0) return -1;
        v = v * 16 + (uint64_t)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    }
    *out = v;
    return 0;
}

/* The protection of the mapping holding `addr`, from /proc/self/maps, or
 * -1 if it isn't mapped. Read with the lock held, so it's never a
 * protection another patch set for a moment. */
static int maps_prot(uint64_t addr) {
    if (known_prot >= 0 && addr >= known_lo && addr < known_hi) return known_prot;
    struct maps m;
    m.fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (m.fd < 0) return -1;
    m.len = m.pos = 0;
    int prot = -1;
    uint64_t lo, hi;
    while (maps_hex(&m, '-', &lo) == 0 && maps_hex(&m, ' ', &hi) == 0) {
        int r = maps_char(&m), w = maps_char(&m), x = maps_char(&m);
        if (x < 0) break;
        if (addr >= lo && addr < hi) {
            prot = (r == 'r' ? PROT_READ : 0) | (w == 'w' ? PROT_WRITE : 0) | (x == 'x' ? PROT_EXEC : 0);
            known_lo = lo;
            known_hi = hi;
            known_prot = prot;
            break;
        }
        int c = maps_char(&m);
        while (c >= 0 && c != '\n') c = maps_char(&m);
        if (c < 0) break;
    }
    close(m.fd);
    return prot;
}
#elif defined(__APPLE__)
static void forget_maps(void) {}
static int maps_prot(uint64_t addr) {
    mach_vm_address_t region = (mach_vm_address_t)addr;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t obj = MACH_PORT_NULL;
    if (mach_vm_region(mach_task_self(), &region, &size, VM_REGION_BASIC_INFO_64,
                       (vm_region_info_t)&info, &count, &obj) != KERN_SUCCESS)
        return -1;
    if (addr < (uint64_t)region || addr >= (uint64_t)(region + size)) return -1;
    return ((info.protection & VM_PROT_READ) ? PROT_READ : 0) |
           ((info.protection & VM_PROT_WRITE) ? PROT_WRITE : 0) |
           ((info.protection & VM_PROT_EXECUTE) ? PROT_EXEC : 0);
}
#else
static void forget_maps(void) {}
#ifndef _WIN32
/* No /proc/self/maps: callers give the protection. */
static int maps_prot(uint64_t addr) {
    (void)addr;
    return -1;
}
#endif
#endif

static void take_lock(void) {
    while (__sync_lock_test_and_set(&patch_lock, 1)) relax();
    forget_maps();
}

static void drop_lock(void) {
    forget_maps();
    __sync_lock_release(&patch_lock);
}

#ifdef __APPLE__
/* A patch to executable pages on macOS, where no page is writable and
 * executable at once and a signed one can't be made writable in place: the
 * change goes into a copy, which then takes the pages' place in one step. A
 * thread running them sees the old code or the new, never a page it can't
 * run. */
static int patch_code(uint64_t first, size_t span, uint64_t addr, const unsigned char *old, const unsigned char *now, size_t n) {
    mach_port_t self = mach_task_self();
    mach_vm_address_t copy = 0;
    if (mach_vm_allocate(self, &copy, span, VM_FLAGS_ANYWHERE) != KERN_SUCCESS) return 2;
    memcpy((void *)(uintptr_t)copy, (const void *)(uintptr_t)first, span);
    int rc = swap_bytes(copy + (addr - first), old, now, n);
    if (rc == 0) {
        mach_vm_address_t at = first;
        vm_prot_t cur = 0, max = 0;
        flush_icache(copy, span);
        if (mach_vm_protect(self, copy, span, 0, VM_PROT_READ | VM_PROT_EXECUTE) != KERN_SUCCESS ||
            mach_vm_remap(self, &at, span, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, self, copy, 0, &cur, &max,
                          VM_INHERIT_COPY) != KERN_SUCCESS)
            rc = 2;
        else
            flush_icache(addr, n);
    }
    mach_vm_deallocate(self, copy, span);
    return rc;
}
#endif

/* The patch, with the lock held. Each page is made writable, and stays
 * executable if it was, since other threads may be running it; then it
 * gets its own protection back. */
static int patch_locked(uint64_t addr, const unsigned char *old, const unsigned char *now, size_t n, int prot) {
#ifdef _WIN32
    /* VirtualProtect gives each page's protection, to put back. */
    (void)prot;
    uint64_t first = addr & ~(uint64_t)4095, last = (addr + n - 1) & ~(uint64_t)4095;
    DWORD p0, p1 = 0, back;
    if (!VirtualProtect((void *)(uintptr_t)first, 4096, PAGE_EXECUTE_READWRITE, &p0)) return 2;
    int rc = 2;
    if (last == first || VirtualProtect((void *)(uintptr_t)last, 4096, PAGE_EXECUTE_READWRITE, &p1)) {
        rc = swap_bytes(addr, old, now, n);
        if (last != first && !VirtualProtect((void *)(uintptr_t)last, 4096, p1, &back) && rc == 0) rc = 2;
    }
    if (!VirtualProtect((void *)(uintptr_t)first, 4096, p0, &back) && rc == 0) rc = 2;
    if (rc == 0) flush_icache(addr, n);
    return rc;
#else
    uint64_t size = (uint64_t)sysconf(_SC_PAGESIZE);
    uint64_t first = addr & ~(size - 1), last = (addr + n - 1) & ~(size - 1);
    int p0 = prot >= 0 ? prot : maps_prot(first);
    int p1 = last == first ? p0 : prot >= 0 ? prot : maps_prot(last);
    if (p0 < 0 || p1 < 0) return 2;
#ifdef __APPLE__
    if ((p0 | p1) & PROT_EXEC) return patch_code(first, (size_t)(last - first + size), addr, old, now, n);
#endif
    if (mprotect((void *)(uintptr_t)first, size, p0 | PROT_READ | PROT_WRITE) != 0) return 2;
    int rc = 2;
    if (last == first || mprotect((void *)(uintptr_t)last, size, p1 | PROT_READ | PROT_WRITE) == 0) {
        rc = swap_bytes(addr, old, now, n);
        if (last != first && mprotect((void *)(uintptr_t)last, size, p1) != 0 && rc == 0) rc = 2;
    }
    if (mprotect((void *)(uintptr_t)first, size, p0) != 0 && rc == 0) rc = 2;
    if (rc == 0) flush_icache(addr, n);
    return rc;
#endif
}

/* Swaps `n` bytes (1 to PATCH_MAX) at `addr` from `old` to `now`; with
 * `old` NULL, whatever is there. `prot` is the pages' protection to put
 * back, or -1 to read it from /proc/self/maps with the lock held, which
 * callers should prefer. Gives 0 when swapped, 1 when the bytes there
 * weren't `old`, 2 when the pages' protection couldn't be read or changed.
 * Exported from libcinder.so for sdk_native's patch_code. */
CINDER_EXPORT int cinder_native_patch(uint64_t addr, const unsigned char *old, const unsigned char *now, size_t n, int prot) {
    if (n == 0 || n > PATCH_MAX || !now) return 1;
    take_lock();
    int rc = patch_locked(addr, old, now, n, prot);
    drop_lock();
    return rc;
}

/* Swaps `count` aligned words with one hold of the lock, so a table of
 * slots reads /proc/self/maps about once: words[3i] is the slot,
 * words[3i + 1] what it must hold and words[3i + 2] what it gets.
 * results[i] is cinder_native_patch's answer for it, 2 for a slot that's 0
 * or not aligned. */
void cinder_native_patch_words(const uint64_t *words, size_t count, int32_t *results) {
    take_lock();
    for (size_t i = 0; i < count; i++) {
        const uint64_t *w = words + 3 * i;
        results[i] = w[0] == 0 || (w[0] & 7) != 0 ? 2 : patch_locked(w[0], (const unsigned char *)&w[1], (const unsigned char *)&w[2], 8, -1);
    }
    drop_lock();
}
#else
CINDER_EXPORT int cinder_native_patch(uint64_t addr, const unsigned char *old, const unsigned char *now, size_t n, int prot) {
    (void)addr;
    (void)old;
    (void)now;
    (void)n;
    (void)prot;
    return 2;
}
void cinder_native_patch_words(const uint64_t *words, size_t count, int32_t *results) {
    (void)words;
    for (size_t i = 0; i < count; i++) results[i] = 2;
}
#endif
