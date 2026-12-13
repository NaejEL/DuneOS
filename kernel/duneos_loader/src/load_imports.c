#include "load_imports.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include "duneos/abi.h"
#include "duneos/elf_parse.h"
#include "duneos/klog.h"

static const char *TAG = "duneos/loader";

static const duneos_symbol_t *symbol_find(const char *name)
{
    for (const duneos_symbol_t *t = duneos_symbol_table_get(); t->name; t++) {
        if (strcmp(t->name, name) == 0) return t;
    }
    return NULL;
}

/* An undefined symbol the kernel does not export, or exports behind a
 * permission bit the app lacks (resolve_symbol returns NULL for both), used to
 * relocate to address 0 and the app loaded, crashing at its first call.
 * A missing export is -ENOENT; a permission denial alone is -EACCES; an
 * undefined symbol whose name lies outside the string table is -EINVAL.
 * STB_WEAK undefined symbols are skipped: the ELF rule is that they resolve to
 * 0, which the relocation pass already does, and apps/system/bin/reboot
 * (duneos_reboot_download) and apps/system/bin/usbmode
 * (duneos_usb_set_boot_mode) rely on it on boards without USB CDC.
 * noinline: inlined into duneos_loader_load() it would grow that frame, and
 * LEG-37 shows what a frame added on the main_task path costs. */
__attribute__((noinline))
int duneos_load_check_imports(const elf32_sym_t *symtab, int symcount,
                              const char *strtab, size_t strtab_size,
                              uint32_t permissions)
{
    int missing = 0, denied = 0;
    for (int i = 0; i < symcount; i++) {
        const elf32_sym_t *sym = &symtab[i];
        if (sym->st_shndx != SHN_UNDEF) continue;
        if (ELF32_ST_BIND(sym->st_info) == STB_WEAK) continue;
        const char *name = duneos_elf_string(strtab, strtab_size, sym->st_name);
        if (!name) {
            klog_e(TAG, "refusing image: symbol %d has a name offset outside the string table", i);
            return -EINVAL;
        }
        if (!name[0]) continue;
        const duneos_symbol_t *exp = symbol_find(name);
        if (!exp) {
            klog_e(TAG, "unresolved symbol: '%s'", name);
            missing++;
        } else if (exp->required_perm &&
                   !(permissions & exp->required_perm)) {
            klog_e(TAG, "permission denied: '%s' (need 0x%08lx, app has 0x%08lx)",
                   name, (unsigned long)exp->required_perm,
                   (unsigned long)permissions);
            denied++;
        }
    }
    if (missing || denied) {
        klog_e(TAG, "refusing image: %d unresolved, %d permission-denied symbol(s)",
               missing, denied);
        return missing ? -ENOENT : -EACCES;
    }
    return 0;
}
