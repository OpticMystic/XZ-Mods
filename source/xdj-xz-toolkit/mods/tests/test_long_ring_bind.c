/* SPDX-License-Identifier: MIT */
/* Preloaded into long_ring_bind_player.c with the real loader: it changes the player's import of snd_pcm_writei to a function of
 * its own that calls the library's, as block_order.c does on the unit before the player has made its first call.
 *   XZ_BIND=address  the library's function is taken by its address in this code, as the first build did: that address is the
 *                    player's stub, the stub leads here again. Leaves with 42 at the sixth turn; on the unit it never left.
 *   XZ_BIND=library  asked of the library by name (xz_block_ring_library): 0.
 *   XZ_BIND=player   the same, told that the whole address space is the player's: refused, 7. */
#define _GNU_SOURCE
#define XZ_BLOCK_ORDER_NO_RUNTIME
#include "../block_order.c"
#include <elf.h>
#include <link.h>
#include <stdlib.h>
#include <unistd.h>
extern long snd_pcm_writei(void *pcm, const void *sound, unsigned long frames) __attribute__((weak));
static long (*library_write)(void *, const void *, unsigned long);
static int turns;
static long write_in_turn(void *pcm, const void *sound, unsigned long frames)
{
    if (++turns > 5) _exit(42);
    const long result = library_write(pcm, sound, frames);
    turns = 0;
    return result;
}
static int first_program(struct dl_phdr_info *info, size_t size, void *found)
{
    (void)size;
    const ElfW(Dyn) *dynamic = NULL;
    for (int i = 0; i < info->dlpi_phnum; i++) if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) dynamic = (const ElfW(Dyn) *)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
    if (!dynamic) return 1;
    const ElfW(Sym) *symbols = NULL; const char *names = NULL; const char *slots = NULL; size_t bytes = 0; int with_addend = 0;
    for (; dynamic->d_tag != DT_NULL; dynamic++) switch (dynamic->d_tag) {
        case DT_SYMTAB: symbols = (const ElfW(Sym) *)dynamic->d_un.d_ptr; break;
        case DT_STRTAB: names = (const char *)dynamic->d_un.d_ptr; break;
        case DT_JMPREL: slots = (const char *)dynamic->d_un.d_ptr; break;
        case DT_PLTRELSZ: bytes = dynamic->d_un.d_val; break;
        case DT_PLTREL: with_addend = dynamic->d_un.d_val == DT_RELA; break;
        default: break;
    }
    if (!symbols || !names || !slots) return 1;
    const size_t each = with_addend ? sizeof(ElfW(Rela)) : sizeof(ElfW(Rel));
    for (size_t at = 0; at < bytes; at += each) {
        const ElfW(Rel) *slot = (const ElfW(Rel) *)(slots + at); /* a Rela begins alike */
#if __ELF_NATIVE_CLASS == 64
        const size_t symbol = ELF64_R_SYM(slot->r_info);
#else
        const size_t symbol = ELF32_R_SYM(slot->r_info);
#endif
        if (!strcmp(names + symbols[symbol].st_name, "snd_pcm_writei")) *(void ***)found = (void **)(info->dlpi_addr + slot->r_offset);
    }
    return 1; /* the first is the program itself */
}
__attribute__((constructor)) static void start(void)
{
    const char *how = getenv("XZ_BIND");
    void **import = NULL;
    dl_iterate_phdr(first_program, &import);
    if (!how || !import) _exit(3);
    if (!strcmp(how, "address")) library_write = snd_pcm_writei;
    else library_write = (long (*)(void *, const void *, unsigned long))xz_block_ring_library("libxzlongringbind.so", "snd_pcm_writei", 0, !strcmp(how, "player") ? UINTPTR_MAX : 0);
    if (!library_write) _exit(7);
    if (xz_block_ring_library("libxznotloaded.so", "snd_pcm_writei", 0, 0) || xz_block_ring_library("libxzlongringbind.so", "snd_pcm_readi", 0, 0)) _exit(8);
    *import = (void *)write_in_turn;
}
