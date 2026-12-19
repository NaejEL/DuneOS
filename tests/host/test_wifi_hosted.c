/*
 * arch/xtensa_esp32s3/hal/hal_wifi_hosted.c — the WiFi HAL backend whose radio is an ESP32-C6
 * companion, compiled from the shipped source against a fake companion (stubs_hosted/ is the
 * slice of the ESP-IDF, esp_wifi_remote and esp_hosted headers it names). drv_wifi.c is linked
 * as shipped so a failed bring-up is seen from the driver's side too.
 *
 * What is pinned: the scan count comes from esp_wifi_scan_get_ap_num() and not from the records
 * call (the remote does not shrink *number); a scan the companion refuses or aborts is retried
 * after a disconnect, a bounded number of times; a dead link makes every call return an errno
 * and none abort; a bring-up that fails is an errno and can be retried.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/hal_lwip.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/wifi.h"
#include "lwip/lwip_fake.h"
#include "tassert.h"

/* The settle delay is the test's: it records what was asked and does not sleep. */
static unsigned s_slept_ms;
static void test_delay_ms(uint32_t ms) { s_slept_ms += ms; }
#define osal_delay_ms test_delay_ms

#include "../../arch/xtensa_esp32s3/hal/hal_wifi_hosted.c"

#undef osal_delay_ms

#define KIB 1024u
#define FAKE_RECORDS 20

enum link { LINK_UP, LINK_DOWN };

struct attempt {
    esp_err_t rc;
    uint32_t  done_status;
};

static struct {
    enum link link;
    int       hosted_init_rc, wifi_init_rc;
    int       hosted_init_calls, wifi_init_calls, start_calls;
    int       disconnect_calls, scan_calls, storage_ram, sdmmc_real_rc;
    int       set_mode_calls, set_config_calls;
    struct attempt script[8];
    int       script_n;
    uint16_t  ap_num;
    wifi_ap_record_t recs[FAKE_RECORDS];
    uint16_t  records_asked;
    esp_event_handler_t wifi_handler, hosted_handler;
    size_t    mem_free;
} g;

esp_event_base_t WIFI_EVENT = "WIFI_EVENT";
esp_event_base_t ESP_HOSTED_EVENT = "ESP_HOSTED_EVENT";
const ip4_addr_t lwip_fake_any = { 0 };

static char s_log[1024];

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag;
    size_t used = strlen(s_log);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_log + used, sizeof(s_log) - used, fmt, ap);
    va_end(ap);
    if (used + 1 < sizeof(s_log))
        strncat(s_log, "\n", sizeof(s_log) - strlen(s_log) - 1);
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof(*out));
    out->total_free = g.mem_free;
    out->largest_free = g.mem_free;
}

int hal_lwip_start(void) { return -ENOSYS; }
int duneos_getpid(void) { return 2; }
int hal_lwip_dhcps_start(void *n, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    (void)n; (void)a; (void)b; (void)c; (void)d;
    return -ENOTSUP;
}
int hal_lwip_dhcps_stop(void *n) { (void)n; return 0; }
int hal_lwip_dhcps_lease(const uint8_t m[6], uint32_t *ip) { (void)m; (void)ip; return -ENOENT; }

/* ---- the fake companion ------------------------------------------------- */

static esp_err_t answer(esp_err_t ok)
{
    return g.link == LINK_DOWN ? ESP_FAIL : ok;
}

esp_err_t esp_event_loop_create_default(void) { return ESP_ERR_INVALID_STATE; }

esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t id,
                                     esp_event_handler_t handler, void *arg)
{
    (void)id; (void)arg;
    if (base == WIFI_EVENT) g.wifi_handler = handler;
    else                    g.hosted_handler = handler;
    return ESP_OK;
}

int esp_hosted_init(void)
{
    g.hosted_init_calls++;
    return g.hosted_init_rc;
}

static int s_fw_read_rc;
static unsigned s_connect_calls;

int esp_hosted_get_coprocessor_fwversion(esp_hosted_coprocessor_fwver_t *v)
{
    v->major1 = 2; v->minor1 = 3; v->patch1 = 0;
    return s_fw_read_rc;
}

int esp_hosted_connect_to_slave(void)
{
    s_connect_calls++;
    return ESP_OK;
}

