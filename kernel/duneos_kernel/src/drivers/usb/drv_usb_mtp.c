/*
 * drv_usb_mtp.c — SD-BUSY-01: the MTP transport on TinyUSB.
 *
 * A TinyUSB application class driver (usbd_app_driver_get_cb) that frames the
 * MTP bulk containers and hands the operations to mtp.c. The filesystem ops go
 * through the DuneOS VFS (/sd), so every SD access takes the SD command-stream
 * lock and the BRICK-01 liveness sections like any other VFS caller; the host
 * never sees a sector. Everything runs in the TinyUSB task.
 *
 * This file cannot include duneos/osal.h (TinyUSB's osal_mutex_t/osal_queue_t
 * clash with it): its memory comes through tusb_osal.h.
 *
 * RAM-03: the 8 KiB payload buffer is taken when SendObject starts and given
 * back when it ends; only the 1 KiB dataset buffer lives from configuration to
 * bus reset.
 */

#include "drv_usb_mtp_priv.h"

#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/mtp.h"
#include "duneos/pm.h"
#include "duneos/sd_admin.h"
#include "duneos/vfs.h"

#include "board_config.h"
#include "device/usbd_pvt.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *TAG = "duneos/mtp";

#define MTP_STORE_ROOT   "/sd"
#define MTP_INDEX_DIR    "/data/.mtp"
#define MTP_INDEX_FILE   MTP_INDEX_DIR "/index"
#define MTP_IDX_FALLBACK_SLOTS  64
#define MTP_IDX_SLACK  (16u * 1024u)
#define MTP_XFER_BUF     512
#define MTP_SLOW_MS      500u
#ifndef CONFIG_DUNEOS_MTP_IDX_OBJECTS
#define CONFIG_DUNEOS_MTP_IDX_OBJECTS 4096
#endif
#ifndef CONFIG_DUNEOS_MTP_WRITE_BUF
#define CONFIG_DUNEOS_MTP_WRITE_BUF 8192
#endif
#define MTP_WRITE_BUF    CONFIG_DUNEOS_MTP_WRITE_BUF
_Static_assert(MTP_WRITE_BUF % 512 == 0 && MTP_WRITE_BUF >= MTP_DATASET_MAX,
               "the MTP write buffer is whole sectors and holds a dataset");

/* TinyUSB's DWC2 driver runs in DMA mode on the ESP32-P4, whose L1 cache line is 64 B: a
 * buffer the controller writes must start on a line and share it with nothing. */
#ifdef DUNEOS_USB_OTG_PHY
#define MTP_DMA_ALIGN    64
#else
#define MTP_DMA_ALIGN    4
#endif

#define MTP_FS_PACKET    64
#define MTP_CT_DATA      2u
#define MTP_CT_RESPONSE  3u
#define MTP_LEN_UNKNOWN  0xFFFFFFFFu

#define MTP_REQ_CANCEL        0x64
#define MTP_REQ_DEVICE_RESET  0x66
#define MTP_REQ_GET_STATUS    0x67

#define MTP_EDPT_XFER(rh, ep, buf, len) usbd_edpt_xfer((rh), (ep), (buf), (len))

/* ----- VFS-backed filesystem ops ----------------------------------------- */

static int vfs_list(void *ctx, const char *path, mtp_list_cb cb, void *arg)
{
    (void)ctx;
    DIR *d = opendir(path);
    if (!d) return -errno;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char full[MTP_PATH_MAX + 1 + 256 + 1];
        snprintf(full, sizeof full, "%s/%s", path, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (cb(arg, e->d_name, S_ISDIR(st.st_mode), (uint64_t)st.st_size,
               (uint32_t)st.st_mtime))
            break;
    }
    closedir(d);
    return 0;
}

static int vfs_stat(void *ctx, const char *path, bool *is_dir, uint64_t *size,
                    uint32_t *mtime)
{
    (void)ctx;
    struct stat st;
    if (stat(path, &st) != 0) return -errno;
    *is_dir = S_ISDIR(st.st_mode);
    *size = (uint64_t)st.st_size;
    *mtime = (uint32_t)st.st_mtime;
    return 0;
}

