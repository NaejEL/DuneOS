#pragma once
#include <stdint.h>

/* The fault record. It lives in the `.kept` area, which neither the start-up code nor a
 * watchdog reboot clears, so the reporter that runs after the reboot can print it. */
#define BARE_REPORT_MAGIC 0x52504d46u

typedef enum {
    BARE_REPORT_NONE = 0,
    BARE_REPORT_CPU_FAULT = 1,
    BARE_REPORT_PANIC = 2,
    BARE_REPORT_REQUESTED = 3,
} bare_report_kind_t;

typedef struct {
    uint32_t magic;
    uint32_t kind;
    uint32_t core;
    uint32_t exc;
    uint32_t r[9];          /* r0-r3, r12, lr, pc, xpsr, the frame's address */
    uint32_t cfsr;
    uint32_t hfsr;
    uint32_t mmfar;
    uint32_t bfar;
    char task[24];
    char note[40];
    uint32_t check;
} bare_report_t;

/* The heartbeat state is kept too: after a hang with no record, it says which core stopped. */
typedef struct {
    uint32_t magic;
    uint32_t beat[2];
    uint32_t registered;
    uint32_t feed_ok;       /* last verdict of the feeder: bit n set when core n was fresh */
    uint32_t uptime_ms;
    char image[16];         /* the image that wrote it: a state of another image is not a hang of this one */
    uint32_t check;
} bare_kept_state_t;

/* What a session's image was doing, kept so that a reset in the middle of a test is named and the totals of a run
 * that ended can be printed by whoever connects late. */
typedef struct {
    uint32_t magic;
    char image[16];
    char test[24];          /* the test that started last */
    uint32_t run;
    uint32_t failed;
    uint32_t done;          /* 1 when bare_run_end() was called */
    uint32_t check;
} bare_run_t;

void bare_run_store(const bare_run_t *r);
int bare_run_load(bare_run_t *out);
void bare_kept_state_clear(void);

void bare_report_store(const bare_report_t *r);
/* Returns 1 and copies the record out when a valid one was kept; the record is then cleared. */
int bare_report_take(bare_report_t *out);
int bare_report_pending(void);
void bare_kept_state_store(const bare_kept_state_t *s);
int bare_kept_state_load(bare_kept_state_t *out);
uint32_t bare_report_checksum(const void *p, unsigned words);
