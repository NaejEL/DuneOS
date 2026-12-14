#ifndef ICON_SVG_H
#define ICON_SVG_H

#include <stddef.h>
#include <stdint.h>

#include "nanosvg.h"

#define ICON_SVG_MAX_BYTES    2048
#define ICON_SVG_MAX_SHAPES   8
#define ICON_SVG_MAX_SUBPATHS 24
#define ICON_SVG_MAX_COORDS   1280

typedef enum {
    ICON_ROLE_FG = 0,
    ICON_ROLE_ACCENT,
    ICON_ROLE_TILE,
    ICON_ROLE_BORDER,
    ICON_ROLE_CAT,
    ICON_ROLE_COUNT
} icon_role_t;

typedef enum {
    ICON_OK                  = 0,
    ICON_E_TOO_BIG           = -1,
    ICON_E_SYNTAX            = -2,
    ICON_E_ELEMENT           = -3,
    ICON_E_ATTR              = -4,
    ICON_E_VIEWBOX           = -5,
    ICON_E_TOO_MANY_SHAPES   = -6,
    ICON_E_RGB_FILL          = -7,
    ICON_E_ROLE              = -8,
    ICON_E_PATH              = -9,
    ICON_E_NOMEM             = -10,
    ICON_E_SIZE              = -11
} icon_err_t;

typedef struct {
    icon_err_t code;
    char       element[16];
    char       attr[16];
} icon_svg_diag_t;

typedef struct {
    float       vb_x, vb_y, vb_w, vb_h;
    int         nshapes;
    NSVGshape   shapes[ICON_SVG_MAX_SHAPES];
    icon_role_t roles[ICON_SVG_MAX_SHAPES];
    NSVGimage   image;
} icon_svg_t;

/*
 * Parses `svg` (NUL-terminated, at most ICON_SVG_MAX_BYTES) into `*out`, built
 * inside `arena`: the arena keeps the result alive and is the only memory used.
 * `diag` (optional) names the offending element and attribute on failure.
 */
int icon_svg_parse(NSVGarena *arena, const char *svg, icon_svg_t **out,
                   icon_svg_diag_t *diag);

const char *icon_svg_strerror(int code);

#endif
