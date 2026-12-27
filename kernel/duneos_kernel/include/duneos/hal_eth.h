#pragma once

/*
 * DuneOS Hardware Interface — Ethernet (medium-agnostic MAC control)
 *
 * Pure-C API: no SDK error type, no RMII/SPI medium details.
 * Medium-specific wiring (MDC/MDIO pins, CLK mode, SPI CS …) is read from
 * board_config.h internally by the arch implementation.
 *
 * Implementations:
 *   arch/xtensa_esp32/hal/hal_eth.c  — RMII (ESP32 integrated MAC, any clause 22 PHY)
 *   arch/xtensa_esp32s3/hal/hal_eth.c — SPI Ethernet (future: W5500, …)
 *
 * The kernel's side is eth_netif.c (`eth0` on the interface registry). It needs from an
 * implementation: rx-frame callback, tx, link events and the MAC. The seam names no SDK
 * type: a frame is a byte span, the link a (up, speed, duplex) triple.
 *
 * Returns: 0 on success, -errno on failure.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/*
 * Called by the kernel when Ethernet link state changes.
 * Invoked from the HAL's own task, never an interrupt nor the stack's TCP/IP
 * thread: the handler may block (a carrier change waits for the TCP/IP thread).
 */
typedef void (*duneos_hal_eth_link_cb_t)(bool up, uint32_t speed_mbps, bool full_duplex);

/*
 * Initialise the Ethernet MAC and PHY.
 * Reads all medium-specific config (pins, PHY address, clock mode) from
 * board_config.h — no parameters needed.
 * Must be called before duneos_hal_eth_start().
 */
int duneos_hal_eth_init(void);

/* Start the Ethernet interface: link events, then frames, reach the callbacks. */
int duneos_hal_eth_start(void);

/* Stop it (ifconfig eth0 down): no frame passes, and the link is reported down. */
int duneos_hal_eth_stop(void);

/* Read the MAC address burned into the chip. mac must be 6 bytes. */
int duneos_hal_eth_get_mac(uint8_t mac[6]);

/*
 * Read the current link state as a consistent snapshot. The arch implementation
 * owns the synchronisation (link state is updated from an event task), keeping
 * kernel callers free of any RTOS primitive. Any out pointer may be NULL.
 */
int duneos_hal_eth_get_link(bool *up, uint32_t *speed_mbps, bool *full_duplex);

/*
 * Register a link-state callback. Only one callback is supported per arch
 * implementation. Pass NULL to deregister.
 * Must be called before duneos_hal_eth_start() to avoid missing the first
 * link-up event.
 */
int duneos_hal_eth_set_link_callback(duneos_hal_eth_link_cb_t cb);

/*
 * A frame received from the wire, handed to the stack: one whole Ethernet frame without its
 * checksum, valid for the call only. A frame that wraps around the controller's ring comes in two
 * parts, head then tail; otherwise tail_len is 0. The head is at least 14 bytes. With head NULL,
 * head_len frames were lost since the last call for want of a buffer. Called from the HAL's
 * receive task.
 */
typedef void (*duneos_hal_eth_rx_cb_t)(const uint8_t *head, size_t head_len, const uint8_t *tail, size_t tail_len);

/* Register the receive callback. Only one is supported; NULL deregisters. */
int duneos_hal_eth_set_rx_callback(duneos_hal_eth_rx_cb_t cb);

/*
 * Transmit one Ethernet frame. The span is the caller's: the HAL copies it or
 * finishes with it before returning. Called on lwIP's TCP/IP thread, so it must
 * not block. 0 or -errno.
 */
int duneos_hal_eth_tx(const uint8_t *frame, size_t len);
