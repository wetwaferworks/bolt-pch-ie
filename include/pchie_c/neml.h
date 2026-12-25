/* Bolt PCHIE (C port) - NEML episodic memory, the in-memory part: the on-disk record layouts (NemlLedger.h), the
 * in-run recorder and grid tracker (NemlTrack.h), the ring parse / append, the earned priors, the ledger snapshot
 * from bytes, the read-only queries and the memory prior (NemlQuery.h). Pure functions of their inputs.
 * Also the save files, the hash-chained journal, write_receipt, Snapshot::take and chat notes (NemlJournal.h /
 * NemlStore.h). No OS file lock (see docs/notes/locks-and-backends.md): one writer per ledger file, temp+fsync+rename,
 * O_APPEND appends, a second writer is refused instead of waiting. */
#ifndef PCHIE_C_NEML_H
#define PCHIE_C_NEML_H
#define PCHIE_NEML_MIN_CAP 64
#include "pchie_c/common.h"
#include "pchie_c/maze.h"
#include "pchie_c/search.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Packed record format (C-012 note): the records below are serialized as
 * their packed in-memory image, with no byte-order conversion or check.
 * The format therefore assumes a little-endian host and is portable only
 * between same-endian hosts.
 * Replay note (C-006): pchie_neml_receipt.timestamp_utc is the one
 * non-replay field of the receipt record... it is a wall-clock stamp, so
 * two otherwise identical runs differ in exactly this field. Any byte-exact
 * replay comparison over NEML receipts must exclude timestamp_utc. */
#pragma pack(push, 1)
typedef struct
{
	uint16_t step_index;
	uint8_t event_type;
	uint8_t confidence_q8;
	int16_t grid_x, grid_y;
	uint8_t dir;
	uint8_t reserved;
	char tag[22];
} pchie_neml_event;
typedef struct
{
	uint32_t run_id, timestamp_utc;
	uint16_t total_steps, mcts_forks_triggered, dead_ends_hit;
	uint8_t exit_reached, flags;
	uint64_t maze_key;
	uint32_t maze_seed;
	uint8_t maze_w, maze_h, path_kind, reserved;
	pchie_neml_event key_events[6];
	char note[32];
} pchie_neml_receipt;
typedef struct
{
	char magic[8];
	uint32_t total_written, capacity, total_hi;
	uint8_t flags;
	uint8_t reserved[11];
} pchie_neml_ring_header;
typedef struct
{
	uint16_t step_index;
	uint8_t event_type, confidence_q8;
	int16_t grid_x, grid_y;
	char tag[24];
} pchie_neml_v1_event;
typedef struct
{
	uint32_t run_id, timestamp_utc;
	uint16_t total_steps, mcts_forks_triggered, dead_ends_hit;
	uint8_t exit_reached, reserved_pad;
	pchie_neml_v1_event key_events[6];
	char cortana_note[48];
} pchie_neml_v1_receipt;
#pragma pack(pop)
_Static_assert(sizeof(pchie_neml_event) == 32, "VisualLandmarkEvent must be 32 bytes");
_Static_assert(sizeof(pchie_neml_receipt) == 256, "MazeRunReceipt must be 256 bytes");
_Static_assert(sizeof(pchie_neml_ring_header) == 32, "RingHeader must be 32 bytes");
_Static_assert(sizeof(pchie_neml_v1_receipt) == 256, "v1 receipt must be 256 bytes");

enum
{
	PCHIE_NEML_DEAD_END = 0,
	PCHIE_NEML_VISUAL_RECOVERY = 1,
	PCHIE_NEML_FORK_PIVOT = 2,
	PCHIE_NEML_EXIT_FOUND = 3,
	PCHIE_NEML_NO_EVENT = 0xFF
};
enum
{
	PCHIE_NEML_DIR_N = 0,
	PCHIE_NEML_DIR_S = 1,
	PCHIE_NEML_DIR_E = 2,
	PCHIE_NEML_DIR_W = 3,
	PCHIE_NEML_DIR_NONE = 0xFF
};
enum
{
	PCHIE_NEML_FLAG_MODEL = 1,
	PCHIE_NEML_FLAG_MEMORY_PRIOR = 2
};
enum
{
	PCHIE_NEML_RING_JOURNALED = 1
};
enum
{
	PCHIE_NEML_PATH_MAZE = 0,
	PCHIE_NEML_PATH_VISION = 1,
	PCHIE_NEML_PATH_STAGEB = 2
};
#define PCHIE_NEML_CAP 16u
#define PCHIE_NEML_RING_BYTES                                                                                          \
	(sizeof(pchie_neml_ring_header) + PCHIE_NEML_CAP * sizeof(pchie_neml_receipt)) /* 4128                             \
																					*/
