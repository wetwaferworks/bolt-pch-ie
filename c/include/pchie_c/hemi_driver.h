/* Bolt PCHIE (C port) - the hemispheres driver: the classroom and the hemisphere swap on a
 * real model, with PCHIE as the world and the answer key and Mjolnir as the pilot.
 * Port of tools/pchie_hemispheres.cpp; the model runtime is behind pchie_hemi_backend so the
 * same driver runs Bolt E4B (Gemma 4) or a small synthetic CPU model used by the tests.
 *
 *   probe --gguf FILE --ternary DIR [--tail-from 38] [--threads 8]
 *   run   --gguf FILE --ternary DIR --data DIR --mjolnir MJ_HEMI_EXE
 *         [--tail-from 38] [--train-mazes 6] [--holdout-mazes 10] [--size 7] [--seed 1]
 *         [--classroom-rounds 2] [--swap-rounds 2] [--threads 8] [--chunk 8] [--step-cap 3] [--save-model]
 *
 * The two hemispheres are the same network at two precisions in its last layers
 * (tail-from .. n_layer-1): the left runs the ternary weights the converter made, the right
 * runs the Q4_K weights of the GGUF. Every model the pipeline can make lies on the line
 * W(t) = (1 - t) * ternary + t * Q4, t = i / 8. Mjolnir is never told a score: for every
 * decision it gets sealed MJHEMI2 lesson and holdout sets and works the scores out itself.
 * It is started as a program with an argument list, never through a shell.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_HEMI_DRIVER_H
#define PCHIE_C_HEMI_DRIVER_H
#include "pchie_c/hemi.h"
#include "pchie_c/hemi_world.h"

#define PCHIE_HEMI_GRID 8 /* t = i / 8, i = 0 (ternary) .. 8 (Q4) */

typedef struct pchie_hemi_options {
    const char *cmd, *gguf, *ternary, *data, *mjolnir; /* "" when not given */
    int tail_from, train_mazes, holdout_mazes, size, classroom_rounds, swap_rounds;
    int threads, chunk, step_cap;
    uint64_t seed;
    bool save_model;
} pchie_hemi_options;

void pchie_hemi_options_default(pchie_hemi_options *o);

/* The model runtime. A captured trunk state is opaque to the driver. */
typedef struct pchie_hemi_backend_ops {
    /* Load the model named by o->gguf (Gemma4Model::load). */
    bool (*load)(void *self, const pchie_hemi_options *o, pchie_err *err);
    int (*n_layer)(const void *self);
    int (*n_layer_kv)(const void *self);
    /* Caches, thread pool and the GPU trunk up to (at most) tail_from (CudaBackend::init). */
    bool (*attach)(void *self, int tail_from, pchie_err *err);
    /* Tokenize the six move names and run the instruction prefix; tokens += prefix tokens.
     * The driver times this call as trunk work, as the C++ tool timed its prefix loop. */
    bool (*prefix)(void *self, double *tokens, pchie_err *err);
    int (*gpu_layers)(const void *self);
    uint64_t (*gguf_directory_digest)(const void *self);
    pchie_weight_overlay (*overlay)(void *self);
    /* Run the trunk over one state's text; capture the residual entering tail_from at the last
     * token, and the full forward pass's six move logits. tokens += tokens run. */
    void *(*trunk)(void *self, const pchie_maze *g, double *tokens);
    /* The tail and the six head rows for the weights in place now. */
    void (*tail_logits)(void *self, const void *cap, float out[PCHIE_GRID_ACTIONS]);
    const float *(*full_logits)(const void *cap);
    void (*release)(void *self, void *cap);
    void (*destroy)(void *self);
} pchie_hemi_backend_ops;

typedef struct pchie_hemi_backend {
    const pchie_hemi_backend_ops *ops;
    void *self;
    const char *tool_name; /* the name printed in messages, "pchie_hemispheres" */
} pchie_hemi_backend;

/* main() of the tool with the given backend (argv[0] is the program name). */
int pchie_hemispheres_main(int argc, char **argv, pchie_hemi_backend *b);

#endif
