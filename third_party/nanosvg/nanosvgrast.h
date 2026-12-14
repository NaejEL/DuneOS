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
 * The polygon rasterization is heavily based on stb_truetype rasterizer
 * by Sean Barrett - http://nothings.org/
 *
 * ALTERED SOURCE: fill-only, single precision, no libm, no malloc, writes
 * RGB565. Every difference from upstream nanosvgrast.h is listed in README.md.
 */

#ifndef NANOSVGRAST_H
#define NANOSVGRAST_H

#include "nanosvg.h"

typedef struct NSVGrasterizer NSVGrasterizer;

// Carves the rasterizer and its fixed work buffers from `arena`: `maxEdges`
// edges, a scanline of `maxWidth` pixels and a small active-edge pool.
// Returns NULL when the arena is too small.
NSVGrasterizer* nsvgInitRasterizer(NSVGarena* arena, int maxEdges, int maxWidth);

// Fills the shapes of `image` over what `dst` already holds (RGB565, anti-aliased
// against it). Returns 0, or -1 when a shape needs more edges or active edges
// than the work buffers hold (the output is then incomplete).
//   tx,ty - image offset (applied after scaling)
//   scale - image scale
//   w,h   - size of the destination in pixels, w <= maxWidth
//   stride - number of pixels per scanline in the destination buffer
int nsvgRasterize565(NSVGrasterizer* r,
					 NSVGimage* image, float tx, float ty, float scale,
					 unsigned short* dst, int w, int h, int stride);

// Largest edge count and active-edge pool use of any shape rasterized so far.
void nsvgRasterizerPeaks(const NSVGrasterizer* r, int* edges, int* active);

#ifdef NANOSVGRAST_IMPLEMENTATION

#include <string.h>

// Float division hook: a target without a float-divide helper defines its own.
#ifndef NSVG_DIVF
#define NSVG_DIVF(a, b) ((a) / (b))
#endif

#define NSVG__SUBSAMPLES	5
#define NSVG__FIXSHIFT		10
#define NSVG__FIX			(1 << NSVG__FIXSHIFT)
#define NSVG__FIXMASK		(NSVG__FIX-1)
#define NSVG__MAX_ACTIVE	32
#define NSVG__MAX_SLOPE		524288.0f

typedef struct NSVGedge {
	float x0,y0, x1,y1;
	int dir;
} NSVGedge;

typedef struct NSVGactiveEdge {
	int x,dx;
	float ey;
	int dir;
	struct NSVGactiveEdge *next;
} NSVGactiveEdge;

struct NSVGrasterizer
{
	float tessTol;
	float distTol;

	NSVGedge* edges;
	int nedges;
	int cedges;

	NSVGactiveEdge* pool;
	int npool;
	NSVGactiveEdge* freelist;

	unsigned char* scanline;
	int cscanline;

	unsigned short* bitmap;
	int width, height, stride;

	float firstx, firsty, lastx, lasty;
	int havePoint;
	int overflow;
	int peakEdges;
	int peakActive;
};

void nsvgRasterizerPeaks(const NSVGrasterizer* r, int* edges, int* active)
{
	*edges = r->peakEdges;
	*active = r->peakActive;
}

NSVGrasterizer* nsvgInitRasterizer(NSVGarena* arena, int maxEdges, int maxWidth)
{
	NSVGrasterizer* r = (NSVGrasterizer*)nsvgArenaAlloc(arena, sizeof(NSVGrasterizer));
	if (r == NULL) return NULL;
	memset(r, 0, sizeof(NSVGrasterizer));

	r->tessTol = 0.25f;
	r->distTol = 0.01f;

	r->edges = (NSVGedge*)nsvgArenaAlloc(arena, sizeof(NSVGedge) * (size_t)maxEdges);
	r->cedges = maxEdges;
	r->pool = (NSVGactiveEdge*)nsvgArenaAlloc(arena, sizeof(NSVGactiveEdge) * NSVG__MAX_ACTIVE);
	r->scanline = (unsigned char*)nsvgArenaAlloc(arena, (size_t)maxWidth);
	r->cscanline = maxWidth;
	if (r->edges == NULL || r->pool == NULL || r->scanline == NULL) return NULL;
	return r;
}

static int nsvg__ptEquals(float x1, float y1, float x2, float y2, float tol)
{
	float dx = x2 - x1;
	float dy = y2 - y1;
	return dx*dx + dy*dy < tol*tol;
}

