#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/mtp_index.h"

/*
 * SD-BUSY-01: the MTP responder, USB-free.
 *
 * The board stays the only owner of the FAT filesystem; the PC lists, reads,
 * writes and deletes through it, by object. This unit holds the object-handle
 * table, the MTP datasets and the mapping onto the VFS. It sees neither
 * TinyUSB nor ESP-IDF: the filesystem is the mtp_fs_ops_t below and the USB
 * container framing belongs to the transport (drv_usb_mtp.c), so the host suite
 * runs the shipped code (tests/host/test_mtp.c).
 *
 * Transport protocol, one transaction at a time:
 *   mtp_command()  -> MTP_PHASE_RESPONSE: read mtp_resp_*().
 *                  -> MTP_PHASE_DATA_OUT: send mtp_out_length() payload bytes
 *                     pulled with mtp_out_read(), then mtp_out_end(), then
 *                     the response.
 *                  -> MTP_PHASE_DATA_IN: feed the payload to mtp_in_write(),
 *                     then mtp_in_end(), then the response.
 */

#define MTP_STORAGE_ID   0x00010001u
#define MTP_DATASET_MAX  1024        /* largest dataset exchanged in one piece */

/* Operation codes */
#define MTP_OP_GET_DEVICE_INFO     0x1001
#define MTP_OP_OPEN_SESSION        0x1002
#define MTP_OP_CLOSE_SESSION       0x1003
#define MTP_OP_GET_STORAGE_IDS     0x1004
#define MTP_OP_GET_STORAGE_INFO    0x1005
#define MTP_OP_GET_NUM_OBJECTS     0x1006
#define MTP_OP_GET_OBJECT_HANDLES  0x1007
#define MTP_OP_GET_OBJECT_INFO     0x1008
#define MTP_OP_GET_OBJECT          0x1009
#define MTP_OP_DELETE_OBJECT       0x100B
#define MTP_OP_SEND_OBJECT_INFO    0x100C
#define MTP_OP_SEND_OBJECT         0x100D
#define MTP_OP_GET_PARTIAL_OBJECT  0x101B

/* Response codes */
#define MTP_RC_OK                    0x2001
#define MTP_RC_GENERAL_ERROR         0x2002
#define MTP_RC_SESSION_NOT_OPEN      0x2003
#define MTP_RC_OP_NOT_SUPPORTED      0x2005
#define MTP_RC_PARAM_NOT_SUPPORTED   0x2006
#define MTP_RC_INCOMPLETE_TRANSFER   0x2007
#define MTP_RC_INVALID_STORAGE_ID    0x2008
#define MTP_RC_INVALID_OBJECT_HANDLE 0x2009
#define MTP_RC_STORE_FULL            0x200C
#define MTP_RC_ACCESS_DENIED         0x200F
#define MTP_RC_STORE_NOT_AVAILABLE   0x2013
#define MTP_RC_NO_VALID_OBJECT_INFO  0x2015
#define MTP_RC_DEVICE_BUSY           0x2019
#define MTP_RC_INVALID_PARENT        0x201A
#define MTP_RC_INVALID_PARAMETER     0x201D
#define MTP_RC_SESSION_ALREADY_OPEN  0x201E

#define MTP_FMT_UNDEFINED    0x3000
#define MTP_FMT_ASSOCIATION  0x3001

#define MTP_HANDLE_ROOT_ALL  0xFFFFFFFFu

#define MTP_O_READ   0
#define MTP_O_WRITE  1   /* create or truncate */

/* Return non-zero from the callback to stop the listing early. */
typedef int (*mtp_list_cb)(void *arg, const char *name, bool is_dir,
                           uint64_t size, uint32_t mtime);

/* Every operation takes a full VFS path and returns 0 / a count, or -errno. */
typedef struct {
    int (*list)(void *ctx, const char *path, mtp_list_cb cb, void *arg);
    int (*stat)(void *ctx, const char *path, bool *is_dir, uint64_t *size,
                uint32_t *mtime);
    int (*open)(void *ctx, const char *path, int mode);   /* fd >= 0 */
    int (*pread)(void *ctx, int fd, uint64_t off, void *buf, size_t len);
    int (*pwrite)(void *ctx, int fd, uint64_t off, const void *buf, size_t len);
    int (*close)(void *ctx, int fd);
    int (*unlink)(void *ctx, const char *path);
    int (*rmdir)(void *ctx, const char *path);
    int (*mkdir)(void *ctx, const char *path);
    int (*statfs)(void *ctx, uint64_t *total, uint64_t *free_bytes);
} mtp_fs_ops_t;

typedef enum {
    MTP_PHASE_RESPONSE,
    MTP_PHASE_DATA_OUT,
    MTP_PHASE_DATA_IN,
} mtp_phase_t;

typedef enum {
    MTP_NONE,
    MTP_BUF,
    MTP_FILE,
    MTP_OBJINFO,
} mtp_xfer_kind_t;

/* RAM-03: where the SendObject payload buffer comes from. alloc returns NULL on
 * failure; mtp.c calls it in task context only. */
typedef struct {
    void *(*alloc)(void *ctx, size_t n);
    void  (*release)(void *ctx, void *p);
    void  *ctx;
} mtp_alloc_t;

