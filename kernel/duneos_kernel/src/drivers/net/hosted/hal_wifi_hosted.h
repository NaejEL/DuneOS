#pragma once
/* What the WiFi (hal_wifi_hosted.c) and the firmware update (hal_companion_hosted.c) of a companion chip
 * share: its link. */
#include "hosted.h"

/* The board's: the transport under the link. */
extern const hosted_port_t hosted_port;

/* The link up, whatever the WiFi does; `restart` through a reset in any case. 0 or -errno. */
int hal_wifi_hosted_link_up(bool restart);
