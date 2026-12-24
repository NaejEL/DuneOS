#include "fwupd_core.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "sha256.h"

#define ESP_IMAGE_MAGIC     0xE9
#define APP_DESC_MAGIC      0xABCD5432u
#define APP_DESC_OFFSET     32          /* 24 header + 8 segment header */
#define APP_DESC_VERSION_AT (APP_DESC_OFFSET + 16)
#define APP_DESC_VERSION_N  32
#define CHIP_ID_AT          12

uint16_t fwupd_chip_id(const char *chip)
{
    static const struct { const char *name; uint16_t id; } ids[] = {
        { "esp32", 0x0000 }, { "esp32s2", 0x0002 }, { "esp32c3", 0x0005 },
        { "esp32s3", 0x0009 }, { "esp32c2", 0x000C }, { "esp32c6", 0x000D },
        { "esp32h2", 0x0010 }, { "esp32p4", 0x0012 }, { "esp32c5", 0x0017 },
        { "esp32c61", 0x0014 },
    };
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
        if (strcmp(chip, ids[i].name) == 0)
            return ids[i].id;
    return 0xFFFF;
}

int fwupd_parse_image_header(const uint8_t *buf, size_t len, fwupd_image_hdr_t *out)
{
    if (len < FWUPD_HEADER_BYTES || buf[0] != ESP_IMAGE_MAGIC)
        return -1;
    uint32_t magic = (uint32_t)buf[APP_DESC_OFFSET] | ((uint32_t)buf[APP_DESC_OFFSET + 1] << 8) |
                     ((uint32_t)buf[APP_DESC_OFFSET + 2] << 16) |
                     ((uint32_t)buf[APP_DESC_OFFSET + 3] << 24);
    if (magic != APP_DESC_MAGIC)
        return -1;
    out->chip_id = (uint16_t)(buf[CHIP_ID_AT] | (buf[CHIP_ID_AT + 1] << 8));
    memcpy(out->version, buf + APP_DESC_VERSION_AT, APP_DESC_VERSION_N);
    out->version[APP_DESC_VERSION_N - 1] = '\0';
    return 0;
}

/* ---- the device catalogue --------------------------------------------------------------- */

/* `"key":` in a line, then a string or an unsigned integer value. */
static const char *value_of(const char *line, size_t len, const char *key, size_t *vlen,
                            bool *quoted)
{
    char pat[40];
    int n = snprintf(pat, sizeof(pat), "\"%s\":", key);
    if (n <= 0 || (size_t)n >= sizeof(pat))
        return NULL;
    for (size_t i = 0; i + (size_t)n <= len; i++) {
        if (memcmp(line + i, pat, (size_t)n) != 0)
            continue;
        const char *v = line + i + n;
        size_t room = len - i - (size_t)n;
        size_t k = 0;
        if (room && *v == '"') {
            v++;
            room--;
            while (k < room && v[k] != '"') k++;
            if (k == room) return NULL;
            *quoted = true;
        } else {
            while (k < room && v[k] >= '0' && v[k] <= '9') k++;
            if (k == 0) return NULL;
            *quoted = false;
        }
        *vlen = k;
        return v;
    }
    return NULL;
}

static int get_str(const char *line, size_t len, const char *key, char *dst, size_t cap)
{
    size_t vlen;
    bool quoted;
    const char *v = value_of(line, len, key, &vlen, &quoted);
    if (!v || !quoted || vlen >= cap)
        return -1;
    memcpy(dst, v, vlen);
    dst[vlen] = '\0';
    return 0;
}

static int get_uint(const char *line, size_t len, const char *key, uint32_t *dst)
{
    size_t vlen;
    bool quoted;
    const char *v = value_of(line, len, key, &vlen, &quoted);
    if (!v || quoted || vlen > 10)
        return -1;
    unsigned long long n = 0;
    for (size_t i = 0; i < vlen; i++)
        n = n * 10 + (unsigned long long)(v[i] - '0');
    if (n > 0xFFFFFFFFull)
        return -1;
    *dst = (uint32_t)n;
    return 0;
}

