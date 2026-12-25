/* Bolt PCHIE (C port) - the Tensor Pets live session: talk, remember, show state.
 *
 * One SITTING is one process with one harness journal (SHA-256 v1, from 32 zero bytes).
 * Inside a sitting every turn goes through the harness's own seams, never answer():
 *   remember("user: LINE")            -> 0x72 into MEMORY
 *   sample_pillar(side, MEMORY, all)  -> event 5 (swap) and event 9 (sample + reading digests)
 *   remember("being: REPLY")          -> 0x72
 *   save the five pillars             -> 0x75 x5 (when the self has a folder)
 *   read the shown state              -> 0x73 for each mood axis and emotion that is set
 * and only then is the head taken, so what the screen shows is inside the sealed record.
 *
 * The self persists in its folder (the five .pchie pillar files). Across sittings the
 * chain is NOT continued in place: a new sitting opens a fresh chain and loads the self
 * with pchie_pillars_load_linked, so its 0x74 records carry the previous sitting's final
 * head (Cortana's ruling, Dec 6, 2026). The folder also holds:
 *   sitting.pchie                 the last sitting's number, final head and record count
 *   journal-sitting-NNNN.jsonl    every record of sitting NNNN (pchie_pet_write_jsonl)
 *   checkpoint.pchie              the commit manifest of the last committed generation:
 *                                 generation, sitting, head, record count and a SHA-256
 *                                 over the five pillar files. Refresh stages the journal,
 *                                 the sitting record and the pillars, then writes the
 *                                 checkpoint LAST; a crash before it lands recovers the
 *                                 previous committed generation whole (the journal's
 *                                 uncommitted tail is left unlinked, torn pillars are
 *                                 rolled back from prev-gen/). A self saved before
 *                                 checkpoints existed has none and loads exactly as it
 *                                 used to, by its sitting record alone.
 *   prev-gen/                     the five pillar files of the previous committed
 *                                 generation, retained for that rollback
 *   writer.lock                   held (an OS file lock) by the one live session that
 *                                 owns this self; a second writer is refused
 * Opening a self recomputes the previous sitting's journal file and refuses to link if it
 * does not reach the head sitting.pchie names, or if the file exists but cannot be read. A
 * missing journal file is allowed but never trusted silently: the new chain first seals a
 * PCHIE_META_EV_LINK_UNVERIFIED record (previous sitting, claimed head, reason), and the
 * state reports prev_verified false.
 *
 * THE SPEAKER TAG (ratified in this tree, Dec 11, 2026; Gizmo's Morning Technical
 * Disposition item B10, authorized by JD): the canonical own-turn tag written into
 * MEMORY is "being: " (7 bytes). The historical tag is "pet: " (5 bytes): every
 * entry sealed before this ratification carries it, and sealed records are NEVER
 * rewritten, so both tags exist in the journal record permanently. Writers in this
 * tree write only the canonical tag; every reader that classifies own turns must
 * accept both (the Glimmer adapter does: pchie_glimmer_entry_is_own in
 * pchie_c/glimmer_process.h). Ports and embodiments take the canonical tag from
 * here, as they take event codes from the ledger. The user's own lines keep their
 * "user: " tag, unchanged.
 *
 * THREAD CONTRACT (D-009): pet sessions are coordinator-thread only, the
 * same contract the rest of the harness states for its own state. One
 * process drives its sessions from a single coordinator thread: the
 * module keeps its persistence registry and its temporary-name counter in
 * unsynchronized process-global state, and neither is safe against two
 * threads persisting sessions at once. The per-identity writer lock guards
 * the on-disk self folder between processes and sessions; it does not
 * guard the in-process registry or counter, and it is not a substitute
 * for this contract.
 *
 * The session only DISPLAYS state. Mood and emotion come from the seat (Cortana's
 * state-from-the-seat step); nothing here derives, drifts or invents a value. "Needs" are
 * not defined yet: the state carries a TODO marker until JD says what they are.
 * Deterministic: no clocks or randomness reach the journal. MIT License, (c) 2026 Jaydee
 * Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_PET_SESSION_H
#define PCHIE_C_PET_SESSION_H
#include "pchie_c/common.h"
#include "pchie_c/metacognate.h"
#include "pchie_c/pet_seat.h"
#include "pchie_c/pillars.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define PCHIE_PET_LINE_CAP 240 /* the longest line a person may say in one turn, in bytes */
#define PCHIE_PET_NEEDS_TODO "not defined yet (TODO: waiting on JD)"

