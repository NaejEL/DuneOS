/*
 * Copyright (c) 2013-14 Mikko Mononen memon@inside.org
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 * claim that you wrote the original software. If you use this software
 * in a product, an acknowledgment in the product documentation would be
 * appreciated but is not required.
 * 2. Altered source versions must be plainly marked as such, and must not be
 * misrepresented as being the original software.
 * 3. This notice may not be removed or altered from any source distribution.
 *
 * ALTERED SOURCE: only the image/shape/path structs of upstream nanosvg.h
 * survive here. The XML/CSS parser, gradients, strokes and every libm
 * dependency are gone, and NSVGarena replaces malloc. See README.md.
 */

#ifndef NANOSVG_H
#define NANOSVG_H

#include <stddef.h>

enum NSVGfillRule {
	NSVG_FILLRULE_NONZERO = 0,
	NSVG_FILLRULE_EVENODD = 1
};

enum NSVGflags {
	NSVG_FLAGS_VISIBLE = 0x01
};

typedef struct NSVGpath
{
	float* pts;				// Cubic bezier points: x0,y0, [cpx1,cpx1,cpx2,cpy2,x1,y1], ...
	int npts;				// Total number of bezier points.
	char closed;			// Flag indicating if shapes should be treated as closed.
	struct NSVGpath* next;	// Pointer to next path, or NULL if last element.
} NSVGpath;

typedef struct NSVGshape
{
	unsigned int fillColor;	// 0xAARRGGBB (upstream packs 0xAABBGGRR: see README.md).
	char fillRule;			// Fill rule, see NSVGfillRule.
	unsigned char flags;	// Logical or of NSVG_FLAGS_* flags
	NSVGpath* paths;		// Linked list of paths in the shape.
	struct NSVGshape* next;	// Pointer to next shape, or NULL if last element.
} NSVGshape;

typedef struct NSVGimage
{
	NSVGshape* shapes;		// Linked list of shapes in the image.
} NSVGimage;

// Bump allocator over a caller-owned buffer: the only memory the parser and the
// rasterizer ever use. `high` is the high-water mark of `used`.
typedef struct NSVGarena
{
	unsigned char* base;
	size_t cap;
	size_t used;
	size_t high;
} NSVGarena;

static inline void nsvgArenaInit(NSVGarena* a, void* buf, size_t cap)
{
	a->base = (unsigned char*)buf;
	a->cap = cap;
	a->used = 0;
	a->high = 0;
}

static inline void* nsvgArenaAlloc(NSVGarena* a, size_t size)
{
	size_t at = (a->used + 7u) & ~(size_t)7u;
	size_t end = at + ((size + 7u) & ~(size_t)7u);
	if (end < at || end > a->cap) return NULL;
	a->used = end;
	if (end > a->high) a->high = end;
	return a->base + at;
}

// Gives back the tail of the most recent allocation `p` (sized `old_size`),
// keeping `keep` bytes of it. Does nothing if `p` is not the last allocation.
static inline void nsvgArenaTrim(NSVGarena* a, void* p, size_t old_size, size_t keep)
{
	size_t at = (size_t)((unsigned char*)p - a->base);
	size_t old_end = at + ((old_size + 7u) & ~(size_t)7u);
	if (old_end != a->used || keep > old_size) return;
	a->used = at + ((keep + 7u) & ~(size_t)7u);
}

#endif // NANOSVG_H