static int parse_entry(const char *line, size_t len, fwupd_entry_t *out)
{
    char recovery[16];
    memset(out, 0, sizeof(*out));
    if (get_str(line, len, "id", out->id, sizeof(out->id)) ||
        get_str(line, len, "chip", out->chip, sizeof(out->chip)) ||
        get_str(line, len, "version", out->version, sizeof(out->version)) ||
        get_str(line, len, "sha256", out->sha256, sizeof(out->sha256)) ||
        get_str(line, len, "min_running_version", out->min_running, sizeof(out->min_running)) ||
        get_str(line, len, "recovery", recovery, sizeof(recovery)) ||
        get_uint(line, len, "size", &out->size) ||
        get_uint(line, len, "max_size", &out->max_size))
        return -1;
    if (strcmp(recovery, "none") == 0)           out->recovery = COMPANION_RECOVERY_NONE;
    else if (strcmp(recovery, "physical") == 0)  out->recovery = COMPANION_RECOVERY_PHYSICAL;
    else if (strcmp(recovery, "automatic") == 0) out->recovery = COMPANION_RECOVERY_AUTOMATIC;
    else return -1;
    return 0;
}

int fwupd_catalogue_find(const char *text, size_t len, const char *image_id, fwupd_entry_t *out)
{
    char want[64];
    int n = snprintf(want, sizeof(want), "\"id\":\"%s\"", image_id);
    if (n <= 0 || (size_t)n >= sizeof(want))
        return -1;
    size_t at = 0;
    while (at < len) {
        const char *line = text + at;
        size_t end = at;
        while (end < len && text[end] != '\n') end++;
        size_t llen = end - at;
        for (size_t i = 0; i + (size_t)n <= llen; i++)
            if (memcmp(line + i, want, (size_t)n) == 0)
                return parse_entry(line, llen, out);
        at = end + 1;
    }
    return -1;
}

/* ---- the plan ----------------------------------------------------------------------------- */

const char *fwupd_recovery_name(uint8_t recovery)
{
    switch (recovery) {
    case COMPANION_RECOVERY_NONE:      return "none";
    case COMPANION_RECOVERY_PHYSICAL:  return "physical";
    default:                           return "automatic";
    }
}

static int refuse(int code, char *msg, size_t msglen, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static int refuse(int code, char *msg, size_t msglen, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, msglen, fmt, ap);
    va_end(ap);
    return code;
}

