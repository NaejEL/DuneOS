#ifndef DUNEOS_DRV_USB_CDC_SYNC_H
#define DUNEOS_DRV_USB_CDC_SYNC_H

#include <stdbool.h>
#include <stdint.h>

/* The CDC driver's locks and wait, kept here because TinyUSB's own OS layer defines
 * osal_mutex_t and friends: this file includes duneos/osal.h, drv_usb_cdc.c includes TinyUSB. */

int      cdc_sync_init(unsigned rx_capacity);
bool     cdc_sync_ready(void);   /* the write mutex exists */
bool     cdc_rx_ready(void);     /* the RX semaphore exists */

bool     cdc_tx_lock(uint32_t timeout_ms, bool forever);
void     cdc_tx_unlock(void);
void     cdc_tx_destroy(void);

void     cdc_rx_enter(void);
void     cdc_rx_exit(void);
void     cdc_rx_give(void);
bool     cdc_rx_take(uint32_t timeout_ms);

void     cdc_sync_yield(void);

#endif
