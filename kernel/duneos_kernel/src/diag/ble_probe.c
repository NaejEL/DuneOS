/*
 * BLE-01 measurement probe — compiled only into the opt-in measurement build
 * (DUNEOS_BLE_PROBE=1, sdkconfig.ble-probe). Procedure and results table:
 * docs/audit-ble-cost-2026-12.md.
 *
 * One run per boot, on its own task: boot finishes first (LEG-37, nothing is
 * added to main_task's depth), the operator has the delay to bring WiFi up or
 * leave it off, then each BT state is entered in turn and the internal heap
 * is read with duneos_meminfo(), the figure `free` prints. Results go to klog
 * and to /tmp/state/ble_probe. The stack is left running at the end: tearing
 * it down is not a measured state, and a one-shot build does not need it.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_bt.h"
#include "esp_err.h"
#include "esp_wifi.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

#include "duneos/ambient.h"
#include "duneos/driver_init.h"
#include "duneos/klog.h"
#include "duneos/meminfo.h"
#include "duneos/wifi.h"

#include "ble_probe_model.h"

#define TAG "ble_probe"
#define PROBE_PATH        AMBIENT_STATE_DIR "/ble_probe"
#define PROBE_STACK_BYTES 4096
#define PROBE_SETTLE_MS   1000
#define PROBE_SYNC_MS     5000
#define PROBE_SCAN_MS     5000

static SemaphoreHandle_t s_synced;
static volatile uint32_t s_adv_seen;

static void on_sync(void)
{
    xSemaphoreGive(s_synced);
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static int on_gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    if (event->type == BLE_GAP_EVENT_DISC) s_adv_seen++;
    return 0;
}

static void read_heap(uint32_t *free, uint32_t *largest)
{
    duneos_meminfo_t mi;
    duneos_meminfo(&mi);
    *free    = mi.internal_free;
    *largest = mi.internal_largest;
}

/* Pre-flight the next state; on refusal the cell records "preflight" so a
 * short heap is a result, not an abort inside the BT init path. */
static int enter_allowed(ble_probe_run_t *run, ble_probe_state_t st, const char *call)
{
    uint32_t free, largest;
    read_heap(&free, &largest);
    if (ble_probe_preflight(st, free, largest) == 0) return 1;

    char why[BLE_PROBE_NAME_MAX];
    snprintf(why, sizeof(why), "preflight:%lu/%lu",
             (unsigned long)free, (unsigned long)largest);
    ble_probe_record_err(run, call, why);
    return 0;
}

static void measure(ble_probe_run_t *run)
{
    uint32_t free, largest;
    vTaskDelay(pdMS_TO_TICKS(PROBE_SETTLE_MS));
    read_heap(&free, &largest);
    ble_probe_record_ok(run, free, largest);
}

static void run_controller(ble_probe_run_t *run)
{
    if (!enter_allowed(run, BLE_PROBE_ST_CONTROLLER, "esp_bt_controller_init")) return;

    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_bt_controller_init(&cfg);
    if (err != ESP_OK) {
        ble_probe_record_err(run, "esp_bt_controller_init", esp_err_to_name(err));
        return;
    }
    err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (err != ESP_OK) {
        ble_probe_record_err(run, "esp_bt_controller_enable", esp_err_to_name(err));
        return;
    }
    measure(run);
}

/* nimble_port_init() would init the controller again; the controller state
 * is already up, so only the host half (esp_nimble_init) is started here. */