int fwupd_check(const fwupd_plan_t *p, char *msg, size_t msglen)
{
    const companion_info_t *info = p->info;
    const fwupd_entry_t *e = p->entry;
    bool forced = p->force && p->reason && p->reason[0];

    if (p->force && !forced)
        return refuse(FWUPD_REFUSE_FORCE_REASON, msg, msglen,
                      "--force needs --reason \"<why>\": a forced update is recorded with it");

    uint16_t want_chip = fwupd_chip_id(info->chip);
    if (want_chip == 0xFFFF || p->image_chip_id != want_chip)
        return refuse(FWUPD_REFUSE_CHIP, msg, msglen,
                      "the image is for chip id 0x%02x, the companion %s is a %s (0x%02x)",
                      (unsigned)p->image_chip_id, info->id, info->chip, (unsigned)want_chip);

    if (strcmp(p->image_sha256, e->sha256) != 0 || p->image_size != e->size)
        return refuse(FWUPD_REFUSE_HASH, msg, msglen,
                      "the image is not the catalogue's %s %s: sha256 %.16s... (%u bytes), "
                      "the catalogue says %.16s... (%u bytes)", e->id, e->version,
                      p->image_sha256, (unsigned)p->image_size, e->sha256, (unsigned)e->size);

    if (strcmp(p->image_version, info->pinned) != 0 || strcmp(e->version, info->pinned) != 0)
        return refuse(FWUPD_REFUSE_VERSION, msg, msglen,
                      "the image is version %s, the board pins %s", p->image_version,
                      info->pinned);

    if (p->image_size > info->max_size)
        return refuse(FWUPD_REFUSE_SIZE, msg, msglen,
                      "the image is %u bytes, the slot holds %u", (unsigned)p->image_size,
                      (unsigned)info->max_size);

    if (info->running_valid) {
        companion_version_t running, pinned, min;
        if (companion_version_parse(info->running, &running) != 0 ||
            companion_version_parse(info->pinned, &pinned) != 0 ||
            companion_version_parse(e->min_running, &min) != 0)
            return refuse(FWUPD_FAILED, msg, msglen,
                          "cannot read a version: running '%s', pinned '%s', minimum '%s'",
                          info->running, info->pinned, e->min_running);
        int cmp = companion_version_cmp(&running, &pinned);
        if (cmp == 0)
            return refuse(FWUPD_REFUSE_UP_TO_DATE, msg, msglen,
                          "%s already runs %s: nothing to do", info->id, info->running);
        if (companion_version_cmp(&running, &min) < 0)
            return refuse(FWUPD_REFUSE_TOO_OLD, msg, msglen,
                          "%s runs %s, older than %s, the oldest this update can start from",
                          info->id, info->running, e->min_running);
        if (cmp > 0 && !forced)
            return refuse(FWUPD_REFUSE_DOWNGRADE, msg, msglen,
                          "%s runs %s, newer than the pinned %s: that is a downgrade (--force "
                          "--reason \"<why>\" to do it)", info->id, info->running, info->pinned);
    }

    if (info->recovery == COMPANION_RECOVERY_NONE && !forced)
        return refuse(FWUPD_REFUSE_NO_RECOVERY, msg, msglen,
                      "a failed update of %s cannot be recovered (recovery: none): --force "
                      "--reason \"<why>\" to take the risk", info->id);

    if (p->battery_declared &&
        (p->battery_percent < 0 || p->battery_percent < FWUPD_BATTERY_MIN_PERCENT)) {
        if (p->battery_percent < 0)
            return refuse(FWUPD_REFUSE_BATTERY, msg, msglen,
                          "the battery level is unreadable: plug the board in and retry");
        return refuse(FWUPD_REFUSE_BATTERY, msg, msglen,
                      "the battery is at %d%%, an update needs %d%%", p->battery_percent,
                      FWUPD_BATTERY_MIN_PERCENT);
    }

    msg[0] = '\0';
    return FWUPD_OK;
}

int fwupd_confirm(bool yes_flag, bool typed_yes, char *msg, size_t msglen)
{
    if (yes_flag || typed_yes) {
        msg[0] = '\0';
        return FWUPD_OK;
    }
    return refuse(FWUPD_REFUSE_NO_CONFIRM, msg, msglen,
                  "not confirmed: type yes at the prompt, or pass --yes");
}

void fwupd_describe(const fwupd_plan_t *p, char *out, size_t outlen)
{
    const companion_info_t *i = p->info;
    int n = snprintf(out, outlen,
                     "update %s (%s): running %s -> %s\r\n"
                     "  image %s, %u bytes, sha256 %.16s...\r\n"
                     "  recovery if it fails: %s\r\n",
                     i->id, i->chip, i->running_valid ? i->running : "unreadable", i->pinned,
                     p->entry->id, (unsigned)p->image_size, p->image_sha256,
                     fwupd_recovery_name(i->recovery));
    if (n > 0 && (size_t)n < outlen && !p->battery_declared)
        snprintf(out + n, outlen - (size_t)n,
                 "  no battery is declared on this board: keep it on USB power\r\n");
}

/* ---- streaming ---------------------------------------------------------------------------- */

#define STREAM_CHUNK COMPANION_CHUNK_MAX