const char *pchie_neml_type_name(uint8_t t);
const char *pchie_neml_dir_name(uint8_t d);
const char *pchie_neml_path_name(uint8_t k);

/* Recorder */
typedef struct
{
	pchie_neml_event *all;
	size_t n_all, cap_all;
	uint16_t forks, dead_ends;
	bool oom;
} pchie_neml_recorder;
void pchie_neml_recorder_init(pchie_neml_recorder *r);
void pchie_neml_recorder_free(pchie_neml_recorder *r);
void pchie_neml_recorder_clear(pchie_neml_recorder *r);
void pchie_neml_recorder_event(
	pchie_neml_recorder *r, uint8_t type, int step, uint8_t conf_q8, int gx, int gy, const char *tag, uint8_t dir);
pchie_neml_receipt pchie_neml_recorder_finish(
	const pchie_neml_recorder *r, uint32_t ts_utc, int total_steps, bool exit_reached, const char *note);

/* Ring */
typedef struct
{
	pchie_neml_ring_header h;
	pchie_neml_receipt slots[PCHIE_NEML_CAP];
} pchie_neml_ring;
void pchie_neml_ring_clear(pchie_neml_ring *r);
bool pchie_neml_ring_parse(pchie_neml_ring *r, const uint8_t *b, size_t n); /* empty input: empty ring */
void pchie_neml_ring_bytes(const pchie_neml_ring *r, uint8_t out[PCHIE_NEML_RING_BYTES]);
uint64_t pchie_neml_ring_total(const pchie_neml_ring *r);
void pchie_neml_ring_set_total(pchie_neml_ring *r, uint64_t t);
uint32_t pchie_neml_ring_append(pchie_neml_ring *r, pchie_neml_receipt rc);
size_t pchie_neml_ring_ordered(const pchie_neml_ring *r, pchie_neml_receipt out[PCHIE_NEML_CAP]); /* oldest first */

/* Earned priors */
typedef struct
{
	int commits, pauses;
	double recovery_avg;
	int recovery_n;
	char dominant[96];
} pchie_neml_priors;
pchie_neml_priors pchie_neml_priors_of(const pchie_neml_receipt *runs, size_t n);
bool pchie_neml_priors_text(const pchie_neml_priors *p, pchie_buf *out); /* appends */

/* Snapshot (from bytes) and queries */
typedef struct
{
	uint8_t bytes[PCHIE_NEML_RING_BYTES];
	size_t n_bytes; /* 0 = empty ledger */
	uint8_t sha256[32];
	pchie_neml_receipt runs[PCHIE_NEML_CAP];
	size_t n_runs;
	uint64_t lifetime;
	bool ok, busy;
	const char *why;
	char why_buf[512];
} pchie_neml_snapshot;
void pchie_neml_snapshot_from_bytes(pchie_neml_snapshot *s, const uint8_t *b, size_t n);
uint64_t pchie_neml_maze_key_of(const uint8_t *canonical, size_t n);
typedef struct
{
	int dead_ends[4], pivots[4], exits[4];
} pchie_neml_junction;
pchie_neml_junction pchie_neml_junction_at(const pchie_neml_snapshot *s, uint64_t maze_key, int x, int y);
/* Memory prior: true if any prior changed. dir_of maps a token to N..W (NONE for non-moves). */
bool pchie_neml_apply_memory_prior(pchie_puct_edge *edges,
								   size_t n,
								   const pchie_neml_junction *j,
								   uint8_t (*dir_of)(int32_t tok));
uint8_t pchie_neml_dir_of_action(int32_t tok);
int32_t pchie_neml_top_prior_token(const pchie_puct_edge *edges, size_t n);

/* GridTracker (maze grids; special(post) marks key / door / pit cells for the dead-end rule) */
typedef struct
{
	int x, y;
} pchie_neml_cell;
typedef struct
{
	pchie_neml_recorder rec;
	bool exit_seen;
	pchie_neml_cell *visited;
	size_t n_visited, cap_visited; /* sorted (x, y) */
	bool have_branch, recovering;
	int bx, by;
	uint8_t bd;
} pchie_neml_tracker;
void pchie_neml_tracker_init(pchie_neml_tracker *t);
void pchie_neml_tracker_free(pchie_neml_tracker *t);
/* Grid ops: C++ GridTracker is a template over G (HeadlessMaze and StageBDoorGrid). */
typedef struct
{
	int (*x)(const void *g);
	int (*y)(const void *g);
	bool (*at_exit)(const void *g);
	int (*open_moves)(const void *g);
} pchie_neml_grid_ops;
void pchie_neml_tracker_begin_g(pchie_neml_tracker *t, const void *g, const pchie_neml_grid_ops *ops);
void pchie_neml_tracker_step_g(pchie_neml_tracker *t,
							   const void *pre,
							   int32_t act,
							   const void *post,
							   int32_t top_tok,
							   int root_moves,
							   int step_index,
							   bool (*special)(const void *g),
							   const pchie_neml_grid_ops *ops);
