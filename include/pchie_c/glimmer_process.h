/* Bolt PCHIE (C port) - a hemisphere interpreter backed by NTSE's Glimmer engine.
 *
 * This is the first real weights adapter behind the metacognate seam
 * (pchie_c/metacognate.h). It does not link NTSE code into PCHIE. It runs NTSE's own
 * engine binary (nq2_glimmer_infer, by Elfie) as a child process, once per
 * interpretation, against a NanoTensor .nq2 pack plus the bf16 checkpoint folder the
 * engine reads its norms and tokenizer from.
 *
 * What it takes: a MEMORY pillar sample, the bytes the metacognate hands over through
 * pchie_metacognate_system_sample_pillar. Entries whose value starts with "being: " are
 * the being's own earlier turns, and so are entries carrying the historical tag "pet: "
 * (sealed before the Dec 11, 2026 ratification; sealed records are never rewritten, so
 * both tags classify as own turns — pchie_glimmer_entry_is_own below). Every other entry
 * is something the being was told. The last few
 * entries become one short chat (Glimmer's own chat format, see glimmer_process.c) and
 * the engine's greedy reply is the reading.
 *
 * Contract duties:
 *   - swap and load_pack reset the context. By default each interpretation is a fresh
 *     engine process. With resident on, one engine process serves every interpretation
 *     of a bound pack and keeps the last chat's keys and values; a reply still depends
 *     only on the prompt it is given (the cache skips only positions whose token ids
 *     match exactly, and the result is the same bits), and load_pack of another pack
 *     stops that process, so nothing of one pack's context reaches another (the P5 duty).
 *   - Untrusted text cannot become control tokens: any special token id (200000 and up)
 *     that the tokenizer produces from pillar text is refused, and the interpretation
 *     fails instead of running.
 *   - Greedy decoding only, so the same pack, prompt and thread count give the same reply.
 *   - U8 packs only (JD, Dec 6, 2026): load_pack reads the pack header and refuses any
 *     other width, so no U4 or U6 pack can be bound to a hemisphere or the seat.
 *
 * What it does not do (yet): interpret vision or text feeds (interpret refuses with a
 * plain message), and it derives no emotion from the reply (has_emotion stays false).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_GLIMMER_PROCESS_H
#define PCHIE_C_GLIMMER_PROCESS_H
#include "pchie_c/common.h"
#include "pchie_c/metacognate.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_GLIMMER_PATH_CAP 1024

typedef struct {
    char engine[PCHIE_GLIMMER_PATH_CAP]; /* path to nq2_glimmer_infer(.exe) */
    char ckpt[PCHIE_GLIMMER_PATH_CAP];   /* bf16 checkpoint folder (norms, tokenizer, config) */
    char pack[PCHIE_GLIMMER_PATH_CAP];   /* the bound .nq2 pack; empty until load_pack */
    char persona[512];                   /* the system line the pet speaks under */
    char label[64];                      /* interpreter name, e.g. "glimmer-u8-left" */
    int threads;                         /* engine worker threads */
    int max_new;                         /* reply length cap in tokens */
    int history;                         /* how many trailing memory entries form the chat */
    /* observable state, for the transcript and tests */
    uint64_t resets;       /* context resets (swap + load_pack) */
    uint64_t runs;         /* engine generations completed */
    double last_seconds;   /* wall time of the last generation, seconds */
    int last_kv_reused;    /* prompt positions the engine reused from its saved KV last run (-1 if not reported) */
    double last_prefill;   /* the engine's own prefill time for the last run, seconds (0 if not reported) */
    int last_prompt_tokens;
    char last_stop[32];    /* "eot", "eom", "cap" or "" */
    pchie_buf last_raw;    /* the engine's full stdout for the last generation */
    /* Speed-ups (Dec 6, 2026). After init every one is off or left to the engine, so an
     * older engine binary sees exactly the arguments it always did. */
    int prompt_room;                     /* longest prompt in tokens: 78 for nq2_glimmer_infer's fixed 80 positions */
    char mirror[PCHIE_GLIMMER_PATH_CAP]; /* a byte-identical copy of the pack on a second drive (engine --mirror) */
    char kv[PCHIE_GLIMMER_PATH_CAP];     /* the engine's KV file (--kv); "" = none */
    bool resident;                       /* one engine process per bound pack (see the contract above) */
    int gpu;                             /* -1 = the engine's default, 0 = --no-gpu */
    int spec;                            /* -1 = the engine's default, 0 = --no-spec, K = --spec K */
    void *twin;                          /* another adapter on the same pack: an identical prompt takes its reading */
    bool last_reused;                    /* the last reading came from the twin, not from an engine run */
    uint64_t reused;                     /* readings taken from the twin */
    pchie_buf last_ids, last_reply;      /* the last prompt (token ids) and its reply, for a twin */
    double start_seconds;                /* the resident engine's start-up time */
    uint64_t starts;                     /* resident engine start-ups */
    pchie_buf start_raw;                 /* what it printed while starting */
    void *child_proc, *child_in, *child_out;
    bool child_up;
    /* Streaming: with on_piece set, a resident engine runs with --stream and each kept
     * token's text is handed to on_piece as it arrives. The "@@tok" lines are not kept
     * in last_raw, so the reading and the journal are the same with or without it. */
    void (*on_piece)(void *ctx, const char *text);
    void *on_piece_ctx;
} pchie_glimmer_process;

/* Set up the adapter. No pack is bound yet: bind one with
 * pchie_metacognate_system_switch_hemisphere_pack (which journals the direction and then
 * calls load_pack). threads <= 0 means 4; max_new <= 0 means 16; history <= 0 means 4. */
bool pchie_glimmer_process_init(pchie_glimmer_process *g, const char *engine, const char *ckpt, const char *persona,
                                const char *label, int threads, int max_new, int history, pchie_err *err);
/* The interpreter handle for pchie_metacognate_system_init. The system does not own g
 * (destroy only frees the adapter's buffers, never g itself). */
pchie_rec_interpreter pchie_glimmer_process_interpreter(pchie_glimmer_process *g);
void pchie_glimmer_process_free(pchie_glimmer_process *g);
/* The engine command line the adapter would run (argv[0] is the engine; no mode or prompt
 * arguments). bufs holds the number strings. Returns the count (at most 16). For tests and logs. */
/* Prompt positions the engine reports reusing from its saved KV ("kv: reused N of M"), or -1. */
int pchie_glimmer_kv_reused(const char *engine_output);
/* The own-turn classification of one MEMORY entry, under the speaker tag ratified in
 * pchie_c/pet_session.h (Dec 11, 2026): true when the entry starts with the canonical
 * tag "being: " or the historical tag "pet: " (sealed before the ratification, never
 * rewritten), with *body set just past the tag; false otherwise, *body untouched. */
bool pchie_glimmer_entry_is_own(const char *entry, const char **body);
int pchie_glimmer_process_argv(const pchie_glimmer_process *g, const char **argv, char bufs[3][16]);

/* Run a program with an argument vector (no shell), capture its stdout into out, and
 * return its exit code (or -1 if it could not be started). The child runs at below
 * normal priority on Windows and nice 10 elsewhere. Exposed for the pet tool and tests. */
int pchie_run_capture(const char *const *argv, pchie_buf *out, pchie_err *err);
#endif