static void nsvg__addEdge(NSVGrasterizer* r, float x0, float y0, float x1, float y1)
{
	NSVGedge* e;

	// Skip horizontal edges
	if (y0 == y1)
		return;

	if (r->nedges+1 > r->cedges) {
		r->overflow = 1;
		return;
	}

	e = &r->edges[r->nedges];
	r->nedges++;

	if (y0 < y1) {
		e->x0 = x0;
		e->y0 = y0;
		e->x1 = x1;
		e->y1 = y1;
		e->dir = 1;
	} else {
		e->x0 = x1;
		e->y0 = y1;
		e->x1 = x0;
		e->y1 = y0;
		e->dir = -1;
	}
}

static void nsvg__addPathPoint(NSVGrasterizer* r, float x, float y)
{
	if (r->havePoint) {
		if (nsvg__ptEquals(r->lastx, r->lasty, x, y, r->distTol))
			return;
		nsvg__addEdge(r, r->lastx, r->lasty, x, y);
	} else {
		r->firstx = x;
		r->firsty = y;
		r->havePoint = 1;
	}
	r->lastx = x;
	r->lasty = y;
}

static float nsvg__absf(float x) { return x < 0 ? -x : x; }

static int nsvg__roundi(float x)
{
	if (!(x < 2.0e9f)) x = 2.0e9f;
	if (x < -2.0e9f) x = -2.0e9f;
	return (int)(x >= 0.0f ? x + 0.5f : x - 0.5f);
}

static void nsvg__flattenCubicBez(NSVGrasterizer* r,
								  float x1, float y1, float x2, float y2,
								  float x3, float y3, float x4, float y4,
								  int level)
{
	float x12,y12,x23,y23,x34,y34,x123,y123,x234,y234,x1234,y1234;
	float dx,dy,d2,d3;

	if (level > 10) return;

	x12 = (x1+x2)*0.5f;
	y12 = (y1+y2)*0.5f;
	x23 = (x2+x3)*0.5f;
	y23 = (y2+y3)*0.5f;
	x34 = (x3+x4)*0.5f;
	y34 = (y3+y4)*0.5f;
	x123 = (x12+x23)*0.5f;
	y123 = (y12+y23)*0.5f;

	dx = x4 - x1;
	dy = y4 - y1;
	d2 = nsvg__absf((x2 - x4) * dy - (y2 - y4) * dx);
	d3 = nsvg__absf((x3 - x4) * dy - (y3 - y4) * dx);

	if ((d2 + d3)*(d2 + d3) < r->tessTol * (dx*dx + dy*dy)) {
		nsvg__addPathPoint(r, x4, y4);
		return;
	}

	x234 = (x23+x34)*0.5f;
	y234 = (y23+y34)*0.5f;
	x1234 = (x123+x234)*0.5f;
	y1234 = (y123+y234)*0.5f;

	nsvg__flattenCubicBez(r, x1,y1, x12,y12, x123,y123, x1234,y1234, level+1);
	nsvg__flattenCubicBez(r, x1234,y1234, x234,y234, x34,y34, x4,y4, level+1);
}

static void nsvg__flattenShape(NSVGrasterizer* r, NSVGshape* shape, float scale)
{
	int i;
	NSVGpath* path;

	for (path = shape->paths; path != NULL; path = path->next) {
		r->havePoint = 0;
		nsvg__addPathPoint(r, path->pts[0]*scale, path->pts[1]*scale);
		for (i = 0; i < path->npts-1; i += 3) {
			float* p = &path->pts[i*2];
			nsvg__flattenCubicBez(r, p[0]*scale,p[1]*scale, p[2]*scale,p[3]*scale, p[4]*scale,p[5]*scale, p[6]*scale,p[7]*scale, 0);
		}
		// Close path
		nsvg__addPathPoint(r, path->pts[0]*scale, path->pts[1]*scale);
	}
}

static void nsvg__sortEdges(NSVGedge* a, int n)
{
	static const int gaps[] = { 701, 301, 132, 57, 23, 10, 4, 1 };
	int g, i, j;

	for (g = 0; g < 8; g++) {
		int gap = gaps[g];
		if (gap >= n && gap != 1) continue;
		for (i = gap; i < n; i++) {
			NSVGedge t = a[i];
			for (j = i; j >= gap && a[j-gap].y0 > t.y0; j -= gap)
				a[j] = a[j-gap];
			a[j] = t;
		}
	}
}

