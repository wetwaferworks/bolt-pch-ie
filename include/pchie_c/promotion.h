/* Bolt PCHIE (C port) - C1 binding decision order for candidate evaluation.
 *
 * Gadget's C1 decision order, made executable on the harness side. For any
 * candidate the verdicts are considered in exactly this order:
 *
 *   1. EVAL_FAULT  the evaluation itself cannot be trusted: provenance
 *      incomplete, inputs invalid, profile incompatible, environment reset
 *      failed, the evaluated seed bank differs from the expected bank in
 *      count or ORDER (two empty banks are a fault, never an equality: the
 *      D-08 twin), any metric nonfinite, or a same-weight replay does not
 *      reproduce. Nothing downstream of a fault is meaningful.
 *   2. NO_CHANGE   the candidate's weights are identical to the incumbent's
 *      AND identical behavior was verified. (Identical weights WITHOUT
 *      verified identical behavior are an EVAL_FAULT, not a NO_CHANGE: the
 *      evaluator failed to establish the one fact the verdict rests on.)
 *   3. The gate    with weights changed and evidence sufficient: ELIGIBLE
 *      when the metric meets the threshold, REJECT when it does not. With
 *      evidence insufficient the verdict is DEFER: no gate decision may be
 *      manufactured from thin evidence.
 *   4. KEEP        only after durable publication. pchie_promotion_commit
 *      performs it: the candidate bundle must verify PASS, the promotion
 *      authorization must be bound to the exact parent, candidate, and
 *      trust policy (the three bindings re-checked against the candidate
 *      bundle's own manifest, E-010), the incumbent must still be the
 *      expected parent, and the caller's publish step must complete
 *      durably. The generation id is NOT one of the checked bindings: no
 *      manifest field carries it. It serves as the publication label and
 *      registry record, and generation uniqueness is enforced separately
 *      by publication's duplicate-generation refusal in run_close. Any
 *      failure leaves the verdict at ELIGIBLE (or NO_CHANGE on that path)
 *      with the blocking reason recorded: an eligible candidate is never
 *      silently promoted, and a blocked promotion is never silently dropped.
 *
 * The module enforces ORDER only. Gate thresholds, metric choice, and what
 * counts as sufficient evidence are the caller's policy, supplied in the
 * evidence struct; production learning remains unauthorized and nothing here
 * ratifies a learning result.
 *
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_PROMOTION_H
#define PCHIE_C_PROMOTION_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_PROMOTION_ERR_PROMOTION_AUTHORIZATION_BINDING_MISMATCH "promotion: authorization binding mismatch"
#define PCHIE_PROMOTION_ERR_PROMOTION_BAD_INCUMBENT_REGISTRY_ARGUMENTS "promotion: bad incumbent registry arguments"
#define PCHIE_PROMOTION_ERR_PROMOTION_CANDIDATE_BUNDLE_DOES_NOT_VERIFY "promotion: candidate bundle does not verify"
#define PCHIE_PROMOTION_ERR_PROMOTION_CANDIDATE_MANIFEST_UNREADABLE "promotion: candidate manifest unreadable"
#define PCHIE_PROMOTION_ERR_PROMOTION_CANNOT_CREATE_THE_INCUMBENT_REGISTRY_DIRECTORY                                   \
	"promotion: cannot create the incumbent registry directory"
#define PCHIE_PROMOTION_ERR_PROMOTION_COMMIT_REQUIRES_AN_ELIGIBLE_OR_NO_CHANGE_VERDICT                                 \
	"promotion: commit requires an ELIGIBLE or NO_CHANGE verdict"
#define PCHIE_PROMOTION_ERR_PROMOTION_DURABLE_PUBLICATION_FAILED "promotion: durable publication failed"
#define PCHIE_PROMOTION_ERR_PROMOTION_INCUMBENT_IS_NOT_THE_EXPECTED_PARENT                                             \
	"promotion: incumbent is not the expected parent"
#define PCHIE_PROMOTION_ERR_PROMOTION_INCUMBENT_RECORD_DOES_NOT_FIT_ITS_BUFFER                                         \
	"promotion: incumbent record does not fit its buffer"
#define PCHIE_PROMOTION_ERR_PROMOTION_INCUMBENT_REGISTRY_ADVANCE_FAILED_C1_R02                                         \
	"promotion: incumbent registry advance failed (C1-R02)"
#define PCHIE_PROMOTION_ERR_PROMOTION_INCUMBENT_REGISTRY_IS_BUSY_C1_R02 "promotion: incumbent registry is busy (C1-R02)"
#define PCHIE_PROMOTION_ERR_PROMOTION_NO_INCUMBENT_REGISTRY_DIRECTORY_SUPPLIED_C1_R02                                  \
	"promotion: no incumbent registry directory supplied (C1-R02)"
#define PCHIE_PROMOTION_ERR_PROMOTION_NO_PUBLICATION_STEP_SUPPLIED "promotion: no publication step supplied"
#define PCHIE_PROMOTION_ERR_PROMOTION_THE_INCUMBENT_REGISTRY_CANNOT_BE_READ                                            \
	"promotion: the incumbent registry cannot be read"
#define PCHIE_PROMOTION_ERR_PROMOTION_THE_INCUMBENT_REGISTRY_CARRIES_NO_VALID_WEIGHT_DIGEST                            \
	"promotion: the incumbent registry carries no valid weight digest"
#define PCHIE_PROMOTION_ERR_PROMOTION_THE_INCUMBENT_REGISTRY_IS_MALFORMED                                              \
	"promotion: the incumbent registry is malformed"
#define PCHIE_PROMOTION_ERR_PROMOTION_THE_INCUMBENT_REGISTRY_IS_NOT_INITIALIZED                                        \
	"promotion: the incumbent registry is not initialized"

#include "pchie_c/receipt.h"
#include "pchie_c/run_manifest.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum
{
	PCHIE_PROMO_EVAL_FAULT = 0,
	PCHIE_PROMO_NO_CHANGE,
	PCHIE_PROMO_REJECT,
	PCHIE_PROMO_DEFER,
	PCHIE_PROMO_ELIGIBLE,
	PCHIE_PROMO_KEEP
} pchie_promotion_verdict;

const char *pchie_promotion_verdict_name(pchie_promotion_verdict v);

typedef struct
{
	/* Evaluator integrity (any failure is EVAL_FAULT). */
	int provenance_complete;
	int inputs_valid;
	int profile_compatible;
	int reset_ok;
	size_t expected_seed_count;
	const uint64_t *expected_seed_ids; /* ordered */
	size_t evaluated_seed_count;
	const uint64_t *evaluated_seed_ids; /* ordered */
	int metrics_finite;
	int same_weight_replay_ok;
	/* Identity. */
	int weights_identical;
	int behavior_identical_verified;
	/* Gate (consulted only for changed weights with sound evaluation). */
	int evidence_sufficient;
	double gate_metric;
	double gate_threshold;
} pchie_promotion_evidence;

