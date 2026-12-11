/*
 * kernel/duneos_kernel/src/diag/ble_probe_model.c — the BLE-01 probe's state
 * sequencing and result record, compiled from the shipped source.
 */

#include <errno.h>
#include <string.h>

#include "ble_probe_model.h"
#include "tassert.h"

static void test_wifi_classify(void)
{
    CHECK_INT(ble_probe_wifi_classify(0, 0), BLE_PROBE_WIFI_OFF);
    CHECK_INT(ble_probe_wifi_classify(0, 1), BLE_PROBE_WIFI_OFF);
    CHECK_INT(ble_probe_wifi_classify(1, 1), BLE_PROBE_WIFI_ASSOC);
    CHECK_INT(ble_probe_wifi_classify(1, 0), BLE_PROBE_WIFI_UNASSOC);
}

static void test_full_run_in_order(void)
{
    ble_probe_run_t run;
    ble_probe_begin(&run, BLE_PROBE_WIFI_ASSOC);

    CHECK_INT(ble_probe_next(&run), BLE_PROBE_ST_NOT_INIT);
    ble_probe_record_ok(&run, 150000, 90000);
    CHECK_INT(ble_probe_next(&run), BLE_PROBE_ST_CONTROLLER);
    ble_probe_record_ok(&run, 120000, 80000);
    CHECK_INT(ble_probe_next(&run), BLE_PROBE_ST_SCANNING);
    ble_probe_record_ok(&run, 90000, 40000);
    CHECK_INT(ble_probe_next(&run), BLE_PROBE_ST_COUNT);

    ble_probe_record_ok(&run, 1, 1);
    CHECK_INT(run.cells[BLE_PROBE_ST_SCANNING].free, 90000);

    for (int i = 0; i < BLE_PROBE_ST_COUNT; i++)
        CHECK_INT(run.cells[i].status, BLE_PROBE_CELL_MEASURED);
    CHECK_INT(run.cells[BLE_PROBE_ST_NOT_INIT].largest, 90000);
    CHECK_INT(run.cells[BLE_PROBE_ST_CONTROLLER].free, 120000);
}

static void test_failure_ends_the_run(void)
{
    ble_probe_run_t run;
    ble_probe_begin(&run, BLE_PROBE_WIFI_OFF);

    ble_probe_record_ok(&run, 150000, 90000);
    ble_probe_record_err(&run, "esp_bt_controller_init", "ESP_ERR_NO_MEM");

    CHECK_INT(ble_probe_next(&run), BLE_PROBE_ST_COUNT);
    CHECK_INT(run.cells[BLE_PROBE_ST_NOT_INIT].status, BLE_PROBE_CELL_MEASURED);
    CHECK_INT(run.cells[BLE_PROBE_ST_CONTROLLER].status, BLE_PROBE_CELL_FAILED);
    CHECK_INT(run.cells[BLE_PROBE_ST_SCANNING].status, BLE_PROBE_CELL_NOT_REACHED);
    CHECK_STR(run.cells[BLE_PROBE_ST_SCANNING].call, "esp_bt_controller_init");
    CHECK_STR(run.cells[BLE_PROBE_ST_SCANNING].err, "ESP_ERR_NO_MEM");

    ble_probe_record_err(&run, "late", "late");
    CHECK_STR(run.cells[BLE_PROBE_ST_CONTROLLER].call, "esp_bt_controller_init");
}

static void test_last_state_failure(void)
{
    ble_probe_run_t run;
    ble_probe_begin(&run, BLE_PROBE_WIFI_ASSOC);
    ble_probe_record_ok(&run, 1, 1);
    ble_probe_record_ok(&run, 2, 2);
    ble_probe_record_err(&run, "ble_gap_disc", "BLE_HS_rc=6");
    CHECK_INT(run.cells[BLE_PROBE_ST_CONTROLLER].status, BLE_PROBE_CELL_MEASURED);
    CHECK_INT(run.cells[BLE_PROBE_ST_SCANNING].status, BLE_PROBE_CELL_FAILED);
    CHECK_INT(ble_probe_next(&run), BLE_PROBE_ST_COUNT);
}

