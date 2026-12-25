/* Bolt PCHIE (C port) - JD's interleaving vision: foveated, center-first image sampling.
 *
 * The raster order every vision system inherits (line by line, left to right, top to bottom)
 * is a printer's habit, not an eye's. Interleaving vision consumes an image the way JD
 * specified it (Dec 5, 2026): starting at the center pixel group, TWO interleaved spirals
 * wind outward. The left spiral reads every other pixel GROUP, leaving a group in between;
 * the right spiral reads exactly the groups the left one skipped. Together the two streams
 * cover the whole field exactly once; apart, each holds only its interleaved subset.
 *
 * Sampling is FOVEATED: the group size grows with the radius band from the center, so the
 * center is read densely and the periphery sparsely. The falloff is a parameter
 * (base_group + band * fovea_step is the size CEILING of a band). The field is tiled by a
 * center-out quadtree: blocks subdivide while they are coarser than the ceiling of the
 * band at their nearest point to the center, so no pixel is read more coarsely than its
 * own band allows; the ordered blocks are then dealt alternately to the two streams.
 * JD's second variant, the center-out SERPENTINE, sweeps
 * horizontal lines in alternating directions (left-to-right, then right-to-left) expanding
 * upward from the center row to the top, mirrored downward from the bottom center.
 *
 * What the literature informed (consulted Dec 5, 2026): paired interleaved spirals with
 * foveated density are also the mechanism of Double-Helix Vision (DH-V2, arXiv:2606.14773),
 * whose Alpha/Beta helices are phase-offset 180 degrees and whose radius follows a
 * power law r(theta) = R * (theta/theta_max)^gamma (gamma < 1 concentrates samples at
 * the center; DH-V2 defaults gamma = 0.55). Our discrete analog of that falloff is the
 * radius-band parameterization above: band_radius sets the radial scale and fovea_step
 * plays gamma's role, growing the group ceiling so per-band sample density falls off as
 * roughly 1 / group(band)^2. SpiralFovea (arXiv:2607.00780) likewise tokenizes with
 * multi-scale spiral rings; the fovi library's falloff functions informed the same
 * center-dense / periphery-sparse profile.
 *
 * JD's differentiators, which the literature does NOT have: (1) the anchor is the FIXED
 * image center, never content- or entropy-driven hotspots (SpiralFovea anchors on
 * hotspots; JD's design does not); (2) the two streams are not a compression format but
 * INDEPENDENT HEMISPHERE FEEDS inside a deterministic, hash-chained harness (PCHIE): the
 * left hemisphere is fed only the left stream, the right only the right; (3) the full
 * picture is reconstructible ONLY at the metacognate model that receives both
 * hemispheres' interpretations (see pchie_c/metacognate.h).
 *
 * Hard invariant (JD, Dec 5, 2026): the streams are independently feedable and neither one
 * reconstructs the picture. The full field exists only where the two streams are combined
 * (see pchie_c/metacognate.h, where each hemisphere is fed exactly one stream).
 *
 * Deterministic: identical params give byte-identical streams. No clocks, no randomness,
 * integer math only. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * Architecture by Jaydee Wetwork. */
#ifndef PCHIE_C_INTERLEAVE_VISION_H
#define PCHIE_C_INTERLEAVE_VISION_H
#define PCHIE_INTERLEAVE_VISION_MIN_CAP 64
#include "pchie_c/common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Which of the two interleaved streams a sample (or a feed) belongs to. */
enum
{
	PCHIE_IV_LEFT = 0,
	PCHIE_IV_RIGHT = 1
};

typedef enum
{
	PCHIE_IV_SPIRAL = 0,
	PCHIE_IV_SERPENTINE = 1
} pchie_iv_mode;

/* One sample: a square block of pixels read as a unit, one leaf of the foveation quadtree.
 * (x, y) is the block's anchor (its top-left pixel, always inside the image); the block
 * covers group x group pixels from the anchor, clipped at the image edges. group is a
 * power of two and never exceeds the foveation ceiling of the radius band at the block's
 * nearest point to the center (pchie_iv_group_for_band), so group grows with band.
 * band is the radius band of the block's ANCHOR pixel (pchie_iv_band_of(x, y)): it names
 * where the block sits, while its size ceiling was governed by the nearest point, which
 * can be one band inward for blocks that reach toward the center. pchie_iv_group_extent
 * is the one definition of a sample's footprint. */
typedef struct
{
	int32_t x, y;
	uint16_t group;
	uint16_t band;
} pchie_iv_sample;

/* An ordered sample stream: one spiral's (or one serpentine parity's) reading of the field. */
typedef struct
{
	pchie_iv_sample *items;
	size_t n, cap;
	int side; /* PCHIE_IV_LEFT or PCHIE_IV_RIGHT */
} pchie_iv_stream;

typedef struct
{
	int width, height;	/* image size in pixels, both >= 1 */
	pchie_iv_mode mode; /* spiral or center-out serpentine */
	int base_group;		/* group size (pixels) in band 0, >= 1 */
	int fovea_step;		/* group growth per band, >= 0 (0 = uniform density) */
	int band_radius;	/* Chebyshev radius in pixels per band, >= 1 */
} pchie_iv_params;

/* Sensible defaults: spiral, 1-pixel groups at the center, +1 pixel per band, 8 px bands. */
void pchie_iv_params_defaults(pchie_iv_params *p, int width, int height);

void pchie_iv_stream_init(pchie_iv_stream *s, int side);
void pchie_iv_stream_free(pchie_iv_stream *s);

/* Generate both streams for an image. On success left and right together cover every pixel
 * of the image exactly once (each pixel belongs to exactly one sample's group), each stream
 * is center-first, and the two streams are disjoint proper subsets of the field.
 * False (and *err set, when err is not NULL) on bad params or OOM; streams stay valid. */
bool pchie_iv_generate(const pchie_iv_params *p, pchie_iv_stream *left, pchie_iv_stream *right, pchie_err *err);

/* The foveation ceiling for a band under these params (base_group + band * fovea_step):
 * the largest group size any block whose nearest point lies in that band may take. */
int pchie_iv_group_for_band(const pchie_iv_params *p, int band);
/* The radius band of a pixel: Chebyshev distance from the image center / band_radius. */
int pchie_iv_band_of(const pchie_iv_params *p, int x, int y);
/* A sample's footprint: the half-open rectangle [x0, x1) x [y0, y1) the group covers.
 * Depends only on the image size and the sample itself, so any holder of a sample (the
 * generator, a test, the metacognate) reconstructs the same footprint. */
void pchie_iv_group_extent(const pchie_iv_params *p, const pchie_iv_sample *s, int *x0, int *y0, int *x1, int *y1);

/* SHA-256 over the stream's canonical bytes (side, then per sample x/y/group/band as
 * fixed-width big-endian): the stream's identity for journals and determinism checks. */
void pchie_iv_stream_digest(const pchie_iv_stream *s, uint8_t out[32]);

#endif
