/*
 * NET-SVC-01: the mapping of duneos_wifi_ap_start()'s security fields to the HAL request.
 * wifi_ap_auth.c is pure, so it is compiled from the shipped source with no radio.
 */

#include <errno.h>
#include <stddef.h>

#include "duneos/abi.h"
#include "duneos/hal_wifi.h"
#include "duneos/wifi.h"
#include "wifi_ap_auth.h"
#include "tassert.h"

#define FULL (HAL_WIFI_AP_CAP_AP | HAL_WIFI_AP_CAP_SAE | HAL_WIFI_AP_CAP_GCMP)

static void expect(unsigned flags, hal_wifi_auth_t auth, hal_wifi_ap_cipher_t cipher, hal_wifi_ap_pmf_t pmf)
{
    hal_wifi_ap_sec_t s;
    CHECK_INT(wifi_ap_auth_resolve(flags, 0, FULL, &s), 0);
    CHECK_INT(s.auth, auth);
    CHECK_INT(s.cipher, cipher);
    CHECK_INT(s.pmf, pmf);
}

static int refuse(unsigned flags, unsigned caps)
{
    hal_wifi_ap_sec_t s;
    return wifi_ap_auth_resolve(flags, 0, caps, &s);
}

static void test_each_request_maps_to_its_hal_request(void)
{
    expect(DUNEOS_WIFI_AP_KM_WPA | DUNEOS_WIFI_AP_CIPHER_TKIP, HAL_WIFI_AUTH_WPA_PSK,
           HAL_WIFI_AP_CIPHER_TKIP, HAL_WIFI_AP_PMF_DEFAULT);
    expect(DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_CCMP, HAL_WIFI_AUTH_WPA2_PSK,
           HAL_WIFI_AP_CIPHER_CCMP, HAL_WIFI_AP_PMF_DEFAULT);
    expect(DUNEOS_WIFI_AP_KM_WPA_WPA2 | DUNEOS_WIFI_AP_CIPHER_TKIP_CCMP, HAL_WIFI_AUTH_WPA_WPA2_PSK,
           HAL_WIFI_AP_CIPHER_TKIP_CCMP, HAL_WIFI_AP_PMF_DEFAULT);
    expect(DUNEOS_WIFI_AP_KM_SAE | DUNEOS_WIFI_AP_CIPHER_CCMP | DUNEOS_WIFI_AP_PMF_REQUIRED,
           HAL_WIFI_AUTH_WPA3_PSK, HAL_WIFI_AP_CIPHER_CCMP, HAL_WIFI_AP_PMF_REQUIRED);
    expect(DUNEOS_WIFI_AP_KM_WPA2_SAE | DUNEOS_WIFI_AP_CIPHER_CCMP | DUNEOS_WIFI_AP_PMF_CAPABLE,
           HAL_WIFI_AUTH_WPA2_WPA3_PSK, HAL_WIFI_AP_CIPHER_CCMP, HAL_WIFI_AP_PMF_CAPABLE);
    expect(DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_GCMP256, HAL_WIFI_AUTH_WPA2_PSK,
           HAL_WIFI_AP_CIPHER_GCMP256, HAL_WIFI_AP_PMF_DEFAULT);
    expect(DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_GCMP, HAL_WIFI_AUTH_WPA2_PSK,
           HAL_WIFI_AP_CIPHER_GCMP, HAL_WIFI_AP_PMF_DEFAULT);
}

static void test_impossible_combinations_are_einval(void)
{
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_SAE | DUNEOS_WIFI_AP_CIPHER_TKIP | DUNEOS_WIFI_AP_PMF_REQUIRED, FULL),
              -EINVAL);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_SAE | DUNEOS_WIFI_AP_CIPHER_TKIP_CCMP | DUNEOS_WIFI_AP_PMF_REQUIRED,
                     FULL), -EINVAL);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_SAE | DUNEOS_WIFI_AP_CIPHER_CCMP, FULL), -EINVAL);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_SAE | DUNEOS_WIFI_AP_CIPHER_CCMP | DUNEOS_WIFI_AP_PMF_CAPABLE, FULL),
              -EINVAL);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_WPA2_SAE | DUNEOS_WIFI_AP_CIPHER_TKIP, FULL), -EINVAL);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_WPA2_SAE | DUNEOS_WIFI_AP_PMF_REQUIRED, FULL), -EINVAL);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_WPA | DUNEOS_WIFI_AP_CIPHER_GCMP, FULL), -EINVAL);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_WPA | DUNEOS_WIFI_AP_PMF_REQUIRED, FULL), -EINVAL);
    CHECK_INT(refuse(6u << DUNEOS_WIFI_AP_KM_SHIFT, FULL), -EINVAL);
    CHECK_INT(refuse(6u << DUNEOS_WIFI_AP_CIPHER_SHIFT, FULL), -EINVAL);
    CHECK_INT(refuse(3u << DUNEOS_WIFI_AP_PMF_SHIFT, FULL), -EINVAL);
}

