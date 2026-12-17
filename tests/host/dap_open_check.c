/* Host check for test_dap_section_gc.py: the shipped lib/elf reader opens a .dap
   and the loader-visible facts hold. Exit 0 when app_main sits in a loaded
   section at sh_addr 0 and, with argv[2] == "api", so does __duneos_api_ptr. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "duneos/elf_parse.h"
#include "duneos/loader_limits.h"

static int rd(void *c, long off, void *b, size_t n)
{
    FILE *f = c;
    if (fseek(f, off, SEEK_SET)) return -5;
    return fread(b, 1, n, f) == n ? 0 : -5;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    int want_api = argc > 2 && !strcmp(argv[2], "api");
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    duneos_elf_io_t io = { rd, f, (size_t)sz };
    duneos_elf_image_t img;
    duneos_elf_reject_t why;
    if (duneos_elf_image_open(&io, DUNEOS_LOADER_MACHINE_XTENSA,
                              DUNEOS_LOADER_MAX_SECTIONS, &img, &why)) {
        printf("open refused\n");
        return 1;
    }
    int main_ok = 0, api_ok = 0;
    for (int i = 0; i < img.hdr.e_shnum; i++) {
        elf32_shdr_t *sh = &img.shdrs[i];
        if (sh->sh_type != 2) continue;
        elf32_shdr_t *strsh = &img.shdrs[sh->sh_link];
        elf32_sym_t *syms = malloc(sh->sh_size);
        char *str = malloc(strsh->sh_size + 1);
        rd(f, sh->sh_offset, syms, sh->sh_size);
        rd(f, strsh->sh_offset, str, strsh->sh_size);
        str[strsh->sh_size] = 0;
        for (size_t k = 0; k < sh->sh_size / sizeof *syms; k++) {
            const char *n = duneos_elf_string(str, strsh->sh_size, syms[k].st_name);
            if (!n || !syms[k].st_shndx || syms[k].st_shndx >= img.hdr.e_shnum) continue;
            elf32_shdr_t *t = &img.shdrs[syms[k].st_shndx];
            int loaded = duneos_elf_classify_section(duneos_elf_section_name(&img, t),
                                                     t->sh_flags) != SEC_IGNORE;
            if (!strcmp(n, "app_main") && loaded && t->sh_addr == 0) main_ok = 1;
            if (!strcmp(n, "__duneos_api_ptr") && loaded && t->sh_addr == 0) api_ok = 1;
        }
        free(syms);
        free(str);
    }
    duneos_elf_image_close(&img);
    fclose(f);
    return main_ok && (api_ok || !want_api) ? 0 : 1;
}