typedef struct {
    const mtp_fs_ops_t *fs;
    void               *fs_ctx;
    const char         *root;      /* VFS path of the storage, e.g. "/sd" */
    mtp_index_t         idx;
    bool                session;
    const char        *serial;
    bool              (*admin_busy)(void *ctx);
    void               *admin_ctx;
    void              (*session_cb)(void *ctx, bool open);
    void               *session_ctx;

    /* The dataset being built or received (MTP_DATASET_MAX bytes, the caller's)
     * and the SendObject payload being coalesced, which exists only from
     * SendObject until the transfer ends. */
    uint8_t            *buf;
    size_t              buf_len;
    mtp_alloc_t         palloc;
    uint8_t            *pbuf;
    size_t              pcap;
    bool                buf_overflow;
    size_t              wfill;
    int                 werr;

    mtp_xfer_kind_t     xfer;
    size_t              out_pos;
    uint64_t            out_total;
    uint64_t            out_left;
    uint64_t            file_off;
    int                 fd;
    bool                io_error;

    uint32_t            pend_handle;
    uint32_t            pend_parent;
    uint32_t            pend_size;

    void              (*notice)(void *ctx, int what);
    void               *notice_ctx;
    bool                full_noted;

    uint16_t            resp;
    uint32_t            resp_p[3];
    unsigned            resp_np;
} mtp_t;

#define MTP_NOTICE_IDX_FALLBACK  1   /* the index storage did not open: RAM store */
#define MTP_NOTICE_IDX_FULL      2   /* an object was not listed: index at capacity */
#define MTP_NOTICE_PAYLOAD_NOMEM 3   /* SendObject refused: no payload buffer */

/* `buf` is the dataset buffer, MTP_DATASET_MAX bytes. The payload buffer is
 * `payload_cap` bytes (a multiple of 512), taken from `palloc` when SendObject
 * starts and given back when the transfer ends: SendObject data reaches the
 * filesystem in writes of exactly that size at offsets that are multiples of
 * it, so the FAT layer never does a read-modify-write of a partial sector. The
 * index storage is `primary`, or `fallback` when it cannot be opened. 0 or
 * -EINVAL. */
int mtp_init(mtp_t *m, const mtp_fs_ops_t *fs, void *fs_ctx, const char *root,
             const mtp_index_ops_t *primary, void *primary_ctx,
             const mtp_index_ops_t *fallback, void *fallback_ctx,
             uint8_t *buf, const mtp_alloc_t *palloc, size_t payload_cap);

/* The serial DeviceInfo reports; it must be the USB string descriptor's. NULL or
 * never set: MTP_USB_SERIAL. The string must outlive the responder. */
void mtp_set_serial(mtp_t *m, const char *serial);

void mtp_set_notice(mtp_t *m, void (*notice)(void *ctx, int what), void *ctx);

/* SETTINGS-05: asked by OpenSession, after it has marked the session open. True
 * means an SD administration operation is running: the session is rolled back and
 * the host is answered Device_Busy, so no filesystem op reaches FatFS under it.
 * Call after mtp_init. */
void mtp_set_admin_busy(mtp_t *m, bool (*busy)(void *ctx), void *ctx);

/* Told once when a session opens (after OpenSession succeeded) and once when it
 * ends, by CloseSession or by mtp_reset. Never twice in a row with the same value.
 * The kernel holds a CPU wake lock for the length of a session (ADR 067). Call
 * after mtp_init. */
void mtp_set_session_hook(mtp_t *m, void (*cb)(void *ctx, bool open), void *ctx);

/* Whether a session is open. Safe to call from another task. */
bool mtp_session_open(const mtp_t *m);

/* The bus went away or was reset: close what is open, forget the session and
 * every handle (none is ever reissued). */
void mtp_reset(mtp_t *m);

mtp_phase_t mtp_command(mtp_t *m, uint16_t op, const uint32_t *params, unsigned np);

uint16_t        mtp_resp_code(const mtp_t *m);
const uint32_t *mtp_resp_params(const mtp_t *m, unsigned *np);

uint64_t mtp_out_length(const mtp_t *m);
size_t   mtp_out_read(mtp_t *m, void *dst, size_t cap);  /* 0 = done or failed */
void     mtp_out_end(mtp_t *m);

int  mtp_in_write(mtp_t *m, const void *src, size_t len);
void mtp_in_end(mtp_t *m, bool complete);

/* End of a host-to-device data phase after one bulk OUT transfer that asked
 * for `requested` bytes and got `got`. A declared length ends it at zero bytes
 * left; an unknown one (0xFFFFFFFF) ends on the first short transfer, which
 * can be anything from a ZLP to requested - 1 bytes. */
bool mtp_rx_done(bool unknown_len, uint32_t left, size_t got, size_t requested);

/* A data container whose declared length is a whole number of bulk packets is
 * followed by a zero-length packet from the host. The OUT endpoint must stay
 * armed for it while the response goes out: a host blocked on that ZLP never
 * reads the response and the transaction times out. */
bool mtp_rx_expects_zlp(bool unknown_len, uint32_t container_len, size_t packet);

#define MTP_HDR_LEN      12u
#define MTP_CT_COMMAND   1u

/* The first packet of a host-to-device data phase is a command container: the
 * host dropped that data phase and started a new transaction. */
bool mtp_rx_abandoned(bool first, const uint8_t *pkt, size_t got);

/* UTF-8 <-> MTP string (length byte, UTF-16LE units, NUL unit). Exposed for the
 * tests. mtp_str_put returns the bytes written or -1; mtp_str_get returns the
 * bytes consumed or -1. */
int mtp_str_put(uint8_t *dst, size_t cap, const char *utf8);
int mtp_str_get(const uint8_t *src, size_t len, char *utf8, size_t cap);
