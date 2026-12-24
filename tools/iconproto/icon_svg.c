#include "icon_svg.h"

#include <string.h>

#include "icon_math.h"

#define I_PI        IM_PI
#define I_KAPPA     0.55228475f
#define I_MAX_COORD 16384.0f
#define I_MIN_VIEWBOX 0.01f

typedef struct {
    NSVGarena       *arena;
    icon_svg_t      *doc;
    NSVGpath        *paths;
    int              npaths;
    float           *co;
    int              nco;
    icon_svg_diag_t *diag;
    char             elem[16];

    NSVGshape       *shape;
    NSVGpath        *tail;
    int              open;
    int              start;
    float            cx, cy, sx, sy;
    float            lo_x, hi_x, lo_y, hi_y;
    int              err;
} build_t;

static int bytes_eq(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

static void copy_name(char *dst, const char *s, size_t n)
{
    if (n > 15) n = 15;
    memcpy(dst, s, n);
    dst[n] = '\0';
}

static int fail(build_t *b, int code, const char *attr)
{
    if (b->diag) {
        b->diag->code = (icon_err_t)code;
        memcpy(b->diag->element, b->elem, sizeof(b->diag->element));
        b->diag->attr[0] = '\0';
        if (attr) copy_name(b->diag->attr, attr, strlen(attr));
    }
    return code;
}

static void set_elem(build_t *b, const char *s, size_t n)
{
    copy_name(b->elem, s, n);
}

/* ---- builder ------------------------------------------------------------ */

static void push_pt(build_t *b, float x, float y)
{
    if (b->err) return;
    if (b->nco + 2 > ICON_SVG_MAX_COORDS) { b->err = ICON_E_NOMEM; return; }
    /* A point farther than one viewBox from the box would scale (viewBox 0.01
     * wide, coordinate 500) past what the rasterizer's fixed-point edge setup
     * holds. */
    if (!(x >= b->lo_x && x <= b->hi_x) || !(y >= b->lo_y && y <= b->hi_y)) { b->err = ICON_E_PATH; return; }
    b->co[b->nco++] = x;
    b->co[b->nco++] = y;
}

static void finish_sub(build_t *b, int closed)
{
    int npts;
    NSVGpath *p;
    if (!b->open) return;
    b->open = 0;
    npts = (b->nco - b->start) / 2;
    if (npts < 4) { b->nco = b->start; return; }
    if (b->npaths >= ICON_SVG_MAX_SUBPATHS) { b->err = ICON_E_NOMEM; return; }
    p = &b->paths[b->npaths++];
    p->pts = &b->co[b->start];
    p->npts = npts;
    p->closed = (char)closed;
    p->next = NULL;
    if (b->tail) b->tail->next = p; else b->shape->paths = p;
    b->tail = p;
}

static void begin_sub(build_t *b, float x, float y)
{
    finish_sub(b, 0);
    b->start = b->nco;
    b->open = 1;
    push_pt(b, x, y);
    b->cx = x; b->cy = y;
}

static void ensure_open(build_t *b)
{
    if (!b->open) begin_sub(b, b->cx, b->cy);
}

static void cubic_to(build_t *b, float x1, float y1, float x2, float y2, float x, float y)
{
    ensure_open(b);
    push_pt(b, x1, y1);
    push_pt(b, x2, y2);
    push_pt(b, x, y);
    b->cx = x; b->cy = y;
}

static void line_to(build_t *b, float x, float y)
{
    float x0 = b->cx, y0 = b->cy;
    cubic_to(b, x0 + (x - x0) * (1.0f / 3.0f), y0 + (y - y0) * (1.0f / 3.0f),
             x0 + (x - x0) * (2.0f / 3.0f), y0 + (y - y0) * (2.0f / 3.0f), x, y);
}

static void quad_to(build_t *b, float qx, float qy, float x, float y)
{
    float x0 = b->cx, y0 = b->cy;
    cubic_to(b, x0 + (qx - x0) * (2.0f / 3.0f), y0 + (qy - y0) * (2.0f / 3.0f),
             x + (qx - x) * (2.0f / 3.0f), y + (qy - y) * (2.0f / 3.0f), x, y);
}

static void close_sub(build_t *b)
{
    if (!b->open) return;
    finish_sub(b, 1);
    b->cx = b->sx; b->cy = b->sy;
}

static const float k_inv_segs[5] = { 0.0f, 1.0f, 0.5f, 1.0f / 3.0f, 0.25f };

static __attribute__((noinline)) void arc_to(build_t *b, float rx, float ry, float rot, int fa, int fs, float x, float y)
{
    float x0 = b->cx, y0 = b->cy;
    float sphi, cphi, dx2, dy2, x1p, y1p, lam, rx2, ry2, num, den, co, cxp, cyp;
    float ccx, ccy, ux, uy, vx, vy, n, dth, step, s4, c4, t, c2, s2, cstep, sstep, px, py;
    int segs, k;

    if (x0 == x && y0 == y) return;
    rx = im_absf(rx);
    ry = im_absf(ry);
    if (rx < 1e-6f || ry < 1e-6f || im_absf(rot) > 3600.0f) {
        if (im_absf(rot) > 3600.0f) b->err = ICON_E_PATH;
        else line_to(b, x, y);
        return;
    }
    im_sincosf(rot * (I_PI / 180.0f), &sphi, &cphi);
    dx2 = (x0 - x) * 0.5f;
    dy2 = (y0 - y) * 0.5f;
    x1p = cphi * dx2 + sphi * dy2;
    y1p = -sphi * dx2 + cphi * dy2;
    lam = im_divf(x1p * x1p, rx * rx) + im_divf(y1p * y1p, ry * ry);
    if (lam > 1.0f) {
        float sl = im_sqrtf(lam);
        rx *= sl;
        ry *= sl;
    }
    rx2 = rx * rx;
    ry2 = ry * ry;
    num = rx2 * ry2 - rx2 * y1p * y1p - ry2 * x1p * x1p;
    den = rx2 * y1p * y1p + ry2 * x1p * x1p;
    co = (den > 1e-12f && num > 0.0f) ? im_sqrtf(im_divf(num, den)) : 0.0f;
    if (fa == fs) co = -co;
    cxp = im_divf(co * rx * y1p, ry);
    cyp = -im_divf(co * ry * x1p, rx);
    ccx = cphi * cxp - sphi * cyp + (x0 + x) * 0.5f;
    ccy = sphi * cxp + cphi * cyp + (y0 + y) * 0.5f;
    ux = im_divf(x1p - cxp, rx);
    uy = im_divf(y1p - cyp, ry);
    vx = im_divf(-x1p - cxp, rx);
    vy = im_divf(-y1p - cyp, ry);
    n = im_sqrtf(ux * ux + uy * uy);
    if (n > 1e-9f) { ux = im_divf(ux, n); uy = im_divf(uy, n); }
    n = im_sqrtf(vx * vx + vy * vy);
    if (n > 1e-9f) { vx = im_divf(vx, n); vy = im_divf(vy, n); }
    dth = im_atan2f(ux * vy - uy * vx, ux * vx + uy * vy);
    if (!fs && dth > 0.0f) dth -= 2.0f * I_PI;
    else if (fs && dth < 0.0f) dth += 2.0f * I_PI;
    if (!(im_absf(dth) <= 7.0f)) { b->err = ICON_E_PATH; return; }

    segs = (int)(im_absf(dth) * (2.0f / I_PI) + 0.999f);
    if (segs < 1) segs = 1;
    if (segs > 4) segs = 4;
    step = dth * k_inv_segs[segs];
    im_sincosf(step * 0.25f, &s4, &c4);
    t = (4.0f / 3.0f) * im_divf(s4, c4);
    c2 = c4 * c4 - s4 * s4;
    s2 = 2.0f * s4 * c4;
    cstep = c2 * c2 - s2 * s2;
    sstep = 2.0f * s2 * c2;

    px = ux;
    py = uy;
    for (k = 0; k < segs; k++) {
        float qx = px * cstep - py * sstep;
        float qy = px * sstep + py * cstep;
        float e1x = px - t * py, e1y = py + t * px;
        float e2x = qx + t * qy, e2y = qy - t * qx;
        float ex = qx, ey = qy;
        float X1 = ccx + cphi * rx * e1x - sphi * ry * e1y;
        float Y1 = ccy + sphi * rx * e1x + cphi * ry * e1y;
        float X2 = ccx + cphi * rx * e2x - sphi * ry * e2y;
        float Y2 = ccy + sphi * rx * e2x + cphi * ry * e2y;
        float X = ccx + cphi * rx * ex - sphi * ry * ey;
        float Y = ccy + sphi * rx * ex + cphi * ry * ey;
        if (k == segs - 1) { X = x; Y = y; }
        cubic_to(b, X1, Y1, X2, Y2, X, Y);
        px = qx;
        py = qy;
    }
}

/* ---- lexer -------------------------------------------------------------- */

static int is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int is_name(char c) { return is_alpha(c) || is_digit(c) || c == '-' || c == '_' || c == ':' || c == '.' || c == '!'; }

static void skip_ws(const char **p, const char *e)
{
    while (*p < e && is_ws(**p)) (*p)++;
}

static void skip_sep(const char **p, const char *e)
{
    int comma = 0;
    while (*p < e && (is_ws(**p) || (**p == ',' && !comma))) {
        if (**p == ',') comma = 1;
        (*p)++;
    }
}

/* Literals, not a division: the compiler rounds each one correctly, and "6.0"
 * stays exactly 6 so a whole-pixel edge is still on a whole pixel. */
static const float k_pow10_pos[31] = {
    1e0f, 1e1f, 1e2f, 1e3f, 1e4f, 1e5f, 1e6f, 1e7f, 1e8f, 1e9f, 1e10f,
    1e11f, 1e12f, 1e13f, 1e14f, 1e15f, 1e16f, 1e17f, 1e18f, 1e19f, 1e20f,
    1e21f, 1e22f, 1e23f, 1e24f, 1e25f, 1e26f, 1e27f, 1e28f, 1e29f, 1e30f,
};
static const float k_pow10_neg[31] = {
    1e0f, 1e-1f, 1e-2f, 1e-3f, 1e-4f, 1e-5f, 1e-6f, 1e-7f, 1e-8f, 1e-9f, 1e-10f,
    1e-11f, 1e-12f, 1e-13f, 1e-14f, 1e-15f, 1e-16f, 1e-17f, 1e-18f, 1e-19f, 1e-20f,
    1e-21f, 1e-22f, 1e-23f, 1e-24f, 1e-25f, 1e-26f, 1e-27f, 1e-28f, 1e-29f, 1e-30f,
};

static __attribute__((noinline)) int read_num(const char **pp, const char *e, float *out)
{
    const char *p = *pp;
    int neg = 0, digits = 0, seen = 0, exp10 = 0, ex = 0, exneg = 0;
    uint32_t m = 0;
    float f;

    skip_sep(&p, e);
    if (p < e && (*p == '+' || *p == '-')) { neg = *p == '-'; p++; }
    while (p < e && is_digit(*p)) {
        seen = 1;
        if (digits < 9) { m = m * 10u + (uint32_t)(*p - '0'); if (m) digits++; }
        else exp10++;
        p++;
    }
    if (p < e && *p == '.') {
        p++;
        while (p < e && is_digit(*p)) {
            seen = 1;
            if (digits < 9) { m = m * 10u + (uint32_t)(*p - '0'); if (m) digits++; exp10--; }
            p++;
        }
    }
    if (!seen) return -1;
    if (p < e && (*p == 'e' || *p == 'E')) {
        const char *q = p + 1;
        if (q < e && (*q == '+' || *q == '-')) { exneg = *q == '-'; q++; }
        if (q < e && is_digit(*q)) {
            while (q < e && is_digit(*q)) {
                if (ex < 100) ex = ex * 10 + (*q - '0');
                q++;
            }
            exp10 += exneg ? -ex : ex;
            p = q;
        }
    }
    if (exp10 > 30 || exp10 < -30) return -1;
    f = (float)m;
    f *= exp10 < 0 ? k_pow10_neg[-exp10] : k_pow10_pos[exp10];
    *out = neg ? -f : f;
    *pp = p;
    return 0;
}

static int read_flag(const char **pp, const char *e, int *out)
{
    const char *p = *pp;
    skip_sep(&p, e);
    if (p >= e || (*p != '0' && *p != '1')) return -1;
    *out = *p - '0';
    *pp = p + 1;
    return 0;
}

static int read_full_num(const char *s, const char *e, float *out)
{
    const char *p = s;
    if (read_num(&p, e, out)) return -1;
    skip_ws(&p, e);
    return p == e ? 0 : -1;
}

/* ---- path data ---------------------------------------------------------- */

static __attribute__((noinline)) int parse_path_d(build_t *b, const char *d, const char *e)
{
    const char *p = d;
    char cmd = 0;
    char prev = 0;
    float lcx = 0.0f, lcy = 0.0f;
    int have_move = 0;

    for (;;) {
        char c;
        int rel;
        float v[7];
        int fa = 0, fs = 0;
        char kind;

        skip_sep(&p, e);
        if (p >= e) break;
        c = *p;
        if (is_alpha(c)) {
            if (!strchr("MmLlHhVvCcSsQqTtAaZz", c)) return -1;
            cmd = c;
            p++;
            if (cmd == 'Z' || cmd == 'z') {
                if (!have_move) return -1;
                close_sub(b);
                prev = 0;
                continue;
            }
        } else if (cmd == 0 || cmd == 'Z' || cmd == 'z') {
            return -1;
        }
        if (!have_move && cmd != 'M' && cmd != 'm') return -1;

        rel = cmd >= 'a';
        kind = (char)(cmd & ~0x20);
        switch (kind) {
        case 'M': {
            float x, y;
            if (read_num(&p, e, &v[0]) || read_num(&p, e, &v[1])) return -1;
            x = v[0] + (rel && have_move ? b->cx : 0.0f);
            y = v[1] + (rel && have_move ? b->cy : 0.0f);
            begin_sub(b, x, y);
            b->sx = x; b->sy = y;
            have_move = 1;
            cmd = rel ? 'l' : 'L';
            prev = 0;
            break;
        }
        case 'L': {
            if (read_num(&p, e, &v[0]) || read_num(&p, e, &v[1])) return -1;
            line_to(b, v[0] + (rel ? b->cx : 0.0f), v[1] + (rel ? b->cy : 0.0f));
            prev = 0;
            break;
        }
        case 'H':
            if (read_num(&p, e, &v[0])) return -1;
            line_to(b, v[0] + (rel ? b->cx : 0.0f), b->cy);
            prev = 0;
            break;
        case 'V':
            if (read_num(&p, e, &v[0])) return -1;
            line_to(b, b->cx, v[0] + (rel ? b->cy : 0.0f));
            prev = 0;
            break;
        case 'C': {
            int i;
            float ox = rel ? b->cx : 0.0f, oy = rel ? b->cy : 0.0f;
            for (i = 0; i < 6; i++) if (read_num(&p, e, &v[i])) return -1;
            cubic_to(b, v[0] + ox, v[1] + oy, v[2] + ox, v[3] + oy, v[4] + ox, v[5] + oy);
            lcx = v[2] + ox; lcy = v[3] + oy;
            prev = 'C';
            break;
        }
        case 'S': {
            int i;
            float ox = rel ? b->cx : 0.0f, oy = rel ? b->cy : 0.0f;
            float c1x = b->cx, c1y = b->cy;
            for (i = 0; i < 4; i++) if (read_num(&p, e, &v[i])) return -1;
            if (prev == 'C') { c1x = 2.0f * b->cx - lcx; c1y = 2.0f * b->cy - lcy; }
            cubic_to(b, c1x, c1y, v[0] + ox, v[1] + oy, v[2] + ox, v[3] + oy);
            lcx = v[0] + ox; lcy = v[1] + oy;
            prev = 'C';
            break;
        }
        case 'Q': {
            int i;
            float ox = rel ? b->cx : 0.0f, oy = rel ? b->cy : 0.0f;
            for (i = 0; i < 4; i++) if (read_num(&p, e, &v[i])) return -1;
            quad_to(b, v[0] + ox, v[1] + oy, v[2] + ox, v[3] + oy);
            lcx = v[0] + ox; lcy = v[1] + oy;
            prev = 'Q';
            break;
        }
        case 'T': {
            float ox = rel ? b->cx : 0.0f, oy = rel ? b->cy : 0.0f;
            float qx = b->cx, qy = b->cy;
            if (read_num(&p, e, &v[0]) || read_num(&p, e, &v[1])) return -1;
            if (prev == 'Q') { qx = 2.0f * b->cx - lcx; qy = 2.0f * b->cy - lcy; }
            quad_to(b, qx, qy, v[0] + ox, v[1] + oy);
            lcx = qx; lcy = qy;
            prev = 'Q';
            break;
        }
        case 'A': {
            float ox = rel ? b->cx : 0.0f, oy = rel ? b->cy : 0.0f;
            if (read_num(&p, e, &v[0]) || read_num(&p, e, &v[1]) || read_num(&p, e, &v[2])
                || read_flag(&p, e, &fa) || read_flag(&p, e, &fs)
                || read_num(&p, e, &v[5]) || read_num(&p, e, &v[6])) return -1;
            ensure_open(b);
            arc_to(b, v[0], v[1], v[2], fa, fs, v[5] + ox, v[6] + oy);
            prev = 0;
            break;
        }
        default:
            return -1;
        }
        if (b->err) return -1;
    }
    finish_sub(b, 0);
    return have_move && !b->err ? 0 : -1;
}

/* ---- shapes ------------------------------------------------------------- */

static int role_of(const char *v, size_t n)
{
    static const struct { const char *name; icon_role_t role; } k[] = {
        { "fg", ICON_ROLE_FG }, { "accent", ICON_ROLE_ACCENT }, { "tile", ICON_ROLE_TILE },
        { "border", ICON_ROLE_BORDER }, { "cat", ICON_ROLE_CAT },
    };
    size_t i;
    for (i = 0; i < sizeof k / sizeof k[0]; i++)
        if (strlen(k[i].name) == n && bytes_eq(k[i].name, v, n)) return (int)k[i].role;
    return -1;
}

typedef struct {
    const char *name;
    size_t      nlen;
    const char *val;
    size_t      vlen;
} attr_t;

static int next_attr(const char **pp, const char *e, attr_t *a)
{
    const char *p = *pp;
    char q;
    skip_ws(&p, e);
    if (p >= e) return -1;
    if (*p == '>' || *p == '/') return 1;
    a->name = p;
    while (p < e && is_name(*p)) p++;
    a->nlen = (size_t)(p - a->name);
    if (a->nlen == 0) return -1;
    skip_ws(&p, e);
    if (p >= e || *p != '=') return -1;
    p++;
    skip_ws(&p, e);
    if (p >= e || (*p != '"' && *p != '\'')) return -1;
    q = *p++;
    a->val = p;
    while (p < e && *p != q) p++;
    if (p >= e) return -1;
    a->vlen = (size_t)(p - a->val);
    *pp = p + 1;
    return 0;
}

static int attr_is(const attr_t *a, const char *name)
{
    return strlen(name) == a->nlen && bytes_eq(a->name, name, a->nlen);
}

static int attr_fail(build_t *b, int code, const attr_t *a)
{
    char nm[16];
    copy_name(nm, a->name, a->nlen);
    return fail(b, code, nm);
}

static int fill_role(build_t *b, const attr_t *a, int *role)
{
    int r;
    if (a->vlen && (a->val[0] == '#' || (a->vlen >= 3 && (a->val[0] | 0x20) == 'r'
                                         && (a->val[1] | 0x20) == 'g' && (a->val[2] | 0x20) == 'b')))
        return attr_fail(b, ICON_E_RGB_FILL, a);
    r = role_of(a->val, a->vlen);
    if (r < 0) return attr_fail(b, ICON_E_ROLE, a);
    *role = r;
    return 0;
}

static int add_shape(build_t *b, int role)
{
    NSVGshape *s = &b->doc->shapes[b->doc->nshapes];
    memset(s, 0, sizeof *s);
    s->flags = NSVG_FLAGS_VISIBLE;
    s->fillColor = 0xff000000u;
    s->fillRule = NSVG_FILLRULE_NONZERO;
    b->doc->roles[b->doc->nshapes] = (icon_role_t)role;
    if (b->doc->nshapes > 0) b->doc->shapes[b->doc->nshapes - 1].next = s;
    else b->doc->image.shapes = s;
    b->doc->nshapes++;
    b->shape = s;
    b->tail = NULL;
    b->open = 0;
    return 0;
}

static int finish_shape(build_t *b)
{
    finish_sub(b, 0);
    if (b->err) return fail(b, b->err, NULL);
    if (b->shape->paths == NULL) return fail(b, ICON_E_PATH, NULL);
    return 0;
}

static void build_circle(build_t *b, float cx, float cy, float r)
{
    float k = I_KAPPA * r;
    begin_sub(b, cx + r, cy);
    b->sx = cx + r; b->sy = cy;
    cubic_to(b, cx + r, cy + k, cx + k, cy + r, cx, cy + r);
    cubic_to(b, cx - k, cy + r, cx - r, cy + k, cx - r, cy);
    cubic_to(b, cx - r, cy - k, cx - k, cy - r, cx, cy - r);
    cubic_to(b, cx + k, cy - r, cx + r, cy - k, cx + r, cy);
    close_sub(b);
}

static void build_rect(build_t *b, float x, float y, float w, float h, float rx, float ry)
{
    if (rx <= 0.0f || ry <= 0.0f) {
        begin_sub(b, x, y);
        b->sx = x; b->sy = y;
        line_to(b, x + w, y);
        line_to(b, x + w, y + h);
        line_to(b, x, y + h);
        close_sub(b);
        return;
    }
    {
        float kx = I_KAPPA * rx, ky = I_KAPPA * ry;
        begin_sub(b, x + rx, y);
        b->sx = x + rx; b->sy = y;
        line_to(b, x + w - rx, y);
        cubic_to(b, x + w - rx + kx, y, x + w, y + ry - ky, x + w, y + ry);
        line_to(b, x + w, y + h - ry);
        cubic_to(b, x + w, y + h - ry + ky, x + w - rx + kx, y + h, x + w - rx, y + h);
        line_to(b, x + rx, y + h);
        cubic_to(b, x + rx - kx, y + h, x, y + h - ry + ky, x, y + h - ry);
        line_to(b, x, y + ry);
        cubic_to(b, x, y + ry - ky, x + rx - kx, y, x + rx, y);
        close_sub(b);
    }
}

typedef enum { EL_PATH, EL_CIRCLE, EL_RECT } el_kind_t;

static __attribute__((noinline)) int parse_shape(build_t *b, el_kind_t kind, const char **pp, const char *e)
{
    attr_t a;
    int role = ICON_ROLE_FG, rc, have_fill = 0, have_id = 0;
    const char *d = NULL, *dend = NULL;
    float num[6] = { 0 };
    int have[6] = { 0 };
    static const char *const cnames[] = { "cx", "cy", "r" };
    static const char *const rnames[] = { "x", "y", "width", "height", "rx", "ry" };
    int i, n = kind == EL_CIRCLE ? 3 : 6;
    const char *const *names = kind == EL_CIRCLE ? cnames : rnames;

    if (b->doc->nshapes >= ICON_SVG_MAX_SHAPES) return fail(b, ICON_E_TOO_MANY_SHAPES, NULL);

    while ((rc = next_attr(pp, e, &a)) == 0) {
        int matched = 0;
        if (attr_is(&a, "fill")) {
            int r;
            if (have_fill) return attr_fail(b, ICON_E_ATTR, &a);
            have_fill = 1;
            r = fill_role(b, &a, &role);
            if (r) return r;
            continue;
        }
        if (attr_is(&a, "id")) {
            if (have_id) return attr_fail(b, ICON_E_ATTR, &a);
            have_id = 1;
            continue;
        }
        if (kind == EL_PATH) {
            if (attr_is(&a, "d") && !d) { d = a.val; dend = a.val + a.vlen; continue; }
            return attr_fail(b, ICON_E_ATTR, &a);
        }
        for (i = 0; i < n; i++) {
            if (attr_is(&a, names[i])) {
                if (have[i]) return attr_fail(b, ICON_E_ATTR, &a);
                if (read_full_num(a.val, a.val + a.vlen, &num[i])) return attr_fail(b, ICON_E_ATTR, &a);
                have[i] = 1;
                matched = 1;
                break;
            }
        }
        if (!matched) return attr_fail(b, ICON_E_ATTR, &a);
    }
    if (rc < 0) return fail(b, ICON_E_SYNTAX, NULL);

    add_shape(b, role);
    if (kind == EL_PATH) {
        if (!d) return fail(b, ICON_E_ATTR, "d");
        if (parse_path_d(b, d, dend)) {
            if (b->err == ICON_E_NOMEM) return fail(b, ICON_E_NOMEM, "d");
            return fail(b, ICON_E_PATH, "d");
        }
    } else if (kind == EL_CIRCLE) {
        if (!have[0] || !have[1] || !have[2] || num[2] <= 0.0f) return fail(b, ICON_E_ATTR, "r");
        build_circle(b, num[0], num[1], num[2]);
    } else {
        float rx = num[4], ry = num[5];
        if (!have[2] || !have[3] || num[2] <= 0.0f || num[3] <= 0.0f) return fail(b, ICON_E_ATTR, "width");
        if (have[4] && num[4] < 0.0f) return fail(b, ICON_E_ATTR, "rx");
        if (have[5] && num[5] < 0.0f) return fail(b, ICON_E_ATTR, "ry");
        if (have[4] && !have[5]) ry = rx;
        if (have[5] && !have[4]) rx = ry;
        if (rx > num[2] * 0.5f) rx = num[2] * 0.5f;
        if (ry > num[3] * 0.5f) ry = num[3] * 0.5f;
        build_rect(b, num[0], num[1], num[2], num[3], rx, ry);
    }
    return finish_shape(b);
}

static int parse_viewbox(const char *v, const char *e, icon_svg_t *doc)
{
    const char *p = v;
    float n[4];
    int i;
    for (i = 0; i < 4; i++) if (read_num(&p, e, &n[i])) return -1;
    skip_ws(&p, e);
    if (p != e || !(n[2] >= I_MIN_VIEWBOX) || !(n[3] >= I_MIN_VIEWBOX)
        || !(n[2] <= I_MAX_COORD) || !(n[3] <= I_MAX_COORD)
        || !(im_absf(n[0]) <= I_MAX_COORD) || !(im_absf(n[1]) <= I_MAX_COORD)) return -1;
    doc->vb_x = n[0]; doc->vb_y = n[1]; doc->vb_w = n[2]; doc->vb_h = n[3];
    return 0;
}

int icon_svg_parse(NSVGarena *arena, const char *svg, icon_svg_t **out, icon_svg_diag_t *diag)
{
    build_t b;
    const char *p = svg, *e;
    size_t len = 0, co_bytes = sizeof(float) * ICON_SVG_MAX_COORDS;
    int have_vb = 0, rc, seen_mask = 0;
    attr_t a;

    memset(&b, 0, sizeof b);
    b.arena = arena;
    b.diag = diag;
    copy_name(b.elem, "svg", 3);
    if (diag) memset(diag, 0, sizeof *diag);
    *out = NULL;

    while (len <= ICON_SVG_MAX_BYTES && svg[len]) len++;
    if (len > ICON_SVG_MAX_BYTES) return fail(&b, ICON_E_TOO_BIG, NULL);
    e = svg + len;

    b.doc = (icon_svg_t *)nsvgArenaAlloc(arena, sizeof(icon_svg_t));
    b.paths = (NSVGpath *)nsvgArenaAlloc(arena, sizeof(NSVGpath) * ICON_SVG_MAX_SUBPATHS);
    b.co = (float *)nsvgArenaAlloc(arena, co_bytes);
    if (!b.doc || !b.paths || !b.co) return fail(&b, ICON_E_NOMEM, NULL);
    memset(b.doc, 0, sizeof *b.doc);

    skip_ws(&p, e);
    if (p >= e || *p != '<') return fail(&b, ICON_E_SYNTAX, NULL);
    p++;
    {
        const char *s = p;
        while (p < e && is_name(*p)) p++;
        set_elem(&b, s, (size_t)(p - s));
        if ((size_t)(p - s) != 3 || !bytes_eq(s, "svg", 3)) return fail(&b, ICON_E_ELEMENT, NULL);
    }
    while ((rc = next_attr(&p, e, &a)) == 0) {
        static const char *const known[] = { "xmlns", "id", "width", "height" };
        if (attr_is(&a, "viewBox")) {
            if (have_vb) return attr_fail(&b, ICON_E_ATTR, &a);
            if (parse_viewbox(a.val, a.val + a.vlen, b.doc)) return attr_fail(&b, ICON_E_VIEWBOX, &a);
            have_vb = 1;
        } else {
            int k, hit = -1;
            for (k = 0; k < 4; k++) if (attr_is(&a, known[k])) hit = k;
            if (hit < 0 || (seen_mask & (1 << hit))) return attr_fail(&b, ICON_E_ATTR, &a);
            seen_mask |= 1 << hit;
        }
    }
    if (rc < 0) return fail(&b, ICON_E_SYNTAX, NULL);
    if (!have_vb) return fail(&b, ICON_E_VIEWBOX, "viewBox");
    b.lo_x = b.doc->vb_x - b.doc->vb_w;
    b.hi_x = b.doc->vb_x + 2.0f * b.doc->vb_w;
    b.lo_y = b.doc->vb_y - b.doc->vb_h;
    b.hi_y = b.doc->vb_y + 2.0f * b.doc->vb_h;

    if (p < e && *p == '/') {
        p++;
        if (p >= e || *p != '>') return fail(&b, ICON_E_SYNTAX, NULL);
        p++;
    } else {
        p++;
        for (;;) {
            const char *s;
            size_t nl;
            skip_ws(&p, e);
            if (p >= e || *p != '<') return fail(&b, ICON_E_SYNTAX, NULL);
            p++;
            if (p < e && *p == '/') {
                p++;
                s = p;
                while (p < e && is_name(*p)) p++;
                if ((size_t)(p - s) != 3 || !bytes_eq(s, "svg", 3)) {
                    set_elem(&b, s, (size_t)(p - s));
                    return fail(&b, ICON_E_SYNTAX, NULL);
                }
                skip_ws(&p, e);
                if (p >= e || *p != '>') return fail(&b, ICON_E_SYNTAX, NULL);
                p++;
                break;
            }
            s = p;
            while (p < e && is_name(*p)) p++;
            nl = (size_t)(p - s);
            set_elem(&b, s, nl);
            if (nl == 0) return fail(&b, ICON_E_SYNTAX, NULL);
            {
                el_kind_t kind;
                if (nl == 4 && bytes_eq(s, "path", 4)) kind = EL_PATH;
                else if (nl == 6 && bytes_eq(s, "circle", 6)) kind = EL_CIRCLE;
                else if (nl == 4 && bytes_eq(s, "rect", 4)) kind = EL_RECT;
                else return fail(&b, ICON_E_ELEMENT, NULL);
                rc = parse_shape(&b, kind, &p, e);
                if (rc) return rc;
            }
            skip_ws(&p, e);
            if (p < e && *p == '/') p++;
            if (p >= e || *p != '>') return fail(&b, ICON_E_SYNTAX, NULL);
            p++;
        }
    }
    skip_ws(&p, e);
    if (p != e) return fail(&b, ICON_E_SYNTAX, NULL);

    nsvgArenaTrim(arena, b.co, co_bytes, sizeof(float) * (size_t)b.nco);
    *out = b.doc;
    return ICON_OK;
}

const char *icon_svg_strerror(int code)
{
    switch (code) {
    case ICON_OK:                return "ok";
    case ICON_E_TOO_BIG:         return "document over 2 KB";
    case ICON_E_SYNTAX:          return "malformed markup";
    case ICON_E_ELEMENT:         return "element not allowed";
    case ICON_E_ATTR:            return "attribute not allowed";
    case ICON_E_VIEWBOX:         return "missing or bad viewBox";
    case ICON_E_TOO_MANY_SHAPES: return "more than 8 shapes";
    case ICON_E_RGB_FILL:        return "RGB fill (use a theme role)";
    case ICON_E_ROLE:            return "unknown fill role";
    case ICON_E_PATH:            return "bad path data";
    case ICON_E_NOMEM:           return "arena or path limits exceeded";
    case ICON_E_SIZE:            return "unsupported render size";
    default:                     return "unknown error";
    }
}
