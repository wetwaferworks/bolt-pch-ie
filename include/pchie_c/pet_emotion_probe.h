/* Bolt PCHIE (C port) - the emotion probe derivation: from one next-token distribution
 * to the measurements docs/EMOTION-FROM-OUTPUT-PROPOSAL.md (sections 3.4 to 3.6) defines.
 *
 * The proposal's original scale, v(c) = round(255 * exp(lp(c) - max lp)), always reads
 * 255 for the strongest category, even when the model gives every emotion word almost
 * no probability. Gizmo's review (Dec 9, 2026) approved the probe for controlled
 * experimentation only with that fixed: keep THREE measurements separate, and keep an
 * UNDETERMINED state for thin evidence. This file is that derivation, and nothing else:
 * a pure function of the 34 log-probabilities and the 34 candidate token ids. It runs no
 * engine and seals nothing; the adapter (proposal section 5.2) supplies the inputs from
 * a real distribution and journals the outputs.
 *
 *   relative affinity    round(255 * exp(lp(c) - max lp)): strength against the other
 *                        categories only. All zero when the probe is undetermined, so
 *                        the misleading 255 can never appear on thin evidence.
 *   absolute probability exp(lp(c)), and its byte round(255 * p(c)): what the model
 *                        actually assigned to the candidate, on an absolute scale.
 *   probe coverage       the probability mass on the DISTINCT candidate token ids
 *                        (first-token collisions share one token; its mass counts once).
 *
 * UNDETERMINED when the candidate tokens together carry less than
 * PCHIE_PET_EMOTION_PROBE_MIN_COVERAGE of the distribution, or the strongest candidate
 * carries less than PCHIE_PET_EMOTION_PROBE_MIN_TOP: the probe then derives no
 * contribution, and the absolute probabilities and coverage are still returned, so the
 * journal can show the evidence that was too thin to use.
 *
 * Replay-grade: the recorded bytes (absolute_byte, relative_affinity) and the
 * probabilities they derive from are deterministic across compilers and libm
 * builds... the exponential is a deterministic implementation built from
 * + - * / only (C-003), the summation order is fixed (category order), and
 * there are no clocks and no randomness. The
 * stated limits of the method live in the proposal (section 4): first-token collisions,
 * the probe word list is a choice, and this measures what the model would SAY it feels,
 * not any inner state. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_PET_EMOTION_PROBE_H
#define PCHIE_C_PET_EMOTION_PROBE_H
#include "pchie_c/pillars.h" /* PCHIE_EMOTION_COUNT, the category names and order */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCHIE_PET_EMOTION_PROBE_VERSION 1
/* The stated evidence floors (proposal section 3.6). */
#define PCHIE_PET_EMOTION_PROBE_MIN_COVERAGE 0.05 /* the candidates together: 1/20 of the mass */
#define PCHIE_PET_EMOTION_PROBE_MIN_TOP 0.01	  /* the strongest candidate alone: 1/100 */

typedef struct
{
	double coverage;								  /* mass on the distinct candidate tokens, 0..1 */
	double absolute_probability[PCHIE_EMOTION_COUNT]; /* exp(lp(c)) per category */
	uint8_t absolute_byte[PCHIE_EMOTION_COUNT];		  /* round(255 * p(c)) per category */
	uint8_t relative_affinity[PCHIE_EMOTION_COUNT];	  /* the relative scale; all zero when undetermined */
	int top;										  /* the strongest category index, -1 when none was present */
	bool determined;								  /* false: UNDETERMINED, derive no contribution */
} pchie_pet_emotion_probe_result;

/* Derive the measurements from one distribution read. logprob[c] is the log-probability
 * of category c's candidate token (log(0), i.e. -INFINITY, when the token was absent
 * from the read); token_id[c] is that token's id, used only to count shared tokens once
 * in the coverage. False (and *out untouched) on input that is not a log-probability
 * read: any entry above 0 or NaN. */
bool pchie_pet_emotion_probe(const double logprob[PCHIE_EMOTION_COUNT],
							 const uint32_t token_id[PCHIE_EMOTION_COUNT],
							 pchie_pet_emotion_probe_result *out);
#endif
