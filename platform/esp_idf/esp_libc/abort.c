/*
 * abort.c — abort() and a failed assert, in internal RAM: they may be called while a flash write has the caches off.
 * Then no text in flash is read, and an address says where. esp_system_abort() does the rest: the text to the console
 * and the log ring, the record, the reset.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "duneos/osal.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_private/cache_utils.h"
#include "esp_system.h"
#include "soc/soc_memory_layout.h"

/* From a return address to the call before it. */
#ifdef __XTENSA__
#define CALL_LEN 3
#else
#define CALL_LEN 4
#endif

typedef struct {
    char  *p;
    size_t left;
} line_t;

static void put(line_t *l, char c)
{
    if (l->left > 1) {
        *l->p++ = c;
        l->left--;
    }
    *l->p = '\0';
}

static void put_text(line_t *l, const char *s)
{
    while (s && *s) put(l, *s++);
}

static void put_number(line_t *l, uint32_t v, unsigned base)
{
    char     digits[11];
    unsigned n = 0;
    do {
        unsigned d = v % base;
        digits[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v /= base;
    } while (v);
    while (n) put(l, digits[--n]);
}

static void put_address(line_t *l, const void *return_address)
{
    put(l, '0');
    put(l, 'x');
    put_number(l, (uint32_t)(uintptr_t)return_address - CALL_LEN, 16);
}

void __attribute__((noreturn)) abort(void)
{
    static const DRAM_ATTR char at[] = "abort() was called at PC ", on[] = " on core ";
    char   text[56];
    line_t l = { text, sizeof(text) };
    put_text(&l, at);
    put_address(&l, __builtin_return_address(0));
    put_text(&l, on);
    put_number(&l, (uint32_t)esp_cpu_get_core_id(), 10);
    esp_system_abort(text);
}

void __attribute__((noreturn)) __assert_func(const char *file, int line, const char *func, const char *expr)
{
    static const DRAM_ATTR char failed[] = "assert failed: ", hidden[] = "<cached disabled>";
    static const DRAM_ATTR char pc[] = "PC ", task[] = " in task ";
    const bool flash = spi_flash_cache_enabled();
    char       text[CONFIG_LIBC_ASSERT_BUFFER_SIZE];
    line_t     l = { text, sizeof(text) };
    put_text(&l, failed);
    if (!file && !expr) {       /* the option that keeps no text of an assert */
        put_text(&l, pc);
        put_address(&l, __builtin_return_address(0));
        if (flash && osal_task_current()) {
            put_text(&l, task);
            put_text(&l, osal_task_name(NULL));
        }
        esp_system_abort(text);
    }
    if (func && !flash && esp_ptr_in_drom(func)) put_address(&l, __builtin_return_address(0));
    else if (func) put_text(&l, func);
    put(&l, ' ');
    put_text(&l, !flash && esp_ptr_in_drom(file) ? hidden : file);
    put(&l, ':');
    put_number(&l, (uint32_t)line, 10);
    put(&l, ' ');
    put(&l, '(');
    put_text(&l, !flash && esp_ptr_in_drom(expr) ? hidden : expr);
    put(&l, ')');
    esp_system_abort(text);
}
