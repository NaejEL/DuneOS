/* What esp_wpa_main.c asks of the files this component leaves out. */
#include "utils/includes.h"
#include "utils/common.h"
#include "esp_wps_i.h"

struct wps_sm_funcs *wps_get_wps_sm_cb(void)
{
    return NULL;  /* no WPS */
}
