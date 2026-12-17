/* Stands in for a native plugin that hooked the engine's pa_stream_disconnect
 * import before the tap starts, in tests/audio_tap.calx. The test swaps the
 * slot through libcinder's patch helper, as a plugin's HOOK_SLOT does; this
 * finds the slot and counts the hook's calls. */
#define _GNU_SOURCE
#include <elf.h>
#include <link.h>
#include <stdint.h>
#include <string.h>

typedef int (*disconnect_fn)(void *);
static disconnect_fn real_disconnect;
static int calls;

static int hook_disconnect(void *s) {
    calls++;
    return real_disconnect(s);
}

struct find {
    const char *object;
    const char *name;
    uint64_t slot;
};

static int visit(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    struct find *f = data;
    if (!info->dlpi_name || !strstr(info->dlpi_name, f->object)) return 0;
    const ElfW(Dyn) *dyn = 0;
    for (int i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn) *)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
    if (!dyn) return 1;
    const ElfW(Sym) *syms = 0;
    const char *strs = 0;
    const ElfW(Rela) *rel = 0;
    size_t bytes = 0;
    for (const ElfW(Dyn) *d = dyn; d->d_tag != DT_NULL; d++) {
        ElfW(Addr) p = d->d_un.d_ptr < info->dlpi_addr ? info->dlpi_addr + d->d_un.d_ptr : d->d_un.d_ptr;
        if (d->d_tag == DT_SYMTAB) syms = (const ElfW(Sym) *)p;
        if (d->d_tag == DT_STRTAB) strs = (const char *)p;
        if (d->d_tag == DT_JMPREL) rel = (const ElfW(Rela) *)p;
        if (d->d_tag == DT_PLTRELSZ) bytes = d->d_un.d_val;
    }
    for (size_t k = 0; rel && syms && strs && k < bytes / sizeof *rel; k++)
        if (strcmp(strs + syms[ELF64_R_SYM(rel[k].r_info)].st_name, f->name) == 0)
            f->slot = info->dlpi_addr + rel[k].r_offset;
    return 1;
}

/* The address of the PLT slot for `name` in the loaded object whose path
 * contains `object`, or 0. */
uint64_t fake_hook_slot(const char *object, const char *name) {
    struct find f = {object, name, 0};
    dl_iterate_phdr(visit, &f);
    return f.slot;
}

/* Keeps what `slot` holds now as the function the hook calls on, and gives
 * the hook's address to put there. */
uint64_t fake_hook_prepare(uint64_t slot) {
    real_disconnect = *(disconnect_fn *)(uintptr_t)slot;
    return (uint64_t)(uintptr_t)hook_disconnect;
}

uint64_t fake_hook_read(uint64_t slot) { return *(uint64_t *)(uintptr_t)slot; }

int fake_hook_calls(void) { return calls; }
