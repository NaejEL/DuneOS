#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_spi.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/spidev.h"
#include "duneos/supervisor.h"
#include "spidev_msg.h"
#include "board_config.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/*
 * One /dev/spidev<B>.<C> node per chip-select that board.yaml gives a raw bus
 * (bspgen derives the node table from board.yaml). A node owns one HAL
 * device, created by the first open and removed by the last close, so every
 * descriptor of the node shares the mode and speed — Linux spidev's model.
 * Nodes on the same bus share the bus handle; ESP-IDF's own bus mutex
 * serialises their transfers.
 */

#define container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

#define MAX_RAW_BUSES 4

typedef struct {
    int      bus_index;
    int      rank;
    int      cs_pin;
    uint32_t max_hz;
} spidev_node_cfg_t;

#ifdef DUNEOS_SPIDEV_NODES

static const char *TAG = "duneos/spi";

static const spidev_node_cfg_t k_node_cfg[] = {
    DUNEOS_SPIDEV_NODES
};
#define NODE_COUNT ((int)(sizeof(k_node_cfg) / sizeof(k_node_cfg[0])))

typedef struct {
    duneos_dev_driver_t   drv;              /* first: container_of target */
    char                  name_buf[16];     /* "spidev<B>.<C>" */
    duneos_hal_spi_t     *bus;
    const spidev_node_cfg_t *cfg;
    osal_mutex_t          lock;
    duneos_hal_spi_dev_t *dev;              /* NULL while no fd is open */
    int                   refcount;
    uint8_t               mode;
    uint32_t              speed_hz;
    bool                  dirty;            /* mode or speed changed since the HAL device was made */
} spidev_node_t;

static spidev_node_t s_nodes[NODE_COUNT];
static duneos_hal_spi_t *s_buses[MAX_RAW_BUSES + 1];

static spidev_node_t *node_from_fd(const duneos_devfd_t *fd)
{
    return container_of(fd->drv, spidev_node_t, drv);
}

/* The HAL device is made on the first transfer, with the mode and speed the
 * descriptors have set by then, and remade only when one of them changed since.
 * Adding or removing a device on a bus the SD card shares is the one thing that
 * can disturb its chip-select lines, so an open followed by two setting ioctls
 * costs one add, as the old per-CS pool did, not three. Called with the lock held. */
static int ensure_dev(spidev_node_t *n)
{
    duneos_hal_spi_dev_config_t cfg = {
        .cs_pin  = n->cfg->cs_pin,
        .mode    = n->mode,
        .freq_hz = n->speed_hz,
    };
    if (!n->dev) {
        n->dev = duneos_hal_spi_dev_add(n->bus, &cfg);
        if (!n->dev) {
            klog_e(TAG, "%s: spi_dev_add(cs=%d) failed", n->name_buf, n->cfg->cs_pin);
            return -EIO;
        }
    } else if (n->dirty) {
        if (duneos_hal_spi_dev_reconfig(n->dev, &cfg) != 0) return -EIO;
    }
    n->dirty = false;
    return 0;
}

static int node_open(duneos_devfd_t *fd, int flags)
{
    (void)flags;
    spidev_node_t *n = node_from_fd(fd);

    osal_mutex_lock(n->lock);
    if (n->refcount == 0) {
        n->mode     = SPIDEV_DEFAULT_MODE;
        n->speed_hz = SPIDEV_DEFAULT_SPEED_HZ;
        n->dirty    = false;
    }
    n->refcount++;
    osal_mutex_unlock(n->lock);
    return 0;
}

static int node_close(duneos_devfd_t *fd)
{
    spidev_node_t *n = node_from_fd(fd);

    duneos_supervisor_io_enter();
    osal_mutex_lock(n->lock);
    if (n->refcount > 0 && --n->refcount == 0 && n->dev) {
        duneos_hal_spi_dev_remove(n->dev);
        n->dev = NULL;
    }
    osal_mutex_unlock(n->lock);
    duneos_supervisor_io_leave();
    return 0;
}