static NSVGactiveEdge* nsvg__addActive(NSVGrasterizer* r, NSVGedge* e, float startPoint)
{
	NSVGactiveEdge* z;
	float dxdy;

	if (r->freelist != NULL) {
		// Restore from freelist.
		z = r->freelist;
		r->freelist = z->next;
	} else if (r->npool < NSVG__MAX_ACTIVE) {
		z = &r->pool[r->npool++];
	} else {
		r->overflow = 1;
		return NULL;
	}

	dxdy = NSVG_DIVF(e->x1 - e->x0, e->y1 - e->y0);
	if (dxdy > NSVG__MAX_SLOPE) dxdy = NSVG__MAX_SLOPE;
	if (dxdy < -NSVG__MAX_SLOPE) dxdy = -NSVG__MAX_SLOPE;
	// round dx down to avoid going too far
	if (dxdy < 0)
		z->dx = -nsvg__roundi(NSVG__FIX * -dxdy);
	else
		z->dx = nsvg__roundi(NSVG__FIX * dxdy);
	z->x = nsvg__roundi(NSVG__FIX * (e->x0 + dxdy * (startPoint - e->y0)));
	z->ey = e->y1;
	z->next = 0;
	z->dir = e->dir;

	return z;
}

static void nsvg__freeActive(NSVGrasterizer* r, NSVGactiveEdge* z)
{
	z->next = r->freelist;
	r->freelist = z;
}

static void nsvg__fillScanline(unsigned char* scanline, int len, int x0, int x1, int maxWeight, int* xmin, int* xmax)
{
	int i = x0 >> NSVG__FIXSHIFT;
	int j = x1 >> NSVG__FIXSHIFT;
	if (i < *xmin) *xmin = i;
	if (j > *xmax) *xmax = j;
	if (i < len && j >= 0) {
		if (i == j) {
			// x0,x1 are the same pixel, so compute combined coverage
			scanline[i] = (unsigned char)(scanline[i] + ((x1 - x0) * maxWeight >> NSVG__FIXSHIFT));
		} else {
			if (i >= 0) // add antialiasing for x0
				scanline[i] = (unsigned char)(scanline[i] + (((NSVG__FIX - (x0 & NSVG__FIXMASK)) * maxWeight) >> NSVG__FIXSHIFT));
			else
				i = -1; // clip

			if (j < len) // add antialiasing for x1
				scanline[j] = (unsigned char)(scanline[j] + (((x1 & NSVG__FIXMASK) * maxWeight) >> NSVG__FIXSHIFT));
			else
				j = len; // clip

			for (++i; i < j; ++i) // fill pixels between x0 and x1
				scanline[i] = (unsigned char)(scanline[i] + maxWeight);
		}
	}
}

static void nsvg__fillActiveEdges(unsigned char* scanline, int len, NSVGactiveEdge* e, int maxWeight, int* xmin, int* xmax, char fillRule)
{
	int x0 = 0, w = 0;

	if (fillRule == NSVG_FILLRULE_NONZERO) {
		while (e != NULL) {
			if (w == 0) {
				// if we're currently at zero, we need to record the edge start point
				x0 = e->x; w += e->dir;
			} else {
				int x1 = e->x; w += e->dir;
				// if we went to zero, we need to draw
				if (w == 0)
					nsvg__fillScanline(scanline, len, x0, x1, maxWeight, xmin, xmax);
			}
			e = e->next;
		}
	} else if (fillRule == NSVG_FILLRULE_EVENODD) {
		while (e != NULL) {
			if (w == 0) {
				// if we're currently at zero, we need to record the edge start point
				x0 = e->x; w = 1;
			} else {
				int x1 = e->x; w = 0;
				nsvg__fillScanline(scanline, len, x0, x1, maxWeight, xmin, xmax);
			}
			e = e->next;
		}
	}
}

static int nsvg__div255(int x)
{
	return ((x+1) * 257) >> 16;
}

