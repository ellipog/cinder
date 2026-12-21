#define _GNU_SOURCE
#include "sockets.h"

#include <elf.h>
#include <string.h>

/* Searches what the loaded library maps read-only, segment by segment, since
 * the gaps between them may not be readable. */
uint64_t cinder_share_find(uint64_t base, const char *text, size_t n)
{
    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)(uintptr_t)base;
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_phentsize != sizeof(Elf64_Phdr))
        return 0;
    const Elf64_Phdr *ph = (const Elf64_Phdr *)(uintptr_t)(base + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD || !(ph[i].p_flags & PF_R) || (ph[i].p_flags & PF_W))
            continue;
        const void *at = memmem((const void *)(uintptr_t)(base + ph[i].p_vaddr), ph[i].p_filesz, text, n);
        if (at)
            return (uint64_t)(uintptr_t)at;
    }
    return 0;
}
