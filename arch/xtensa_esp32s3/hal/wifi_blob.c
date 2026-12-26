#include "wifi_blob.h"
#include "wifi_backend.h"
#include "wifi_events.h"

#include <errno.h>

#include "duneos/klog.h"
#include "duneos/osal.h"

#include "esp_event.h"
#include "esp_phy_init.h"
#include "esp_private/phy.h"
#include "esp_private/sleep_modem.h"
#include "esp_private/wifi.h"
#include "esp_wifi.h"
#include "esp_wpa.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

/* What ESP-IDF's wifi_init.c does under these options has no counterpart here. */
#if CONFIG_PM_ENABLE || CONFIG_FREERTOS_USE_TICKLESS_IDLE || CONFIG_ESP_PHY_MAC_BB_PD || \
    CONFIG_ESP_WIFI_SLP_IRAM_OPT || CONFIG_ESP_WIFI_SLP_BEACON_LOST_OPT || \
    CONFIG_ESP_WIFI_SLP_SAMPLE_BEACON_FEATURE || CONFIG_ESP_WIFI_ENHANCED_LIGHT_SLEEP || \
    CONFIG_ESP_WIFI_FTM_ENABLE || CONFIG_ESP_WIFI_NAN_SYNC_ENABLE || CONFIG_ESP_WIFI_ENABLE_ROAMING_APP || \
    !CONFIG_ESP_WIFI_SOFTAP_SUPPORT
#error "wifi_blob.c does not bring the radio up under this esp_wifi option (compare esp_wifi/src/wifi_init.c)"
#endif
_Static_assert(!(WIFI_FEATURE_CAPS & CONFIG_FEATURE_CACHE_TX_BUF_BIT) || WIFI_CACHE_TX_BUFFER_NUM > 0,
               "cache TX buffers are on and there is none");
WIFI_EVENTS_ASSERT_SDK();

/* In the blob, and in no header. */
extern uint8_t esp_wifi_get_user_init_flag_internal(void);

static const char *TAG = "duneos/wifi_blob";

static bool s_nvs;       /* our reference on NVS */
static bool s_powered;   /* our reference on the radio's power domain */
static bool s_phy;       /* our reference on the PHY's register store */
static bool s_driver;    /* the blob has been initialised, wholly or in part */
static bool s_up;

/* --- Events ----------------------------------------------------------------- */

ESP_EVENT_DEFINE_BASE(WIFI_EVENT);

/* The blob posts here through its table, the supplicant and the mesh library by name. */
esp_err_t esp_event_post(esp_event_base_t base, int32_t id, const void *data, size_t size,
                         TickType_t ticks)
{
    if (base != WIFI_EVENT) return ESP_OK;
    unsigned reason = 0;
    if (id == WIFI_EVENT_STA_DISCONNECTED && data && size >= sizeof(wifi_event_sta_disconnected_t))
        reason = ((const wifi_event_sta_disconnected_t *)data)->reason;
    int event = wifi_event_translate(id, reason);
    if (event < 0) return ESP_OK;
    if (wifi_blob_events_post(event, reason, osal_ticks_to_ms(ticks)) == 0) return ESP_OK;
    klog_w(TAG, "event %d lost", event);
    return ESP_ERR_TIMEOUT;
}

/* Only the mesh library asks for these, and nothing of it runs. */
esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t id, esp_event_handler_t handler, void *arg)
{
    (void)base; (void)id; (void)handler; (void)arg;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t esp_event_handler_unregister(esp_event_base_t base, int32_t id, esp_event_handler_t handler)
{
    (void)base; (void)id; (void)handler;
    return ESP_ERR_NOT_SUPPORTED;
}

void wifi_backend_listen(void)
{
}

/* --- Bring-up and shutdown -------------------------------------------------- */

/* NVS holds the PHY's calibration and what the blob stores of its own. */
static esp_err_t nvs_up(void)
{
    if (s_nvs) return ESP_OK;
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    s_nvs = err == ESP_OK;
    return err;
}

static esp_err_t driver_down(void)
{
    if (s_driver) {
        if (esp_wifi_get_user_init_flag_internal()) return ESP_ERR_WIFI_NOT_STOPPED;
        esp_wifi_internal_reg_rxcb(WIFI_IF_STA, NULL);
        esp_wifi_internal_reg_rxcb(WIFI_IF_AP, NULL);
        esp_supplicant_deinit();
        esp_err_t err = esp_wifi_deinit_internal();
        if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_INIT) return err;
        s_driver = false;
    }
    if (s_powered) esp_wifi_power_domain_off();
    if (s_phy) esp_phy_modem_deinit(SLEEP_MODEM_WIFI);
    s_powered = false;
    s_phy     = false;
    return ESP_OK;
}

