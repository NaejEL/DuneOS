/* abort() and a failed assert of the kernel's C library: the text each one gives, with and without the texts of the
 * assert, with the flash's caches on and off. */
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "tassert.h"

void __attribute__((noreturn)) our_abort(void);
void __attribute__((noreturn)) our_assert_func(const char *file, int line, const char *func, const char *expr);

static jmp_buf     s_back;
static char        s_text[200];
static bool        s_cache = true;
static const char *s_task  = "launcher";

void __attribute__((noreturn)) esp_system_abort(const char *text)
{
    snprintf(s_text, sizeof(s_text), "%s", text);
    longjmp(s_back, 1);
}
bool        spi_flash_cache_enabled(void) { return s_cache; }
bool        esp_ptr_in_drom(const void *p) { return p != NULL; }
void       *osal_task_current(void) { return (void *)s_task; }
const char *osal_task_name(void *handle) { (void)handle; return s_task; }

static const char *failed(const char *file, int line, const char *func, const char *expr)
{
    if (setjmp(s_back) == 0) our_assert_func(file, line, func, expr);
    return s_text;
}

/* The text with its address replaced by "@". */
static const char *no_address(void)
{
    static char out[200];
    unsigned    pc;
    int         len = 0;
    char       *at = strstr(s_text, "0x");
    if (!at || sscanf(at, "%x%n", &pc, &len) != 1) return "no address";
    snprintf(out, sizeof(out), "%.*s@%s", (int)(at - s_text), s_text, at + len);
    return out;
}

int main(void)
{
    CHECK_STR(failed("a.c", 12, "f", "x > 0"), "assert failed: f a.c:12 (x > 0)");
    CHECK_STR(failed("a.c", 12, NULL, "x > 0"), "assert failed:  a.c:12 (x > 0)");      /* __assert() */

    failed(NULL, 0, NULL, NULL);
    CHECK_STR(no_address(), "assert failed: PC @ in task launcher");
    s_task = NULL;                                      /* before the scheduler */
    failed(NULL, 0, NULL, NULL);
    CHECK_STR(no_address(), "assert failed: PC @");
    s_task = "launcher";

    s_cache = false;                                    /* nothing in flash is read, and no code there runs */
    failed(NULL, 0, NULL, NULL);
    CHECK_STR(no_address(), "assert failed: PC @");
    failed("a.c", 12, "f", "x > 0");
    CHECK_STR(no_address(), "assert failed: @ <cached disabled>:12 (<cached disabled>)");
    s_cache = true;

    char expr[300];
    memset(expr, 'e', sizeof(expr) - 1);
    expr[sizeof(expr) - 1] = '\0';
    CHECK_INT((int)strlen(failed("a.c", 12, "f", expr)), 99);

    if (setjmp(s_back) == 0) our_abort();
    CHECK_STR(no_address(), "abort() was called at PC @ on core 1");
    return t_report("test_libc_abort");
}
