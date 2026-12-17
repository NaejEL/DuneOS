/*
 * libappmeta — see <duneos/appmeta.h>.
 *
 * The ELF32 read is the shared lib/elf unit (ADR 043), the same one the kernel
 * loader uses: there is no second reader to harden, fuzz or forget. What stays
 * here is the field extraction, because the manifest JSON is the compact form
 * emitted by tools/dbt/builder.py (no whitespace) and a scoped string scan is
 * what an app can afford where the kernel spends cJSON.
 */

#include "duneos/appmeta.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/elf_parse.h"
#include "duneos/loader_limits.h"

#define MANIFEST_SECTION ".duneos_manifest"

/* The loader's own bound (extract_manifest() in loader.c). Rejecting outside
 * it rather than truncating is the point: a truncated manifest loses every
 * field past the cut and the launcher shows the defaults instead. */
#define MANIFEST_MIN 2u
#define MANIFEST_MAX 4096u

static int fd_read_at(void *ctx, long offset, void *buf, size_t len)
{
    int fd = *(const int *)ctx;

    if (lseek(fd, offset, SEEK_SET) != offset) return -EIO;

    size_t         got = 0;
    unsigned char *p   = buf;
    while (got < len) {
        ssize_t n = read(fd, p + got, len - got);
        if (n <= 0) return -EIO;
        got += (size_t)n;
    }
    return 0;
}

/* duneos_elf_io_t.size bounds every section extent, so it must describe
 * exactly the bytes fd_read_at() can serve. */
static size_t fd_size_of(int fd)
{
    off_t end = lseek(fd, 0, SEEK_END);
    return end < 0 ? 0u : (size_t)end;
}

/* The text after the first `"key":` in json, or NULL when the key is absent. */
static const char *json_after_key(const char *json, const char *key)
{
    char pat[24];
    int  pn = 0;
    pat[pn++] = '"';
    for (const char *k = key; *k && pn < (int)sizeof(pat) - 3; k++) pat[pn++] = *k;
    pat[pn++] = '"'; pat[pn++] = ':'; pat[pn] = '\0';

    const char *m = strstr(json, pat);
    return m ? m + pn : NULL;
}

/* Copy the string value of "key":"<value>" into out (NUL-terminated). */
static void json_str(const char *json, const char *key, char *out, unsigned outsz)
{
    out[0] = '\0';
    const char *m = json_after_key(json, key);
    if (!m || *m != '"') return;    /* absent, or not a string value */
    m++;
    unsigned i = 0;
    while (*m && *m != '"' && i + 1 < outsz) out[i++] = *m++;
    out[i] = '\0';
}

/* Read a boolean "key":true/false. Returns `dflt` when the key is absent or
 * malformed — so a manifest built before the field existed keeps the default. */
static bool json_bool(const char *json, const char *key, bool dflt)
{
    const char *m = json_after_key(json, key);
    if (!m) return dflt;
    if (strncmp(m, "true", 4) == 0)  return true;
    if (strncmp(m, "false", 5) == 0) return false;
    return dflt;
}

/* True if capabilities[] contains "display" — scoped to that array so a path
 * like "$SDK/display/gfx.c" in sources[] can't false-match. */
static bool json_caps_display(const char *json)
{
    const char *c = strstr(json, "\"capabilities\":[");
    if (!c) return false;
    c += strlen("\"capabilities\":[");
    const char *end = strchr(c, ']');
    if (!end) return false;
    for (const char *p = c; p + 9 <= end; p++)
        if (strncmp(p, "\"display\"", 9) == 0) return true;
    return false;
}

/* Parse decimal digits at p (stopping at end) into *out. Returns 0, or -1 when
 * there is no digit or the value does not fit in 32 bits. */
static int parse_u32(const char *p, const char *end, uint32_t *out)
{
    uint64_t v = 0;
    const char *s = p;
    while (p < end && *p >= '0' && *p <= '9') {
        v = v * 10u + (uint64_t)(*p - '0');
        if (v > UINT32_MAX) return -1;
        p++;
    }
    if (p == s) return -1;
    *out = (uint32_t)v;
    return 0;
}

/* Past the closing quote of the string opening at p; NULL if unterminated. */
static const char *skip_str(const char *p)
{
    for (p++; *p; p++) {
        if (*p == '\\') {
            if (!*++p) return NULL;
        } else if (*p == '"') {
            return p + 1;
        }
    }
    return NULL;
}

/* Past the JSON value at p — string, object, array or bare scalar — with
 * strings honoured inside containers, so a '}' in a value does not close one.
 * NULL when malformed. */
static const char *skip_value(const char *p)
{
    if (*p == '"') return skip_str(p);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') {
                p = skip_str(p);
                if (!p) return NULL;
                continue;
            }
            if (*p == '{' || *p == '[') depth++;
            else if ((*p == '}' || *p == ']') && --depth == 0) return p + 1;
            p++;
        }
        return NULL;
    }
    const char *s = p;
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p == s ? NULL : p;
}

