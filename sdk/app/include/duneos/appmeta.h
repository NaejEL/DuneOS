#pragma once

/*
 * DuneOS SDK — libappmeta: read an app's embedded manifest from a .dap file
 * without loading the app.
 *
 * Each .dap (ET_REL ELF) carries its manifest as a JSON string in the
 * ".duneos_manifest" section (see tools/dbt/builder.py). This helper opens the
 * file, locates that section, and extracts the few fields a launcher cares
 * about — no ELF relocation, no exec-pool allocation, just file reads.
 *
 * Used by the launcher to (a) show the manifest `name` instead of the bare
 * filename and (b) keep the grid to graphical apps (those declaring the
 * `display` capability), and (c) ask before launching an app whose `requires`
 * the board does not meet (ADR 045). Phase 25 extends appmeta_t with the icon
 * asset read from a parallel section.
 */

#include <stdbool.h>
#include <stdint.h>

#include "duneos/input_ioctl.h"
#include <stddef.h>

/* Manifest `category` (LAUNCH-01 categories). OTHER is 0 so a zeroed appmeta_t
 * already carries the default: an absent field and an unknown token both land
 * there, which is what keeps a newer token from breaking an older launcher. */
typedef enum {
    APPMETA_CAT_OTHER = 0,
    APPMETA_CAT_RADIO,
    APPMETA_CAT_NFC,
    APPMETA_CAT_WIFI,
    APPMETA_CAT_TOOLS,
    APPMETA_CAT_GAMES,
    APPMETA_CAT_UTILITIES,
    APPMETA_CAT_SYSTEM,
    APPMETA_CAT_COUNT
} appmeta_category_t;

typedef struct {
    char name[32];      /* manifest "name", or "" if absent                 */
    char icon[64];      /* manifest "icon" string, or "" if absent          */
    bool has_display;   /* manifest capabilities[] contains "display"       */
    bool launchable;    /* manifest "launchable" (default true if absent):  */
                        /* false marks a boot asset / the launcher itself   */
    bool     req_psram;     /* requires.psram (default false, ADR 045)       */
    uint32_t req_min_heap;  /* requires.min_heap in bytes (default 0)        */
    bool     req_keyboard;  /* requires.keyboard (default false)             */
    uint8_t  category;      /* appmeta_category_t (default APPMETA_CAT_OTHER) */
} appmeta_t;

/*
 * Read the embedded manifest of the .dap at dap_path into *out.
 * Returns 0 on success, -1 if the file can't be opened, is not an ELF32 LE
 * ET_REL image the shared lib/elf reader accepts, has no ".duneos_manifest"
 * section, or carries one outside 2..4096 bytes (the loader's own bound — the
 * manifest is rejected, never truncated). On -1 *out is left zeroed.
 *
 * Reentrant, and it allocates: the section header table, the section name
 * table and the manifest payload are transient mallocs, so a caller with a
 * per-app heap must budget for them (ADR 025).
 */
int appmeta_read(const char *dap_path, appmeta_t *out);

/*
 * The manifest's top-level `icon_svg` string (ICONS-02), JSON-unescaped into
 * out (NUL-terminated, at most outsz - 1 bytes). Returns its length, 0 when the
 * app declares none, or -1 when the manifest cannot be read or the value does
 * not fit or holds a non-ASCII escape; out is "" in every non-positive case.
 * A NULL out only measures: the length, with nothing copied.
 * Same allocations as appmeta_read; only iconcache calls it.
 */
int appmeta_read_icon_svg(const char *dap_path, char *out, size_t outsz);

/*
 * ADR 045 — does the board meet the app's `requires`? board_info is the text of
 * /board.info ("key: value" lines), or NULL when it could not be read. Returns
 * a mask of APPMETA_UNMET_* bits; 0 means nothing to warn about. A fact the
 * board does not report is never an incompatibility: it sets
 * APPMETA_FACT_UNKNOWN instead, for the caller to log, not to warn on.
 */
#define APPMETA_UNMET_PSRAM   (1u << 0)
#define APPMETA_UNMET_HEAP    (1u << 1)
#define APPMETA_FACT_UNKNOWN  (1u << 2)
#define APPMETA_UNMET_KEYBOARD (1u << 3)
#define APPMETA_UNMET_MASK    (APPMETA_UNMET_PSRAM | APPMETA_UNMET_HEAP | \
                               APPMETA_UNMET_KEYBOARD)

unsigned appmeta_requires_check(const appmeta_t *m, const char *board_info);

/*
 * The keyboard half of the verdict, from the board's ioctl(INPUT_GET_TOPOLOGY)
 * answer rather than /board.info, so it holds for whatever kernel is running.
 * A version-0 topology (no input driver, or a query libinput had to discard)
 * is a fact the board did not report: APPMETA_FACT_UNKNOWN, never UNMET.
 */
unsigned appmeta_keyboard_check(const appmeta_t *m, const input_topology_t *topo);

/* Read the unsigned decimal value of `key:` from board.info text. Returns 0,
 * or -1 when the key is absent or its value is not a number that fits. */
int appmeta_board_fact(const char *board_info, const char *key, uint32_t *out);