int fwupd_stream(const fwupd_io_t *io, void *ctx, uint32_t size, const char *want_sha256,
                 char *msg, size_t msglen)
{
    static uint8_t chunk[STREAM_CHUNK];
    sha256_t sha;
    char got[SHA256_HEX_LEN + 1];
    uint32_t sent = 0;

    if (io->begin(ctx, size) != 0)
        return refuse(FWUPD_FAILED, msg, msglen, "the companion refused to begin the update");

    sha256_init(&sha);
    for (;;) {
        ssize_t n = io->read_image(ctx, chunk, sizeof(chunk));
        if (n < 0) {
            io->abort(ctx);
            return refuse(FWUPD_FAILED, msg, msglen, "the image could not be read again");
        }
        if (n == 0)
            break;
        if ((uint32_t)n > size - sent) {
            io->abort(ctx);
            return refuse(FWUPD_STREAM_CHANGED, msg, msglen,
                          "the image grew since it was checked: update aborted");
        }
        sha256_update(&sha, chunk, (size_t)n);
        size_t off = 0;
        while (off < (size_t)n) {
            ssize_t w = io->write(ctx, chunk + off, (size_t)n - off);
            if (w <= 0) {
                io->abort(ctx);
                return refuse(FWUPD_FAILED, msg, msglen,
                              "the companion refused data after %u bytes: update aborted",
                              (unsigned)(sent + off));
            }
            off += (size_t)w;
        }
        sent += (uint32_t)n;
    }
    sha256_final_hex(&sha, got);

    if (sent != size || strcmp(got, want_sha256) != 0) {
        io->abort(ctx);
        return refuse(FWUPD_STREAM_CHANGED, msg, msglen,
                      "the image changed since it was checked (%u of %u bytes, sha256 %.16s...): "
                      "update aborted before its end", (unsigned)sent, (unsigned)size, got);
    }
    if (io->end(ctx) != 0) {
        io->abort(ctx);
        return refuse(FWUPD_FAILED, msg, msglen, "the companion rejected the finished image");
    }
    if (io->activate(ctx) != 0)
        return refuse(FWUPD_FAILED, msg, msglen, "the companion did not activate the new image");
    msg[0] = '\0';
    return FWUPD_OK;
}

static int parse_update_options(int argc, char **argv, fwupd_args_t *a)
{
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0) a->dry_run = true;
        else if (strcmp(argv[i], "--yes") == 0) a->yes = true;
        else if (strcmp(argv[i], "--force") == 0) a->force = true;
        else if (strcmp(argv[i], "--reason") == 0 && i + 1 < argc) a->reason = argv[++i];
        else if (strncmp(argv[i], "--reason=", 9) == 0) a->reason = argv[i] + 9;
        else if (argv[i][0] != '-' && !a->id) a->id = argv[i];
        else return -1;
    }
    if (a->reason && strlen(a->reason) >= FWUPD_REASON_MAX)
        return -1;
    return 0;
}

fwupd_cmd_t fwupd_parse_command(int argc, char **argv, fwupd_args_t *out)
{
    memset(out, 0, sizeof(*out));
    if (argc == 0)
        return FWUPD_CMD_CHECK;
    if (argc == 2 && strcmp(argv[1], "list") == 0)
        return FWUPD_CMD_LIST;
    if (argc == 2 && strcmp(argv[1], "check") == 0)
        return FWUPD_CMD_CHECK;
    if (argc >= 2 && strcmp(argv[1], "update") == 0)
        return parse_update_options(argc, argv, out) == 0 ? FWUPD_CMD_UPDATE : FWUPD_CMD_BAD;
    return FWUPD_CMD_BAD;
}

int fwupd_pending_format(char *out, size_t outlen, const char *id, const char *from,
                         const char *target)
{
    int n = snprintf(out, outlen, "%s %s %s\n", id, from, target);
    return (n > 0 && (size_t)n < outlen) ? n : -1;
}

int fwupd_pending_parse(char *line, const char **id, const char **from, const char **target)
{
    char *f = strchr(line, ' ');
    if (!f)
        return -1;
    *f++ = '\0';
    char *t = strchr(f, ' ');
    if (!t)
        return -1;
    *t++ = '\0';
    char *eol = strchr(t, '\n');
    if (eol)
        *eol = '\0';
    *id = line;
    *from = f;
    *target = t;
    return 0;
}
