#pragma once

/*
 * The receiving half of XMODEM and of YMODEM batch, over two small interfaces: the line
 * (read with a timeout, write) and the file side (a temporary file taken to its final
 * name only when it is complete). Nothing here knows UARTs or a file system, so the host
 * suite runs the shipped code against a simulated line.
 */

#include <stddef.h>
#include <stdint.h>

#define XYM_NAME_MAX      128    /* longest file name a header may carry, without the NUL */
#define XYM_BLOCK_MAX     1024
#define XYM_QUIET_MS      100    /* the line must be this quiet before a NAK */
#define XYM_HDR_MS        2000   /* wait for a block header mid-transfer */
#define XYM_BODY_MS       1000   /* wait for the rest of a block */
#define XYM_SILENT_MAX    10     /* headers in a row with nothing: 20 s, more than dbt waits for a late answer */
#define XYM_ERRORS_MAX    10     /* bad blocks in a row */
#define XYM_PURGE_READS   32     /* 64-byte reads to drain the rest of a bad block */
#define XYM_JUNK_MAX      4096   /* bytes in a row that start no block: counted as one bad block */
#define XYM_START_MS      3000   /* between two handshake bytes */
#define XYM_START_TRIES   33     /* 99 s */

typedef struct {
    void *ctx;
    /* Up to `n` bytes that arrive within `timeout_ms`: the count, or 0 when none did. */
    int (*read)(void *ctx, uint8_t *buf, int n, uint32_t timeout_ms);
    int (*write)(void *ctx, const uint8_t *buf, int n);
} xym_line_t;

typedef struct {
    void *ctx;
    /* Open the temporary file for `name`, creating its folders. `size` is -1 when the
     * sender gave none. 0, or -errno (EEXIST: the file is there and may not be replaced). */
    int  (*open)(void *ctx, const char *name, int64_t size);
    int  (*write)(void *ctx, const uint8_t *buf, size_t n);   /* 0 or -errno */
    int  (*commit)(void *ctx);                                /* close, take the final name; 0 or -errno */
    void (*abort)(void *ctx);                                 /* close and remove the temporary file */
} xym_file_t;

typedef enum {
    XYM_OK = 0,
    XYM_ERR_CANCELLED = 1,   /* the sender sent CAN */
    XYM_ERR_ERRORS    = 2,   /* too many bad blocks in a row */
    XYM_ERR_SILENT    = 3,   /* nothing came */
    XYM_ERR_FILE      = 4,   /* the file side failed (full card, close failed, refused name) */
    XYM_ERR_SIZE      = 5,   /* the bytes written differ from the length in the header */
    XYM_ERR_LINE      = 6,   /* the line itself failed */
} xym_status_t;

const char *xym_status_text(xym_status_t s);

/* XMODEM into the file `name`: asks for CRC, then the checksum, as BusyBox's rx. */
xym_status_t xym_recv_xmodem(const xym_line_t *line, const xym_file_t *file, const char *name);

/* YMODEM batch: every file the sender names, until its empty header. `files` counts the
 * files committed. On a refusal or a failure the batch stops at that file. */
xym_status_t xym_recv_batch(const xym_line_t *line, const xym_file_t *file, int *files);

/* Why a YMODEM name is refused: absolute, a ".." component, empty, or over XYM_NAME_MAX.
 * 1 when it is refused. */
int xym_name_refused(const char *name);

uint16_t xym_crc16(const uint8_t *p, size_t n);
