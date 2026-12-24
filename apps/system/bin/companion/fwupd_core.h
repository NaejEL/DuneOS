#pragma once

/*
 * fwupd's decisions, with no file, no device and no console in them: what an image has to be
 * before it is sent, what is refused (each refusal its own exit code and text), and how an
 * image is streamed to a companion while it is hashed again. fwupd.c does the I/O; the host
 * suite (tests/host/test_fwupd.c) drives this file against a fake companion.
 *
 * The policy of ADR 076: an image is sent only when it is the catalogue's, for the declared
 * chip, at the pinned version, and fits the slot; a downgrade or a chip with no way back is a
 * decision a person takes aloud (--force with a reason); nothing is sent without a yes.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <duneos/companion.h>

/* Exit codes. A refusal sends nothing to the chip. */
enum {
    FWUPD_OK               = 0,
    FWUPD_FAILED           = 1,    /* an I/O or device failure */
    FWUPD_USAGE            = 2,
    FWUPD_REFUSE_CHIP      = 10,   /* the image is for another chip */
    FWUPD_REFUSE_HASH      = 11,   /* not the catalogue's image */
    FWUPD_REFUSE_VERSION   = 12,   /* the image is not the pinned version */
    FWUPD_REFUSE_SIZE      = 13,   /* does not fit the slot */
    FWUPD_REFUSE_DOWNGRADE = 14,
    FWUPD_REFUSE_UP_TO_DATE = 15,  /* running == pinned */
    FWUPD_REFUSE_TOO_OLD   = 16,   /* running < min_running_version */
    FWUPD_REFUSE_NO_RECOVERY = 17, /* a failed update cannot be undone */
    FWUPD_REFUSE_BATTERY   = 18,
    FWUPD_REFUSE_NO_CONFIRM = 19,
    FWUPD_REFUSE_FORCE_REASON = 20, /* --force without --reason */
    FWUPD_REFUSE_NO_IMAGE  = 21,   /* the catalogue's image is not on the device */
    FWUPD_REFUSE_NO_COMPANION = 22,
    FWUPD_REFUSE_NO_CATALOGUE = 23,
    FWUPD_STREAM_CHANGED   = 24,   /* the image changed between check and send */
};

#define FWUPD_BATTERY_MIN_PERCENT 30
#define FWUPD_REASON_MAX          96

/* One image of /lib/firmware/catalogue.json, the fields fwupd reads. */
typedef struct {
    char     id[48];
    char     chip[24];
    char     version[COMPANION_VERSION_MAX];
    char     sha256[65];
    char     min_running[COMPANION_VERSION_MAX];
    uint32_t size;
    uint32_t max_size;
    uint8_t  recovery;
} fwupd_entry_t;

/* What the image file says about itself, from its first bytes. */
#define FWUPD_HEADER_BYTES 80
typedef struct {
    uint16_t chip_id;
    char     version[32];
} fwupd_image_hdr_t;

/* The ESP-IDF image chip ids (esp_image_header_t.chip_id), 0xFFFF for a name this does not know. */
uint16_t fwupd_chip_id(const char *chip);

/* The header of an ESP image and its esp_app_desc_t version: 0, or -1 when `buf` is not an ESP
 * app image (magic 0xE9, app descriptor magic 0xABCD5432). `len` >= FWUPD_HEADER_BYTES. */
int fwupd_parse_image_header(const uint8_t *buf, size_t len, fwupd_image_hdr_t *out);

/* The catalogue.json of a device: one flat image object per line (tools/dbt/firmware.py).
 * Finds `image_id`: 0, or -1. */
int fwupd_catalogue_find(const char *text, size_t len, const char *image_id, fwupd_entry_t *out);

typedef struct {
    const companion_info_t *info;     /* the companion, as the kernel reports it */
    const fwupd_entry_t    *entry;    /* the catalogue's image for it */
    uint16_t                image_chip_id;
    const char             *image_version;   /* esp_app_desc_t.version */
    uint32_t                image_size;
    const char             *image_sha256;    /* hex, of the file as read now */
    bool                    force;
    const char             *reason;          /* NULL when none was given */
    bool                    battery_declared;
    int                     battery_percent; /* < 0: unreadable */
} fwupd_plan_t;

/* The refusal of a plan, or FWUPD_OK, with its text in `msg`. Checked in this order: force
 * without a reason, chip, hash and size of the file, version, slot, an update with nothing to
 * do, a running version too old to update, a downgrade, a chip with no recovery, the battery.
 * --force --reason lifts the downgrade and no-recovery refusals only. */
int fwupd_check(const fwupd_plan_t *plan, char *msg, size_t msglen);

/* The last gate: `yes_flag` (--yes, which the PC side only passes after its own typed
 * confirmation) or `typed_yes` (the word typed on this console). */
int fwupd_confirm(bool yes_flag, bool typed_yes, char *msg, size_t msglen);

/* How the plan reads, for the person about to confirm. */
void fwupd_describe(const fwupd_plan_t *plan, char *out, size_t outlen);

const char *fwupd_recovery_name(uint8_t recovery);

/* ---- command line --------------------------------------------------------------------- */

typedef enum { FWUPD_CMD_BAD = 0, FWUPD_CMD_LIST, FWUPD_CMD_CHECK, FWUPD_CMD_UPDATE } fwupd_cmd_t;

typedef struct {
    const char *id;
    bool        dry_run, yes, force;
    const char *reason;
} fwupd_args_t;

/* The verb of `companion ...` and the options of `update`. No argument is the boot-time check
 * of init.yaml. Any other verb (`get-devices` and `fwupd`'s old ones among them), a stray
 * option or an over-long reason is FWUPD_CMD_BAD. */
fwupd_cmd_t fwupd_parse_command(int argc, char **argv, fwupd_args_t *out);

/* ---- streaming ------------------------------------------------------------------------ */

typedef struct {
    /* the image, read again from the start; bytes read, 0 at the end, -1 on error */
    ssize_t (*read_image)(void *ctx, void *buf, size_t len);
    int     (*begin)(void *ctx, uint32_t size);
    ssize_t (*write)(void *ctx, const void *buf, size_t len);
    int     (*end)(void *ctx);
    int     (*activate)(void *ctx);
    int     (*abort)(void *ctx);
} fwupd_io_t;

/* BEGIN, the image in chunks while it is hashed again, then END and ACTIVATE. The hash of what
 * was sent must be `want_sha256` and its length `size`: otherwise ABORT, never END, and
 * FWUPD_STREAM_CHANGED. A companion refusal is FWUPD_FAILED, after an ABORT. */
int fwupd_stream(const fwupd_io_t *io, void *ctx, uint32_t size, const char *want_sha256,
                 char *msg, size_t msglen);

/* ---- the marker of an update in flight ------------------------------------------------ */

#define FWUPD_PENDING_PATH "/data/companion/pending"

/* "<id> <from> <target>\n": the companion's id, the version that ran, the pinned one. Returns the
 * length written, or -1 when it does not fit. */
int fwupd_pending_format(char *out, size_t outlen, const char *id, const char *from,
                         const char *target);

/* Splits such a line in place (the newline is cut): 0, or -1 when it has not three fields. */
int fwupd_pending_parse(char *line, const char **id, const char **from, const char **target);