void pchie_neml_tracker_begin(pchie_neml_tracker *t, const pchie_maze *g);
void pchie_neml_tracker_step(pchie_neml_tracker *t,
							 const pchie_maze *pre,
							 int32_t act,
							 const pchie_maze *post,
							 int32_t top_tok,
							 int root_moves,
							 int step_index,
							 bool (*special)(const pchie_maze *));
int pchie_neml_open_moves(const pchie_maze *g);

/* ---- Config, paths, journal / store (no file lock) ---- */
typedef struct
{
	bool record;		 /* true */
	bool memory_prior;	 /* true */
	bool chat_writeback; /* false */
	char dir[4096];		 /* empty = default user data folder */
} pchie_neml_config;
void pchie_neml_config_init(pchie_neml_config *c); /* defaults, empty dir */
bool pchie_neml_env_flag(const char *name, bool dflt);
void pchie_neml_default_dir(char *out, size_t cap);
void pchie_neml_config_from_env(pchie_neml_config *c);
void pchie_neml_resolved_dir(const pchie_neml_config *c, char *out, size_t cap);
pchie_neml_config *pchie_neml_process_config(void); /* set once from the env at first call */
/* 0 = not a NEML flag, -1 = bad value, else argv entries consumed (2). */
int pchie_neml_parse_flag(int argc, char **argv, int i, pchie_neml_config *c);
bool pchie_neml_apply_cli(int argc, char **argv);
void pchie_neml_ring_path(const pchie_neml_config *c, char *out, size_t cap);
void pchie_neml_ring_journal_path(const pchie_neml_config *c, char *out, size_t cap);
void pchie_neml_priors_path(const pchie_neml_config *c, char *out, size_t cap);
void pchie_neml_chat_path(const pchie_neml_config *c, char *out, size_t cap);
void pchie_neml_chat_journal_path(const pchie_neml_config *c, char *out, size_t cap);

#define PCHIE_NEML_BUSY "ledger busy: another writer already has this ledger open"
#define PCHIE_NEML_PATH_MAX 4096
#define PCHIE_NEML_WHY_MAX 512
#define PCHIE_NEML_CHAT_NOTE_BYTES 64
#define PCHIE_NEML_CHAT_BYTES (16u + PCHIE_NEML_CAP * PCHIE_NEML_CHAT_NOTE_BYTES)

/* Exclusive writer claim: O_CREAT|O_EXCL on <dir>/<name>, no wait, no flock. Unlinked on release.
 * A crash can leave a stale claim file; the next writer is refused until it is removed. */
typedef struct
{
	char path[PCHIE_NEML_PATH_MAX];
	int fd;
	bool held;
} pchie_neml_writer;
void pchie_neml_writer_init(pchie_neml_writer *w);
/* name defaults to "nemo_episodic.lock" when NULL. */
bool pchie_neml_writer_acquire(pchie_neml_writer *w, const char *dir, const char *name);
void pchie_neml_writer_release(pchie_neml_writer *w);

typedef bool (*pchie_neml_journal_apply)(
	char kind, const uint8_t *payload, size_t n, pchie_buf *state, char *why, size_t why_cap);
typedef bool (*pchie_neml_bytes_ok)(const uint8_t *b, size_t n);
typedef struct
{
	char file[PCHIE_NEML_PATH_MAX], journal[PCHIE_NEML_PATH_MAX];
	pchie_neml_journal_apply apply;
	pchie_neml_bytes_ok valid, journaled;
} pchie_neml_save_file;
typedef struct
{
	pchie_buf state;
	bool has_journal, pending;
	uint64_t records;
	char head[65];
	char (*line_sha)[65];
	size_t n_line_sha, cap_line_sha;
} pchie_neml_loaded;
void pchie_neml_loaded_init(pchie_neml_loaded *ld);
void pchie_neml_loaded_free(pchie_neml_loaded *ld);

