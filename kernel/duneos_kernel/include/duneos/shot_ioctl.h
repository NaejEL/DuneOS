#pragma once

#include <stdint.h>

#include "duneos/shot_format.h"

/*
 * /dev/shot0 — screen capture (SHOTS-01, ADR 061). Needs FB to open.
 *
 *   SHOT_ARM       arg unused    start mirroring panel writes (no-op where /dev/fb0 exists)
 *   SHOT_SET_AREA  arg shot_area_t*, then write() w*h*2 pixel bytes; ignored unless armed
 *   SHOT_TAKE      arg shot_take_t*, writes /sd/shots/<stem>-<n>.shot, returns its path
 *   SHOT_OFF       arg unused    disarm and remove the mirror
 *   SHOT_GET_STATE arg uint32_t* set to 1 while armed
 *
 * Errors: -1 with errno. TAKE: EINVAL bad stem, ENODATA not armed, EIO SD failure.
 */

extern int ioctl(int fd, unsigned long request, ...);

#define SHOT_ARM        0x01
#define SHOT_SET_AREA   0x02
#define SHOT_TAKE       0x03
#define SHOT_OFF        0x04
#define SHOT_GET_STATE  0x05

#define SHOT_PATH_MAX   48

typedef struct {
    uint16_t x, y, w, h;
} shot_area_t;

typedef struct {
    char stem[SHOT_STEM_MAX + 1];
    char path[SHOT_PATH_MAX];
} shot_take_t;