static void test_names_are_truncated_not_overflowed(void)
{
    char longname[200];
    memset(longname, 'x', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';

    ble_probe_run_t run;
    ble_probe_begin(&run, BLE_PROBE_WIFI_OFF);
    ble_probe_record_err(&run, longname, NULL);
    CHECK_INT(strlen(run.cells[0].call), BLE_PROBE_NAME_MAX - 1);
    CHECK_STR(run.cells[0].err, "?");
}

static void test_preflight(void)
{
    CHECK_INT(ble_probe_preflight(BLE_PROBE_ST_NOT_INIT, 0, 0), 0);

    CHECK_INT(ble_probe_preflight(BLE_PROBE_ST_CONTROLLER,
                                  BLE_PROBE_CTRL_MIN_FREE, BLE_PROBE_CTRL_MIN_LARGEST), 0);
    CHECK_INT(ble_probe_preflight(BLE_PROBE_ST_CONTROLLER,
                                  BLE_PROBE_CTRL_MIN_FREE - 1, BLE_PROBE_CTRL_MIN_LARGEST),
              -ENOMEM);
    CHECK_INT(ble_probe_preflight(BLE_PROBE_ST_CONTROLLER,
                                  BLE_PROBE_CTRL_MIN_FREE, BLE_PROBE_CTRL_MIN_LARGEST - 1),
              -ENOMEM);

    CHECK_INT(ble_probe_preflight(BLE_PROBE_ST_SCANNING,
                                  BLE_PROBE_NIMBLE_MIN_FREE, BLE_PROBE_NIMBLE_MIN_LARGEST), 0);
    CHECK_INT(ble_probe_preflight(BLE_PROBE_ST_SCANNING,
                                  BLE_PROBE_NIMBLE_MIN_FREE - 1, BLE_PROBE_NIMBLE_MIN_LARGEST),
              -ENOMEM);
    CHECK_INT(ble_probe_preflight(BLE_PROBE_ST_SCANNING,
                                  BLE_PROBE_NIMBLE_MIN_FREE, BLE_PROBE_NIMBLE_MIN_LARGEST - 1),
              -ENOMEM);

    CHECK_INT(ble_probe_preflight(BLE_PROBE_ST_COUNT, 1u << 20, 1u << 20), -EINVAL);
}

static void test_format(void)
{
    char buf[160];
    ble_probe_run_t run;

    ble_probe_begin(&run, BLE_PROBE_WIFI_ASSOC);
    CHECK_STR((ble_probe_format(&run, BLE_PROBE_ST_NOT_INIT, buf, sizeof(buf)), buf),
              "ble_probe wifi=assoc state=not-init pending");

    ble_probe_record_ok(&run, 123456, 65536);
    ble_probe_record_err(&run, "esp_bt_controller_init", "ESP_ERR_NO_MEM");

    int n = ble_probe_format(&run, BLE_PROBE_ST_NOT_INIT, buf, sizeof(buf));
    CHECK_STR(buf, "ble_probe wifi=assoc state=not-init internal_free=123456 internal_largest=65536");
    CHECK_INT(n, (int)strlen(buf));

    ble_probe_format(&run, BLE_PROBE_ST_CONTROLLER, buf, sizeof(buf));
    CHECK_STR(buf, "ble_probe wifi=assoc state=controller err=ESP_ERR_NO_MEM call=esp_bt_controller_init");

    ble_probe_format(&run, BLE_PROBE_ST_SCANNING, buf, sizeof(buf));
    CHECK_STR(buf, "ble_probe wifi=assoc state=nimble-scan err=ESP_ERR_NO_MEM "
                   "call=esp_bt_controller_init not-reached");

    ble_probe_begin(&run, BLE_PROBE_WIFI_OFF);
    ble_probe_record_ok(&run, 4294967295u, 0);
    ble_probe_format(&run, BLE_PROBE_ST_NOT_INIT, buf, sizeof(buf));
    CHECK_STR(buf, "ble_probe wifi=off state=not-init internal_free=4294967295 internal_largest=0");

    ble_probe_begin(&run, BLE_PROBE_WIFI_UNASSOC);
    ble_probe_format(&run, BLE_PROBE_ST_SCANNING, buf, sizeof(buf));
    CHECK_STR(buf, "ble_probe wifi=unassoc state=nimble-scan pending");

    CHECK_INT(ble_probe_format(&run, BLE_PROBE_ST_COUNT, buf, sizeof(buf)), -1);

    char tiny[8];
    n = ble_probe_format(&run, BLE_PROBE_ST_SCANNING, tiny, sizeof(tiny));
    CHECK(n > (int)sizeof(tiny));
    CHECK_INT(strlen(tiny), sizeof(tiny) - 1);
}

int main(void)
{
    test_wifi_classify();
    test_full_run_in_order();
    test_failure_ends_the_run();
    test_last_state_failure();
    test_names_are_truncated_not_overflowed();
    test_preflight();
    test_format();
    return t_report("test_ble_probe_model");
}