static bool span_is(const char *p, const char *end, const char *lit)
{
    size_t n = strlen(lit);
    return (size_t)(end - p) == n && memcmp(p, lit, n) == 0;
}

/* Read one member of an object, p being just past its '{' or a ','. *key to
 * *key_end span the raw key bytes and *val the value; returns the position
 * after the member, or NULL at the closing '}' (*closed = true) or on malformed input. */
static const char *next_member(const char *p, const char **key,
                               const char **key_end, const char **val,
                               bool *closed)
{
    *closed = false;
    if (*p == '}') { *closed = true; return NULL; }
    if (*p != '"') return NULL;
    const char *ke = skip_str(p);
    if (!ke || *ke != ':') return NULL;
    *key = p + 1;
    *key_end = ke - 1;
    *val = ke + 1;
    const char *after = skip_value(*val);
    if (!after) return NULL;
    if (*after == ',') return after + 1;
    if (*after == '}') return after;
    return NULL;
}

/* Indexed by appmeta_category_t; the dbt token set (manifest.py _CATEGORIES). */
static const char *const k_cat_tokens[APPMETA_CAT_COUNT] = {
    [APPMETA_CAT_RADIO]     = "radio",
    [APPMETA_CAT_NFC]       = "nfc",
    [APPMETA_CAT_WIFI]      = "wifi",
    [APPMETA_CAT_TOOLS]     = "tools",
    [APPMETA_CAT_GAMES]     = "games",
    [APPMETA_CAT_UTILITIES] = "utilities",
    [APPMETA_CAT_SYSTEM]    = "system",
};

/* Only the top-level "category" counts: the same key nested in data:, opens:
 * or any other value, even one placed before it, must not match. */
static uint8_t json_category(const char *json)
{
    if (*json != '{') return APPMETA_CAT_OTHER;
    const char *p = json + 1, *k, *ke, *v;
    bool closed;
    while ((p = next_member(p, &k, &ke, &v, &closed)) != NULL) {
        if (!span_is(k, ke, "category")) continue;
        if (*v != '"') return APPMETA_CAT_OTHER;
        const char *ve = skip_str(v);
        for (int i = 1; i < APPMETA_CAT_COUNT; i++)
            if (span_is(v + 1, ve - 1, k_cat_tokens[i])) return (uint8_t)i;
        return APPMETA_CAT_OTHER;
    }
    return APPMETA_CAT_OTHER;
}

/* Only the top-level "requires" object counts (ADR 045): a "requires" or
 * "psram" key nested in data:, opens: or any other value must not match. The
 * manifest is compact (builder.py), so no whitespace is expected. The fields
 * are committed only once the requires object has closed cleanly; anything
 * malformed in it leaves the defaults. */
static void json_requires(const char *json, appmeta_t *out)
{
    if (*json != '{') return;
    const char *p = json + 1, *k, *ke, *v, *req = NULL;
    bool closed;
    while ((p = next_member(p, &k, &ke, &v, &closed)) != NULL)
        if (span_is(k, ke, "requires")) req = v;
    if (!req || *req != '{') return;

    bool     psram = false, keyboard = false;
    uint32_t heap  = 0;
    p = req + 1;
    while ((p = next_member(p, &k, &ke, &v, &closed)) != NULL) {
        const char *ve = skip_value(v);
        if (span_is(k, ke, "psram")) {
            psram = span_is(v, ve, "true");
        } else if (span_is(k, ke, "keyboard")) {
            keyboard = span_is(v, ve, "true");
        } else if (span_is(k, ke, "min_heap")) {
            uint32_t n;
            if (parse_u32(v, ve, &n) != 0) return;
            const char *d = v;
            while (d < ve && *d >= '0' && *d <= '9') d++;
            if (d != ve) return;
            heap = n;
        }
    }
    if (!closed) return;
    out->req_psram    = psram;
    out->req_min_heap = heap;
    out->req_keyboard = keyboard;
}

int appmeta_board_fact(const char *board_info, const char *key, uint32_t *out)
{
    if (!board_info) return -1;
    size_t kn = strlen(key);
    for (const char *line = board_info; *line; ) {
        const char *eol = strchr(line, '\n');
        const char *end = eol ? eol : line + strlen(line);
        if ((size_t)(end - line) > kn && strncmp(line, key, kn) == 0 &&
            line[kn] == ':') {
            const char *v = line + kn + 1;
            while (v < end && *v == ' ') v++;
            return parse_u32(v, end, out);
        }
        if (!eol) break;
        line = eol + 1;
    }
    return -1;
}

unsigned appmeta_requires_check(const appmeta_t *m, const char *board_info)
{
    unsigned verdict = 0;
    uint32_t fact;

    if (m->req_psram) {
        if (appmeta_board_fact(board_info, "psram", &fact) != 0)
            verdict |= APPMETA_FACT_UNKNOWN;
        else if (fact == 0)
            verdict |= APPMETA_UNMET_PSRAM;
    }
    if (m->req_min_heap > 0) {
        if (appmeta_board_fact(board_info, "heap", &fact) != 0)
            verdict |= APPMETA_FACT_UNKNOWN;
        else if (fact < m->req_min_heap)
            verdict |= APPMETA_UNMET_HEAP;
    }
    return verdict;
}

