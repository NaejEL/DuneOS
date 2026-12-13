/*
 * nfc_bridge — Proxmark-style PN532 USB-CDC relay (NFC-USB-01).
 *
 * Bridges the board's PN532 (on /dev/i2c-N, reset on /dev/gpiochip0) to a host
 * PC over the USB-CDC node /dev/ttyUSB0, so desktop tooling (libnfc's
 * pn532_uart transport) drives the operator's own reader over the wire. The
 * bridge is transparent: it carries PN532 information frames verbatim in both
 * directions, translating only the two wire differences between HSU and I2C —
 * the I2C status byte and the HSU wake preamble — in sdk/nfc/libpn532_hsu.c.
 *
 * It is NOT the NFC-01 read library: that one is deliberately read-only and
 * refuses InDataExchange/InCommunicateThru. This relay has no command
 * whitelist (it is a transport), which is why mfoc/mfcuk command bytes pass —
 * though their nested/darkside timing does not survive the CDC+I2C latency
 * (see docs/nfc-usb-relay.md). The honest set is firmware/UID/nfc-list and
 * known-key InDataExchange/APDU relay.
 *
 * MUTUAL EXCLUSION: /dev/ttyUSB0 is the single CDC node usb_shell also opens
 * (ADR 009). Two readers on it steal each other's bytes, so the operator must
 * stop usb_shell before running the relay — see docs/nfc-usb-relay.md.
 *
 * Errors follow ADR 001: 0 on success, -errno on failure. Userspace app over
 * the existing kernel devices; no kernel change, no ABI bump.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

extern int dprintf(int fd, const char *fmt, ...);

#include "duneos/board.h"
#include "duneos/pn532.h"
#include "duneos/pn532_hsu.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_NFC_I2C_DEV
#error "nfc_bridge needs the nfc capability on a board with a PN532"
#endif

#ifdef DUNEOS_NFC_RESET_PIN
#define NFC_RESET_PIN DUNEOS_NFC_RESET_PIN
#else
#define NFC_RESET_PIN (-1)
#endif

#define CDC_DEV "/dev/ttyUSB0"

/* Room for a wake preamble ahead of a full information frame. */
#define HOST_BUF (64 + PN532_HSU_FRAME_MAX)
/* One I2C read returns the status byte and at most a full frame. */
#define I2C_READ (1 + PN532_HSU_FRAME_MAX)

static int write_all(int fd, const uint8_t *buf, size_t n)
{
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, buf + off, n - off);
        if (w < 0) return errno ? -errno : -EIO;
        if (w == 0) return -EIO;
        off += (size_t)w;
    }
    return 0;
}

/* Poll the chip's I2C status byte until the ready bit is set or the wait runs
 * out. One byte per probe on the shared bus, PN532_POLL_MS apart. */
static int wait_ready(pn532_t *dev, uint32_t timeout_ms)
{
    uint32_t waited = 0;
    for (;;) {
        uint8_t st = 0;
        int rc = dev->tp.read(dev->tp.ctx, &st, 1);
        if (rc < 0) return rc;
        if (st & PN532_I2C_READY) return 0;
        if (waited >= timeout_ms) return -ETIMEDOUT;
        dev->tp.delay_ms(dev->tp.ctx, PN532_POLL_MS);
        waited += PN532_POLL_MS;
    }
}

/* After a command goes to the chip, relay what comes back to the host: the
 * ACK first, then the response frame. Stops at the first non-ACK frame (the
 * response, an error or a NACK) or when the chip stays silent. */
static int relay_response(pn532_t *dev, int cdc_fd)
{
    for (int frame = 0; frame < 2; frame++) {
        int rc = wait_ready(dev, PN532_RESP_TIMEOUT_MS);
        if (rc < 0) return rc == -ETIMEDOUT ? 0 : rc;

        uint8_t rd[I2C_READ];
        rc = dev->tp.read(dev->tp.ctx, rd, sizeof(rd));
        if (rc < 0) return rc;

        uint8_t out[PN532_HSU_FRAME_MAX];
        int r = pn532_hsu_chip_to_host(rd, sizeof(rd), out, sizeof(out));
        if (r == -EAGAIN) continue;
        if (r < 0) return 0;   /* drop a garbled frame; do not kill the bridge */

        rc = write_all(cdc_fd, out, (size_t)r);
        if (rc < 0) return rc;

        size_t flen = 0;
        if (pn532_hsu_classify(out, (size_t)r, &flen) != PN532_HSU_ACK)
            return 0;          /* response delivered */
    }
    return 0;
}

static void pump(pn532_t *dev, int cdc_fd)
{
    uint8_t host[HOST_BUF];
    size_t hlen = 0;

    for (;;) {
        if (hlen < sizeof(host)) {
            ssize_t rc = read(cdc_fd, host + hlen, sizeof(host) - hlen);
            if (rc < 0) {
                if (errno == EINTR) continue;
                return;        /* CDC gone */
            }
            hlen += (size_t)rc;   /* rc == 0 is the 100 ms idle timeout (R3) */
        }
        if (hlen == 0) continue;

        uint8_t i2c[PN532_HSU_FRAME_MAX];
        size_t consumed = 0;
        int w = pn532_hsu_host_to_chip(host, hlen, i2c, sizeof(i2c), &consumed);
        if (w == -EAGAIN) {
            /* A buffer full of bytes that is still not a frame cannot ever be
             * one: drop the oldest byte and resync. */
            if (hlen >= sizeof(host)) {
                memmove(host, host + 1, --hlen);
            }
            continue;
        }
        if (w == -EBADMSG) {
            memmove(host, host + 1, --hlen);
            continue;
        }
        if (w < 0) return;

        if (dev->tp.write(dev->tp.ctx, i2c, (size_t)w) < 0) {
            /* A bus error is not fatal to the bridge; drop this frame. */
            memmove(host, host + consumed, hlen - consumed);
            hlen -= consumed;
            continue;
        }
        memmove(host, host + consumed, hlen - consumed);
        hlen -= consumed;

        /* A host ACK is libnfc's abort/cancel: the chip does not answer it, so
         * waiting for a response would stall the pump for the whole response
         * timeout and leave the next host command unread. A NACK asks for a
         * retransmit, which the chip does send, so relay that one. */
        if (pn532_hsu_classify(i2c, (size_t)w, NULL) == PN532_HSU_ACK)
            continue;

        if (relay_response(dev, cdc_fd) < 0) return;
    }
}

void app_main(void)
{
    dprintf(2,
            "nfc_bridge: PN532 <-> host over %s. Stop usb_shell first; the two "
            "cannot share this CDC node.\n", CDC_DEV);

    int cdc_fd = open(CDC_DEV, O_RDWR);
    if (cdc_fd < 0) {
        dprintf(2, "nfc_bridge: %s unavailable (%d); the board needs a "
                "USB-CDC node.\n", CDC_DEV, errno);
        duneos_exit(1);
        return;
    }

    pn532_t dev;
    pn532_cfg_t cfg = { DUNEOS_NFC_I2C_DEV, DUNEOS_NFC_ADDR, NFC_RESET_PIN };
    int rc = pn532_open(&dev, &cfg);
    if (rc < 0) {
        dprintf(2, "nfc_bridge: PN532 open failed (%d)\n", -rc);
        close(cdc_fd);
        duneos_exit(1);
        return;
    }

    pump(&dev, cdc_fd);

    pn532_close(&dev);
    close(cdc_fd);
    duneos_exit(0);
}