static int vfs_open(void *ctx, const char *path, int mode)
{
    (void)ctx;
    int fd = mode == MTP_O_WRITE ? open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666)
                                 : open(path, O_RDONLY);
    return fd < 0 ? -errno : fd;
}

static int vfs_pread(void *ctx, int fd, uint64_t off, void *buf, size_t len)
{
    (void)ctx;
    if (lseek(fd, (off_t)off, SEEK_SET) < 0) return -errno;
    ssize_t r = read(fd, buf, len);
    return r < 0 ? -errno : (int)r;
}

static int vfs_pwrite(void *ctx, int fd, uint64_t off, const void *buf, size_t len)
{
    (void)ctx;
    if (lseek(fd, (off_t)off, SEEK_SET) < 0) return -errno;
    ssize_t r = write(fd, buf, len);
    return r < 0 ? -errno : (int)r;
}

static int vfs_close(void *ctx, int fd)
{
    (void)ctx;
    return close(fd) == 0 ? 0 : -errno;
}

static int vfs_unlink(void *ctx, const char *path)
{
    (void)ctx;
    return unlink(path) == 0 ? 0 : -errno;
}

static int vfs_rmdir(void *ctx, const char *path)
{
    (void)ctx;
    return rmdir(path) == 0 ? 0 : -errno;
}

static int vfs_mkdir(void *ctx, const char *path)
{
    (void)ctx;
    return mkdir(path, 0777) == 0 ? 0 : -errno;
}

static int vfs_statfs(void *ctx, uint64_t *total, uint64_t *free_bytes)
{
    (void)ctx;
    return duneos_vfs_sd_space(total, free_bytes) == 0 ? 0 : -ENODEV;
}

static const mtp_fs_ops_t s_vfs_ops = {
    vfs_list, vfs_stat, vfs_open, vfs_pread, vfs_pwrite, vfs_close,
    vfs_unlink, vfs_rmdir, vfs_mkdir, vfs_statfs,
};

/* ----- object index storage ----------------------------------------------- */

/* The records are written once each, in handle order, so the file only ever
 * grows at its end: LittleFS rewrites everything after a write in the middle. */
static int s_idx_fd = -1;

