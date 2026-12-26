#pragma once

/*
 * The run recording. The control thread pushes one binary sample per period into a fixed ring and
 * never makes a file call; the interface task drains the ring, formats the rows and writes them to
 * the SD card in chunks, from launch to exit, in files that split by size:
 *
 *   /sd/bala/<run>-<part>.csv      <run> the next free 4-digit number, <part> from 0
 *
 * Every part opens with `#` header lines (the bala.conf text, the build, the gains), then the
 * column names, then one row per sample, and ends with `# cont` (another part follows) or
 * `# end rows=<n> drops=<n>` (the run's last part). Fixed-point integers only.
 *
 * Pure: the file calls go through bala_rec_io_t, so the host tests run it on a fake card.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bala_conf.h"
#include "bala_ctrl.h"
#include "bala_log.h"

#define BALA_REC_LIVE_PIECE 512
#define BALA_REC_CHUNKS_MAX 4   /* chunks one service call writes when the ring is filling */

typedef struct {
    void *ctx;
    /* Does the path exist: the card ("/sd") before the run, and the directory read back after a mkdir
     * that said 0, because a card can take the call and keep nothing. */
    bool (*is_dir)(void *ctx, const char *path);
    int  (*mkdir)(void *ctx, const char *path);                    /* 0 or -errno; -EEXIST is fine */
    int  (*open)(void *ctx, const char *path);                     /* create, exclusive: fd or -errno */
    int  (*write)(void *ctx, int fd, const void *buf, size_t n);   /* bytes written or -errno */
    int  (*close)(void *ctx, int fd);
    void (*log)(void *ctx, const char *line);
    /* Optional: every byte that reaches the file also goes here, in pieces of at most
     * BALA_REC_LIVE_PIECE, and its result is ignored (a live reader that is slow loses data, bala never waits). */
    void (*live)(void *ctx, const void *buf, size_t n);
    /* Optional: closes `fd` and opens `path` again for appending, which is what puts the data on the card
     * (nothing exports fsync to an app). Returns the new fd or -errno. `fd` is closed whatever the result: after a
     * failure the caller holds no fd and does not close one. */
    int  (*reopen)(void *ctx, int fd, const char *path);
} bala_rec_io_t;

#define BALA_REC_SYNC_MS 1000   /* of data written between two reopens: a power cut loses about this much, plus the ring */

typedef enum { BALA_REC_OFF = 0, BALA_REC_ON, BALA_REC_SKIPPED, BALA_REC_FAILED, BALA_REC_CLOSED } bala_rec_state_t;

typedef struct {
    bala_rec_io_t     io;
    const bala_conf_t *conf;
    float             K[BALA_NX];
    const char       *build;
    bala_ring_t      *ring;
    char             *buf;
    unsigned          cap, len;
    int               fd;
    unsigned          run, part, rows, part_rows, part_bytes, since_sync;
    bala_rec_state_t  state;
    bool              live_hdr;
    const char       *note;        /* what the launch said about bala.conf (refused, rejected keys), header line `# conf_note` */
    char              path[40];
} bala_recw_t;

/* `buf` is bala_rec_buf_bytes(conf) long. */
void bala_recw_init(bala_recw_t *w, const bala_rec_io_t *io, const bala_conf_t *conf, const float K[BALA_NX],
                    const char *build, bala_ring_t *ring, char *buf);
/* The note the header carries under `# conf_note`: empty or NULL for none. Set before bala_recw_open. */
void bala_recw_note(bala_recw_t *w, const char *note);
/* At launch: checks the card, makes the directory, opens part 0 and writes its header. */
void bala_recw_open(bala_recw_t *w);
/* Formats and writes up to conf->rec_chunk bytes of rows per write, and up to BALA_REC_CHUNKS_MAX
 * writes while more than a quarter of the ring is waiting; splits when the part is full. The one
 * exception to the chunk bound is a part's header, written whole (at most the buffer) in the tick
 * that opens the part, with the previous part's footer before it. */
void bala_recw_service(bala_recw_t *w);
/* With a live sink, a run the card does not keep (no card, or a failure) still feeds the sink the
 * same bytes the file would have had, every chunk and one header: the live view never waits on the SD. */
/* Every exit path: the rows still in the ring, the footer, the close. A run with no file still
 * reports its drops (footer of the live sink, and the log). */
void bala_recw_close(bala_recw_t *w);

/* Puts every row the ring holds on the card now (the file is written and reopened, no footer): called when the
 * run changes mode, a fall above all, because the board may be reset by a serial port opening before the app
 * ever exits. Does nothing unless the recording is on. */
void bala_recw_sync(bala_recw_t *w);

/* The live file starts over when the next piece would pass its cap; the new file begins on a row.
 * The bytes of `p` to drop to get there: through the first newline, or all of them. */
size_t bala_live_cut(const char *p, size_t n);