bool pchie_neml_write_file_atomic(const char *path, const uint8_t *b, size_t n);
bool pchie_neml_read_file(const char *path, pchie_buf *out); /* missing file: empty, true */
bool pchie_neml_ring_apply(char kind, const uint8_t *payload, size_t n, pchie_buf *state, char *why, size_t why_cap);
void pchie_neml_ring_save(const pchie_neml_config *c, pchie_neml_save_file *sf);
bool pchie_neml_chat_apply(char kind, const uint8_t *payload, size_t n, pchie_buf *state, char *why, size_t why_cap);
void pchie_neml_chat_save(const pchie_neml_config *c, pchie_neml_save_file *sf);
bool pchie_neml_load_checked(const pchie_neml_save_file *sf, pchie_neml_loaded *out, char *why, size_t why_cap);
bool pchie_neml_save_checked(const pchie_neml_save_file *sf,
							 pchie_neml_loaded *ld,
							 char kind,
							 const uint8_t *payload,
							 size_t n,
							 pchie_buf *new_state,
							 char *why,
							 size_t why_cap);
bool pchie_neml_load_ring(
	const pchie_neml_config *c, pchie_neml_ring *r, char *err, size_t err_cap, pchie_neml_loaded *ld);
bool pchie_neml_journal_repair_tail(
	const pchie_neml_save_file *sf, size_t *removed, char *backup, size_t backup_cap, char *why, size_t why_cap);

typedef struct
{
	uint64_t maze_key;
	uint32_t maze_seed;
	int maze_w, maze_h;
	uint8_t path_kind, flags;
} pchie_neml_receipt_info;
void pchie_neml_receipt_info_init(pchie_neml_receipt_info *i);
/* Returns the run id, or 0 when recording is off or the write was refused (err says which). */
uint32_t pchie_neml_write_receipt(const pchie_neml_config *c,
								  const pchie_neml_recorder *rec,
								  int total_steps,
								  bool exit_reached,
								  const char *note,
								  const pchie_neml_receipt_info *info,
								  char *err,
								  size_t err_cap);
bool pchie_neml_load_chat_notes(const pchie_neml_config *c, char ***out, size_t *n, char *err, size_t err_cap);
void pchie_neml_chat_notes_free(char **notes, size_t n);
bool pchie_neml_chat_writeback(const pchie_neml_config *c, const char *note, char *err, size_t err_cap);
void pchie_neml_snapshot_take(pchie_neml_snapshot *s, const pchie_neml_config *c);
/* why in snapshot.why is a borrowed static or points into s->why_buf. */
enum
{
	PCHIE_NEML_SNAPSHOT_WHY = 512
};

typedef size_t (*pchie_neml_token_count)(void *ctx, const char *s, size_t n);
bool pchie_neml_digest(const pchie_neml_receipt *runs,
					   size_t n_runs,
					   uint64_t lifetime,
					   pchie_neml_token_count ntok,
					   void *ntok_ctx,
					   size_t max_tokens,
					   pchie_buf *out,
					   size_t *out_tokens,
					   const char *const *chat_notes,
					   size_t n_notes);
bool pchie_neml_memory_block(const pchie_neml_config *c,
							 pchie_neml_token_count ntok,
							 void *ntok_ctx,
							 size_t max_tokens,
							 pchie_buf *out,
							 size_t *tokens,
							 char *err,
							 size_t err_cap);

/* Query helpers (read only from a snapshot). */
typedef struct
{
	uint32_t run_id;
	bool run_exit;
	pchie_neml_event e;
} pchie_neml_event_hit;
size_t pchie_neml_query_runs_for(
	const pchie_neml_snapshot *s, uint64_t maze_key, int64_t seed, pchie_neml_receipt *out, size_t max);
size_t pchie_neml_query_events(const pchie_neml_snapshot *s,
							   uint64_t maze_key,
							   uint8_t type,
							   bool have_cell,
							   int x,
							   int y,
							   pchie_neml_event_hit *out,
							   size_t max);
size_t
pchie_neml_query_recent_outcomes(const pchie_neml_snapshot *s, uint64_t maze_key, size_t n, bool *out, size_t max);

/* --neml-inject gates */
bool pchie_neml_inject_build_allowed(void);
bool pchie_neml_is_scratch_path(const char *out);
bool pchie_neml_inject_allowed(bool requested, bool build_allowed, const char *out, char *why, size_t why_cap);

const char *pchie_neml_zero_sha(void);
void pchie_neml_sha_hex(const uint8_t *p, size_t n, char out[65]);
void pchie_neml_hex_of(const uint8_t *p, size_t n, pchie_buf *out);

#endif