static unsigned short nsvg__pack565(int r, int g, int b)
{
	return (unsigned short)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static void nsvg__scanlineSolid(unsigned short* dst, int count, const unsigned char* cover, unsigned int color)
{
	int i;
	int cr = (int)((color >> 16) & 0xff);
	int cg = (int)((color >> 8) & 0xff);
	int cb = (int)(color & 0xff);
	int ca = (int)((color >> 24) & 0xff);
	unsigned short full = nsvg__pack565(cr, cg, cb);

	for (i = 0; i < count; i++) {
		int a = cover[i];
		unsigned short d;
		int dr, dg, db;
		if (a == 0) continue;
		if (ca != 255) a = nsvg__div255(a * ca);
		if (a == 255) {
			dst[i] = full;
			continue;
		}
		d = dst[i];
		dr = (d >> 11) & 31; dr = (dr << 3) | (dr >> 2);
		dg = (d >> 5) & 63;  dg = (dg << 2) | (dg >> 4);
		db = d & 31;         db = (db << 3) | (db >> 2);
		dst[i] = nsvg__pack565(
			nsvg__div255(cr * a + dr * (255 - a)),
			nsvg__div255(cg * a + dg * (255 - a)),
			nsvg__div255(cb * a + db * (255 - a)));
	}
}

static void nsvg__rasterizeSortedEdges(NSVGrasterizer *r, unsigned int color, char fillRule)
{
	NSVGactiveEdge *active = NULL;
	int y, s;
	int e = 0;
	int maxWeight = (255 / NSVG__SUBSAMPLES);  // weight per vertical scanline
	int xmin, xmax;

	for (y = 0; y < r->height; y++) {
		memset(r->scanline, 0, (size_t)r->width);
		xmin = r->width;
		xmax = 0;
		for (s = 0; s < NSVG__SUBSAMPLES; ++s) {
			// find center of pixel for this scanline
			float scany = (float)(y*NSVG__SUBSAMPLES + s) + 0.5f;
			NSVGactiveEdge **step = &active;

			// update all active edges;
			// remove all active edges that terminate before the center of this scanline
			while (*step) {
				NSVGactiveEdge *z = *step;
				if (z->ey <= scany) {
					*step = z->next; // delete from list
					nsvg__freeActive(r, z);
				} else {
					z->x += z->dx; // advance to position for current scanline
					step = &((*step)->next); // advance through list
				}
			}

			// resort the list if needed
			for (;;) {
				int changed = 0;
				step = &active;
				while (*step && (*step)->next) {
					if ((*step)->x > (*step)->next->x) {
						NSVGactiveEdge* t = *step;
						NSVGactiveEdge* q = t->next;
						t->next = q->next;
						q->next = t;
						*step = q;
						changed = 1;
					}
					step = &(*step)->next;
				}
				if (!changed) break;
			}

			// insert all edges that start before the center of this scanline -- omit ones that also end on this scanline
			while (e < r->nedges && r->edges[e].y0 <= scany) {
				if (r->edges[e].y1 > scany) {
					NSVGactiveEdge* z = nsvg__addActive(r, &r->edges[e], scany);
					if (z == NULL) break;
					// find insertion point
					if (active == NULL) {
						active = z;
					} else if (z->x < active->x) {
						// insert at front
						z->next = active;
						active = z;
					} else {
						// find thing to insert AFTER
						NSVGactiveEdge* p = active;
						while (p->next && p->next->x < z->x)
							p = p->next;
						// at this point, p->next->x is NOT < z->x
						z->next = p->next;
						p->next = z;
					}
				}
				e++;
			}

			// now process all active edges
			if (active != NULL)
				nsvg__fillActiveEdges(r->scanline, r->width, active, maxWeight, &xmin, &xmax, fillRule);
		}
		// Blit
		if (xmin < 0) xmin = 0;
		if (xmax > r->width-1) xmax = r->width-1;
		if (xmin <= xmax) {
			nsvg__scanlineSolid(&r->bitmap[y * r->stride] + xmin, xmax-xmin+1, &r->scanline[xmin], color);
		}
	}
}

int nsvgRasterize565(NSVGrasterizer* r,
					 NSVGimage* image, float tx, float ty, float scale,
					 unsigned short* dst, int w, int h, int stride)
{
	NSVGshape *shape = NULL;
	NSVGedge *e = NULL;
	int i;

	if (w > r->cscanline) return -1;

	r->bitmap = dst;
	r->width = w;
	r->height = h;
	r->stride = stride;
	r->overflow = 0;

	for (shape = image->shapes; shape != NULL; shape = shape->next) {
		if (!(shape->flags & NSVG_FLAGS_VISIBLE))
			continue;
		if ((shape->fillColor >> 24) == 0)
			continue;

		r->npool = 0;
		r->freelist = NULL;
		r->nedges = 0;

		nsvg__flattenShape(r, shape, scale);

		// Scale and translate edges
		for (i = 0; i < r->nedges; i++) {
			e = &r->edges[i];
			e->x0 = tx + e->x0;
			e->y0 = (ty + e->y0) * NSVG__SUBSAMPLES;
			e->x1 = tx + e->x1;
			e->y1 = (ty + e->y1) * NSVG__SUBSAMPLES;
		}

		if (r->nedges != 0)
			nsvg__sortEdges(r->edges, r->nedges);

		nsvg__rasterizeSortedEdges(r, shape->fillColor, shape->fillRule);

		if (r->nedges > r->peakEdges) r->peakEdges = r->nedges;
		if (r->npool > r->peakActive) r->peakActive = r->npool;
	}

	r->bitmap = NULL;
	r->width = 0;
	r->height = 0;
	r->stride = 0;
	return r->overflow ? -1 : 0;
}

#endif // NANOSVGRAST_IMPLEMENTATION

#endif // NANOSVGRAST_H
