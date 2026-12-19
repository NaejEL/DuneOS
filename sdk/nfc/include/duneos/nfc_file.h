#pragma once

/*
 * nfc_file — Flipper's `.nfc` format, Version 4, read and written.
 *
 * The parser is a line feeder: hand it chunks as they come off a file and it
 * never holds more than one line, so a 4K Classic (15 KiB of text) is never
 * in memory as text. nfc_file_parse() is the same thing over one buffer.
 *
 * Reads Version 4, and Versions 3 and 2 of NTAG/Ultralight and MIFARE
 * Classic, into the same model. Anything else is refused with -ENOTSUP and
 * the version stays in `version` so a message can name it. Unknown keys are
 * ignored (a newer Flipper adds some); a malformed line of a known key is
 * -EINVAL. A UTF-8 BOM, CRLF line ends and trailing blank lines are accepted.
 *
 * The serializer writes one line per call of the callback, never more than
 * NFC_FILE_CHUNK_MAX bytes, so the caller can write straight to a descriptor.
 */

#include "duneos/nfc_card.h"

#define NFC_FILE_VERSION    4
#define NFC_FILE_LINE_MAX   192
#define NFC_FILE_CHUNK_MAX  128

typedef int (*nfc_write_fn)(void *ctx, const char *s, size_t n);

typedef struct {
    nfc_dev_t *dev;
    int        version;      /* the Version: line, 0 until seen */
    int        err;          /* first error, sticky */
    uint16_t   len;
    uint8_t    lines;        /* non-comment lines seen */
    uint8_t    skip;         /* discarding the rest of a long comment */
    uint8_t    bom;          /* bytes of the BOM already skipped */
    uint8_t    have_type;
    uint8_t    have_filetype;
    char       line[NFC_FILE_LINE_MAX];
} nfc_file_parser_t;

void nfc_file_parser_init(nfc_file_parser_t *p, nfc_dev_t *dev);

/* Returns 0, or the first error (also left in p->err). */
int nfc_file_parser_feed(nfc_file_parser_t *p, const char *buf, size_t n);

/* Flushes the last line and checks that a Filetype, a Version and a Device
 * type were seen. */
int nfc_file_parser_end(nfc_file_parser_t *p);

int nfc_file_parse(const char *buf, size_t n, nfc_dev_t *dev);

/* Streams `d` through `wr`, one line per call. Returns 0, or the callback's
 * first negative return, or -EINVAL for a device that holds no type. */
int nfc_file_serialize(const nfc_dev_t *d, nfc_write_fn wr, void *ctx);

/* True for a name ending in ".nfc", in any case (a FAT card answers 8.3
 * upper case). */
bool nfc_file_is_name(const char *name);
