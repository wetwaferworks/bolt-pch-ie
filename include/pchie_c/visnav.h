/* Bolt PCHIE (C port) - visnav pure regions: stored-deflate PNG, pixel encoder, action words,
 * and the vision-only decide gate. Port of the VISNAV_PURE blocks in vision/pchie_lk_visnav.cpp
 * (7227c05), as compiled by vision/visnav_pure_test.cpp. No model, no game, no threads, no mutex.
 * The LithoKraft driver (pchie_lk_visnav) stays WIN32/game-only, like pchie_lk_pilot.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_VISNAV_H
#define PCHIE_C_VISNAV_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_VISNAV_MAX_PROTO 64
#define PCHIE_VISNAV_PHRASE 192
#define PCHIE_VISNAV_TEXT 2048
#define PCHIE_VISNAV_PCT 512
#define PCHIE_VISNAV_RECENT 128
#define PCHIE_VISNAV_ASCII 1024
#define PCHIE_VISNAV_SHUT_CAP 256

/* Encoder policy values (F-008): the reference frame the band geometry is written
 * against, the shipped encoder defaults, and the classification thresholds. The
 * prototype RGB table in visnav.c is data and stays bare. */
#define PCHIE_VISNAV_REF_W 320.0
#define PCHIE_VISNAV_REF_H 180.0
#define PCHIE_VISNAV_REF_CX 160
#define PCHIE_VISNAV_BAND1_TOP 99
#define PCHIE_VISNAV_BAND2_TOP 67
#define PCHIE_VISNAV_BAND3_TOP 43
#define PCHIE_VISNAV_BAND4_TOP 30
#define PCHIE_VISNAV_BAND1_BOT 127
#define PCHIE_VISNAV_BAND2_BOT 99
#define PCHIE_VISNAV_BAND3_BOT 67
#define PCHIE_VISNAV_BAND4_BOT 43
#define PCHIE_VISNAV_STRIP_HALF_DEFAULT 18
#define PCHIE_VISNAV_PIT_PCT_DEFAULT 25
#define PCHIE_VISNAV_LAMP_PCT_DEFAULT 20
#define PCHIE_VISNAV_GLASS_PCT_DEFAULT 30
#define PCHIE_VISNAV_GLASS_FEET_LAMP_PCT 3
#define PCHIE_VISNAV_GLASS_FEET_GLASS_PCT 12
#define PCHIE_VISNAV_GLASS_FEET_FLOOR_MAX_PCT 70
#define PCHIE_VISNAV_KEY_BAND_GLASS_MAX_PCT 10

typedef struct
{
	int r, g, b;
	char c;
} pchie_visnav_proto;
typedef struct
{
	pchie_visnav_proto protos[PCHIE_VISNAV_MAX_PROTO];
	int n_protos;
	int band_top[5];
	int band_bot[5];
	int strip_half, pit_pct, lamp_pct, glass_pct, lamp_beats_glass;
} pchie_visnav_enc;
void pchie_visnav_enc_defaults(pchie_visnav_enc *c);
bool pchie_visnav_enc_load(pchie_visnav_enc *c, const char *path, char *err, size_t err_cap);

bool pchie_visnav_b64decode(const char *in, size_t n, uint8_t **out, size_t *on);
uint32_t pchie_visnav_be32(const uint8_t *p);
bool pchie_visnav_png_decode(
	const uint8_t *png, size_t n, int *w, int *h, uint8_t **rgb, size_t *rgb_n, char *err, size_t err_cap);

