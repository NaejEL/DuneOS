/* ICONS-03: the restricted-SVG parser, compiled from the SHIPPED tools/iconproto/icon_svg.c. */

#include <stdio.h>
#include <string.h>

#include "tassert.h"
#include "icon_data.h"
#include "icon_svg.h"

#define I_TEST_MAX 16385.0f

static uint8_t s_mem[64 * 1024];

static int parse(const char *svg, icon_svg_t **doc, icon_svg_diag_t *dg)
{
    NSVGarena arena;
    nsvgArenaInit(&arena, s_mem, sizeof s_mem);
    return icon_svg_parse(&arena, svg, doc, dg);
}

static int parse_d(const char *d, icon_svg_t **doc, icon_svg_diag_t *dg)
{
    char buf[ICON_SVG_MAX_BYTES + 64];
    snprintf(buf, sizeof buf, "<svg viewBox=\"0 0 24 24\"><path d=\"%s\"/></svg>", d);
    return parse(buf, doc, dg);
}

static int count_paths(const icon_svg_t *doc, int shape)
{
    int n = 0;
    const NSVGpath *p;
    for (p = doc->shapes[shape].paths; p; p = p->next) n++;
    return n;
}

static const NSVGpath *nth_path(const icon_svg_t *doc, int n)
{
    const NSVGpath *p = doc->shapes[0].paths;
    while (n-- > 0 && p) p = p->next;
    return p;
}

static int near(float a, float b) { return (a > b ? a - b : b - a) < 0.01f; }

static int last_is(const NSVGpath *p, float x, float y)
{
    return near(p->pts[(p->npts - 1) * 2], x) && near(p->pts[(p->npts - 1) * 2 + 1], y);
}

static void test_material_paths_parse(void)
{
    static const int subpaths[ICON_DATA_COUNT] = { 4, 1, 3, 4, 1, 6, 3, 1 };
    int i;
    for (i = 0; i < ICON_DATA_COUNT; i++) {
        icon_svg_t *doc = NULL;
        icon_svg_diag_t dg;
        const NSVGpath *p;
        int rc = parse(k_icons[i].svg, &doc, &dg);
        CHECK_INT(rc, ICON_OK);
        if (rc) { fprintf(stderr, "  %s: %s\n", k_icons[i].name, icon_svg_strerror(rc)); continue; }
        CHECK_INT(doc->nshapes, 1);
        CHECK_INT(doc->roles[0], ICON_ROLE_CAT);
        CHECK_INT(count_paths(doc, 0), subpaths[i]);
        CHECK(strlen(k_icons[i].svg) <= ICON_SVG_MAX_BYTES);
        for (p = doc->shapes[0].paths; p; p = p->next) {
            int k;
            CHECK_INT(p->npts % 3, 1);
            for (k = 0; k < p->npts * 2; k++) CHECK(p->pts[k] > -1.0f && p->pts[k] < 25.0f);
        }
    }
}

