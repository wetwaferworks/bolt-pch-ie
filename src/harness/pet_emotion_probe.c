/* Bolt PCHIE (C port) - see pchie_c/pet_emotion_probe.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/pet_emotion_probe.h"
#include <math.h>
#include <string.h>

bool pchie_pet_emotion_probe(const double logprob[PCHIE_EMOTION_COUNT],
                             const uint32_t token_id[PCHIE_EMOTION_COUNT], pchie_pet_emotion_probe_result *out) {
    if (!logprob || !token_id || !out) return false;
    /* Validate first, so a refused read leaves *out untouched. */
    for (size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c)
        if (isnan(logprob[c]) || logprob[c] > 0.0) return false;
    memset(out, 0, sizeof *out);
    out->top = -1;
    double max_lp = 0.0;
    for (size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c) {
        out->absolute_probability[c] = exp(logprob[c]); /* exp(-INFINITY) is 0 */
        out->absolute_byte[c] = (uint8_t)lround(255.0 * out->absolute_probability[c]);
        if (logprob[c] > -INFINITY && (out->top < 0 || logprob[c] > max_lp)) {
            max_lp = logprob[c];
            out->top = (int)c;
        }
    }
    /* Coverage: the distinct candidate tokens' mass, summed in category order; a token
     * shared by colliding categories (proposal 4.1) is counted at its first category. */
    double coverage = 0.0;
    for (size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c) {
        bool seen = false;
        for (size_t k = 0; k < c; ++k)
            if (token_id[k] == token_id[c]) {
                seen = true;
                break;
            }
        if (!seen) coverage += out->absolute_probability[c];
    }
    out->coverage = coverage;
    out->determined = out->top >= 0 && coverage >= PCHIE_PET_EMOTION_PROBE_MIN_COVERAGE &&
                      out->absolute_probability[out->top] >= PCHIE_PET_EMOTION_PROBE_MIN_TOP;
    if (out->determined)
        for (size_t c = 0; c < PCHIE_EMOTION_COUNT; ++c)
            out->relative_affinity[c] = (uint8_t)lround(255.0 * exp(logprob[c] - max_lp));
    return true;
}
