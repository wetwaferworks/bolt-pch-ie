/* Bolt PCHIE (C port) - TESLA-manner watcher (port of TeslaWatcher.h, 7227c05).
 * A step packet is safe only if it arrived before its interval key was disclosed, in canonical stream order.
 * Late is forged until proven otherwise, and it cannot be proven. A bad MAC flags the stream at that step
 * and no later step is released as verified. Missing steps are gaps, never smoothed over. A disclosure that
 * does not hash to the commitment fails authenticity, full stop. This layer is tamper evident, not tamper proof.
 * Arrival order of accept_* is the clock: never a wall clock. Coordinator thread only: no mutex.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_TESLA_WATCHER_H
#define PCHIE_C_TESLA_WATCHER_H
/* Diagnostic messages (JD-F4/B-006): text byte-identical to the historical literals. */
#define PCHIE_TESLA_WATCHER_ERR_NONE ""
#define PCHIE_TESLA_WATCHER_ERR_TESLA_WATCHER_COMMITMENT_MUST_BE_32_BYTES "TESLA watcher: commitment must be 32 bytes"
#define PCHIE_TESLA_WATCHER_ERR_TESLA_WATCHER_MAX_INTERVALS_OUT_OF_RANGE "TESLA watcher: max_intervals out of range"
#include "pchie_c/stream_auth.h"

typedef enum
{
	PCHIE_TESLA_LATE = 0,
	PCHIE_TESLA_BAD_MAC,
	PCHIE_TESLA_WRONG_KEY,
	PCHIE_TESLA_EARLY_DISCLOSURE,
	PCHIE_TESLA_GAP,
	PCHIE_TESLA_BAD_INTERVAL,
	PCHIE_TESLA_DUPLICATE,
	PCHIE_TESLA_OUT_OF_RANGE,
	PCHIE_TESLA_TOO_LONG,
	PCHIE_TESLA_AFTER_END
} pchie_tesla_flag;

const char *pchie_tesla_flag_name(pchie_tesla_flag f);

typedef struct
{
	uint32_t max_intervals; /* default 4096 */
	uint64_t max_packets;	/* 0 = derived from max_intervals and I */
} pchie_tesla_watch_limits;
static inline pchie_tesla_watch_limits pchie_tesla_watch_limits_default(void)
{
	pchie_tesla_watch_limits l = {4096, 0};
	return l;
}

typedef struct
{
	pchie_tesla_flag flag;
	uint64_t step_index;
	uint32_t interval_index;
} pchie_tesla_flag_event;

typedef struct
{
	uint64_t step_index;
	uint32_t interval_index;
	uint8_t seal[32];
	size_t seal_len;
	uint8_t payload_hash[32];
	size_t payload_len;
} pchie_tesla_released;

typedef struct
{
	bool authentic; /* false after a wrong-key disclosure */
	bool all_verified;
	uint64_t failed_at; /* ~0 if none */
	pchie_tesla_released *released;
	size_t n_released, cap_released;
	uint64_t *gaps; /* first PCHIE_TESLA_MAX_GAP_INDICES missing indices */
	size_t n_gaps;
	uint64_t gap_count;
	pchie_tesla_flag_event *flags;
	size_t n_flags, cap_flags;
} pchie_tesla_watch_result;
void pchie_tesla_watch_result_init(pchie_tesla_watch_result *r);
void pchie_tesla_watch_result_free(pchie_tesla_watch_result *r);

#define PCHIE_TESLA_MAX_GAP_INDICES 1024u
#define PCHIE_TESLA_MAX_FLAGS 1024u
#define PCHIE_TESLA_MAX_STEPS (1ull << 24)

typedef struct pchie_tesla_watcher pchie_tesla_watcher;
/* False with *err on bad commitment, schedule, or limits. */
bool pchie_tesla_watcher_init(pchie_tesla_watcher *w,
							  const uint8_t *commitment,
							  size_t clen,
							  pchie_tesla_schedule sch,
							  pchie_tesla_watch_limits lim,
							  const char **err);
void pchie_tesla_watcher_free(pchie_tesla_watcher *w);
void pchie_tesla_watcher_accept_step(pchie_tesla_watcher *w, const pchie_tesla_step *p);
void pchie_tesla_watcher_accept_disclosure(pchie_tesla_watcher *w, const pchie_tesla_disclosure *d);
void pchie_tesla_watcher_note_end_of_steps(pchie_tesla_watcher *w);
/* Copies the result into *out (out is reset). The watcher stays valid until free. */
bool pchie_tesla_watcher_finish(pchie_tesla_watcher *w, pchie_tesla_watch_result *out);
const pchie_tesla_watch_result *pchie_tesla_watcher_snapshot(const pchie_tesla_watcher *w);

/* Opaque storage (defined here so the watcher can live on the stack). */
typedef struct
{
	uint64_t arrival;
	pchie_tesla_step packet;
} pchie_tesla_buffered;
typedef struct
{
	uint32_t interval;
	pchie_tesla_buffered *items;
	size_t n, cap;
} pchie_tesla_bucket;

struct pchie_tesla_watcher
{
	uint8_t commitment[32];
	pchie_tesla_schedule sch;
	pchie_tesla_watch_limits lim;
	uint64_t max_steps, packets, arrival, highest_step_seen;
	uint8_t *seen;
	size_t seen_n;
	bool saw_step, steps_ended, stopped;
	int64_t top_known; /* -1: none yet */
	uint8_t (*keys)[32];
	uint8_t *keys_known;
	size_t n_keys;
	pchie_tesla_bucket *buf;
	size_t n_buf, cap_buf;
	pchie_tesla_watch_result result;
};
#endif