esp_err_t esp_wifi_init(const wifi_init_config_t *cfg)
{
    (void)cfg;
    g.wifi_init_calls++;
    return g.wifi_init_rc;
}
esp_err_t esp_wifi_set_mode(wifi_mode_t mode) { (void)mode; g.set_mode_calls++; return answer(ESP_OK); }
esp_err_t esp_wifi_set_storage(wifi_storage_t s)
{
    g.storage_ram = s == WIFI_STORAGE_RAM;
    return ESP_OK;
}
esp_err_t esp_wifi_start(void) { g.start_calls++; return answer(ESP_OK); }
esp_err_t esp_wifi_stop(void) { return answer(ESP_OK); }
esp_err_t esp_wifi_connect(void) { return answer(ESP_OK); }
esp_err_t esp_wifi_disconnect(void) { g.disconnect_calls++; return answer(ESP_OK); }
esp_err_t esp_wifi_set_config(wifi_interface_t i, wifi_config_t *c)
{
    (void)i; (void)c;
    g.set_config_calls++;
    return answer(ESP_OK);
}
esp_err_t esp_wifi_get_mac(wifi_interface_t ifx, uint8_t mac[6])
{
    (void)ifx;
    static const uint8_t m[6] = { 0x40, 0x4c, 0xca, 0x01, 0x02, 0x03 };
    memcpy(mac, m, 6);
    return answer(ESP_OK);
}

esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *cfg, bool block)
{
    (void)cfg; (void)block;
    int i = g.scan_calls++;
    if (g.link == LINK_DOWN) return ESP_FAIL;
    if (i >= g.script_n) i = g.script_n - 1;
    if (g.script[i].done_status != 0 && g.wifi_handler) {
        wifi_event_sta_scan_done_t done = { .status = g.script[i].done_status };
        g.wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &done);
    } else if (g.wifi_handler) {
        wifi_event_sta_scan_done_t done = { .status = 0 };
        g.wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &done);
    }
    return g.script[i].rc;
}
esp_err_t esp_wifi_scan_get_ap_num(uint16_t *n) { *n = g.ap_num; return answer(ESP_OK); }
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *out)
{
    g.records_asked = *n;
    memcpy(out, g.recs, (size_t)*n * sizeof(*out));
    return answer(ESP_OK);
}
esp_err_t esp_wifi_clear_ap_list(void) { return ESP_OK; }
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap)
{
    memset(ap, 0, sizeof(*ap));
    return answer(ESP_OK);
}

esp_err_t esp_wifi_internal_reg_rxcb(wifi_interface_t i, wifi_rxcb_t fn)
{
    (void)i; (void)fn;
    return answer(ESP_OK);
}
int esp_wifi_internal_tx(wifi_interface_t i, void *b, uint16_t len)
{
    (void)i; (void)b; (void)len;
    return g.link == LINK_DOWN ? -1 : 0;
}
void esp_wifi_internal_free_rx_buffer(void *b) { free(b); }


/* ---- lwIP is never reached: the failures under test stop before it ------- */

char *ip4addr_ntoa_r(const ip4_addr_t *a, char *buf, int buflen)
{
    (void)a; (void)buflen;
    return buf;
}
struct pbuf *pbuf_alloc(int layer, u16_t length, int type)
{
    (void)layer; (void)length; (void)type;
    return NULL;
}
struct pbuf *pbuf_clone(int layer, int type, struct pbuf *p)
{
    (void)layer; (void)type; (void)p;
    return NULL;
}
err_t pbuf_take(struct pbuf *p, const void *data, u16_t len)
{
    (void)p; (void)data; (void)len;
    return ERR_MEM;
}
void pbuf_free(struct pbuf *p) { (void)p; }
err_t etharp_output(struct netif *n, struct pbuf *p, const ip4_addr_t *ip)
{
    (void)n; (void)p; (void)ip;
    return ERR_OK;
}
err_t tcpip_input(struct pbuf *p, struct netif *inp)
{
    (void)p; (void)inp;
    return ERR_OK;
}
void netif_add_ext_callback(netif_ext_callback_t *cb, netif_ext_callback_fn fn)
{
    (void)cb; (void)fn;
}
void netif_remove_ext_callback(netif_ext_callback_t *cb) { (void)cb; }
err_t netifapi_netif_add(struct netif *n, const ip4_addr_t *ip, const ip4_addr_t *mask,
                         const ip4_addr_t *gw, void *state, netif_init_fn init,
                         netif_input_fn input)
{
    (void)n; (void)ip; (void)mask; (void)gw; (void)state; (void)init; (void)input;
    return ERR_MEM;
}
err_t netifapi_netif_remove(struct netif *n) { (void)n; return ERR_OK; }
err_t netifapi_netif_set_default(struct netif *n) { (void)n; return ERR_OK; }
err_t netifapi_netif_set_up(struct netif *n) { (void)n; return ERR_OK; }
err_t netifapi_netif_set_link_up(struct netif *n) { (void)n; return ERR_OK; }
err_t netifapi_netif_set_link_down(struct netif *n) { (void)n; return ERR_OK; }
err_t netifapi_dhcp_start(struct netif *n) { (void)n; return ERR_OK; }
err_t netifapi_dhcp_release_and_stop(struct netif *n) { (void)n; return ERR_OK; }

