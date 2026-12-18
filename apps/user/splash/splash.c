/*
 * splash — one-shot boot logo.
 *
 * Reads /etc/splash/config.yaml:
 *   logo:        path to a .dr raster to blit centred (optional)
 *   duration_ms: how long to hold before exiting (optional, default 2000)
 * The logo is read from the SD card (/sd/etc/splash/logo.dr): drop a logo.png
 * next to config.yaml and `dbt system deploy` converts it there — a
 * non-developer can change the splash with an image editor, no toolchain. If no
 * logo loads (no card, no file), falls back to the procedural
 * duneos-mark (D + rising sun + dune waves) in the orange brand palette.
 *
 * Combined with `after: splash` in init.yaml, dependent services (g_shell, app
 * launcher, …) start once it has cleared.
 *
 * STREAM mode (no userspace back-buffer) — CardPuter's DRAM can't afford a
 * 64 KiB framebuffer just for a static image.
 */

/*
 * Pure mark geometry — kept ahead of the SDK includes so tests/host can
 * compile it standalone (test_splash_geom defines SPLASH_GEOM_TEST_ONLY),
 * proving the mark stays centred and unclipped on both panels. No gfx / fd /
 * libdune here: integer arithmetic only.
 */
typedef struct {
    int ox, oy;        /* top-left of the mark bounding box (panel space)     */
    int bw, bh;        /* bounding-box size (square)                          */
    int stroke;        /* D stroke thickness (also the stem width)            */
    int r_out;         /* outer bowl radius (= bh/2)                          */
    int r_in;          /* inner bowl radius (= r_out - stroke)                */
    int arc_cx_local;  /* bowl arc centre x, relative to ox (= bw - r_out)    */
    int cy;            /* bowl arc centre y (panel space)                     */
    int hole_left;     /* counter interior left edge x (panel space)         */
    int hole_right;    /* counter interior right edge x at mid-height         */
    int sun_cx, sun_cy;/* sun disc centre (panel space)                       */
    int sun_r;         /* sun disc radius                                     */
    int dune_top;      /* y of the dune crest baseline (panel space)          */
    int dune_amp;      /* dune crest amplitude                                */
} splash_mark_t;

static void splash_mark_geom(int w, int h, splash_mark_t *m)
{
    /* Square mark sized from the shorter axis so it fits either aspect ratio
     * (240×135 ≈ 1.78:1, 320×170 ≈ 1.88:1) without clipping, then centred. */
    int m_min = (w < h) ? w : h;
    int side  = (m_min * 72) / 100;
    if (side < 2) side = 2;

    m->bw = side;
    m->bh = side;
    m->ox = (w - side) / 2;
    m->oy = (h - side) / 2;

    m->r_out        = m->bh / 2;
    m->stroke       = (m->bw * 22) / 100;
    if (m->stroke < 3) m->stroke = 3;
    m->r_in         = m->r_out - m->stroke;
    if (m->r_in < 1) m->r_in = 1;
    m->arc_cx_local = m->bw - m->r_out;
    m->cy           = m->oy + m->bh / 2;

    /* Counter (bowl interior) horizontal span at mid-height. */
    m->hole_left  = m->ox + m->stroke;
    m->hole_right = m->ox + m->arc_cx_local + m->r_in;

    /* Rising sun: centred in the counter, biased up so the dune crest clips
     * its lower edge. */
    m->sun_cx = (m->hole_left + m->hole_right) / 2;
    m->sun_r  = (m->r_in * 48) / 100;
    if (m->sun_r < 1) m->sun_r = 1;
    m->sun_cy = m->cy - (m->r_in * 10) / 100;

    m->dune_top = m->sun_cy + m->sun_r - m->sun_r / 4;
    m->dune_amp = m->r_in / 5;
}

/*
 * The drawing of the gradient and of the mark below needs only the gfx entry points
 * (gfx_fill, gfx_blit) and integer arithmetic, so it sits ahead of the SDK includes
 * too: test_splash_geom compiles it against a fake canvas as wide as the 800 px
 * screen of a MIPI-DSI board.
 */
#include "duneos/gfx.h"

#ifndef GFX_ROW_FITS_PIECE
/* Fill the screen with a vertical gradient, composed one row at a time on the
 * stack in pieces of GFX_ROW_PIECE_PX and pushed via gfx_blit (a few transactions
 * a row, not W*H pixel writes). */