static void test_each_command_letter(void)
{
    icon_svg_t *doc;
    icon_svg_diag_t dg;
    const NSVGpath *p;

    CHECK_INT(parse_d("M1 2L3 4", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK_INT(p->npts, 4);
    CHECK(near(p->pts[0], 1) && near(p->pts[1], 2) && last_is(p, 3, 4));

    CHECK_INT(parse_d("m1 2l2 2", &doc, &dg), 0);
    CHECK(last_is(nth_path(doc, 0), 3, 4));

    CHECK_INT(parse_d("M0 0 10 0 10 10", &doc, &dg), 0);
    CHECK_INT(nth_path(doc, 0)->npts, 7);
    CHECK(last_is(nth_path(doc, 0), 10, 10));

    CHECK_INT(parse_d("M0 0H10h5", &doc, &dg), 0);
    CHECK(last_is(nth_path(doc, 0), 15, 0));

    CHECK_INT(parse_d("M0 0V10v5", &doc, &dg), 0);
    CHECK(last_is(nth_path(doc, 0), 0, 15));

    CHECK_INT(parse_d("M0 0C1 2 3 4 5 6", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK(near(p->pts[2], 1) && near(p->pts[3], 2) && near(p->pts[4], 3) && near(p->pts[5], 4));
    CHECK(last_is(p, 5, 6));

    CHECK_INT(parse_d("M1 1c1 2 3 4 5 6", &doc, &dg), 0);
    CHECK(last_is(nth_path(doc, 0), 6, 7));

    CHECK_INT(parse_d("M0 0C0 10 10 10 10 0S20 -10 20 0", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK_INT(p->npts, 7);
    CHECK(near(p->pts[8], 10) && near(p->pts[9], -10));
    CHECK(last_is(p, 20, 0));

    CHECK_INT(parse_d("M0 0C0 10 10 10 10 0s10 -10 10 0", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK(near(p->pts[8], 10) && near(p->pts[9], -10));
    CHECK(near(p->pts[10], 20) && near(p->pts[11], -10));
    CHECK(last_is(p, 20, 0));

    CHECK_INT(parse_d("M0 0Q5 10 10 0", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK(near(p->pts[2], 10.0f / 3.0f) && near(p->pts[3], 20.0f / 3.0f));
    CHECK(last_is(p, 10, 0));

    CHECK_INT(parse_d("M0 0q5 10 10 0", &doc, &dg), 0);
    CHECK(last_is(nth_path(doc, 0), 10, 0));

    CHECK_INT(parse_d("M0 0Q5 10 10 0T20 0", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK_INT(p->npts, 7);
    CHECK(near(p->pts[8], 10.0f + 10.0f / 3.0f) && near(p->pts[9], -20.0f / 3.0f));
    CHECK(last_is(p, 20, 0));

    CHECK_INT(parse_d("M0 0Q5 10 10 0t10 0", &doc, &dg), 0);
    CHECK(last_is(nth_path(doc, 0), 20, 0));

    CHECK_INT(parse_d("M0 0A5 5 0 0 1 10 0", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK_INT(p->npts, 7);
    CHECK(near(p->pts[6], 5) && near(p->pts[7], -5));
    CHECK(last_is(p, 10, 0));

    CHECK_INT(parse_d("M0 0A5 5 0 0 0 10 0", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK(near(p->pts[6], 5) && near(p->pts[7], 5));

    CHECK_INT(parse_d("M0 0a5 5 0 0 1 10 0", &doc, &dg), 0);
    CHECK(near(nth_path(doc, 0)->pts[7], -5));

    CHECK_INT(parse_d("M0 0A5 5 0 0110 0", &doc, &dg), 0);
    CHECK(last_is(nth_path(doc, 0), 10, 0));

    CHECK_INT(parse_d("M0 0A1 1 0 0 1 10 0", &doc, &dg), 0);
    CHECK(near(nth_path(doc, 0)->pts[7], -5));

    CHECK_INT(parse_d("M0 0A4 4 0 1 1 4 4", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK_INT(p->npts, 10);
    CHECK(last_is(p, 4, 4));

    CHECK_INT(parse_d("M0 0L10 0L10 10Z", &doc, &dg), 0);
    CHECK_INT(nth_path(doc, 0)->closed, 1);
    CHECK_INT(parse_d("m0 0l10 0l10 10z", &doc, &dg), 0);
    CHECK_INT(nth_path(doc, 0)->closed, 1);
    CHECK_INT(parse_d("M0 0L10 0L10 10", &doc, &dg), 0);
    CHECK_INT(nth_path(doc, 0)->closed, 0);

    CHECK_INT(parse_d("M2 2L10 0L10 10ZL5 5", &doc, &dg), 0);
    CHECK_INT(count_paths(doc, 0), 2);
    p = nth_path(doc, 1);
    CHECK(near(p->pts[0], 2) && near(p->pts[1], 2) && last_is(p, 5, 5));

    CHECK_INT(parse_d("M0 0L1 1M5 5L6 6", &doc, &dg), 0);
    CHECK_INT(count_paths(doc, 0), 2);

    CHECK_INT(parse_d("M1e1 2.5E0L-.5.5", &doc, &dg), 0);
    p = nth_path(doc, 0);
    CHECK(near(p->pts[0], 10) && near(p->pts[1], 2.5f));
    CHECK(last_is(p, -0.5f, 0.5f));
}

static void test_shape_elements(void)
{
    icon_svg_t *doc;
    icon_svg_diag_t dg;
    const NSVGpath *p;
    static const char *const roles[] = { "fg", "accent", "tile", "border", "cat" };
    char buf[256];
    int i;

    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><circle cx=\"12\" cy=\"12\" r=\"8\" fill=\"accent\"/></svg>",
                    &doc, &dg), 0);
    CHECK_INT(doc->nshapes, 1);
    CHECK_INT(doc->roles[0], ICON_ROLE_ACCENT);
    p = nth_path(doc, 0);
    CHECK_INT(p->npts, 13);
    CHECK(near(p->pts[0], 20) && near(p->pts[1], 12));

    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><rect x=\"2\" y=\"2\" width=\"20\" height=\"20\"/></svg>",
                    &doc, &dg), 0);
    CHECK_INT(nth_path(doc, 0)->npts, 10);
    CHECK_INT(nth_path(doc, 0)->closed, 1);
    CHECK_INT(doc->roles[0], ICON_ROLE_FG);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><rect x=\"2\" y=\"2\" width=\"20\" height=\"20\" rx=\"4\"/></svg>",
                    &doc, &dg), 0);
    CHECK_INT(nth_path(doc, 0)->npts, 25);

    for (i = 0; i < 5; i++) {
        snprintf(buf, sizeof buf, "<svg viewBox=\"0 0 24 24\"><path fill=\"%s\" d=\"M0 0L1 1Z\"/></svg>", roles[i]);
        CHECK_INT(parse(buf, &doc, &dg), 0);
        CHECK_INT(doc->roles[0], i);
    }

    CHECK_INT(parse("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
                    "<path d=\"M0 0L1 1Z\"/><circle cx=\"5\" cy=\"5\" r=\"2\" fill=\"tile\"/></svg>", &doc, &dg), 0);
    CHECK_INT(doc->nshapes, 2);
    CHECK(near(doc->vb_w, 24) && near(doc->vb_h, 24));
}

static void test_eight_paths_accepted_ninth_refused(void)
{
    char buf[ICON_SVG_MAX_BYTES + 64];
    icon_svg_t *doc;
    icon_svg_diag_t dg;
    int i, n;

    for (n = 8; n <= 9; n++) {
        strcpy(buf, "<svg viewBox=\"0 0 24 24\">");
        for (i = 0; i < n; i++) strcat(buf, "<path d=\"M0 0L1 1L2 0Z\"/>");
        strcat(buf, "</svg>");
        if (n == 8) {
            CHECK_INT(parse(buf, &doc, &dg), ICON_OK);
            CHECK_INT(doc->nshapes, 8);
        } else {
            CHECK_INT(parse(buf, &doc, &dg), ICON_E_TOO_MANY_SHAPES);
            CHECK_INT(dg.code, ICON_E_TOO_MANY_SHAPES);
            CHECK_STR(dg.element, "path");
        }
    }
}

static void test_size_limit(void)
{
    char buf[ICON_SVG_MAX_BYTES + 256];
    const char *head = "<svg viewBox=\"0 0 24 24\"><path d=\"M0 0L1 1";
    const char *tail = "\"/></svg>";
    size_t fixed = strlen(head) + strlen(tail), pad;
    icon_svg_t *doc;
    icon_svg_diag_t dg;

    memset(buf, ' ', sizeof buf);
    pad = ICON_SVG_MAX_BYTES - fixed;
    memcpy(buf, head, strlen(head));
    memset(buf + strlen(head), ' ', pad);
    strcpy(buf + strlen(head) + pad, tail);
    CHECK_INT((int)strlen(buf), ICON_SVG_MAX_BYTES);
    CHECK_INT(parse(buf, &doc, &dg), ICON_OK);

    memset(buf + strlen(head), ' ', pad + 1);
    strcpy(buf + strlen(head) + pad + 1, tail);
    CHECK_INT((int)strlen(buf), ICON_SVG_MAX_BYTES + 1);
    CHECK_INT(parse(buf, &doc, &dg), ICON_E_TOO_BIG);
    CHECK_INT(dg.code, ICON_E_TOO_BIG);
}

static void test_refusals(void)
{
    icon_svg_t *doc;
    icon_svg_diag_t dg;
    char buf[ICON_SVG_MAX_BYTES + 64];
    int i;

    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><g><path d=\"M0 0L1 1\"/></g></svg>", &doc, &dg), ICON_E_ELEMENT);
    CHECK_STR(dg.element, "g");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><text>x</text></svg>", &doc, &dg), ICON_E_ELEMENT);
    CHECK_STR(dg.element, "text");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><polygon points=\"0,0 1,1\"/></svg>", &doc, &dg), ICON_E_ELEMENT);
    CHECK_STR(dg.element, "polygon");
    CHECK_INT(parse("<div viewBox=\"0 0 24 24\"></div>", &doc, &dg), ICON_E_ELEMENT);
    CHECK_STR(dg.element, "div");

    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path fill=\"#ff0000\" d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_RGB_FILL);
    CHECK_STR(dg.element, "path");
    CHECK_STR(dg.attr, "fill");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path fill=\"rgb(1,2,3)\" d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_RGB_FILL);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><circle cx=\"1\" cy=\"1\" r=\"1\" fill=\"#fff\"/></svg>", &doc, &dg), ICON_E_RGB_FILL);
    CHECK_STR(dg.element, "circle");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path fill=\"red\" d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_ROLE);

    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path stroke=\"cat\" d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.attr, "stroke");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path/></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.attr, "d");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\" class=\"x\"></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.element, "svg");

    CHECK_INT(parse("<svg><path d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_VIEWBOX);
    CHECK_INT(parse("<svg viewBox=\"0 0 0 24\"><path d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_VIEWBOX);
    CHECK_INT(parse("<svg viewBox=\"0 0 24\"></svg>", &doc, &dg), ICON_E_VIEWBOX);
    CHECK_INT(parse("<svg viewBox=\"0 0 0.0001 0.0001\"><path d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_VIEWBOX);
    CHECK_INT(parse("<svg viewBox=\"0 0 1e30 1e30\"><path d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_VIEWBOX);
    CHECK_INT(parse("<svg viewBox=\"1e30 0 24 24\"><path d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_VIEWBOX);
    CHECK_INT(parse("<svg viewBox=\"0 0 0.01 0.01\"><path d=\"M0 0L0.01 0.01\"/></svg>", &doc, &dg), ICON_OK);
    CHECK_INT(parse("<svg viewBox=\"0 0 0.01 0.01\"><path d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_PATH);
    CHECK_INT(parse("<svg viewBox=\"0 0 0.01 0.01\"><path d=\"M0 0L500 0.01L0 0.01Z\"/></svg>", &doc, &dg), ICON_E_PATH);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path d=\"M0 0L48 0\"/></svg>", &doc, &dg), ICON_OK);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path d=\"M0 0L48.5 0\"/></svg>", &doc, &dg), ICON_E_PATH);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path d=\"M-24 0L0 -24.5\"/></svg>", &doc, &dg), ICON_E_PATH);
    CHECK_INT(parse("<svg viewBox=\"10 10 4 4\"><path d=\"M6 6L18 18\"/></svg>", &doc, &dg), ICON_OK);
    CHECK_INT(parse("<svg viewBox=\"10 10 4 4\"><path d=\"M5.9 6L18 18\"/></svg>", &doc, &dg), ICON_E_PATH);
    CHECK_INT(parse("<svg viewBox=\"0 0 0.01 0.01\"><circle cx=\"0.005\" cy=\"0.005\" r=\"1\"/></svg>", &doc, &dg), ICON_E_PATH);
    CHECK_INT(parse("<svg viewBox=\"0 0 0.01 0.01\"><rect width=\"1\" height=\"1\"/></svg>", &doc, &dg), ICON_E_PATH);

    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\" viewBox=\"0 0 24 24\"></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.attr, "viewBox");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\" id=\"a\" id=\"b\"></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\" width=\"8\" width=\"9\"></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\" xmlns=\"a\" xmlns=\"a\"></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\" width=\"8\" height=\"8\"></svg>", &doc, &dg), ICON_OK);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path d=\"M0 0L1 1\" d=\"M0 0L2 2\"/></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.attr, "d");
    CHECK_STR(dg.element, "path");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path fill=\"fg\" fill=\"cat\" d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.attr, "fill");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path id=\"a\" id=\"b\" d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><circle cx=\"1\" cx=\"2\" cy=\"1\" r=\"1\"/></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.attr, "cx");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><rect width=\"4\" width=\"5\" height=\"4\"/></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.attr, "width");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><rect width=\"4\" height=\"4\" rx=\"1\" rx=\"2\"/></svg>", &doc, &dg), ICON_E_ATTR);

    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><rect width=\"4\" height=\"4\" rx=\"-1\"/></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.attr, "rx");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><rect width=\"4\" height=\"4\" ry=\"-1\"/></svg>", &doc, &dg), ICON_E_ATTR);
    CHECK_STR(dg.attr, "ry");
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><rect width=\"4\" height=\"4\" rx=\"0\"/></svg>", &doc, &dg), ICON_OK);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path fill=\"RGB(1,2,3)\" d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_RGB_FILL);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path fill=\"Rgb(1,2,3)\" d=\"M0 0L1 1\"/></svg>", &doc, &dg), ICON_E_RGB_FILL);

    {
        static const char *const bad_d[] = {
            "M0 0X5", "L1 1", "M0 0L", "M0 0Z5", "M0 0A1 1 0 2 1 5 5", "M0 0L99999 0", "M1e99 0L1 1",
            "M0 0 5", "", "M0 0A1 1 99999 0 1 5 5",
            "M0 0A1e30 1e30 0 1 1 1e30 1e30", "M0 0L1e30 1e30",
        };
        for (i = 0; i < (int)(sizeof bad_d / sizeof bad_d[0]); i++) {
            CHECK_INT(parse_d(bad_d[i], &doc, &dg), ICON_E_PATH);
            CHECK_STR(dg.element, "path");
        }
    }

    {
        static const char *const huge_r[] = {
            "M0 0A1e20 1e20 0 0 1 10 10", "M0 0A1e20 1e20 0 1 0 10 10", "M0 0A1e25 1e-3 30 1 1 10 10",
        };
        for (i = 0; i < 3; i++) {
            int rc = parse_d(huge_r[i], &doc, &dg), k;
            CHECK(rc == ICON_OK || rc == ICON_E_PATH);
            if (rc == ICON_OK)
                for (k = 0; k < nth_path(doc, 0)->npts * 2; k++)
                    CHECK(nth_path(doc, 0)->pts[k] > -I_TEST_MAX && nth_path(doc, 0)->pts[k] < I_TEST_MAX);
        }
    }

    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path d=\"M0 0L1 1\"", &doc, &dg), ICON_E_SYNTAX);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><path d=\"M0 0L1 1\"/></svg>junk", &doc, &dg), ICON_E_SYNTAX);
    CHECK_INT(parse("", &doc, &dg), ICON_E_SYNTAX);
    CHECK_INT(parse("<svg viewBox=\"0 0 24 24\"><circle cx=\"1\" cy=\"1\" r=\"-3\"/></svg>", &doc, &dg), ICON_E_ATTR);

    strcpy(buf, "<svg viewBox=\"0 0 24 24\"><path d=\"M0 0");
    for (i = 0; i < 138; i++) strcat(buf, i & 1 ? "a1 1 0 0 1 -2 0" : "a1 1 0 0 1 2 0");
    strcat(buf, "\"/></svg>");
    CHECK(strlen(buf) <= ICON_SVG_MAX_BYTES);
    CHECK_INT(parse(buf, &doc, &dg), ICON_E_NOMEM);
}

static void test_arena_too_small(void)
{
    NSVGarena arena;
    icon_svg_t *doc;
    icon_svg_diag_t dg;
    nsvgArenaInit(&arena, s_mem, 512);
    CHECK_INT(icon_svg_parse(&arena, k_icons[1].svg, &doc, &dg), ICON_E_NOMEM);
}

int main(void)
{
    test_material_paths_parse();
    test_each_command_letter();
    test_shape_elements();
    test_eight_paths_accepted_ninth_refused();
    test_size_limit();
    test_refusals();
    test_arena_too_small();
    return t_report("test_icon_svg");
}
