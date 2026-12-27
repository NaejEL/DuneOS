#pragma once
#include <stdbool.h>
#include <stdint.h>
#define USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT (1u << 2)
#define USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY     (1u << 3)
void     usb_serial_jtag_ll_ena_intr_mask(uint32_t mask);
void     usb_serial_jtag_ll_disable_intr_mask(uint32_t mask);
void     usb_serial_jtag_ll_clr_intsts_mask(uint32_t mask);
uint32_t usb_serial_jtag_ll_get_intsts_mask(void);
int      usb_serial_jtag_ll_read_rxfifo(uint8_t *buf, uint32_t n);
int      usb_serial_jtag_ll_write_txfifo(const uint8_t *buf, uint32_t n);
int      usb_serial_jtag_ll_rxfifo_data_available(void);
int      usb_serial_jtag_ll_txfifo_writable(void);
void     usb_serial_jtag_ll_txfifo_flush(void);
void     usb_serial_jtag_ll_phy_set_defaults(void);
void     usb_serial_jtag_ll_enable_bus_clock(bool on);
