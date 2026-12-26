/* The radio through ESP-IDF's own esp_wifi wrapper and default event loop (wifi_backend.h). */
#include "wifi_backend.h"
#include "wifi_events.h"
#include "wifi_shared.h"

#include "duneos/klog.h"

#include "esp_event.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

static const char *TAG = "duneos/hal_wifi";

WIFI_EVENTS_ASSERT_SDK();

static bool s_listen;

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base != WIFI_EVENT) return;
    unsigned reason = 0;
    if (id == WIFI_EVENT_STA_DISCONNECTED && data)
        reason = ((const wifi_event_sta_disconnected_t *)data)->reason;
    int event = wifi_event_translate(id, reason);
    if (event >= 0) hal_wifi_deliver(event, reason);
}

static int shared_handler_register(void)
{
    esp_err_t a = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             on_wifi_event, NULL);
    if (a != ESP_OK) klog_w(TAG, "event handler register failed");
    return hal_wifi_errno(a);
}

static void shared_handler_unregister(void)
{
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event);
}

static int shared_nvs_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    return hal_wifi_errno(err);
}

static void shared_nvs_deinit(void)
{
    nvs_flash_deinit();
}

static int shared_loop_create(void)
{
    esp_err_t err = esp_event_loop_create_default();
    if (err == ESP_ERR_INVALID_STATE) return -EEXIST;
    return hal_wifi_errno(err);
}

static void shared_loop_delete(void)
{
    esp_event_loop_delete_default();
}

static const wifi_shared_ops_t s_shared_ops = {
    .nvs_init      = shared_nvs_init,
    .nvs_deinit    = shared_nvs_deinit,
    .loop_create   = shared_loop_create,
    .loop_delete   = shared_loop_delete,
    .handler_register   = shared_handler_register,
    .handler_unregister = shared_handler_unregister,
};

void wifi_backend_listen(void)
{
    s_listen = true;
    wifi_shared_handler_attach(&s_shared_ops, true);
}

int wifi_backend_up(void)
{
    const bool started_here = !wifi_shared_is_up();
    int rc = wifi_shared_up(&s_shared_ops);
    if (rc != 0) return rc;
    wifi_shared_handler_attach(&s_shared_ops, s_listen);

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&ic);
    if (err != ESP_OK && started_here) wifi_shared_down(&s_shared_ops);
    return hal_wifi_errno(err);
}

int wifi_backend_down(void)
{
    esp_err_t err = esp_wifi_deinit();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_INIT) return hal_wifi_errno(err);

    wifi_shared_down(&s_shared_ops);
    return 0;
}