static int idx_file_open(void *ctx)
{
    (void)ctx;
    mkdir(MTP_INDEX_DIR, 0777);
    uint64_t total, avail;
    if (duneos_fs_info(MTP_INDEX_DIR, &total, &avail) != 0) return -ENODEV;
    if (avail <= MTP_IDX_SLACK) return -ENOSPC;
    uint64_t fit = (avail - MTP_IDX_SLACK) / MTP_IDX_REC_SIZE;
    if (fit == 0) return -ENOSPC;
    int fd = open(MTP_INDEX_FILE, O_RDWR | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return -errno;
    s_idx_fd = fd;
    return fit < CONFIG_DUNEOS_MTP_IDX_OBJECTS ? (int)fit : CONFIG_DUNEOS_MTP_IDX_OBJECTS;
}

static int idx_file_read(void *ctx, uint32_t slot, void *rec, size_t len)
{
    (void)ctx;
    if (lseek(s_idx_fd, (off_t)slot * (off_t)len, SEEK_SET) < 0) return -errno;
    ssize_t r = read(s_idx_fd, rec, len);
    return r == (ssize_t)len ? 0 : -EIO;
}

static int idx_file_write(void *ctx, uint32_t slot, const void *rec, size_t len)
{
    (void)ctx;
    if (lseek(s_idx_fd, (off_t)slot * (off_t)len, SEEK_SET) < 0) return -errno;
    ssize_t r = write(s_idx_fd, rec, len);
    return r == (ssize_t)len ? 0 : -EIO;
}

static void idx_file_close(void *ctx)
{
    (void)ctx;
    if (s_idx_fd >= 0) close(s_idx_fd);
    s_idx_fd = -1;
    unlink(MTP_INDEX_FILE);
}

static const mtp_index_ops_t s_idx_file_ops = {
    idx_file_open, idx_file_read, idx_file_write, idx_file_close,
};

/* Used only when /data is absent or full: a small store taken from the heap for
 * the length of one session, so the normal path pays no RAM for it. */
static uint8_t *s_idx_ram;

static int idx_ram_open(void *ctx)
{
    (void)ctx;
    s_idx_ram = calloc(MTP_IDX_FALLBACK_SLOTS, MTP_IDX_REC_SIZE);
    return s_idx_ram ? MTP_IDX_FALLBACK_SLOTS : -ENOMEM;
}

static int idx_ram_read(void *ctx, uint32_t slot, void *rec, size_t len)
{
    (void)ctx;
    memcpy(rec, s_idx_ram + (size_t)slot * len, len);
    return 0;
}

static int idx_ram_write(void *ctx, uint32_t slot, const void *rec, size_t len)
{
    (void)ctx;
    memcpy(s_idx_ram + (size_t)slot * len, rec, len);
    return 0;
}

static void idx_ram_close(void *ctx)
{
    (void)ctx;
    free(s_idx_ram);
    s_idx_ram = NULL;
}

static const mtp_index_ops_t s_idx_ram_ops = {
    idx_ram_open, idx_ram_read, idx_ram_write, idx_ram_close,
};

static void index_notice(void *ctx, int what)
{
    (void)ctx;
    if (what == MTP_NOTICE_IDX_FALLBACK)
        klog_w(TAG, "no object index on " MTP_INDEX_DIR ": %d objects at most this session",
               MTP_IDX_FALLBACK_SLOTS);
    else if (what == MTP_NOTICE_IDX_FULL)
        klog_w(TAG, "object index full: further objects are not listed this session");
    else if (what == MTP_NOTICE_PAYLOAD_NOMEM)
        klog_w(TAG, "alloc: no memory for the %d B SendObject buffer: transfer refused",
               MTP_WRITE_BUF);
}

/* The payload buffer lives only for one SendObject (RAM-03). */
static void *payload_alloc(void *ctx, size_t n)
{
    (void)ctx;
    return duneos_tusb_dma_alloc(MTP_DMA_ALIGN, n);
}

static void payload_release(void *ctx, void *p)
{
    (void)ctx;
    duneos_tusb_free(p);
}

static const mtp_alloc_t s_payload_alloc = { payload_alloc, payload_release, NULL };

/* ----- bulk transport ----------------------------------------------------- */

typedef enum {
    ST_IDLE,
    ST_TX_DATA,
    ST_TX_DATA_ZLP,
    ST_TX_RESP,
    ST_RX_DATA,
} st_t;

static struct {
    uint8_t   ep_out, ep_in, ep_evt;
    st_t      st;
    uint16_t  op;
    uint32_t  txid;
    uint64_t  tx_left;
    size_t    last_len;
    bool      rx_first;
    bool      rx_err;
    uint32_t  rx_left;
    uint32_t  rx_len;
    bool      rx_unknown;
    uint8_t   *dbuf;
    bool      up;
} s;

static mtp_t   s_mtp;
static uint8_t s_in[MTP_XFER_BUF] __attribute__((aligned(MTP_DMA_ALIGN)));
static uint8_t s_out[MTP_XFER_BUF] __attribute__((aligned(MTP_DMA_ALIGN)));
_Static_assert(MTP_XFER_BUF % MTP_DMA_ALIGN == 0, "the bulk buffers own whole cache lines");

/* SETTINGS-05: /dev/sdctl refuses an eject, remount or format while a session is
 * open, and this answers OpenSession Device_Busy while one runs. */
static bool admin_busy_probe(void *ctx)
{
    (void)ctx;
    return sd_admin_busy();
}

/* ADR 067: a session holds a CPU wake lock, so a sleep request names it and is
 * refused unless forced. */
static int s_pm_session = -1;

static void session_lock_hook(void *ctx, bool open)
{
    (void)ctx;
    if (open && s_pm_session < 0) {
        s_pm_session = duneos_pm_open("mtp");
        duneos_pm_acquire(s_pm_session, PM_LOCK_CPU);
    } else if (!open) {
        duneos_pm_close(s_pm_session);
        s_pm_session = -1;
    }
}

static bool session_open_now(void)
{
    return s.up && mtp_session_open(&s_mtp);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void wr_header(uint8_t *p, uint32_t len, uint16_t type, uint16_t code, uint32_t txid)
{
    p[0] = (uint8_t)len;  p[1] = (uint8_t)(len >> 8);
    p[2] = (uint8_t)(len >> 16); p[3] = (uint8_t)(len >> 24);
    p[4] = (uint8_t)type; p[5] = (uint8_t)(type >> 8);
    p[6] = (uint8_t)code; p[7] = (uint8_t)(code >> 8);
    p[8] = (uint8_t)txid; p[9] = (uint8_t)(txid >> 8);
    p[10] = (uint8_t)(txid >> 16); p[11] = (uint8_t)(txid >> 24);
}

static void arm_out(uint8_t rhport)
{
    if (!usbd_edpt_busy(rhport, s.ep_out))
        MTP_EDPT_XFER(rhport, s.ep_out, s_out, MTP_XFER_BUF);
}

static void send_response(uint8_t rhport)
{
    unsigned np;
    const uint32_t *p = mtp_resp_params(&s_mtp, &np);
    wr_header(s_in, MTP_HDR_LEN + 4u * np, MTP_CT_RESPONSE, mtp_resp_code(&s_mtp), s.txid);
    for (unsigned i = 0; i < np; i++) {
        s_in[MTP_HDR_LEN + 4 * i]     = (uint8_t)p[i];
        s_in[MTP_HDR_LEN + 4 * i + 1] = (uint8_t)(p[i] >> 8);
        s_in[MTP_HDR_LEN + 4 * i + 2] = (uint8_t)(p[i] >> 16);
        s_in[MTP_HDR_LEN + 4 * i + 3] = (uint8_t)(p[i] >> 24);
    }
    s.st = ST_TX_RESP;
    MTP_EDPT_XFER(rhport, s.ep_in, s_in, (uint16_t)(MTP_HDR_LEN + 4u * np));
}

/* Every chunk but the last is a whole number of packets: a short packet ends a
 * USB transfer, so the buffer is filled completely before it is sent. */
static void send_data_chunk(uint8_t rhport, bool first)
{
    size_t off = 0;
    if (first) {
        uint64_t total = MTP_HDR_LEN + s.tx_left;
        wr_header(s_in, total > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)total, MTP_CT_DATA,
                  s.op, s.txid);
        off = MTP_HDR_LEN;
    }
    while (off < MTP_XFER_BUF && s.tx_left > 0) {
        size_t got = mtp_out_read(&s_mtp, s_in + off, MTP_XFER_BUF - off);
        if (got == 0) break;
        off += got;
        s.tx_left -= got;
    }
    if (s.tx_left > 0 && off < MTP_XFER_BUF) s.tx_left = 0;
    s.last_len = off;
    s.st = ST_TX_DATA;
    MTP_EDPT_XFER(rhport, s.ep_in, s_in, (uint16_t)off);
}

static void run_command(uint8_t rhport, size_t got)
{
    if (got < MTP_HDR_LEN || rd16(s_out + 4) != MTP_CT_COMMAND) {
        arm_out(rhport);
        return;
    }
    uint32_t len = rd32(s_out);
    unsigned np = len > MTP_HDR_LEN ? (len - MTP_HDR_LEN) / 4u : 0;
    if (np > 5) np = 5;
    if (MTP_HDR_LEN + 4u * np > got) np = (unsigned)((got - MTP_HDR_LEN) / 4u);
    uint32_t params[5];
    for (unsigned i = 0; i < np; i++) params[i] = rd32(s_out + MTP_HDR_LEN + 4 * i);

    s.op = rd16(s_out + 6);
    s.txid = rd32(s_out + 8);

    uint64_t t0 = duneos_hal_monotonic_us();
    mtp_phase_t phase = mtp_command(&s_mtp, s.op, params, np);
    uint32_t ms = (uint32_t)((duneos_hal_monotonic_us() - t0) / 1000);
    /* The shell's port is served by this task too: it was silent for that long. */
    if (ms >= MTP_SLOW_MS) klog_w(TAG, "operation 0x%04x held the USB device for %u ms", s.op, (unsigned)ms);

    switch (phase) {
    case MTP_PHASE_DATA_OUT:
        s.tx_left = mtp_out_length(&s_mtp);
        send_data_chunk(rhport, true);
        break;
    case MTP_PHASE_DATA_IN:
        s.st = ST_RX_DATA;
        s.rx_first = true;
        s.rx_err = false;
        arm_out(rhport);
        break;
    case MTP_PHASE_RESPONSE:
    default:
        send_response(rhport);
        break;
    }
}

static void abort_transaction(void);

static void on_out(uint8_t rhport, size_t got)
{
    if (s.st == ST_RX_DATA && mtp_rx_abandoned(s.rx_first, s_out, got)) abort_transaction();

    if (s.st != ST_RX_DATA) {
        if (s.st == ST_IDLE) run_command(rhport, got);
        return;
    }

    const uint8_t *payload = s_out;
    size_t n = got;
    if (s.rx_first) {
        s.rx_first = false;
        if (got < MTP_HDR_LEN || rd16(s_out + 4) != MTP_CT_DATA) {
            s.rx_err = true;
            n = 0;
            s.rx_unknown = false;
            s.rx_len = 0;
            s.rx_left = 0;
        } else {
            uint32_t len = rd32(s_out);
            s.rx_len = len;
            s.rx_unknown = len == MTP_LEN_UNKNOWN;
            s.rx_left = s.rx_unknown ? 0 : (len > MTP_HDR_LEN ? len - MTP_HDR_LEN : 0);
            payload = s_out + MTP_HDR_LEN;
            n = got - MTP_HDR_LEN;
        }
    }
    if (n > 0 && !s.rx_err && mtp_in_write(&s_mtp, payload, n) < 0) s.rx_err = true;
    if (!s.rx_unknown) s.rx_left = n >= s.rx_left ? 0 : s.rx_left - (uint32_t)n;

    bool done = mtp_rx_done(s.rx_unknown, s.rx_left, got, MTP_XFER_BUF);
    if (!done) {
        arm_out(rhport);
        return;
    }
    mtp_in_end(&s_mtp, !s.rx_err);
    if (mtp_rx_expects_zlp(s.rx_unknown, s.rx_len, MTP_FS_PACKET)) arm_out(rhport);
    send_response(rhport);
}

static void on_in(uint8_t rhport)
{
    switch (s.st) {
    case ST_TX_DATA:
        if (s.tx_left > 0) {
            send_data_chunk(rhport, false);
        } else if (s.last_len % MTP_FS_PACKET == 0) {
            s.st = ST_TX_DATA_ZLP;
            MTP_EDPT_XFER(rhport, s.ep_in, s_in, 0);
        } else {
            mtp_out_end(&s_mtp);
            send_response(rhport);
        }
        break;
    case ST_TX_DATA_ZLP:
        mtp_out_end(&s_mtp);
        send_response(rhport);
        break;
    case ST_TX_RESP:
        s.st = ST_IDLE;
        arm_out(rhport);
        break;
    default:
        break;
    }
}

static void abort_transaction(void)
{
    if (s.st == ST_RX_DATA) mtp_in_end(&s_mtp, false);
    else if (s.st == ST_TX_DATA || s.st == ST_TX_DATA_ZLP) mtp_out_end(&s_mtp);
    s.st = ST_IDLE;
}

/* ----- class driver ------------------------------------------------------- */

static void mtp_drv_init(void)
{
    memset(&s, 0, sizeof s);
}

static void mtp_drv_reset(uint8_t rhport)
{
    (void)rhport;
    if (s.up) mtp_reset(&s_mtp);
    duneos_tusb_free(s.dbuf);
    memset(&s, 0, sizeof s);
}

static uint16_t mtp_drv_open(uint8_t rhport, tusb_desc_interface_t const *itf, uint16_t max_len)
{
    if (itf->bInterfaceClass != 6 || itf->bInterfaceSubClass != 1 ||
        max_len < DRV_USB_MTP_DESC_LEN)
        return 0;

    s.dbuf = duneos_tusb_alloc(MTP_DATASET_MAX);
    if (!s.dbuf) {
        klog_w(TAG, "no memory for the %d B dataset buffer: MTP unavailable", MTP_DATASET_MAX);
        return 0;
    }

    uint8_t const *p = tu_desc_next(itf);
    for (int i = 0; i < 3; i++, p = tu_desc_next(p)) {
        tusb_desc_endpoint_t const *ep = (tusb_desc_endpoint_t const *)p;
        if (!usbd_edpt_open(rhport, ep)) return 0;
        if (ep->bmAttributes.xfer == TUSB_XFER_INTERRUPT) s.ep_evt = ep->bEndpointAddress;
        else if (tu_edpt_dir(ep->bEndpointAddress) == TUSB_DIR_IN) s.ep_in = ep->bEndpointAddress;
        else s.ep_out = ep->bEndpointAddress;
    }

    mtp_init(&s_mtp, &s_vfs_ops, NULL, MTP_STORE_ROOT, &s_idx_file_ops, NULL,
             &s_idx_ram_ops, NULL, s.dbuf, &s_payload_alloc, MTP_WRITE_BUF);
    mtp_set_serial(&s_mtp, drv_usb_serial());
    mtp_set_notice(&s_mtp, index_notice, NULL);
    mtp_set_admin_busy(&s_mtp, admin_busy_probe, NULL);
    mtp_set_session_hook(&s_mtp, session_lock_hook, NULL);
    sd_admin_set_mtp_probe(session_open_now);
    s.up = true;
    s.st = ST_IDLE;
    arm_out(rhport);
    klog_i(TAG, "MTP interface up (%s)", MTP_STORE_ROOT);
    return DRV_USB_MTP_DESC_LEN;
}

static bool mtp_drv_control(uint8_t rhport, uint8_t stage, tusb_control_request_t const *req)
{
    if (req->bmRequestType_bit.type != TUSB_REQ_TYPE_CLASS) return false;

    static uint8_t status[4] = { 4, 0, 0x01, 0x20 };
    static uint8_t cancel[6];

    switch (req->bRequest) {
    case MTP_REQ_GET_STATUS:
        return stage != CONTROL_STAGE_SETUP || tud_control_xfer(rhport, req, status, sizeof status);
    case MTP_REQ_CANCEL:
        if (stage == CONTROL_STAGE_SETUP) return tud_control_xfer(rhport, req, cancel, sizeof cancel);
        if (stage == CONTROL_STAGE_ACK) {
            abort_transaction();
            arm_out(rhport);
        }
        return true;
    case MTP_REQ_DEVICE_RESET:
        if (stage == CONTROL_STAGE_SETUP) return tud_control_status(rhport, req);
        if (stage == CONTROL_STAGE_ACK) {
            abort_transaction();
            if (s.up) mtp_reset(&s_mtp);
            arm_out(rhport);
        }
        return true;
    default:
        return false;
    }
}

static bool mtp_drv_xfer(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred)
{
    if (!s.up) return true;
    if (result != XFER_RESULT_SUCCESS) {
        abort_transaction();
        arm_out(rhport);
        return true;
    }
    if (ep_addr == s.ep_out) on_out(rhport, xferred);
    else if (ep_addr == s.ep_in) on_in(rhport);
    return true;
}

static const usbd_class_driver_t s_mtp_driver = {
    .init            = mtp_drv_init,
    .reset           = mtp_drv_reset,
    .open            = mtp_drv_open,
    .control_xfer_cb = mtp_drv_control,
    .xfer_cb         = mtp_drv_xfer,
    .sof             = NULL,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    *driver_count = 1;
    return &s_mtp_driver;
}
