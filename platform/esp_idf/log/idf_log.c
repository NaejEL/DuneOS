/*
 * idf_log.c — ESP-IDF's log functions, answered by DuneOS. The component has ESP-IDF's name for
 * it, `log`, and takes its place, with ESP-IDF's headers: ESP_LOGx() in its libraries, and the log
 * of the WiFi library, come here. No mutex, no tick, no heap. Only the calls that are made are
 * there; a missing one is a link error.
 */
#include "log_line.h"

#include "duneos/klog.h"
#include "duneos/sys_backend.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_private/log_level.h"
#include "esp_private/log_util.h"
#include "esp_private/startup_internal.h"
#include "esp_rom_serial_output.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

#include <string.h>

/* ---- where a line goes ----------------------------------------------------- */

#if CONFIG_LOG_VERSION != 1
#error "the lines are ESP-IDF's version 1: esp_log() gets the whole format"
#endif

static log_line_ops_t s_ops = { .console = duneos_sys_console_write, .ring = klog_foreign };

void duneos_sys_log_sink(void (*console)(const char *text, size_t n))
{
    s_ops.console = console;
}

void duneos_sys_console_error(const char *tag, const char *line)
{
    log_line_console(&s_ops, "E (%u) %s: %s", (unsigned)esp_log_timestamp(), tag, line);
}

void esp_log_va(esp_log_config_t config, const char *tag, const char *format, va_list args)
{
    static const char letter[] = " EWIDV";
    esp_log_level_t level = config.opts.log_level;
    if (level == ESP_LOG_NONE || level >= sizeof(letter) - 1 || !esp_log_is_tag_loggable(level, tag)) return;
    log_line(&s_ops, letter[level], tag, format, args);
}

void esp_log(esp_log_config_t config, const char *tag, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    esp_log_va(config, tag, format, ap);
    va_end(ap);
}

void esp_log_writev(esp_log_level_t level, const char *tag, const char *format, va_list args)
{
    esp_log_va(ESP_LOG_CONFIG_INIT(level), tag, format, args);
}

void esp_log_write(esp_log_level_t level, const char *tag, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    esp_log_va(ESP_LOG_CONFIG_INIT(level), tag, format, ap);
    va_end(ap);
}

/* ---- levels ---------------------------------------------------------------- */

esp_log_level_t esp_log_default_level = CONFIG_LOG_DEFAULT_LEVEL;

/* The tags whose level differs. The callers pass literals: the pointer is kept. */
#define TAGS 4
static struct {
    const char     *tag;
    esp_log_level_t level;
} s_tag[TAGS];

void esp_log_level_set(const char *tag, esp_log_level_t level)
{
    if (!strcmp(tag, "*")) {
        esp_log_default_level = level;
        memset(s_tag, 0, sizeof(s_tag));
        return;
    }
    int at = -1;
    for (int i = 0; i < TAGS; i++) {
        if (s_tag[i].tag && !strcmp(s_tag[i].tag, tag)) {
            at = i;
            break;
        }
        if (!s_tag[i].tag && at < 0) at = i;
    }
    if (at < 0) return;
    s_tag[at].level = level;
    s_tag[at].tag = tag;
}

esp_log_level_t esp_log_level_get(const char *tag)
{
    for (int i = 0; tag && i < TAGS; i++)
        if (s_tag[i].tag && !strcmp(s_tag[i].tag, tag)) return s_tag[i].level;
    return esp_log_default_level;
}

bool esp_log_is_tag_loggable(esp_log_level_t level, const char *tag)
{
    return esp_log_level_get(tag) >= level;
}

/* ---- the clock, and the start ---------------------------------------------- */

static DRAM_ATTR bool s_timer_runs;

/* Called with the flash cache off by ESP_EARLY_LOGx(). The cycle counter wraps within half a
 * minute: it serves until the timer runs. */
uint32_t IRAM_ATTR esp_log_early_timestamp(void)
{
    return esp_cpu_get_cycle_count() / (esp_rom_get_cpu_ticks_per_us() * 1000);
}

uint32_t IRAM_ATTR esp_log_timestamp(void)
{
    return s_timer_runs ? (uint32_t)(esp_timer_get_time() / 1000) : esp_log_early_timestamp();
}

/* The start-up text of ESP-IDF, which goes through the ROM: into the ring as well, from here to
 * duneos_boot_run(). It is older than the kernel's first line, so it leaves the ring first. On a
 * UART console this stays in place after it, for the text of a panic (sys_backend.h). */
static void early_putc(char c)
{
#if !CONFIG_ESP_CONSOLE_NONE
    esp_rom_output_putc(c);
#endif
    klog_put_raw(c);
}

void duneos_log_start(void)
{
    esp_rom_install_channel_putc(1, early_putc);
}

void duneos_log_clock_start(void)
{
    s_timer_runs = true;
}

ESP_SYSTEM_INIT_FN(init_log, CORE, BIT(0), 2)
{
    duneos_log_start();
    return ESP_OK;
}

/* esp_timer starts at 101. */
ESP_SYSTEM_INIT_FN(init_log_clock, CORE, BIT(0), 104)
{
    duneos_log_clock_start();
    return ESP_OK;
}

/* It would keep the log quiet while the cache is off; nothing here is called then. */
void esp_log_util_set_cache_enabled_cb(esp_log_cache_enabled_t func)
{
    (void)func;
}

/* The linker's reason to take this file, for the start functions above. */
void duneos_log_include(void)
{
}
