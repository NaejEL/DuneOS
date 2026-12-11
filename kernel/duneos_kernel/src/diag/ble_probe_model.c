#include "ble_probe_model.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static void copy_name(char *dst, const char *src)
{
    snprintf(dst, BLE_PROBE_NAME_MAX, "%s", src ? src : "?");
}

ble_probe_wifi_t ble_probe_wifi_classify(int wifi_initialised, int has_ip)
{
    if (!wifi_initialised) return BLE_PROBE_WIFI_OFF;
    return has_ip ? BLE_PROBE_WIFI_ASSOC : BLE_PROBE_WIFI_UNASSOC;
}

void ble_probe_begin(ble_probe_run_t *run, ble_probe_wifi_t wifi)
{
    memset(run, 0, sizeof(*run));
    run->wifi = wifi;
}

ble_probe_state_t ble_probe_next(const ble_probe_run_t *run)
{
    for (int i = 0; i < BLE_PROBE_ST_COUNT; i++) {
        if (run->cells[i].status == BLE_PROBE_CELL_PENDING)
            return (ble_probe_state_t)i;
    }
    return BLE_PROBE_ST_COUNT;
}

int ble_probe_preflight(ble_probe_state_t st, uint32_t free, uint32_t largest)
{
    uint32_t min_free, min_largest;

    switch (st) {
    case BLE_PROBE_ST_CONTROLLER:
        min_free = BLE_PROBE_CTRL_MIN_FREE;
        min_largest = BLE_PROBE_CTRL_MIN_LARGEST;
        break;
    case BLE_PROBE_ST_SCANNING:
        min_free = BLE_PROBE_NIMBLE_MIN_FREE;
        min_largest = BLE_PROBE_NIMBLE_MIN_LARGEST;
        break;
    case BLE_PROBE_ST_NOT_INIT:
        return 0;
    default:
        return -EINVAL;
    }
    return (free >= min_free && largest >= min_largest) ? 0 : -ENOMEM;
}

void ble_probe_record_ok(ble_probe_run_t *run, uint32_t free, uint32_t largest)
{
    ble_probe_state_t st = ble_probe_next(run);
    if (st == BLE_PROBE_ST_COUNT) return;

    ble_probe_cell_t *c = &run->cells[st];
    c->status  = BLE_PROBE_CELL_MEASURED;
    c->free    = free;
    c->largest = largest;
}

void ble_probe_record_err(ble_probe_run_t *run, const char *call, const char *err)
{
    ble_probe_state_t st = ble_probe_next(run);
    if (st == BLE_PROBE_ST_COUNT) return;

    for (int i = st; i < BLE_PROBE_ST_COUNT; i++) {
        ble_probe_cell_t *c = &run->cells[i];
        c->status = (i == (int)st) ? BLE_PROBE_CELL_FAILED : BLE_PROBE_CELL_NOT_REACHED;
        copy_name(c->call, call);
        copy_name(c->err, err);
    }
}

const char *ble_probe_state_name(ble_probe_state_t st)
{
    switch (st) {
    case BLE_PROBE_ST_NOT_INIT:   return "not-init";
    case BLE_PROBE_ST_CONTROLLER: return "controller";
    case BLE_PROBE_ST_SCANNING:   return "nimble-scan";
    default:                      return "?";
    }
}

const char *ble_probe_wifi_name(ble_probe_wifi_t wifi)
{
    switch (wifi) {
    case BLE_PROBE_WIFI_OFF:     return "off";
    case BLE_PROBE_WIFI_ASSOC:   return "assoc";
    case BLE_PROBE_WIFI_UNASSOC: return "unassoc";
    default:                     return "?";
    }
}

int ble_probe_format(const ble_probe_run_t *run, ble_probe_state_t st,
                     char *buf, size_t n)
{
    if ((int)st < 0 || (int)st >= BLE_PROBE_ST_COUNT) return -1;

    const ble_probe_cell_t *c = &run->cells[st];
    const char *wifi  = ble_probe_wifi_name(run->wifi);
    const char *state = ble_probe_state_name(st);

    switch (c->status) {
    case BLE_PROBE_CELL_MEASURED:
        return snprintf(buf, n, "ble_probe wifi=%s state=%s internal_free=%lu internal_largest=%lu",
                        wifi, state, (unsigned long)c->free, (unsigned long)c->largest);
    case BLE_PROBE_CELL_FAILED:
        return snprintf(buf, n, "ble_probe wifi=%s state=%s err=%s call=%s",
                        wifi, state, c->err, c->call);
    case BLE_PROBE_CELL_NOT_REACHED:
        return snprintf(buf, n, "ble_probe wifi=%s state=%s err=%s call=%s not-reached",
                        wifi, state, c->err, c->call);
    default:
        return snprintf(buf, n, "ble_probe wifi=%s state=%s pending", wifi, state);
    }
}
