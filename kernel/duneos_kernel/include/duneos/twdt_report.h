#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The task-watchdog record (TWDT-01 D1).
 *
 * Pure encode/validate/format, so tests/host/test_twdt_report.c compiles the
 * shipped source. osal_esp_idf.c fills one in the TWDT interrupt, in RTC_NOINIT
 * memory, before the panic; the boot core formats it on the next boot. After a task-WDT
 * reset nothing else survives to say who starved the idle task.
 */

#define TWDT_NAME_MAX     16
#define TWDT_STARVED_MAX  4
#define TWDT_CPUS         2
#define TWDT_NO_PRIO      0xFFu   /* base priority not recorded */

#define TWDT_LINE_MAX     160

typedef struct {
    uint32_t magic;
    uint32_t uptime_ms;
    uint8_t  n_starved;
    uint8_t  prio[TWDT_CPUS];
    uint8_t  base[TWDT_CPUS];
    char     starved[TWDT_STARVED_MAX][TWDT_NAME_MAX];
    char     running[TWDT_CPUS][TWDT_NAME_MAX];
    uint32_t checksum;
} twdt_record_t;

void twdt_record_begin(twdt_record_t *r, uint32_t uptime_ms);

/* Names are cut to TWDT_NAME_MAX - 1 characters; a fifth starved name is dropped. */
void twdt_record_add_starved(twdt_record_t *r, const char *name);
void twdt_record_set_cpu(twdt_record_t *r, int cpu, const char *name,
                         uint8_t prio, uint8_t base_prio);

/* Writes the magic and the checksum last: a record caught half-written is rejected. */
void twdt_record_seal(twdt_record_t *r);

/*
 * Copies `src` to `out` and clears `src`'s magic when it holds a valid record,
 * so a record is reported once. False for bad magic or checksum.
 */
bool twdt_record_take(twdt_record_t *src, twdt_record_t *out);

/*
 * "previous reset: task watchdog — starved: <names>; CPU 0: '<task>' prio <p>;
 * CPU 1: '<task>' prio <p>", with "/<base>" after <p> when the base priority was
 * recorded. Returns the length written (snprintf semantics).
 */
int twdt_record_format(const twdt_record_t *r, char *buf, size_t len);

/* The scheduler's backend of the OSAL, from that interrupt: what a core runs, and its priority. NULL: no task yet. */
const char *osal_running_task(int cpu, uint8_t *prio);

/* osal_esp_idf.c: the boot-time reader of the RTC record. */
bool twdt_hook_take_boot_line(char *buf, size_t len);
