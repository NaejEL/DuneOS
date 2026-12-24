#include "wifi_ap_auth.h"

#include <errno.h>

#include "duneos/wifi.h"

static hal_wifi_ap_cipher_t cipher_of(unsigned flags, int *ok)
{
    unsigned v = (flags & DUNEOS_WIFI_AP_CIPHER_MASK) >> DUNEOS_WIFI_AP_CIPHER_SHIFT;
    *ok = v <= 5;
    return (hal_wifi_ap_cipher_t)v;
}

int wifi_ap_auth_resolve(unsigned flags, int open, unsigned caps, hal_wifi_ap_sec_t *out)
{
    out->auth = HAL_WIFI_AUTH_OPEN;
    out->cipher = HAL_WIFI_AP_CIPHER_DEFAULT;
    out->pmf = HAL_WIFI_AP_PMF_DEFAULT;

    if (!(caps & HAL_WIFI_AP_CAP_AP)) return -ENOTSUP;
    if (open) return (flags & DUNEOS_WIFI_AP_SEC_MASK) ? -EINVAL : 0;

    unsigned km = (flags & DUNEOS_WIFI_AP_KM_MASK) >> DUNEOS_WIFI_AP_KM_SHIFT;
    unsigned pmf_v = (flags & DUNEOS_WIFI_AP_PMF_MASK) >> DUNEOS_WIFI_AP_PMF_SHIFT;
    int cipher_ok;
    hal_wifi_ap_cipher_t cipher = cipher_of(flags, &cipher_ok);
    if (km > 5 || pmf_v > 2 || !cipher_ok) return -EINVAL;

    hal_wifi_ap_pmf_t pmf = (hal_wifi_ap_pmf_t)pmf_v;
    int gcmp = cipher == HAL_WIFI_AP_CIPHER_GCMP || cipher == HAL_WIFI_AP_CIPHER_GCMP256;
    int tkip = cipher == HAL_WIFI_AP_CIPHER_TKIP || cipher == HAL_WIFI_AP_CIPHER_TKIP_CCMP;

    switch (km) {
    case 0:
    case 2:
        out->auth = HAL_WIFI_AUTH_WPA2_PSK;
        break;
    case 1:
        out->auth = HAL_WIFI_AUTH_WPA_PSK;
        if (gcmp || pmf != HAL_WIFI_AP_PMF_DEFAULT) return -EINVAL;
        break;
    case 3:
        out->auth = HAL_WIFI_AUTH_WPA_WPA2_PSK;
        if (gcmp || pmf != HAL_WIFI_AP_PMF_DEFAULT) return -EINVAL;
        break;
    case 4:
        out->auth = HAL_WIFI_AUTH_WPA3_PSK;
        if (tkip || pmf != HAL_WIFI_AP_PMF_REQUIRED) return -EINVAL;
        if (cipher == HAL_WIFI_AP_CIPHER_DEFAULT) cipher = HAL_WIFI_AP_CIPHER_CCMP;
        break;
    case 5:
        out->auth = HAL_WIFI_AUTH_WPA2_WPA3_PSK;
        if (tkip || pmf == HAL_WIFI_AP_PMF_REQUIRED) return -EINVAL;
        if (cipher == HAL_WIFI_AP_CIPHER_DEFAULT) cipher = HAL_WIFI_AP_CIPHER_CCMP;
        pmf = HAL_WIFI_AP_PMF_CAPABLE;
        break;
    }

    if ((km == 4 || km == 5) && !(caps & HAL_WIFI_AP_CAP_SAE)) return -ENOTSUP;
    if (gcmp && !(caps & HAL_WIFI_AP_CAP_GCMP)) return -ENOTSUP;

    out->cipher = cipher;
    out->pmf = pmf;
    return 0;
}

void wifi_ap_auth_report(const hal_wifi_ap_sec_t *sec, uint8_t *key_mgmt, uint8_t *cipher)
{
    switch (sec->auth) {
    case HAL_WIFI_AUTH_WPA_PSK:       *key_mgmt = 1; break;
    case HAL_WIFI_AUTH_WPA2_PSK:      *key_mgmt = 2; break;
    case HAL_WIFI_AUTH_WPA_WPA2_PSK:  *key_mgmt = 3; break;
    case HAL_WIFI_AUTH_WPA3_PSK:      *key_mgmt = 4; break;
    case HAL_WIFI_AUTH_WPA2_WPA3_PSK: *key_mgmt = 5; break;
    default:                          *key_mgmt = 0; break;
    }
    if (sec->auth == HAL_WIFI_AUTH_OPEN) {
        *cipher = 0;
        return;
    }
    *cipher = sec->cipher == HAL_WIFI_AP_CIPHER_DEFAULT ? (uint8_t)HAL_WIFI_AP_CIPHER_TKIP_CCMP
                                                        : (uint8_t)sec->cipher;
}
