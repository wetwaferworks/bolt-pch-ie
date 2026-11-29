/* Bolt PCHIE (C port) - BF16 and canonical tensor names. Port of src/hemispheres/Hemisphere.cpp
 * (the Gemma4OverlayTarget class itself lives with the Gemma 4 runtime, see gemma4_overlay.c).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/hemi.h"
#include <string.h>

uint16_t pchie_to_bf16(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    if ((u & 0x7F800000u) == 0x7F800000u && (u & 0x007FFFFFu)) return (uint16_t)((u >> 16) | 0x0040u);
    const uint32_t round = 0x7FFFu + ((u >> 16) & 1u);
    return (uint16_t)((u + round) >> 16);
}

float pchie_from_bf16(uint16_t h) {
    const uint32_t u = (uint32_t)h << 16;
    float f;
    memcpy(&f, &u, 4);
    return f;
}

bool pchie_gemma4_parse_name(const char *name, size_t len, int *layer, int *slot) {
    static const char prefix[] = "model.language_model.layers.";
    static const struct { const char *tail; int slot; } tails[] = {
        {".self_attn.q_proj.weight", PCHIE_G4_Q},     {".self_attn.k_proj.weight", PCHIE_G4_K},
        {".self_attn.v_proj.weight", PCHIE_G4_V},     {".self_attn.o_proj.weight", PCHIE_G4_O},
        {".mlp.gate_proj.weight", PCHIE_G4_GATE},     {".mlp.up_proj.weight", PCHIE_G4_UP},
        {".mlp.down_proj.weight", PCHIE_G4_DOWN},     {".per_layer_input_gate.weight", PCHIE_G4_INP_GATE},
        {".per_layer_projection.weight", PCHIE_G4_PROJ},
    };
    const size_t pl = sizeof prefix - 1;
    if (len <= pl || memcmp(name, prefix, pl) != 0) return false;
    size_t i = pl;
    int n = 0, digits = 0;
    while (i < len && name[i] >= '0' && name[i] <= '9' && digits < 4) { n = n * 10 + (name[i] - '0'); ++i; ++digits; }
    if (digits == 0 || (digits > 1 && name[pl] == '0')) return false;
    const char *tail = name + i;
    const size_t tl = len - i;
    for (size_t k = 0; k < sizeof tails / sizeof tails[0]; ++k)
        if (tl == strlen(tails[k].tail) && memcmp(tail, tails[k].tail, tl) == 0) { *layer = n; *slot = tails[k].slot; return true; }
    return false;
}
