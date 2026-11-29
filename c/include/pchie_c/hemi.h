/* Bolt PCHIE (C port) - the hemisphere interface, and the seam for weight edits.
 * Port of include/pchie/hemispheres/Hemisphere.h. The C++ abstract classes become
 * function-table structs (an "interface" is a const ops table plus a self pointer).
 *
 * A hemisphere is anything that can give a distribution over the legal moves of a world
 * state. The toy policy in Mjolnir, a dense transformer, a mixture-of-experts model or a
 * Mamba hybrid all fit: nothing here assumes one model's layer layout.
 *
 * Weight edits go through pchie_weight_overlay, keyed by the canonical (Hugging Face) tensor
 * names, so a converter or an editor never needs to know how a runtime lays a model out.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_HEMI_H
#define PCHIE_C_HEMI_H
#include "pchie_c/hemi_set.h"

typedef struct pchie_hemi_state {
    const int8_t *features; /* what a small policy sees */
    uint32_t n_features;
    uint32_t n_actions;
    uint32_t legal;   /* bit a set: move a is legal */
    const void *rich; /* what a large model reads (text, a captured trunk state, frames) */
} pchie_hemi_state;

/* IHemisphere */
typedef struct pchie_hemisphere_ops {
    /* probs[0..n_actions) = p * 65535 for the legal moves, 0 for the rest (see to_q16). */
    bool (*distribution)(void *self, const pchie_hemi_state *s, uint16_t probs[PCHIE_HEMI_MAX_ACTIONS], pchie_err *err);
    void (*fingerprint)(const void *self, uint8_t out[PCHIE_HEMI_FINGERPRINT]);
    const char *(*name)(const void *self);
    void (*destroy)(void *self); /* may be NULL */
} pchie_hemisphere_ops;
typedef struct pchie_hemisphere {
    const pchie_hemisphere_ops *ops;
    void *self;
} pchie_hemisphere;

/* IWeightOverlayTarget: a model whose linear weights can be pointed at other memory, by name. */
typedef struct pchie_weight_overlay_ops {
    /* rows = outputs, cols = inputs (row-major, inputs contiguous), as in safetensors. */
    bool (*shape)(const void *self, const char *name, uint64_t *rows, uint64_t *cols);
    /* True if a change to this tensor takes effect (a GPU copy made at load time would not). */
    bool (*editable)(const void *self, const char *name);
    /* Point the tensor at BF16 data (rows x cols). The caller keeps the data alive. */
    bool (*set_bf16)(void *self, const char *name, const uint16_t *data, pchie_err *err);
    /* Back to the weights the model was loaded with. */
    void (*restore_all)(void *self);
} pchie_weight_overlay_ops;
typedef struct pchie_weight_overlay {
    const pchie_weight_overlay_ops *ops;
    void *self;
} pchie_weight_overlay;

/* Gemma 4 (E4B) linear slots, in Gemma4Model::LinearSlot order. */
typedef enum pchie_gemma4_slot {
    PCHIE_G4_Q = 0, PCHIE_G4_K, PCHIE_G4_V, PCHIE_G4_O, PCHIE_G4_GATE, PCHIE_G4_UP, PCHIE_G4_DOWN, PCHIE_G4_INP_GATE,
    PCHIE_G4_PROJ
} pchie_gemma4_slot;
/* "model.language_model.layers.38.mlp.up_proj.weight" -> layer 38, slot Up. False if not a
 * linear weight (Gemma4OverlayTarget::parse_name). */
bool pchie_gemma4_parse_name(const char *name, size_t len, int *layer, int *slot);

/* float <-> bfloat16, round to nearest even (NaN kept quiet). */
uint16_t pchie_to_bf16(float f);
float pchie_from_bf16(uint16_t h);

#endif