/* ---- tests -------------------------------------------------------------- */

static const hal_wifi_config_t STA = { .mode = HAL_WIFI_MODE_STA };

static void fresh(void)
{
    memset(&g, 0, sizeof(g));
    g.mem_free = 600u * KIB;
    g.sdmmc_real_rc = ESP_OK;
    s_slept_ms = 0;
    s_transport_started = false;
    s_handlers_registered = false;
    s_wifi_inited = false;
    s_link_connected = false;
    s_scan_aborted = false;
    s_event_cb = NULL;
    s_rx_cb = NULL;
    for (int i = 0; i < FAKE_RECORDS; i++) {
        g.recs[i].rssi = 0;
        snprintf((char *)g.recs[i].ssid, sizeof(g.recs[i].ssid), "stale-%d", i);
    }
}

static void scan_of_three(void)
{
    g.ap_num = 3;
    g.recs[0].rssi = -70;
    g.recs[1].rssi = -40;
    g.recs[2].rssi = -55;
    snprintf((char *)g.recs[0].ssid, 33, "far");
    snprintf((char *)g.recs[1].ssid, 33, "near");
    snprintf((char *)g.recs[2].ssid, 33, "mid");
    g.script_n = 1;
}

static void up(void)
{
    fresh();
    scan_of_three();
    CHECK_INT(hal_wifi_init(&STA), 0);
}

static void test_count_is_the_reported_one_not_the_buffer_size(void)
{
    up();
    hal_wifi_ap_info_t out[FAKE_RECORDS];
    int n = -1;
    CHECK_INT(hal_wifi_scan(out, FAKE_RECORDS, &n), 0);
    CHECK_INT(n, 3);
    CHECK_INT(g.records_asked, 3);
    CHECK_INT(out[0].rssi, -40);
    CHECK_INT(out[1].rssi, -55);
    CHECK_INT(out[2].rssi, -70);
    CHECK_STR(out[0].ssid, "near");
    CHECK_INT(g.scan_calls, 1);
}

static void test_the_caller_capacity_clamps_the_count(void)
{
    up();
    hal_wifi_ap_info_t out[2];
    int n = -1;
    CHECK_INT(hal_wifi_scan(out, 2, &n), 0);
    CHECK_INT(n, 2);
    CHECK_INT(g.records_asked, 2);
}

static void test_an_empty_air_is_zero_networks_not_an_error(void)
{
    up();
    g.ap_num = 0;
    hal_wifi_ap_info_t out[4];
    int n = -1;
    CHECK_INT(hal_wifi_scan(out, 4, &n), 0);
    CHECK_INT(n, 0);
}

static void test_a_refused_first_scan_is_retried_after_a_disconnect(void)
{
    up();
    int disc0 = g.disconnect_calls;
    g.script[0].rc = ESP_ERR_WIFI_STATE;
    g.script[1].rc = ESP_OK;
    g.script_n = 2;
    hal_wifi_ap_info_t out[8];
    int n = -1;
    CHECK_INT(hal_wifi_scan(out, 8, &n), 0);
    CHECK_INT(n, 3);
    CHECK_INT(g.scan_calls, 2);
    CHECK(g.disconnect_calls == disc0 + 1);
    CHECK_INT((int)s_slept_ms, 500);
}

static void test_an_aborted_first_scan_is_retried(void)
{
    up();
    g.script[0].rc = ESP_OK;
    g.script[0].done_status = 1;
    g.script[1].rc = ESP_OK;
    g.script_n = 2;
    hal_wifi_ap_info_t out[8];
    int n = -1;
    CHECK_INT(hal_wifi_scan(out, 8, &n), 0);
    CHECK_INT(n, 3);
    CHECK_INT(g.scan_calls, 2);
}

static void test_a_scan_the_companion_always_refuses_ends_after_three_attempts(void)
{
    up();
    g.script[0].rc = ESP_ERR_WIFI_STATE;
    hal_wifi_ap_info_t out[8];
    int n = 99;
    int rc = hal_wifi_scan(out, 8, &n);
    CHECK(rc < 0);
    CHECK_INT(rc, -EBUSY);
    CHECK_INT(n, 0);
    CHECK_INT(g.scan_calls, SCAN_ATTEMPTS);
    CHECK_INT(SCAN_ATTEMPTS, 3);
}