static void test_what_the_radio_cannot_do_is_enotsup(void)
{
    unsigned no_gcmp = HAL_WIFI_AP_CAP_AP | HAL_WIFI_AP_CAP_SAE;
    unsigned no_sae = HAL_WIFI_AP_CAP_AP | HAL_WIFI_AP_CAP_GCMP;
    unsigned sae = DUNEOS_WIFI_AP_KM_SAE | DUNEOS_WIFI_AP_CIPHER_CCMP | DUNEOS_WIFI_AP_PMF_REQUIRED;

    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_GCMP, no_gcmp), -ENOTSUP);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_GCMP256, no_gcmp), -ENOTSUP);
    CHECK_INT(refuse(sae, no_sae), -ENOTSUP);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_WPA2_SAE | DUNEOS_WIFI_AP_PMF_CAPABLE, no_sae), -ENOTSUP);
    CHECK_INT(refuse(0, 0), -ENOTSUP);
    CHECK_INT(refuse(sae, 0), -ENOTSUP);

    hal_wifi_ap_sec_t s;
    CHECK_INT(wifi_ap_auth_resolve(0, 1, 0, &s), -ENOTSUP);
    CHECK_INT(refuse(DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_CCMP, no_gcmp), 0);
}

static void test_no_new_bits_is_what_the_radio_did_before(void)
{
    hal_wifi_ap_sec_t s;
    CHECK_INT(wifi_ap_auth_resolve(0, 0, FULL, &s), 0);
    CHECK_INT(s.auth, HAL_WIFI_AUTH_WPA2_PSK);
    CHECK_INT(s.cipher, HAL_WIFI_AP_CIPHER_DEFAULT);
    CHECK_INT(s.pmf, HAL_WIFI_AP_PMF_DEFAULT);

    CHECK_INT(wifi_ap_auth_resolve(DUNEOS_WIFI_AP_LINK_ONLY, 0, HAL_WIFI_AP_CAP_AP, &s), 0);
    CHECK_INT(s.auth, HAL_WIFI_AUTH_WPA2_PSK);

    CHECK_INT(wifi_ap_auth_resolve(DUNEOS_WIFI_AP_OPEN, 1, HAL_WIFI_AP_CAP_AP, &s), 0);
    CHECK_INT(s.auth, HAL_WIFI_AUTH_OPEN);
    CHECK_INT(wifi_ap_auth_resolve(DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_KM_WPA2, 1, FULL, &s), -EINVAL);
    CHECK_INT(wifi_ap_auth_resolve(DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_PMF_CAPABLE, 1, FULL, &s), -EINVAL);
}

static void test_the_status_reports_the_request(void)
{
    hal_wifi_ap_sec_t s;
    uint8_t km, ci;

    CHECK_INT(wifi_ap_auth_resolve(0, 0, FULL, &s), 0);
    wifi_ap_auth_report(&s, &km, &ci);
    CHECK_INT(km, 2);
    CHECK_INT(ci, 3);

    CHECK_INT(wifi_ap_auth_resolve(DUNEOS_WIFI_AP_KM_SAE | DUNEOS_WIFI_AP_PMF_REQUIRED, 0, FULL, &s), 0);
    CHECK_INT(s.cipher, HAL_WIFI_AP_CIPHER_CCMP);
    wifi_ap_auth_report(&s, &km, &ci);
    CHECK_INT(km, 4);
    CHECK_INT(ci, 2);

    CHECK_INT(wifi_ap_auth_resolve(DUNEOS_WIFI_AP_OPEN, 1, FULL, &s), 0);
    wifi_ap_auth_report(&s, &km, &ci);
    CHECK_INT(km, 0);
    CHECK_INT(ci, 0);
}

static void test_abi_and_layout(void)
{
    CHECK_INT(DUNEOS_ABI_VERSION, 19);
    CHECK_INT(sizeof(duneos_wifi_ap_status_t), 76);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, key_mgmt), 73);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, cipher), 74);
    CHECK_INT(DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY, 3);
    CHECK_INT(DUNEOS_WIFI_AP_SEC_MASK & 0xf, 0);
}

int main(void)
{
    test_each_request_maps_to_its_hal_request();
    test_impossible_combinations_are_einval();
    test_what_the_radio_cannot_do_is_enotsup();
    test_no_new_bits_is_what_the_radio_did_before();
    test_the_status_reports_the_request();
    test_abi_and_layout();
    return t_report("test_ap_auth");
}