unsigned appmeta_keyboard_check(const appmeta_t *m, const input_topology_t *topo)
{
    if (!m->req_keyboard) return 0;
    if (!topo || topo->version == 0) return APPMETA_FACT_UNKNOWN;
    return (topo->flags & INPUT_TOPO_KEYBOARD) ? 0 : APPMETA_UNMET_KEYBOARD;
}

/* The manifest JSON of the .dap at dap_path as a malloc'd NUL-terminated
 * string, or NULL (see appmeta_read for what is refused). */
static char *manifest_load(const char *dap_path)
{
    int fd = open(dap_path, O_RDONLY);
    if (fd < 0) return NULL;

    const duneos_elf_io_t io = { .read = fd_read_at, .ctx = &fd,
                                 .size = fd_size_of(fd) };
    duneos_elf_image_t  img;
    duneos_elf_reject_t why = DUNEOS_ELF_REJ_NONE;

    /* expect_machine 0 (Q6): the SDK has no CONFIG_IDF_TARGET_*, and a foreign
     * ISA is reported by the loader at launch rather than hidden from the grid
     * at scan time. Class, data and ET_REL are enforced. */
    if (duneos_elf_image_open(&io, 0, DUNEOS_LOADER_MAX_SECTIONS,
                              &img, &why) != 0) {
        close(fd);
        return NULL;
    }

    uint32_t man_off = 0, man_size = 0;
    for (uint16_t i = 0; i < img.hdr.e_shnum; i++) {
        const char *name = duneos_elf_section_name(&img, &img.shdrs[i]);
        if (name && strcmp(name, MANIFEST_SECTION) == 0) {
            man_off  = img.shdrs[i].sh_offset;
            man_size = img.shdrs[i].sh_size;
            break;
        }
    }

    /* Released before the manifest allocation rather than after it: the
     * launcher's per-app pool is 8 KiB (ADR 025) and the two buffers need not
     * be live at the same time. */
    duneos_elf_image_close(&img);

    if (man_size < MANIFEST_MIN || man_size > MANIFEST_MAX) {
        close(fd);
        return NULL;
    }

    char *json = malloc((size_t)man_size + 1u);
    if (!json) { close(fd); return NULL; }
    if (fd_read_at(&fd, (long)man_off, json, man_size) != 0) {
        free(json);
        close(fd);
        return NULL;
    }
    json[man_size] = '\0';
    close(fd);
    return json;
}

int appmeta_read(const char *dap_path, appmeta_t *out)
{
    memset(out, 0, sizeof(*out));

    char *json = manifest_load(dap_path);
    if (!json) return -1;

    json_str(json, "name", out->name, sizeof(out->name));
    json_str(json, "icon", out->icon, sizeof(out->icon));
    out->has_display = json_caps_display(json);
    out->launchable  = json_bool(json, "launchable", true);
    out->category    = json_category(json);
    json_requires(json, out);
    free(json);
    return 0;
}

/* Decode the JSON string at v (its opening quote) into out, NUL-terminated.
 * Returns its length, or -1 when it does not fit, is unterminated, or holds an
 * escape that is not plain ASCII (the icon subset has no use for one). */
static int json_decode_str(const char *v, char *out, size_t outsz)
{
    size_t n = 0;
    if (*v != '"') return -1;
    for (v++; *v && *v != '"'; v++) {
        char c = *v;
        if (c == '\\') {
            v++;
            switch (*v) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u':
                if (strncmp(v + 1, "00", 2) != 0 || !v[3] || !v[4]) return -1;
                {
                    unsigned hi = (unsigned)(v[3] >= 'a' ? v[3] - 'a' + 10 : v[3] >= 'A' ? v[3] - 'A' + 10 : v[3] - '0');
                    unsigned lo = (unsigned)(v[4] >= 'a' ? v[4] - 'a' + 10 : v[4] >= 'A' ? v[4] - 'A' + 10 : v[4] - '0');
                    if (hi > 7 || lo > 15) return -1;
                    c = (char)(hi * 16u + lo);
                }
                v += 4;
                break;
            default: return -1;
            }
        }
        if (out) {
            if (n + 1 >= outsz) return -1;
            out[n] = c;
        }
        n++;
    }
    if (*v != '"') return -1;
    if (out) out[n] = '\0';
    return (int)n;
}

int appmeta_read_icon_svg(const char *dap_path, char *out, size_t outsz)
{
    if (out) {
        if (outsz == 0) return -1;
        out[0] = '\0';
    }

    char *json = manifest_load(dap_path);
    if (!json) return -1;

    int rc = 0;
    if (*json == '{') {
        const char *p = json + 1, *k, *ke, *v;
        bool closed;
        while ((p = next_member(p, &k, &ke, &v, &closed)) != NULL) {
            if (!span_is(k, ke, "icon_svg")) continue;
            rc = json_decode_str(v, out, outsz);
            if (rc < 0 && out) out[0] = '\0';
            break;
        }
    }
    free(json);
    return rc;
}
