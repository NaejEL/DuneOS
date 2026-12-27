#pragma once
/* The one function of lwIP's priv/api_msg.h the port calls; the test defines it. */
#include "lwip/err.h"
int lwip_netconn_is_err_msg(void *msg, err_t *err);
