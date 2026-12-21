#pragma once

/* The IPv4 addresses of a getifaddrs list, in list order, host byte order. The caller owns the
 * list and frees it. Entries without an address or of another family are skipped; at most
 * `max` are written. The count. */

#include <ifaddrs.h>

#include "bala_remote.h"

int bala_remote_addrs_collect(const struct ifaddrs *list, bala_net_addr_t *out, int max);