static esp_err_t driver_up(void)
{
    esp_wifi_set_sleep_min_active_time(CONFIG_ESP_WIFI_SLP_DEFAULT_MIN_ACTIVE_TIME * 1000);
    esp_wifi_set_keep_alive_time(CONFIG_ESP_WIFI_SLP_DEFAULT_MAX_ACTIVE_TIME * 1000 * 1000);
    esp_wifi_set_sleep_wait_broadcast_data_time(CONFIG_ESP_WIFI_SLP_DEFAULT_WAIT_BROADCAST_DATA_TIME * 1000);
    esp_wifi_internal_set_log_level((wifi_log_level_t)CONFIG_LOG_MAXIMUM_LEVEL);

    esp_wifi_power_domain_on();
    s_powered = true;
    s_driver  = true;
    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init_internal(&cfg);
    if (err != ESP_OK) return err;
    esp_phy_modem_init(SLEEP_MODEM_WIFI);
    s_phy = true;
    return esp_supplicant_init();
}

int wifi_backend_up(void)
{
    if (s_up) return -EBUSY;
    esp_err_t err = nvs_up();
    if (err != ESP_OK) return hal_wifi_errno(err);

    int rc = wifi_blob_events_up(hal_wifi_deliver);
    if (rc == 0) {
        err  = driver_up();
        s_up = err == ESP_OK;
        rc   = hal_wifi_errno(err);
    }
    if (rc != 0) wifi_backend_down();
    return rc;
}

int wifi_backend_down(void)
{
    esp_err_t err = driver_down();
    if (err != ESP_OK) return hal_wifi_errno(err);
    s_up = false;
    wifi_blob_events_down();
    if (s_nvs) nvs_flash_deinit();
    s_nvs = false;
    return 0;
}

/* --- The names ESP-IDF's wifi_init.c gives the rest of the image -------------- */

esp_err_t esp_wifi_connect(void)
{
    return esp_wifi_connect_internal();
}

esp_err_t esp_wifi_disconnect(void)
{
    return esp_wifi_disconnect_internal();
}

/* The blob calls these through weak links; the empty ones keep its ranging, NAN and beacon-sampling
 * code out of the image. */
esp_err_t ieee80211_ftm_attach(void)                       { return ESP_OK; }
void      ftm_initiator_cleanup(void)                      { }
esp_err_t nan_start(void)                                  { return ESP_OK; }
esp_err_t nan_stop(void)                                   { return ESP_OK; }
int       nan_input(void *a, int b, int c)                 { (void)a; (void)b; (void)c; return 0; }
void      nan_sm_handle_event(void *a, int b)              { (void)a; (void)b; }
int       wifi_create_nan(void)                            { return 0; }
int       wifi_nan_set_config_local(wifi_nan_sync_config_t *p) { (void)p; return 0; }
esp_err_t nan_dp_post_tx(void *a, void *b)                 { (void)a; (void)b; return ESP_OK; }
void      nan_dp_delete_peer(void *p)                      { (void)p; }
void     *nan_dp_search_node(const uint8_t *p)             { (void)p; return NULL; }
void      nan_ndp_resp_timeout_process(void *p)            { (void)p; }
void      pm_beacon_offset_funcs_init(void)                { pm_beacon_offset_funcs_empty_init(); }