static void test_a_survey_takes_the_same_retry_path(void)
{
    up();
    g.script[0].rc = ESP_ERR_WIFI_STATE;
    g.script[1].rc = ESP_OK;
    g.script_n = 2;
    hal_wifi_ap_info_t out[8];
    int n = -1;
    CHECK_INT(hal_wifi_survey(out, 8, &n, true), 0);
    CHECK_INT(n, 3);
    CHECK_INT(g.scan_calls, 2);
}

static void test_a_dead_link_gives_an_errno_from_every_call_and_aborts_nothing(void)
{
    up();
    g.link = LINK_DOWN;

    hal_wifi_ap_info_t out[4];
    int n = 0;
    uint8_t mac[6];
    int8_t rssi;
    uint8_t frame[64] = { 0 };

    CHECK(hal_wifi_scan(out, 4, &n) < 0);
    CHECK(hal_wifi_survey(out, 4, &n, false) < 0);
    CHECK(hal_wifi_connect_sta("net", "pw") < 0);
    CHECK(hal_wifi_disconnect() < 0);
    CHECK(hal_wifi_start_ap("net", "pw", 6) < 0);
    CHECK(hal_wifi_get_rssi(&rssi) < 0);
    CHECK(hal_wifi_get_mac(mac) < 0);
    CHECK(hal_wifi_get_ap_info(out) < 0);
    CHECK(hal_wifi_stop() < 0);
    CHECK(hal_wifi_tx_packet(frame, sizeof(frame)) < 0);
    CHECK(hal_wifi_set_rx_cb(NULL, NULL) < 0);
    CHECK(hal_wifi_raw_ready() < 0);
    CHECK(hal_wifi_raw_tx(HAL_WIFI_IF_STA, frame, sizeof(frame)) < 0);
}

static void test_every_soft_ap_call_answers_not_supported_and_touches_no_radio_state(void)
{
    up();
    int modes = g.set_mode_calls, configs = g.set_config_calls, starts = g.start_calls;

    uint8_t mac[6];
    uint8_t ch;
    uint8_t macs[2][6];
    uint8_t frame[16] = { 0 };

    CHECK_INT(hal_wifi_start_ap("net", "passphrase1", 6), -ENOTSUP);
    CHECK_INT(hal_wifi_start_ap("net", NULL, 6), -ENOTSUP);
    CHECK_INT(hal_wifi_set_mode(HAL_WIFI_MODE_APSTA), -ENOTSUP);
    CHECK_INT(hal_wifi_set_mode(HAL_WIFI_MODE_STA), -ENOTSUP);
    CHECK_INT(hal_wifi_stop_ap(), -ENOTSUP);
    CHECK_INT(hal_wifi_get_ap_mac(mac), -ENOTSUP);
    CHECK_INT(hal_wifi_get_ap_channel(&ch), -ENOTSUP);
    CHECK_INT(hal_wifi_ap_stations(macs, 2), -ENOTSUP);
    CHECK_INT(hal_wifi_set_ap_rx_cb(NULL, NULL), -ENOTSUP);
    CHECK_INT(hal_wifi_ap_tx_packet(frame, sizeof(frame)), -ENOTSUP);

    CHECK_INT(g.set_mode_calls, modes);
    CHECK_INT(g.set_config_calls, configs);
    CHECK_INT(g.start_calls, starts);
}

static void test_a_failed_transport_is_an_errno_and_the_driver_says_minus_one(void)
{
    fresh();
    g.hosted_init_rc = ESP_FAIL;
    CHECK(hal_wifi_init(&STA) < 0);
    CHECK_INT(g.wifi_init_calls, 0);

    errno = 0;
    CHECK_INT(duneos_wifi_init(), -1);
}

static void test_a_companion_that_never_answers_is_a_timeout(void)
{
    fresh();
    g.wifi_init_rc = ESP_FAIL;
    CHECK_INT(hal_wifi_init(&STA), -ETIMEDOUT);
    CHECK_INT(duneos_wifi_init(), -1);
}

static void test_a_failed_bring_up_can_be_retried(void)
{
    fresh();
    g.hosted_init_rc = ESP_FAIL;
    CHECK(hal_wifi_init(&STA) < 0);
    g.hosted_init_rc = ESP_OK;
    CHECK_INT(hal_wifi_init(&STA), 0);
    CHECK_INT(g.hosted_init_calls, 2);
    CHECK_INT(hal_wifi_init(&STA), 0);
    CHECK_INT(g.hosted_init_calls, 2);
    CHECK_INT(g.wifi_init_calls, 1);
}