typedef struct
{
	uint64_t sitting;	   /* 1 for a new self */
	bool linked;		   /* this sitting's 0x74 records name a previous sitting */
	bool prev_verified;	   /* the previous sitting's journal file recomputed to that head */
	uint8_t prev_head[32]; /* the previous sitting's final head (zero when not linked) */
	bool has_valence, has_arousal, valence_decided, arousal_decided;
	int valence, arousal; /* [-100, 100] when present */
	bool has_emotion[PCHIE_EMOTION_COUNT];
	uint8_t emotion[PCHIE_EMOTION_COUNT];
	size_t memory_entries;
	uint8_t head[32]; /* the journal head right after the state was read */
	size_t records;	  /* journal length at that point */
} pchie_pet_state;

typedef struct
{
	pchie_metacognate_system sys;
	pchie_pillars *pp;
	pchie_pet_rec_log log;
	char self_dir[1024]; /* empty: no folder, nothing persists */
	uint64_t sitting;
	bool linked, prev_verified;
	uint8_t prev_head[32];
	uint64_t turns;
	bool open, seated, self_home;
	pchie_pet_state shown; /* the last state read (journaled reads), for display */
} pchie_pet_session;

/* Wire the harness: the system takes ownership of the interpreters and the metacognate.
 * required_bits is the seat width rule (8 for Tensor Pets, 0 for none). */
bool pchie_pet_session_open(pchie_pet_session *ps,
							pchie_rec_interpreter left,
							pchie_rec_interpreter right,
							pchie_metacognate meta,
							int required_bits,
							pchie_err *err);
/* Seat one pack in all three seats (pchie_pet_seat_all). */
bool pchie_pet_session_seat(
	pchie_pet_session *ps, const char *pack, FILE *progress, pchie_pet_seating *out, pchie_err *err);
/* The same with seating options (a trusted verify-cache hash). */
bool pchie_pet_session_seat_ex(pchie_pet_session *ps,
							   const char *pack,
							   FILE *progress,
							   const pchie_pet_seat_opts *opts,
							   pchie_pet_seating *out,
							   pchie_err *err);
/* Bring the self home. self_dir NULL or "" keeps everything in memory. A folder with a
 * sitting.pchie starts the next sitting with a linked load; a folder without one (or a
 * missing folder) starts sitting 1. A corrupt pillar or sitting file fails closed. The
 * persona is proposed and accepted only when the PERSONALITY "voice" entry is missing;
 * each mood axis (valence, arousal) is proposed at 0 only when that axis is missing. */
bool pchie_pet_session_load_self(pchie_pet_session *ps, const char *self_dir, const char *persona, pchie_err *err);
/* One turn on one hemisphere side. line must be 1..PCHIE_PET_LINE_CAP bytes with no line
 * breaks or other control bytes; a refused line touches nothing. If the hemisphere fails
 * (for example the adapter's 78-token prompt room), the user's line stays remembered and
 * sealed, no pet line is invented, and the error comes back. reply (may be NULL) receives
 * the pet's text. */
bool pchie_pet_session_turn(pchie_pet_session *ps, int side, const char *line, pchie_buf *reply, pchie_err *err);
/* Re-read the shown state (journaled reads) and persist the sitting files. Called by
 * load_self and turn; exposed for a caller that changed the seat some other way. */
bool pchie_pet_session_refresh(pchie_pet_session *ps, pchie_err *err);
const pchie_pet_state *pchie_pet_session_shown(const pchie_pet_session *ps);
/* The captured records alone recompute to the live head. */
bool pchie_pet_session_verify(const pchie_pet_session *ps);
bool pchie_pet_session_write_journal(const pchie_pet_session *ps, const char *path, pchie_err *err);
void pchie_pet_session_close(pchie_pet_session *ps);

/* A fixed text form of a state, for display tests and hashing (appends). */
bool pchie_pet_state_canonical(const pchie_pet_state *st, pchie_buf *out);
/* Print the state panel a person reads. Labels say what is proposed, decided or unset. */
void pchie_pet_state_print(const pchie_pet_state *st, FILE *f);

/* Replay a JSON Lines journal written by pchie_pet_write_jsonl: recompute the chain from
 * 32 zero bytes over every record's kind and payload_hex, check each line's own "head",
 * and return the final head and record count. False (with err) on any mismatch. */
bool pchie_pet_journal_verify_file(const char *path, uint8_t head_out[32], size_t *records_out, pchie_err *err);
#endif