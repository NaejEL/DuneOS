#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * BLE-01 measurement probe, pure half: the order of the BT states, the heap
 * pre-flight before each init call, and the text of the result record.
 *
 * No ESP-IDF, no FreeRTOS, so tests/host/test_ble_probe_model.c compiles the
 * shipped source. ble_probe.c makes the BT calls and feeds the answers here.
 * Only compiled into the opt-in measurement build (sdkconfig.ble-probe).
 */

typedef enum {
    BLE_PROBE_WIFI_OFF,      /* esp_wifi never initialised this boot     */
    BLE_PROBE_WIFI_ASSOC,    /* initialised and holding an IP            */
    BLE_PROBE_WIFI_UNASSOC,  /* initialised, no IP: not a cell of the matrix */
} ble_probe_wifi_t;

/* The three rows of docs/audit-ble-cost-2026-12.md this build can measure;
 * "BT not compiled" is the default build, read with `free`. */
typedef enum {
    BLE_PROBE_ST_NOT_INIT,
    BLE_PROBE_ST_CONTROLLER,
    BLE_PROBE_ST_SCANNING,
    BLE_PROBE_ST_COUNT,
} ble_probe_state_t;

typedef enum {
    BLE_PROBE_CELL_PENDING,
    BLE_PROBE_CELL_MEASURED,
    BLE_PROBE_CELL_FAILED,       /* this state's own call failed             */
    BLE_PROBE_CELL_NOT_REACHED,  /* an earlier state failed                  */
} ble_probe_cell_status_t;

#define BLE_PROBE_NAME_MAX 40

typedef struct {
    ble_probe_cell_status_t status;
    uint32_t free;
    uint32_t largest;
    char     err[BLE_PROBE_NAME_MAX];   /* esp_err name, or "preflight"     */
    char     call[BLE_PROBE_NAME_MAX];  /* the call that failed             */
} ble_probe_cell_t;

typedef struct {
    ble_probe_wifi_t wifi;
    ble_probe_cell_t cells[BLE_PROBE_ST_COUNT];
} ble_probe_run_t;

/* A failed controller or host init must come back as an error, not as an
 * ESP_ERROR_CHECK/SYSINIT abort that turns the cell into a reboot loop. NimBLE
 * asserts on its mempool allocations, so the probe refuses to start a state
 * below these watermarks and records the refusal as the cell's result. */
#define BLE_PROBE_CTRL_MIN_FREE        (24u * 1024u)
#define BLE_PROBE_CTRL_MIN_LARGEST     (8u * 1024u)
#define BLE_PROBE_NIMBLE_MIN_FREE      (24u * 1024u)
#define BLE_PROBE_NIMBLE_MIN_LARGEST   (8u * 1024u)

ble_probe_wifi_t ble_probe_wifi_classify(int wifi_initialised, int has_ip);

void ble_probe_begin(ble_probe_run_t *run, ble_probe_wifi_t wifi);

/* The next state to measure, or BLE_PROBE_ST_COUNT once the run is over. */
ble_probe_state_t ble_probe_next(const ble_probe_run_t *run);

/* 0 when the heap allows entering `st`, -ENOMEM otherwise. */
int ble_probe_preflight(ble_probe_state_t st, uint32_t free, uint32_t largest);

/* Both apply to the state ble_probe_next() returns; a failure marks every
 * later state NOT_REACHED with the same call and error, and ends the run. */
void ble_probe_record_ok(ble_probe_run_t *run, uint32_t free, uint32_t largest);
void ble_probe_record_err(ble_probe_run_t *run, const char *call, const char *err);

const char *ble_probe_state_name(ble_probe_state_t st);
const char *ble_probe_wifi_name(ble_probe_wifi_t wifi);

/* One line, no newline, for klog and /tmp/state/ble_probe. Returns the
 * snprintf length, or -1 for a state out of range. */
int ble_probe_format(const ble_probe_run_t *run, ble_probe_state_t st,
                     char *buf, size_t n);
