/*
 * iconrender — the host front end of the renderer the device runs (icon_svg.c,
 * icon_render.c, icon_raster.c, unchanged), used by dbt to validate a manifest's
 * icon_svg and to prerender the SD icon cache (ICONS-02).
 *
 *   iconrender validate <svg-file>      exit 0, or 1 with the offender on stderr
 *   iconrender render   <jobs-file>     one job per line, tab separated:
 *       <out.dr> <size> <bg> <tile> <fg> <accent> <border> <cat> <svg-file>
 *     colours are RRGGBB hex; the directory of <out.dr> must exist. The image is a
 *     .dr with alpha (format 1): outside the rounded tile it is transparent, and
 *     <bg> is not used.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "icon_dr.h"
#include "icon_render.h"

static uint8_t  s_arena_mem[ICON_ARENA_BYTES];
static uint16_t s_pixels[ICON_MAX_SIZE * ICON_MAX_SIZE];
static uint8_t  s_alpha[ICON_ALPHA_STRIDE(ICON_MAX_SIZE) * ICON_MAX_SIZE];
static char     s_svg[ICON_SVG_MAX_BYTES + 2];

static int read_svg(const char *path)
{
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f) {
        fprintf(stderr, "iconrender: cannot read %s\n", path);
        return -1;
    }
    n = fread(s_svg, 1, sizeof s_svg - 1, f);
    fclose(f);
    s_svg[n] = '\0';
    return 0;
}

static void report(const char *what, int rc, const icon_svg_diag_t *diag)
{
    fprintf(stderr, "%s: %s", what, icon_svg_strerror(rc));
    if (diag->element[0]) fprintf(stderr, " <%s>", diag->element);
    if (diag->attr[0]) fprintf(stderr, " %s", diag->attr);
    fputc('\n', stderr);
}

static int cmd_validate(const char *path)
{
    NSVGarena arena;
    icon_svg_t *doc;
    icon_svg_diag_t diag;
    int rc;

    memset(&diag, 0, sizeof diag);
    if (read_svg(path)) return 1;
    nsvgArenaInit(&arena, s_arena_mem, sizeof s_arena_mem);
    rc = icon_svg_parse(&arena, s_svg, &doc, &diag);
    if (rc) {
        report("icon_svg", rc, &diag);
        return 1;
    }
    return 0;
}

static int cmd_render(const char *jobs)
{
    FILE *f = fopen(jobs, "r");
    char line[1024], out[512], svg[512];
    unsigned long long c[6];
    int size, lineno = 0, failed = 0;

    if (!f) {
        fprintf(stderr, "iconrender: cannot read %s\n", jobs);
        return 1;
    }
    while (fgets(line, sizeof line, f)) {
        NSVGarena arena;
        icon_palette_t pal;
        icon_svg_diag_t diag;
        uint8_t *buf;
        FILE *o;
        size_t total;
        int rc;

        lineno++;
        if (line[0] == '\n' || line[0] == '\0') continue;
        if (sscanf(line, "%511[^\t]\t%d\t%llx\t%llx\t%llx\t%llx\t%llx\t%llx\t%511[^\t\n]",
                   out, &size, &c[0], &c[1], &c[2], &c[3], &c[4], &c[5], svg) != 9) {
            fprintf(stderr, "iconrender: %s:%d: malformed job\n", jobs, lineno);
            failed = 1;
            continue;
        }
        pal.bg = (uint32_t)c[0]; pal.tile = (uint32_t)c[1]; pal.fg = (uint32_t)c[2];
        pal.accent = (uint32_t)c[3]; pal.border = (uint32_t)c[4]; pal.cat = (uint32_t)c[5];
        memset(&diag, 0, sizeof diag);
        if (read_svg(svg)) { failed = 1; continue; }
        nsvgArenaInit(&arena, s_arena_mem, sizeof s_arena_mem);
        rc = icon_render_alpha(s_svg, size, &pal, s_pixels, s_alpha, &arena, &diag);
        if (rc) {
            report(svg, rc, &diag);
            failed = 1;
            continue;
        }
        total = icon_dr_size_a4(size, size);
        buf = (uint8_t *)malloc(total);
        if (!buf) { failed = 1; continue; }
        icon_dr_header_fmt(buf, size, size, ICON_DR_FMT_RGB565_A4);
        for (int y = 0; y < size; y++)
            icon_dr_row_a4(buf + ICON_DR_HEADER_SIZE + (size_t)y * icon_dr_row_bytes_a4(size),
                           s_pixels + y * size, s_alpha + y * ICON_ALPHA_STRIDE(size), size);
        o = fopen(out, "wb");
        if (!o || fwrite(buf, 1, total, o) != total) {
            fprintf(stderr, "iconrender: cannot write %s\n", out);
            failed = 1;
        }
        if (o) fclose(o);
        free(buf);
    }
    fclose(f);
    return failed;
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "validate") == 0) return cmd_validate(argv[2]);
    if (argc == 3 && strcmp(argv[1], "render") == 0) return cmd_render(argv[2]);
    fprintf(stderr, "usage: iconrender validate <svg> | render <jobs>\n");
    return 2;
}