static void test_the_companions_own_association_is_dropped_and_nothing_is_stored(void)
{
    fresh();
    CHECK_INT(hal_wifi_init(&STA), 0);
    CHECK(g.storage_ram);
    CHECK(g.start_calls >= 1);
    CHECK(g.disconnect_calls >= 1);
}

static int s_real_calls;
esp_err_t __real_sdmmc_host_init(void) { s_real_calls++; return g.sdmmc_real_rc; }

static void test_the_sdmmc_controller_is_created_once_whoever_asks_first(void)
{
    fresh();
    s_sdmmc_host_created = false;
    s_real_calls = 0;
    g.sdmmc_real_rc = ESP_ERR_NO_MEM;
    CHECK_INT(__wrap_sdmmc_host_init(), ESP_ERR_NO_MEM);
    CHECK(!s_sdmmc_host_created);
    g.sdmmc_real_rc = ESP_OK;
    CHECK_INT(__wrap_sdmmc_host_init(), ESP_OK);
    g.sdmmc_real_rc = ESP_ERR_NOT_FOUND;
    CHECK_INT(__wrap_sdmmc_host_init(), ESP_OK);
    CHECK_INT(__wrap_sdmmc_host_init(), ESP_OK);
    CHECK_INT(s_real_calls, 2);
}

static int s_seen[8], s_seen_n;
static void record(int ev, void *ctx) { (void)ctx; s_seen[s_seen_n++] = ev; }

static void test_the_event_callback_gets_only_the_four_link_events(void)
{
    s_seen_n = 0;
    up();
    hal_wifi_set_event_cb(record, NULL);
    g.wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, NULL);
    g.wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &(wifi_event_sta_scan_done_t){ 0 });
    g.wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, NULL);
    CHECK_INT(s_seen_n, 2);
    CHECK_INT(s_seen[0], HAL_WIFI_EVENT_STA_CONNECTED);
    CHECK_INT(s_seen[1], HAL_WIFI_EVENT_STA_DISCONNECTED);
}

static void test_the_boot_log_says_what_the_slave_runs_against_the_pin(void)
{
    fresh();
    s_log[0] = '\0';
    s_fw_read_rc = ESP_OK;
    CHECK_INT(hal_wifi_init(&STA), 0);
    CHECK(strstr(s_log, "esp_hosted slave 2.3.0") != NULL);
    CHECK(strstr(s_log, "pinned 2.11.7: update-available") != NULL);

    fresh();
    s_log[0] = '\0';
    s_fw_read_rc = ESP_FAIL;
    CHECK_INT(hal_wifi_init(&STA), 0);
    CHECK(strstr(s_log, "slave version unreadable, pinned 2.11.7: unreadable") != NULL);
    s_fw_read_rc = ESP_OK;
}

static void test_the_update_link_is_brought_up_once_and_left_alone_by_the_wifi_stack(void)
{
    fresh();
    s_connect_calls = 0;
    CHECK_INT(hal_wifi_hosted_link_up(), 0);
    CHECK_INT(hal_wifi_hosted_link_up(), 0);
    CHECK_INT(g.hosted_init_calls, 1);
    CHECK_INT((int)s_connect_calls, 1);
}

int main(void)
{
    test_count_is_the_reported_one_not_the_buffer_size();
    test_the_caller_capacity_clamps_the_count();
    test_an_empty_air_is_zero_networks_not_an_error();
    test_a_refused_first_scan_is_retried_after_a_disconnect();
    test_an_aborted_first_scan_is_retried();
    test_a_scan_the_companion_always_refuses_ends_after_three_attempts();
    test_a_survey_takes_the_same_retry_path();
    test_a_dead_link_gives_an_errno_from_every_call_and_aborts_nothing();
    test_every_soft_ap_call_answers_not_supported_and_touches_no_radio_state();
    test_a_failed_transport_is_an_errno_and_the_driver_says_minus_one();
    test_a_companion_that_never_answers_is_a_timeout();
    test_a_failed_bring_up_can_be_retried();
    test_the_companions_own_association_is_dropped_and_nothing_is_stored();
    test_the_sdmmc_controller_is_created_once_whoever_asks_first();
    test_the_event_callback_gets_only_the_four_link_events();
    test_the_boot_log_says_what_the_slave_runs_against_the_pin();
    test_the_update_link_is_brought_up_once_and_left_alone_by_the_wifi_stack();
    return t_report("test_wifi_hosted");
}