enum
{
	PCHIE_VISNAV_FLOOR = 0,
	PCHIE_VISNAV_WALL,
	PCHIE_VISNAV_PIT,
	PCHIE_VISNAV_KEY,
	PCHIE_VISNAV_DOOR,
	PCHIE_VISNAV_EXIT,
	PCHIE_VISNAV_LAMP,
	PCHIE_VISNAV_UNKNOWN
};
extern const char *const pchie_visnav_seen_word[8];
typedef struct
{
	int cells[4];
	int n;
	bool open_beyond;
	char band_cls[4];
	char band_pct[PCHIE_VISNAV_PCT];
	int bpct[4][6];
} pchie_visnav_dir_view;
void pchie_visnav_dir_view_init(pchie_visnav_dir_view *v);
char pchie_visnav_px_class(const pchie_visnav_enc *c, int r, int g, int b);
void pchie_visnav_encode_dir(const pchie_visnav_enc *c, int w, int h, const uint8_t *rgb, pchie_visnav_dir_view *v);
void pchie_visnav_dir_phrase(const pchie_visnav_dir_view *v, char *out, size_t cap);

extern const char *const pchie_visnav_rel[4];
enum
{
	PCHIE_VISNAV_FWD = 0,
	PCHIE_VISNAV_RIGHT,
	PCHIE_VISNAV_BACK,
	PCHIE_VISNAV_LEFT,
	PCHIE_VISNAV_TAKE,
	PCHIE_VISNAV_OPEN,
	PCHIE_VISNAV_N_ACT
};
extern const char *const pchie_visnav_act_word[PCHIE_VISNAV_N_ACT];

typedef struct
{
	char phrase[4][PCHIE_VISNAV_PHRASE];
	int cell1[4];
	int nvis[4];
	bool shut[4];
	int occ[4];
	int occ_at[4];
	int reach;
	int occ_world[4];
	bool key_clean[4];
	bool reach_miss[4];
	bool carrying;
	char recent[PCHIE_VISNAV_RECENT];
	char ascii[PCHIE_VISNAV_ASCII];
} pchie_visnav_in;
typedef struct
{
	char obs[PCHIE_VISNAV_TEXT], blank[PCHIE_VISNAV_TEXT], leaf_log[PCHIE_VISNAV_TEXT];
	float P[PCHIE_VISNAV_N_ACT], PB[PCHIE_VISNAV_N_ACT];
	bool allowed[PCHIE_VISNAV_N_ACT];
	int take_w, open_w, take_r, open_r, n_allowed, raw_top, pol_top, blank_top, choice;
	size_t ntok;
	double secs;
} pchie_visnav_out;
void pchie_visnav_in_init(pchie_visnav_in *in);
void pchie_visnav_out_init(pchie_visnav_out *o);
void pchie_visnav_mem_word(int n, char *out, size_t cap);
void pchie_visnav_dir_tag(const pchie_visnav_in *in, int r, char *out, size_t cap);
void pchie_visnav_first_occluder(const pchie_visnav_dir_view *v, int *kind, int *at);
bool pchie_visnav_glass_at_feet(const pchie_visnav_dir_view *v);
int pchie_visnav_occluder_world(const pchie_visnav_dir_view *v, int kind, int at);
bool pchie_visnav_key_bands_clean(const pchie_visnav_dir_view *v, int at);
void pchie_visnav_build_obs(const pchie_visnav_in *in, pchie_visnav_out *o);
void pchie_visnav_gate(const pchie_visnav_in *in, pchie_visnav_out *o);
void pchie_visnav_reach_fields(const pchie_visnav_dir_view *v, pchie_visnav_in *in, int r);

typedef struct
{
	int x[PCHIE_VISNAV_SHUT_CAP], y[PCHIE_VISNAV_SHUT_CAP], d[PCHIE_VISNAV_SHUT_CAP];
	int n;
} pchie_visnav_shut;
void pchie_visnav_shut_init(pchie_visnav_shut *m);
void pchie_visnav_shut_mark(pchie_visnav_shut *m, int x, int y, int d);
void pchie_visnav_shut_clear(pchie_visnav_shut *m, int x, int y, int d);
bool pchie_visnav_shut_is(const pchie_visnav_shut *m, int x, int y, int d);

#endif
