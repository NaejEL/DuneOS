#pragma once

/* Between the two files that share the ESP-Hosted link to a companion chip: hal_wifi_hosted.c
 * (the WiFi control plane) and hal_companion_hosted.c (the firmware update transport). */

/* Bring the link up without starting esp_wifi: the transport, then the slave. 0, or -errno.
 * A link the WiFi stack already brought up is left as it is. */
int hal_wifi_hosted_link_up(void);