/* Evaluate the decision order. fault_reasons (optional) receives a
 * human-readable list of every EVAL_FAULT condition that fired; reason
 * receives the deciding explanation. Returns the verdict. */
pchie_promotion_verdict pchie_promotion_evaluate(
	const pchie_promotion_evidence *ev, char *fault_reasons, size_t fault_cap, char *reason, size_t reason_cap);

/* The durable-publication half of a promotion. The request names one
 * parent, one candidate, one trust policy, and one generation; commit
 * re-checks the first three against the candidate bundle's own manifest
 * and the live incumbent before anything is published (E-010). The
 * generation id is not re-checked against the manifest (no manifest field
 * carries it); it is the publication label and registry record, and its
 * uniqueness is enforced separately by publication's duplicate-generation
 * refusal in run_close. */
typedef struct
{
	pchie_promotion_verdict verdict; /* ELIGIBLE or NO_CHANGE */
	uint8_t expected_parent_sha256[32];
	uint8_t candidate_sha256[32];
	const char *trust_policy_id; /* must equal the bundle manifest's */
	const char *generation_id;	 /* the generation this promotion publishes */
} pchie_promotion_request;

/* Caller-supplied durable publication step (for example
 * pchie_bundle_publish_generation). Returns true only when the publication
 * is durable. */
