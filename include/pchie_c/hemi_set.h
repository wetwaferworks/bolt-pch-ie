/* Bolt PCHIE (C port) - the left and right hemispheres: verdicts and MJHEMI2 sample sets.
 * Port of include/pchie/hemispheres/SampleSet.h. The same rules and the same bytes as
 * Mjolnir's mj_hemi (include/mjolnir/mj_hemi.h; the format is in Mjolnir's docs/FORMATS.md).
 * PCHIE writes the sets while a real model plays a world; Mjolnir reads them, decides what is
 * kept and journals it. Integer verdicts, so both sides agree to the bit. Every parse is
 * bounds-checked. The idea is Jaydee Wetwork's. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_HEMI_SET_H
#define PCHIE_C_HEMI_SET_H
#include "pchie_c/common.h"

#define PCHIE_HEMI_MAX_ACTIONS 16u
#define PCHIE_HEMI_MAX_FEATURES 64u
#define PCHIE_HEMI_MAX_RECORDS (1u << 20)
#define PCHIE_HEMI_HEADER_BYTES 128u
#define PCHIE_HEMI_TRAILER_BYTES 32u /* SHA-256 of everything before it */
#define PCHIE_HEMI_RECORD_FIXED 14u
#define PCHIE_HEMI_PROB_ONE 65535u   /* probabilities are stored as p * 65535 */
#define PCHIE_HEMI_FINGERPRINT 32u   /* the SHA-256 of a model (or of its working copy) */
#define PCHIE_HEMI_UNSURE_BP 1000u   /* below this margin a disagreement is "unsure" */

typedef enum pchie_hemi_side { PCHIE_SIDE_LEFT = 0, PCHIE_SIDE_RIGHT = 1 } pchie_hemi_side;
typedef enum pchie_hemi_world_id { PCHIE_WORLD_TOY_MAZE = 1, PCHIE_WORLD_GRID_MAZE = 2, PCHIE_WORLD_CIRCUIT = 3 } pchie_hemi_world_id;
typedef enum pchie_hemi_reason {
    PCHIE_REASON_AGREE = 1,
    PCHIE_REASON_PREFER_OTHER = 2,
    PCHIE_REASON_UNSURE = 3,
    PCHIE_REASON_ILLEGAL = 4
} pchie_hemi_reason;
typedef enum pchie_hemi_grade { PCHIE_GRADE_CLEARED = 1, PCHIE_GRADE_NOT_YET = 2, PCHIE_GRADE_UNGRADED = 3 } pchie_hemi_grade;
/* A lesson is learned from; a holdout set is only scored, on states never in a lesson. */
typedef enum pchie_hemi_purpose { PCHIE_PURPOSE_LESSON = 1, PCHIE_PURPOSE_HOLDOUT = 2 } pchie_hemi_purpose;

typedef struct pchie_hemi_verdict {
    uint8_t choice;         /* the watcher's own move */
    uint8_t reason;         /* pchie_hemi_reason */
    int16_t score_bp;       /* p(actor's move) - p(best other move) */
    uint16_t confidence_bp; /* p(top) - p(second) */
} pchie_hemi_verdict;

typedef struct pchie_hemi_header {
    uint32_t round;
    uint8_t pass;        /* 1 or 2 (the classroom's lesson is pass 1) */
    uint8_t actor_side;  /* pchie_hemi_side */
    uint8_t world;       /* pchie_hemi_world_id */
    uint8_t n_features;  /* 1..64 */
    uint8_t n_actions;   /* 2..16 */
    uint8_t purpose;     /* pchie_hemi_purpose */
    uint64_t seed;
    uint8_t actor[PCHIE_HEMI_FINGERPRINT], observer[PCHIE_HEMI_FINGERPRINT];
} pchie_hemi_header;

typedef struct pchie_hemi_record {
    uint32_t episode;
    uint16_t step;
    uint8_t actor_move;
    uint8_t grade; /* pchie_hemi_grade */
    pchie_hemi_verdict verdict;
    int8_t features[PCHIE_HEMI_MAX_FEATURES];
    uint16_t actor_probs[PCHIE_HEMI_MAX_ACTIONS], watcher_probs[PCHIE_HEMI_MAX_ACTIONS];
} pchie_hemi_record;

typedef struct pchie_hemi_tally {
    uint32_t steps, cleared, not_yet;
    uint32_t agree_right, agree_wrong, object_right, object_wrong, unsure;
} pchie_hemi_tally;
uint32_t pchie_hemi_tally_judged(const pchie_hemi_tally *t);
uint32_t pchie_hemi_tally_judged_right(const pchie_hemi_tally *t);
/* judgments the answer key confirms, basis points (Mjolnir's mj_classroom_judge_bp) */
uint32_t pchie_hemi_tally_judge_bp(const pchie_hemi_tally *t);

/* C++ Header{} defaults: pass 1, Left, GridMaze, Lesson, everything else 0. */
void pchie_hemi_header_default(pchie_hemi_header *h);
/* C++ Record{} defaults: grade Ungraded, verdict reason Agree, everything else 0. */
void pchie_hemi_record_default(pchie_hemi_record *r);

/* The legal move with the highest probability (ties to the lower move); MAX_ACTIONS if none. */
uint32_t pchie_hemi_pick(const uint16_t *probs, uint32_t n_actions, uint32_t legal);
/* The watcher's verdict on the actor's move (Mjolnir's mj_hemi_judge, bit for bit). */
pchie_hemi_verdict pchie_hemi_judge(const uint16_t *watcher_probs, uint32_t n_actions, uint32_t legal, uint32_t actor_move);
/* Softmax over the legal moves, stored as p * 65535; the rounding remainder goes to the most
 * likely move so the legal entries sum to exactly 65535. Illegal moves get 0. Refuses (false)
 * if nothing is legal or a legal logit is not finite. out has MAX_ACTIONS entries. */
bool pchie_hemi_to_q16(const float *logits, uint32_t n_actions, uint32_t legal, uint16_t *out);

typedef struct pchie_hemi_set {
    pchie_hemi_header h;
    pchie_hemi_record *r;
    size_t n, cap;
} pchie_hemi_set;

void pchie_hemi_set_init(pchie_hemi_set *s, const pchie_hemi_header *h); /* h NULL: defaults */
void pchie_hemi_set_free(pchie_hemi_set *s);
bool pchie_hemi_set_copy(pchie_hemi_set *dst, const pchie_hemi_set *src);
/* Checks the record against the header and the order (episode, step strictly increasing). */
bool pchie_hemi_set_add(pchie_hemi_set *s, const pchie_hemi_record *r, pchie_err *err);
pchie_hemi_tally pchie_hemi_set_tally(const pchie_hemi_set *s);
/* MJHEMI2 bytes, sealed with SHA-256 (out is replaced). */
bool pchie_hemi_set_encode(const pchie_hemi_set *s, pchie_buf *out);
/* Refuses anything Mjolnir's reader refuses. out is reset first (and left empty on failure). */
bool pchie_hemi_set_parse(const uint8_t *data, size_t len, pchie_hemi_set *out, pchie_err *err);
/* Write to path (a new file next to it, then renamed over it); sha gets the file's SHA-256. */
bool pchie_hemi_set_save(const pchie_hemi_set *s, const char *path, uint8_t sha[32], pchie_err *err);
bool pchie_hemi_header_ok(const pchie_hemi_header *h);
bool pchie_hemi_record_ok(const pchie_hemi_header *h, const pchie_hemi_record *r);

#endif
