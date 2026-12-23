#pragma once

/*
 * known.yaml — the WiFi known-networks store, shared by every reader and
 * writer of the file (wpa_supplicant, iw, the wifi UI app).
 *
 *   networks:
 *     - ssid: MyNet
 *       psk: secret123
 *
 * "- ssid:" opens an entry; the next "psk:" line at any indent completes it.
 * An entry with an empty ssid is dropped, and its psk line with it. Comment
 * lines (#) and blank lines are skipped. Values are trimmed of surrounding
 * whitespace and of one pair of double quotes, so `psk: ""` is the empty
 * passphrase. Anything longer than the field is truncated.
 *
 * The grammar was hand-rolled three times and the copies disagreed; this is
 * the single implementation, and tests/host/test_known_yaml.c compiles it.
 */

#include <stddef.h>

#define KNOWN_YAML_BUF_SIZE  2048 /* KNOWN_YAML_MAX_NETS full entries, spare */
#define KNOWN_YAML_MAX_NETS  16
#define KNOWN_YAML_SSID_CAP  33   /* 32 chars + NUL — 802.11 SSID maximum */
/* A WPA2 credential is either a 63-character passphrase or a 64 hex-digit
 * pre-shared key; 64 + NUL covers both. The UI app's own input widget caps at
 * the 63-character passphrase, which is a narrower thing and stays there. */
#define KNOWN_YAML_PSK_CAP   65

typedef struct {
    char ssid[KNOWN_YAML_SSID_CAP];
    char psk[KNOWN_YAML_PSK_CAP];
} known_net_t;

/*
 * Writing. known_yaml_serialize() is the only code that emits the file:
 *
 *   networks:
 *     - ssid: <ssid>
 *       psk: <psk>
 *
 * A value is written bare, and between double quotes only when the parser's
 * trim would change it: empty (the open network, `psk: ""`), or starting or
 * ending in whitespace or a double quote. There is no escape mechanism, so a
 * value holding CR or LF is refused with -EINVAL, as is an empty ssid, an ssid
 * over KNOWN_YAML_SSID_CAP - 1 or a psk over KNOWN_YAML_PSK_CAP - 1 characters:
 * a silently cut passphrase is a network that never joins. The check covers the
 * whole list: one entry already holding such a value (a file hand-edited with
 * an inner CR) makes every later save of that list fail with -EINVAL until the
 * entry is removed by hand. More than
 * KNOWN_YAML_MAX_NETS entries, or content the reader's KNOWN_YAML_BUF_SIZE
 * would cut, give -ENOSPC.
 *
 * The caller supplies the buffer (iw serializes into the frame it read the
 * file with). Nothing is written to the file until the whole content is built
 * and known to fit, so a refusal leaves the existing list intact; the file is
 * then truncated and written in one write(), and a short write or a failed
 * close is -EIO.
 */

/* Serialize `n` entries into `buf`, NUL-terminated. Returns the byte count
 * (without the NUL), or -EINVAL / -ENOSPC. Does no I/O and never writes past
 * `bufsz`. */
int known_yaml_serialize(const known_net_t *nets, int n, char *buf,
                         size_t bufsz);

/* known_yaml_serialize() then write the result to `path`. 0 or -errno. */
int known_yaml_save(const char *path, const known_net_t *nets, int n,
                    char *buf, size_t bufsz);

/* Trim whitespace and one pair of surrounding double quotes. */
void known_yaml_copy_value(const char *src, char *dst, size_t dstsz);

/* Parse a NUL-terminated buffer, destructively (line terminators are
 * overwritten). Returns the number of entries, capped at `max`. */
int known_yaml_parse(char *buf, known_net_t *nets, int max);

/* Read `path` into `buf`, NUL-terminated. Returns the byte count, or **-1
 * when the file cannot be opened** — callers distinguish "no file here" from
 * "nothing in it" to fall back from /data to the /etc seed. A writer that
 * already owns an output buffer reads through this and parses in place,
 * rather than paying for a second one on the same stack frame. */
int known_yaml_read(const char *path, char *buf, size_t bufsz);

/* Read and parse `path`. Same -1, and an empty or unreadable file parses as
 * 0 entries — which is not the same thing and must not fall back. */
int known_yaml_load(const char *path, known_net_t *nets, int max);

/*
 * The legacy single-network config — `ssid:` / `password:` at any indent, one
 * network per file — merged into `nets` as one more entry. Same comment and
 * value rules as the main grammar.
 *
 * Appends only when the file names a non-empty ssid that `nets` does not
 * already hold and there is room: an entry the user has since re-saved through
 * the UI wins over the file they migrated from. Returns 1 when an entry was
 * appended, 0 otherwise, and advances *count with it.
 */
int known_yaml_merge_legacy(const char *path, known_net_t *nets, int *count,
                            int max);

/*
 * Where the store lives (DATA-02). wpa_supplicant, iw, the wifi app and Settings
 * all go through these, so they cannot disagree on it.
 *
 * known_yaml_store_locate() asks duneos_data_path() for /data/wifi/known.yaml
 * and returns its result: 0 with the path in `out`, or its -errno with `out`
 * empty. That result is then handed to the pure functions below, which the
 * host suite tests without a /data to stand on.
 *
 * With the store located, reads try it first and fall back to the
 * board-provisioned seed; writes go to it. Without it, reads see the seed
 * only and writes are refused with the locate error. A refused write never
 * lands anywhere else: without a /data mount, both the /data path and the
 * seed resolve onto the sysbin root, which the next reflash erases.
 */
#define KNOWN_YAML_SEED_PATH "/etc/wifi/known.yaml"
#define KNOWN_YAML_PATH_CAP  32 /* "/data/wifi/known.yaml" + NUL, spare */

int known_yaml_store_locate(char *out, size_t outsz);

/* The read side's locate (PERM-01): the same path through
 * duneos_data_path_lookup(), which creates nothing, so a reader holding no
 * FS_WRITE can call it. -ENOENT (no /data/wifi yet) reads the seed only, and,
 * like every negative result, refuses writes. */
int known_yaml_store_lookup(char *out, size_t outsz);

/* The i-th file to read, from 0; NULL past the last. Index rather than array
 * because iw runs on the shell's stack (LEG-37). */
const char *known_yaml_store_read(int locate_rc, const char *data_path, int i);

/* 0 when writes may go to `data_path`, else the locate error unchanged. */
int known_yaml_store_write(int locate_rc, const char *data_path);

/* Locate the store, refuse per known_yaml_store_write(), then known_yaml_save()
 * to it. Returns 0, the locate error, or what known_yaml_save() returns. */
int known_yaml_store_save(const known_net_t *nets, int n, char *buf,
                          size_t bufsz);

/* known_yaml_load() over known_yaml_store_read(): the first file that
 * exists wins. -1 when none does. */
int known_yaml_store_load(int locate_rc, const char *data_path,
                          known_net_t *nets, int max);