static void run_scanning(ble_probe_run_t *run)
{
    if (!enter_allowed(run, BLE_PROBE_ST_SCANNING, "esp_nimble_init")) return;

    esp_err_t err = esp_nimble_init();
    if (err != ESP_OK) {
        ble_probe_record_err(run, "esp_nimble_init", esp_err_to_name(err));
        return;
    }
    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(host_task);

    if (xSemaphoreTake(s_synced, pdMS_TO_TICKS(PROBE_SYNC_MS)) != pdTRUE) {
        ble_probe_record_err(run, "ble_hs_sync", esp_err_to_name(ESP_ERR_TIMEOUT));
        return;
    }

    char rc_name[BLE_PROBE_NAME_MAX];
    uint8_t own_addr_type;
    int rc = ble_hs_id_infer_auto(0, &own_addr_type);
    if (rc != 0) {
        snprintf(rc_name, sizeof(rc_name), "BLE_HS_rc=%d", rc);
        ble_probe_record_err(run, "ble_hs_id_infer_auto", rc_name);
        return;
    }

    struct ble_gap_disc_params params;
    memset(&params, 0, sizeof(params));
    params.passive = 1;
    params.filter_duplicates = 1;
    rc = ble_gap_disc(own_addr_type, BLE_HS_FOREVER, &params, on_gap_event, NULL);
    if (rc != 0) {
        snprintf(rc_name, sizeof(rc_name), "BLE_HS_rc=%d", rc);
        ble_probe_record_err(run, "ble_gap_disc", rc_name);
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(PROBE_SCAN_MS));
    measure(run);
    ble_gap_disc_cancel();
}

static ble_probe_wifi_t wifi_state(void)
{
    wifi_mode_t mode;
    int initialised = esp_wifi_get_mode(&mode) == ESP_OK;
    int has_ip = 0;
#ifdef CONFIG_DUNEOS_DRV_WIFI
    duneos_net_info_t info;
    has_ip = initialised && duneos_wifi_get_info(&info) == 0;
#endif
    return ble_probe_wifi_classify(initialised, has_ip);
}

static void publish(const ble_probe_run_t *run)
{
    char line[160];

    mkdir(AMBIENT_STATE_DIR, 0755);
    int fd = open(PROBE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        klog_w(TAG, "cannot write %s: %s", PROBE_PATH, strerror(errno));

    for (int st = 0; st < BLE_PROBE_ST_COUNT; st++) {
        int n = ble_probe_format(run, (ble_probe_state_t)st, line, sizeof(line));
        if (n < 0) continue;
        klog_i(TAG, "%s", line);
        if (fd >= 0) {
            size_t len = strnlen(line, sizeof(line) - 1);
            line[len] = '\n';
            write(fd, line, len + 1);
        }
    }
    if (fd >= 0) close(fd);
}

static void probe_task(void *arg)
{
    (void)arg;
    ble_probe_run_t run;

    klog_i(TAG, "measuring in %d s: bring WiFi up now for the 'associated' rows",
           CONFIG_DUNEOS_DIAG_BLE_PROBE_DELAY_S);
    vTaskDelay(pdMS_TO_TICKS(CONFIG_DUNEOS_DIAG_BLE_PROBE_DELAY_S * 1000));

    ble_probe_begin(&run, wifi_state());
    if (run.wifi == BLE_PROBE_WIFI_UNASSOC)
        klog_w(TAG, "WiFi is up without an IP: this boot fills no cell of the matrix");

    measure(&run);
    if (ble_probe_next(&run) == BLE_PROBE_ST_CONTROLLER) run_controller(&run);
    if (ble_probe_next(&run) == BLE_PROBE_ST_SCANNING)   run_scanning(&run);

    publish(&run);
    klog_i(TAG, "done, %lu advertisements seen while scanning", (unsigned long)s_adv_seen);
    vTaskDelete(NULL);
}

static void ble_probe_register(void)
{
    s_synced = xSemaphoreCreateBinary();
    if (!s_synced ||
        xTaskCreate(probe_task, "ble_probe", PROBE_STACK_BYTES, NULL,
                    tskIDLE_PRIORITY + 2, NULL) != pdPASS)
        klog_e(TAG, "cannot start the probe task");
}

DUNEOS_DRIVER_REGISTER(9, ble_probe_register);
