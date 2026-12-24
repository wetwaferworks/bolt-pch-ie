/* Bolt PCHIE (C port) - Nemo View ASCII observations: the vision.capture_ascii result checked and turned into
 * prompt text. Port of research/AsciiObservation (7227c05). The capture is untrusted input: accepted only when its
 * shape is right, its glyph rows carry no digits and its SHA-256 matches the canonical record recomputed here.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_ASCII_OBS_H
#define PCHIE_C_ASCII_OBS_H
#include "pchie_c/common.h"
#include "pchie_c/harness.h"
#include "pchie_c/minijson.h"

typedef struct
{
	pchie_buf format, view, ramp, palette, lut_sha, glyph, fg, depth, cls, sha256;
	int cols, rows;
	bool rle;
	double cam_yaw, cam_pitch;
} pchie_ascii_capture;
typedef struct
{
	pchie_buf view, glyph, fg, depth, cls, sha256;
	int cols, rows;
	double cam_yaw, cam_pitch;
} pchie_ascii_view;
void pchie_ascii_capture_init(pchie_ascii_capture *c);
void pchie_ascii_capture_free(pchie_ascii_capture *c);
bool pchie_ascii_capture_copy(pchie_ascii_capture *dst, const pchie_ascii_capture *src); /* dst init'd */
void pchie_ascii_view_init(pchie_ascii_view *v);
void pchie_ascii_view_free(pchie_ascii_view *v);
/* err: static text. */
bool pchie_capture_from_json(const mj_value *p, pchie_ascii_capture *out, pchie_buf *err);
bool pchie_rle_encode(const char *text, size_t n, pchie_buf *out); /* appends */
bool pchie_rle_decode(const char *rle, size_t n, pchie_buf *out);  /* resets out */
bool pchie_ascii_canonical_record(int cols,
								  int rows,
								  const pchie_buf *view,
								  const pchie_buf *lut16,
								  const pchie_buf *glyph,
								  const pchie_buf *fg,
								  const pchie_buf *depth,
								  const pchie_buf *cls,
								  pchie_buf *out);
bool pchie_verify_capture(const pchie_ascii_capture *c, pchie_ascii_view *out, pchie_buf *err);
bool pchie_fit_glyph(const pchie_ascii_view *v, int cols, int rows, pchie_buf *out, pchie_buf *err);
typedef struct
{
	const char *slot;
	int rel, cols;
	bool fovea;
	int fit_cols, fit_rows;
} pchie_ascii_request;
size_t pchie_ascii_requests(uint32_t ctx, pchie_ascii_request out[3]);
const char *pchie_ascii_legend(void);
bool pchie_observation_text(
	const char *label, const char *glyph_rows, size_t glyph_len, int cols, int rows, pchie_buf *out);
bool pchie_log_view(pchie_side_log *log, const char *tag, const char *slot, const pchie_ascii_view *v, pchie_buf *err);
#endif