static int run_message(spidev_node_t *n, const struct spi_ioc_transfer *x, unsigned count)
{
    uint32_t total = 0;
    int rc = spidev_message_validate(x, count, n->speed_hz,
                                     duneos_supervisor_check_user_ptr,
                                     duneos_supervisor_check_app_writable_ptr, &total);
    if (rc != 0) return rc;

    duneos_supervisor_io_enter();
    osal_mutex_lock(n->lock);
    rc = ensure_dev(n);
    for (unsigned i = 0; i < count && rc == 0; i++) {
#ifdef CONFIG_DUNEOS_SPI_WORDS
        if (x[i].bits_per_word == 16 && x[i].len != 0) {
            rc = duneos_hal_spi_write_words(n->dev, (const uint16_t *)(uintptr_t)x[i].tx_buf, x[i].len / 2) == 0 ? 0 : -EIO;
            continue;
        }
#endif
        if (x[i].len != 0 &&
            duneos_hal_spi_transfer(n->dev, (const void *)(uintptr_t)x[i].tx_buf,
                                    (void *)(uintptr_t)x[i].rx_buf, x[i].len) != 0)
            rc = -EIO;
        if (rc == 0 && x[i].delay_usecs != 0) duneos_hal_delay_us(x[i].delay_usecs);
    }
    osal_mutex_unlock(n->lock);
    duneos_supervisor_io_leave();
    return rc == 0 ? (int)total : rc;
}

static int set_setting(spidev_node_t *n, spidev_req_kind_t kind, uint32_t v)
{
    bool is_mode = kind == SPIDEV_REQ_WR_MODE || kind == SPIDEV_REQ_WR_MODE32;
    int rc = is_mode ? spidev_mode_valid(v) : spidev_speed_valid(v, n->cfg->max_hz);
    if (rc != 0) return rc;

    osal_mutex_lock(n->lock);
    if (is_mode ? n->mode != (uint8_t)v : n->speed_hz != v) {
        if (is_mode) n->mode = (uint8_t)v;
        else         n->speed_hz = v;
        n->dirty = true;
    }
    osal_mutex_unlock(n->lock);
    return 0;
}

static int node_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    spidev_node_t *n = node_from_fd(fd);
    spidev_req_t   req;
    int rc = spidev_decode_request(cmd, &req);
    if (rc != 0) return rc;

    if (req.kind == SPIDEV_REQ_MESSAGE) {
        if (req.count == 0) return 0;
        if (!duneos_supervisor_check_user_ptr(arg, req.count * sizeof(struct spi_ioc_transfer)))
            return -EFAULT;
        return run_message(n, (const struct spi_ioc_transfer *)arg, req.count);
    }

    bool     read32 = req.kind == SPIDEV_REQ_RD_MODE32 || req.kind == SPIDEV_REQ_RD_SPEED;
    bool     write32 = req.kind == SPIDEV_REQ_WR_MODE32 || req.kind == SPIDEV_REQ_WR_SPEED;
    bool     is_read = req.kind == SPIDEV_REQ_RD_MODE || req.kind == SPIDEV_REQ_RD_MODE32 ||
                       req.kind == SPIDEV_REQ_RD_LSB_FIRST || req.kind == SPIDEV_REQ_RD_BITS ||
                       req.kind == SPIDEV_REQ_RD_SPEED;
    size_t   width  = (read32 || write32) ? sizeof(uint32_t) : sizeof(uint8_t);

    if (is_read ? !duneos_supervisor_check_app_writable_ptr(arg, width)
                : !duneos_supervisor_check_user_ptr(arg, width))
        return -EFAULT;

    uint32_t v = 0;
    if (!is_read) v = (width == sizeof(uint32_t)) ? *(const uint32_t *)arg : *(const uint8_t *)arg;

    switch (req.kind) {
    case SPIDEV_REQ_RD_MODE:       *(uint8_t *)arg  = n->mode;                 return 0;
    case SPIDEV_REQ_RD_MODE32:     *(uint32_t *)arg = n->mode;                 return 0;
    case SPIDEV_REQ_RD_LSB_FIRST:  *(uint8_t *)arg  = 0;                       return 0;
    case SPIDEV_REQ_RD_BITS:       *(uint8_t *)arg  = SPIDEV_DEFAULT_BITS;     return 0;
    case SPIDEV_REQ_RD_SPEED:      *(uint32_t *)arg = n->speed_hz;             return 0;
    case SPIDEV_REQ_WR_LSB_FIRST:  return v == 0 ? 0 : -EINVAL;
    case SPIDEV_REQ_WR_BITS:       return spidev_bits_valid(v);
    case SPIDEV_REQ_WR_MODE:
    case SPIDEV_REQ_WR_MODE32:
    case SPIDEV_REQ_WR_SPEED:      return set_setting(n, req.kind, v);
    default:                       return -ENOTTY;
    }
}