__attribute__((noinline)) static void fill_gradient(gfx_ctx_t *ctx, int w, int h,
                          uint8_t r0, uint8_t g0, uint8_t b0,
                          uint8_t r1, uint8_t g1, uint8_t b1)
{
    uint16_t row[GFX_ROW_PIECE_PX];
    for (int y = 0; y < h; y++) {
        uint8_t r = (uint8_t)(r0 + (y * (r1 - r0)) / h);
        uint8_t g = (uint8_t)(g0 + (y * (g1 - g0)) / h);
        uint8_t b = (uint8_t)(b0 + (y * (b1 - b0)) / h);
        uint16_t c = GFX_RGB(r, g, b);
        for (int x = 0; x < GFX_ROW_PIECE_PX && x < w; x++) row[x] = c;
        for (int x = 0; x < w; x += GFX_ROW_PIECE_PX)
            gfx_blit(ctx, x, y, w - x < GFX_ROW_PIECE_PX ? w - x : GFX_ROW_PIECE_PX, 1, row);
    }
}

static int isqrt_i(int v)
{
    if (v <= 0) return 0;
    int x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return x;
}

/*
 * Procedural fallback: the duneos-mark evoked with libgfx primitives only — a
 * D silhouette in a warm vertical gradient (top #FBA847 → bottom #E85C26), a
 * flat cream sun (#FFE9A6) rising in its bowl, and golden dune waves (#FBC255)
 * clipping the sun's lower edge, all over a dark ground. Composed one row of
 * the bounding box at a time, in pieces of GFX_ROW_PIECE_PX, into a stack buffer and
 * blitted (one transaction per piece), never gfx_pixel — STREAM mode makes per-pixel
 * writes one transaction each.
 */
__attribute__((noinline)) static void draw_procedural(gfx_ctx_t *ctx, int w, int h)
{
    const uint16_t bg   = GFX_RGB(12, 10, 14);
    const uint16_t sun  = GFX_RGB(255, 233, 166);   /* #FFE9A6 cream          */
    const uint16_t dune = GFX_RGB(251, 194, 85);    /* #FBC255 golden sand    */

    gfx_fill(ctx, bg);

    splash_mark_t m;
    splash_mark_geom(w, h, &m);

    const int r_out2 = m.r_out * m.r_out;
    const int r_in2  = m.r_in * m.r_in;
    const int sun_r2 = m.sun_r * m.sun_r;

    uint16_t row[GFX_ROW_PIECE_PX];
    for (int yy = 0; yy < m.bh; yy++) {
        int py = m.oy + yy;
        int dy = py - m.cy;
        int dd = dy * dy;

        /* D body colour for this row: #FBA847 top → #E85C26 bottom. */
        uint8_t  br = (uint8_t)(251 + (yy * (232 - 251)) / m.bh);
        uint8_t  bgc = (uint8_t)(168 + (yy * (92 - 168)) / m.bh);
        uint8_t  bb = (uint8_t)(71 + (yy * (38 - 71)) / m.bh);
        uint16_t body = GFX_RGB(br, bgc, bb);

        int xo = m.arc_cx_local + (dd <= r_out2 ? isqrt_i(r_out2 - dd) : 0);
        if (xo > m.bw) xo = m.bw;
        int have_hole = dd < r_in2;
        int xi = have_hole ? m.arc_cx_local + isqrt_i(r_in2 - dd) : 0;

        for (int x0 = 0; x0 < m.bw; x0 += GFX_ROW_PIECE_PX) {
            int n = m.bw - x0 < GFX_ROW_PIECE_PX ? m.bw - x0 : GFX_ROW_PIECE_PX;
            for (int i = 0; i < n; i++) {
                int x = x0 + i;
                uint16_t c = bg;
                if (x < xo) {
                    int in_hole = have_hole && x >= m.stroke && x <= xi;
                    if (!in_hole) {
                        c = body;
                    } else {
                        int px  = m.ox + x;
                        int sdx = px - m.sun_cx;
                        int sdy = py - m.sun_cy;
                        if (sdx * sdx + sdy * sdy <= sun_r2) {
                            c = sun;
                        } else {
                            /* Two dune humps across the counter, crest riding a
                             * triangle wave so the sun appears to set behind them. */
                            int span = m.hole_right - m.hole_left;
                            if (span < 1) span = 1;
                            int period = span / 2;
                            if (period < 1) period = 1;
                            int phase = (px - m.hole_left) % period;
                            int tri   = phase <= period / 2 ? phase : period - phase;
                            int half  = period / 2 < 1 ? 1 : period / 2;
                            int crest = m.dune_top - (m.dune_amp * tri) / half;
                            if (py >= crest) c = dune;
                        }
                    }
                }
                row[i] = c;
            }
            gfx_blit(ctx, m.ox + x0, py, n, 1, row);
        }
    }
}
#endif

