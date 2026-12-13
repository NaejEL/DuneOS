/*
 * LOADER-01: the loader's own import check (kernel/duneos_loader/src/
 * load_imports.c, compiled as shipped) against a stub export table. Every ELF
 * symbol table is built in the test body.
 */

#include "load_imports.h"
#include "duneos/abi.h"
#include "tassert.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const duneos_symbol_t k_table[] = {
    { "duneos_open",  (void *)1, 0 },
    { "duneos_write", (void *)2, 0 },
    { "gated_net",    (void *)3, 1u << 4 },
    { NULL, NULL, 0 },
};

const duneos_symbol_t *duneos_symbol_table_get(void) { return k_table; }

static char s_log[2048];
static int  s_log_lines;

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    va_list ap;
    size_t n = strlen(s_log);
    (void)tag;
    if (level != 'E') return;
    va_start(ap, fmt);
    vsnprintf(s_log + n, sizeof s_log - n, fmt, ap);
    va_end(ap);
    strncat(s_log, "\n", sizeof s_log - strlen(s_log) - 1);
    s_log_lines++;
}

static const char k_strtab[] =
    "\0duneos_open\0missing_a\0missing_b\0duneos_write\0weak_sym\0common_sym"
    "\0gated_net";
#define N_OPEN   1
#define N_MISS_A 13
#define N_MISS_B 23
#define N_WRITE  33
#define N_WEAK   46
#define N_COMMON 55
#define N_GATED  66

static elf32_sym_t sym(uint32_t name, uint8_t bind, uint16_t shndx)
{
    elf32_sym_t s;
    memset(&s, 0, sizeof s);
    s.st_name  = name;
    s.st_info  = (uint8_t)(bind << 4);
    s.st_shndx = shndx;
    return s;
}

static int run_perm(const elf32_sym_t *t, int n, uint32_t perms)
{
    s_log[0] = '\0';
    s_log_lines = 0;
    return duneos_load_check_imports(t, n, k_strtab, sizeof k_strtab - 1,
                                   perms);
}

static int run(const elf32_sym_t *t, int n)
{
    return run_perm(t, n, 0);
}

static void test_exported_accepted(void)
{
    elf32_sym_t t[] = { sym(0, 0, 0), sym(N_OPEN, 1, SHN_UNDEF),
                        sym(N_WRITE, 1, SHN_UNDEF) };
    CHECK_INT(run(t, 3), 0);
    CHECK_INT(s_log_lines, 0);
}

static void test_missing_refused_and_logged(void)
{
    elf32_sym_t t[] = { sym(N_OPEN, 1, SHN_UNDEF), sym(N_MISS_A, 1, SHN_UNDEF) };
    CHECK_INT(run(t, 2), -ENOENT);
    CHECK(strstr(s_log, "'missing_a'") != NULL);
    CHECK(strstr(s_log, "1 unresolved") != NULL);
}

static void test_every_missing_name_logged(void)
{
    elf32_sym_t t[] = { sym(N_MISS_A, 1, SHN_UNDEF), sym(N_OPEN, 1, SHN_UNDEF),
                        sym(N_MISS_B, 1, SHN_UNDEF) };
    CHECK_INT(run(t, 3), -ENOENT);
    CHECK(strstr(s_log, "'missing_a'") != NULL);
    CHECK(strstr(s_log, "'missing_b'") != NULL);
    CHECK(strstr(s_log, "2 unresolved") != NULL);
}

static void test_weak_undefined_skipped(void)
{
    elf32_sym_t t[] = { sym(N_WEAK, 2, SHN_UNDEF) };
    CHECK_INT(run(t, 1), 0);
    CHECK_INT(s_log_lines, 0);
}

static void test_defined_symbols_skipped(void)
{
    elf32_sym_t t[] = { sym(N_MISS_A, 1, 5), sym(N_COMMON, 1, SHN_COMMON),
                        sym(N_MISS_B, 1, 0xfff1) };
    CHECK_INT(run(t, 3), 0);
    CHECK_INT(s_log_lines, 0);
}

static void test_bad_name_offset_refused(void)
{
    elf32_sym_t t[] = { sym(0xffff, 1, SHN_UNDEF) };
    CHECK_INT(run(t, 1), -EINVAL);
    CHECK_INT(s_log_lines, 1);
}

static void test_permission_denied_refused_and_logged(void)
{
    elf32_sym_t t[] = { sym(N_OPEN, 1, SHN_UNDEF), sym(N_GATED, 1, SHN_UNDEF) };
    CHECK_INT(run_perm(t, 2, 0), -EACCES);
    CHECK(strstr(s_log, "permission denied: 'gated_net'") != NULL);
    CHECK_INT(run_perm(t, 2, 1u << 3), -EACCES);
}

static void test_permission_held_accepted(void)
{
    elf32_sym_t t[] = { sym(N_GATED, 1, SHN_UNDEF) };
    CHECK_INT(run_perm(t, 1, 1u << 4), 0);
    CHECK_INT(s_log_lines, 0);
}

static void test_missing_wins_over_denied(void)
{
    elf32_sym_t t[] = { sym(N_GATED, 1, SHN_UNDEF), sym(N_MISS_A, 1, SHN_UNDEF) };
    CHECK_INT(run_perm(t, 2, 0), -ENOENT);
}

static void test_weak_gated_skipped(void)
{
    elf32_sym_t t[] = { sym(N_GATED, 2, SHN_UNDEF) };
    CHECK_INT(run_perm(t, 1, 0), 0);
}

int main(void)
{
    test_permission_denied_refused_and_logged();
    test_permission_held_accepted();
    test_missing_wins_over_denied();
    test_weak_gated_skipped();
    test_exported_accepted();
    test_missing_refused_and_logged();
    test_every_missing_name_logged();
    test_weak_undefined_skipped();
    test_defined_symbols_skipped();
    test_bad_name_offset_refused();
    return t_report("test_load_imports");
}
