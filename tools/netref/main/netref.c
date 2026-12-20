/* Stock ESP-IDF reference for the network ledger: the internal free and largest block at the
 * same points the DuneOS ledger reads. One firmware per mode (NETREF_MODE_STA or NETREF_MODE_AP),
 * so the station path and the soft-AP path are never measured on top of each other. The station
 * joins an open network and the soft-AP is open: no password and no saved network. */
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#define PEER_SSID "net-ram-peer"
#define AP_SSID "net-ram-ref"

#if !defined(NETREF_MODE_STA) && !defined(NETREF_MODE_AP)
#error "define NETREF_MODE_STA or NETREF_MODE_AP"
#endif

static volatile int s_up;

static void point(const char *name) {
  printf("NETREF %-22s free=%u largest=%u\n", name,
         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
  (void)arg;
  (void)data;
  if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) s_up = 1;
  if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) s_up = 1;
}

void app_main(void) {
  vTaskDelay(pdMS_TO_TICKS(2000));
#ifdef NETREF_MODE_STA
  printf("NETREF mode=sta\n");
#else
  printf("NETREF mode=ap\n");
#endif
  point("boot");

  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvs_flash_init();
  }
  esp_netif_init();
  esp_event_loop_create_default();
  point("netif_init");

  esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
#ifdef NETREF_MODE_STA
  esp_netif_create_default_wifi_sta();
#else
  esp_netif_create_default_wifi_ap();
#endif
  esp_wifi_init(&cfg);
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  point("wifi_init");

  wifi_config_t conf = {0};
#ifdef NETREF_MODE_STA
  strcpy((char *)conf.sta.ssid, PEER_SSID);
  conf.sta.threshold.authmode = WIFI_AUTH_OPEN;
  esp_wifi_set_mode(WIFI_MODE_STA);
  esp_wifi_set_config(WIFI_IF_STA, &conf);
  esp_wifi_start();
  esp_wifi_connect();
#else
  strcpy((char *)conf.ap.ssid, AP_SSID);
  conf.ap.ssid_len = strlen(AP_SSID);
  conf.ap.max_connection = 1;
  conf.ap.authmode = WIFI_AUTH_OPEN;
  esp_wifi_set_mode(WIFI_MODE_AP);
  esp_wifi_set_config(WIFI_IF_AP, &conf);
  esp_wifi_start();
#endif
  for (int i = 0; i < 400 && !s_up; i++) vTaskDelay(pdMS_TO_TICKS(50));
  vTaskDelay(pdMS_TO_TICKS(2000));
  printf("NETREF up=%d\n", s_up);
  point("up");

#ifdef NETREF_MODE_STA
  esp_wifi_disconnect();
#endif
  esp_wifi_stop();
  esp_wifi_deinit();
  vTaskDelay(pdMS_TO_TICKS(2000));
  point("stopped_and_deinit");
  printf("NETREF done\n");
  for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}