typedef bool (*pchie_promotion_publish_fn)(void *ctx, const char **err);

typedef struct
{
	int publish_attempted;
	int publish_succeeded;
	char detail[512];
} pchie_promotion_commit_report;

/* Attempt the commit. bundle_dir is the candidate's (unpublished) bundle;
 * pol and profile verify it. incumbent_sha256 is the live incumbent's weight
 * digest. On full success the verdict becomes KEEP (or stays NO_CHANGE on
 * the no-change path, whose decision record is likewise published durably
 * before the verdict is final). On any failure the input verdict is
 * returned unchanged and rep->detail names the blocker; publish is never
 * invoked for a bundle that does not verify or a request that does not
 * bind. */
pchie_promotion_verdict pchie_promotion_commit(const pchie_promotion_request *req,
											   const char *bundle_dir,
											   const pchie_trust_policy *pol,
											   const char *profile,
											   const uint8_t *salt,
											   size_t salt_len,
											   bool have_salt,
											   const uint8_t incumbent_sha256[32],
											   pchie_promotion_publish_fn publish,
											   void *publish_ctx,
											   pchie_promotion_commit_report *rep,
											   const char **err);

/* ---- C1-R02: transactional incumbent promotion ----
 * pchie_promotion_commit checks the incumbent identity from a snapshot the CALLER
 * supplies. Two promotions authorized against the same parent can therefore both pass
 * their parent check before either commits; the snapshot design cannot exclude that
 * interleaving, and the legacy entry point is retained for callers who serialize
 * promotions externally. pchie_promotion_commit_tx closes the hole: the incumbent
 * identity lives in a small registry (incumbent.txt in a directory the caller owns),
 * and the whole transaction, parent check against the LIVE registry, bundle
 * verification and binding, durable publication, and the registry advance, runs while
 * holding the registry's stamped claim file (the anchor lock). Two competing
 * candidates from one parent then resolve to exactly one authorized promotion: the
 * loser finds the registry already advanced (or the claim already held) and is
 * refused as stale, unpublished; it may be re-evaluated against the new incumbent and
 * submitted afresh, which is a new authorization, not a retry of the stale one. */

/* Initialize (or reset) an incumbent registry in dir: incumbent.txt records the
 * incumbent's weight digest and the generation that produced it. */
bool pchie_incumbent_init(const char *dir,
						  const uint8_t weights_sha256[32],
						  const char *generation_id,
						  const char **err);

/* Read the live incumbent identity from a registry. */
bool pchie_incumbent_load(
	const char *dir, uint8_t weights_sha256_out[32], char *generation_out, size_t generation_cap, const char **err);

/* Transactional commit against the registry in incumbent_dir. Otherwise identical in
 * contract to pchie_promotion_commit: on any failure the input verdict is returned
 * unchanged (or EVAL_FAULT when the candidate bundle itself faults) and rep->detail
 * names the blocker.
 *
 * Stranded-generation recovery (fix run 2026-12-22, review L5): if generation
 * publication succeeds but the registry advance then fails, the transaction
 * reports failure truthfully, but the generation directory is already published
 * and a retry of the same promotion dead-ends on the duplicate-generation
 * refusal. That is deliberate, not a wedge: recover by adopting the published
 * generation through the R06 verified-adoption path (resolve CURRENT against
 * it), or by resubmitting the candidate under a fresh generation id. Never
 * delete the published generation by hand; it is evidence. */
pchie_promotion_verdict pchie_promotion_commit_tx(const pchie_promotion_request *req,
												  const char *bundle_dir,
												  const pchie_trust_policy *pol,
												  const char *profile,
												  const uint8_t *salt,
												  size_t salt_len,
												  bool have_salt,
												  const char *incumbent_dir,
												  pchie_promotion_publish_fn publish,
												  void *publish_ctx,
												  pchie_promotion_commit_report *rep,
												  const char **err);

#endif