static ssize_t node_transfer(duneos_devfd_t *fd, const void *tx, void *rx, size_t len)
{
    spidev_node_t *n = node_from_fd(fd);
    if (len > SPIDEV_MAX_MESSAGE_BYTES) return -EMSGSIZE;
    if (len == 0) return 0;

    duneos_supervisor_io_enter();
    osal_mutex_lock(n->lock);
    int rc = ensure_dev(n);
    if (rc == 0) rc = duneos_hal_spi_transfer(n->dev, tx, rx, len) == 0 ? 0 : -EIO;
    osal_mutex_unlock(n->lock);
    duneos_supervisor_io_leave();
    return rc == 0 ? (ssize_t)len : rc;
}

static ssize_t node_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    return node_transfer(fd, buf, NULL, len);
}

static ssize_t node_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    return node_transfer(fd, NULL, buf, len);
}

static bool bus_params(int index, int *host, int *mosi, int *miso, int *clk, bool *shared)
{
    *shared = false;
    switch (index) {
#ifdef DUNEOS_SPI1_HOST
    case 1:
        *host = DUNEOS_SPI1_HOST; *mosi = DUNEOS_SPI1_MOSI_PIN;
        *miso = DUNEOS_SPI1_MISO_PIN; *clk = DUNEOS_SPI1_CLK_PIN;
#  ifdef DUNEOS_SPI1_BUS_SHARED
        *shared = true;
#  endif
        return true;
#endif
#ifdef DUNEOS_SPI2_HOST
    case 2:
        *host = DUNEOS_SPI2_HOST; *mosi = DUNEOS_SPI2_MOSI_PIN;
        *miso = DUNEOS_SPI2_MISO_PIN; *clk = DUNEOS_SPI2_CLK_PIN;
#  ifdef DUNEOS_SPI2_BUS_SHARED
        *shared = true;
#  endif
        return true;
#endif
#ifdef DUNEOS_SPI3_HOST
    case 3:
        *host = DUNEOS_SPI3_HOST; *mosi = DUNEOS_SPI3_MOSI_PIN;
        *miso = DUNEOS_SPI3_MISO_PIN; *clk = DUNEOS_SPI3_CLK_PIN;
#  ifdef DUNEOS_SPI3_BUS_SHARED
        *shared = true;
#  endif
        return true;
#endif
    default:
        return false;
    }
}

static duneos_hal_spi_t *bus_ensure(int index)
{
    if (index < 1 || index > MAX_RAW_BUSES) return NULL;
    if (s_buses[index]) return s_buses[index];

    int host, mosi, miso, clk;
    bool shared;
    if (!bus_params(index, &host, &mosi, &miso, &clk, &shared)) {
        klog_e(TAG, "no board facts for raw SPI bus %d", index);
        return NULL;
    }
    if (shared) {
        s_buses[index] = duneos_hal_spi_bus_attach(host);
    } else {
        duneos_hal_spi_bus_config_t bus_cfg = {
            .bus_id          = host,
            .mosi_pin        = mosi,
            .miso_pin        = miso,
            .clk_pin         = clk,
            .max_transfer_sz = SPIDEV_MAX_MESSAGE_BYTES,
        };
        s_buses[index] = duneos_hal_spi_bus_init(&bus_cfg);
    }
    if (!s_buses[index]) klog_e(TAG, "bus %d (host=%d) bring-up failed", index, host);
    return s_buses[index];
}

void drv_spi_register(void)
{
    for (int i = 0; i < NODE_COUNT; i++) {
        spidev_node_t *n = &s_nodes[i];
        n->cfg = &k_node_cfg[i];
        n->bus = bus_ensure(n->cfg->bus_index);
        if (!n->bus) continue;

        n->lock = osal_mutex_create();
        if (!n->lock) {
            klog_e(TAG, "spidev%d.%d: mutex alloc failed", n->cfg->bus_index, n->cfg->rank);
            continue;
        }
        snprintf(n->name_buf, sizeof(n->name_buf), "spidev%d.%d",
                 n->cfg->bus_index, n->cfg->rank);
        n->drv.name  = n->name_buf;
        n->drv.open  = node_open;
        n->drv.close = node_close;
        n->drv.read  = node_read;
        n->drv.write = node_write;
        n->drv.ioctl = node_ioctl;
        if (duneos_dev_register(&n->drv) != 0)
            klog_e(TAG, "%s: dev_register failed", n->name_buf);
#ifdef DUNEOS_DISPLAY_CS_PIN
        else if (n->cfg->cs_pin == DUNEOS_DISPLAY_CS_PIN)
            duneos_supervisor_set_display_node(n->name_buf);
#endif
    }
}

#else  /* a board whose raw buses carry no declared device exposes no node */

void drv_spi_register(void) {}

#endif

DUNEOS_DRIVER_REGISTER(1, drv_spi_register);