#ifndef SPLASH_GEOM_TEST_ONLY

#include "duneos/backlight.h"
#include "duneos/image.h"
#include "duneos/libdune.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

extern void duneos_exit(int code);
extern int  usleep(unsigned int usec);

#define DEFAULT_DURATION_MS 2000

/* Parse /etc/splash/config.yaml for `logo:` (→ out_logo) and `duration_ms:`
 * (→ out_ms). Missing keys leave the outputs untouched. Returns 0 if the file
 * was read, -1 if absent. */
static int read_config(char *out_logo, size_t logosz, int *out_ms)
{
    char conf_path[64];
    if (duneos_config_path("splash", conf_path, sizeof(conf_path)) != 0)
        return -1;
    int fd = open(conf_path, O_RDONLY);
    if (fd < 0) return -1;

    /* Read the whole file: the keys (logo:/duration_ms:) sit after a long
     * comment header, so a short buffer would miss them. */
    char   buf[1024];
    size_t total = 0;
    ssize_t r;
    while (total < sizeof(buf) - 1 &&
           (r = read(fd, buf + total, sizeof(buf) - 1 - total)) > 0)
        total += (size_t)r;
    close(fd);
    if (total == 0) return -1;
    buf[total] = '\0';

    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';

        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == '#' || *p == '\0') { line = nl ? nl + 1 : NULL; continue; }

        char *sep = strchr(p, ':');
        if (sep) {
            char *v = sep + 1;
            while (*v && isspace((unsigned char)*v)) v++;
            size_t len = strlen(v);
            while (len > 0 && isspace((unsigned char)v[len - 1])) v[--len] = '\0';

            if (strncmp(p, "logo", 4) == 0 && *v) {
                snprintf(out_logo, logosz, "%s", v);
            } else if (strncmp(p, "duration_ms", 11) == 0) {
                int val = 0, d = 0;
                for (char *q = v; *q >= '0' && *q <= '9'; q++) { val = val * 10 + (*q - '0'); d++; }
                if (d) *out_ms = val;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    return 0;
}

#ifdef GFX_ROW_FITS_PIECE
/* Fill the screen with a vertical gradient, composed one row at a time on the
 * stack and pushed via gfx_blit (H transactions, not W*H pixel writes). */
static void fill_gradient(gfx_ctx_t *ctx, int w, int h,
                          uint8_t r0, uint8_t g0, uint8_t b0,
                          uint8_t r1, uint8_t g1, uint8_t b1)
{
    uint16_t row[GFX_ROW_PIECE_PX];
    if (w > GFX_ROW_PIECE_PX) w = GFX_ROW_PIECE_PX;
    for (int y = 0; y < h; y++) {
        uint8_t r = (uint8_t)(r0 + (y * (r1 - r0)) / h);
        uint8_t g = (uint8_t)(g0 + (y * (g1 - g0)) / h);
        uint8_t b = (uint8_t)(b0 + (y * (b1 - b0)) / h);
        uint16_t c = GFX_RGB(r, g, b);
        for (int x = 0; x < w; x++) row[x] = c;
        gfx_blit(ctx, 0, y, w, 1, row);
    }
}

static int isqrt_i(int v)
{
    if (v <= 0) return 0;
    int x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return x;
}

/*
 * Procedural fallback: the duneos-mark evoked with libgfx primitives only — a
 * D silhouette in a warm vertical gradient (top #FBA847 → bottom #E85C26), a
 * flat cream sun (#FFE9A6) rising in its bowl, and golden dune waves (#FBC255)
 * clipping the sun's lower edge, all over a dark ground. Composed one row of
 * the bounding box at a time into a GFX_ROW_PIECE_PX stack buffer and blitted
 * (one SPI transaction per row), never gfx_pixel — STREAM mode makes per-pixel
 * writes one transaction each.
 */
static void draw_procedural(gfx_ctx_t *ctx, int w, int h)
{
    const uint16_t bg   = GFX_RGB(12, 10, 14);
    const uint16_t sun  = GFX_RGB(255, 233, 166);   /* #FFE9A6 cream          */
    const uint16_t dune = GFX_RGB(251, 194, 85);    /* #FBC255 golden sand    */

    gfx_fill(ctx, bg);

    splash_mark_t m;
    splash_mark_geom(w, h, &m);
    if (m.bw > GFX_ROW_PIECE_PX) return;

    const int r_out2 = m.r_out * m.r_out;
    const int r_in2  = m.r_in * m.r_in;
    const int sun_r2 = m.sun_r * m.sun_r;

    uint16_t row[GFX_ROW_PIECE_PX];
    for (int yy = 0; yy < m.bh; yy++) {
        int py = m.oy + yy;
        int dy = py - m.cy;
        int dd = dy * dy;

        /* D body colour for this row: #FBA847 top → #E85C26 bottom. */
        uint8_t  br = (uint8_t)(251 + (yy * (232 - 251)) / m.bh);
        uint8_t  bgc = (uint8_t)(168 + (yy * (92 - 168)) / m.bh);
        uint8_t  bb = (uint8_t)(71 + (yy * (38 - 71)) / m.bh);
        uint16_t body = GFX_RGB(br, bgc, bb);

        int xo = m.arc_cx_local + (dd <= r_out2 ? isqrt_i(r_out2 - dd) : 0);
        if (xo > m.bw) xo = m.bw;
        int have_hole = dd < r_in2;
        int xi = have_hole ? m.arc_cx_local + isqrt_i(r_in2 - dd) : 0;

        for (int x = 0; x < m.bw; x++) {
            uint16_t c = bg;
            if (x < xo) {
                int in_hole = have_hole && x >= m.stroke && x <= xi;
                if (!in_hole) {
                    c = body;
                } else {
                    int px  = m.ox + x;
                    int sdx = px - m.sun_cx;
                    int sdy = py - m.sun_cy;
                    if (sdx * sdx + sdy * sdy <= sun_r2) {
                        c = sun;
                    } else {
                        /* Two dune humps across the counter, crest riding a
                         * triangle wave so the sun appears to set behind them. */
                        int span = m.hole_right - m.hole_left;
                        if (span < 1) span = 1;
                        int period = span / 2;
                        if (period < 1) period = 1;
                        int phase = (px - m.hole_left) % period;
                        int tri   = phase <= period / 2 ? phase : period - phase;
                        int half  = period / 2 < 1 ? 1 : period / 2;
                        int crest = m.dune_top - (m.dune_amp * tri) / half;
                        if (py >= crest) c = dune;
                    }
                }
            }
            row[x] = c;
        }
        gfx_blit(ctx, m.ox, py, m.bw, 1, row);
    }
}

#endif

void app_main(void)
{
    /* Before gfx_open_mode(): libst7789 lights the panel there, and it must
     * come up at the saved level, never at full. A missing pref, /data or
     * backlight node is not an error, the board just stays at 100 %. */
    (void)backlight_apply_saved();

    gfx_ctx_t *ctx = gfx_open_mode(GFX_MODE_STREAM);
    if (!ctx) {
        /* Encode the gfx_open failure step in the exit code (10..16). */
        duneos_exit(10 + gfx_last_error());
        return;
    }

    uint16_t w, h;
    gfx_get_info(ctx, &w, &h);

    char logo_path[96] = { 0 };
    int  duration_ms   = DEFAULT_DURATION_MS;
    read_config(logo_path, sizeof(logo_path), &duration_ms);

    uint16_t lw, lh;
    int have_logo = (logo_path[0] && duneos_image_info_dr(logo_path, &lw, &lh) == 0);

    if (have_logo) {
        /* Streamed (duneos_image_blit_dr, 4 KiB of heap while it draws) — no
         * full-image heap, so a full-screen logo is fine on a low-RAM board. Fill behind it only when
         * the logo doesn't cover the screen, so its border blends in. */
        if (lw < w || lh < h)
            fill_gradient(ctx, w, h, 12, 16, 30, 22, 28, 48);
        int x = ((int)w - (int)lw) / 2;
        int y = ((int)h - (int)lh) / 2;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        duneos_image_blit_dr(ctx, x, y, logo_path);
    } else {
        draw_procedural(ctx, w, h);
    }

    gfx_flush(ctx);
    usleep((unsigned)duration_ms * 1000);
    gfx_close(ctx);
    duneos_exit(0);
}

#endif /* SPLASH_GEOM_TEST_ONLY */
