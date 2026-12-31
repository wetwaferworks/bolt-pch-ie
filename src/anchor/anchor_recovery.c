/* Bolt PCHIE (C port) - transactional anchor recovery (C1, amendment C1-A01).
 *
 * The state machine declared in anchor.h. Inspect is read-only and classifies a log directory
 * into COMPLETED, ACTIVE, INTERRUPTED, INCONSISTENT or MISSING from five kinds of evidence:
 * the lock files (stamped with holder pid and host since C1), the parseable record prefix of
 * anchors.log, the persisted STHs (each signature verified, each root recomputed), the signing
 * key's next_q against every leaf index a persisted STH already used, and STH coverage of the
 * record prefix. Recover acts only on INTERRUPTED: it reclaims stale locks (verified-dead
 * holders only, unless the operator explicitly allows unstamped ones), truncates a torn final
 * record, and issues the covering STH under its own writer claim. ACTIVE and INCONSISTENT are
 * refusals, not repair jobs: in particular nothing here advances next_q past a suspected
 * one-time-index reuse, because a key file that no longer exceeds every used leaf is an
 * integrity event (the file was rolled back, or an index was already reused), and silently
 * "repairing" it would destroy the evidence and risk a real reuse.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include "pchie_c/posix_compat.h"
#include <errno.h>
#include <fcntl.h>
#if defined(_WIN32)
#include <io.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <dirent.h>
#if !defined(_WIN32)
#include <signal.h>
#include <unistd.h>
#endif

static void detailf(pchie_anchor_report *rep, const char *fmt, ...)
{
	char frag[192];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(frag, sizeof frag, fmt, ap);
	va_end(ap);
	const size_t used = strlen(rep->detail);
	if(used && used + 1 < sizeof rep->detail)
	{
		rep->detail[used] = ';';
		rep->detail[used + 1] = ' ';
		rep->detail[used + 2] = 0;
	}
	const size_t room = sizeof rep->detail - strlen(rep->detail);
	if(room > 1) snprintf(rep->detail + strlen(rep->detail), room, "%s", frag);
}

const char *pchie_anchor_state_name(pchie_anchor_state s)
{
	switch(s)
	{
	case PCHIE_ANCHOR_STATE_COMPLETED:
		return "COMPLETED";
	case PCHIE_ANCHOR_STATE_ACTIVE:
		return "ACTIVE";
	case PCHIE_ANCHOR_STATE_INTERRUPTED:
		return "INTERRUPTED";
	case PCHIE_ANCHOR_STATE_INCONSISTENT:
		return "INCONSISTENT";
	case PCHIE_ANCHOR_STATE_MISSING:
		return "MISSING";
	}
	return "?";
}

/* ---- lock classification ---- */
enum lock_class
{
	LOCK_ABSENT,
	LOCK_LIVE,
	LOCK_DEAD,
	LOCK_UNSTAMPED,
	LOCK_UNVERIFIABLE
};
static enum lock_class lock_classify(const char *path, long *pid_out)
{
	if(pid_out) *pid_out = -1;
	struct stat st;
	if(stat(path, &st) != 0) return LOCK_ABSENT;
	char *s = NULL;
	size_t n = 0;
	const char *err = NULL;
	if(!pchie_anchor_slurp(path, &s, &n, &err)) return LOCK_UNVERIFIABLE;
	long pid = -1;
	char host[128] = "";
	const char *pp = strstr(s, "pid=");
	if(pp) pid = strtol(pp + 4, NULL, 10);
	const char *hp = strstr(s, "host=");
	if(hp)
	{
		size_t i = 0;
		for(const char *q = hp + 5; *q && *q != ' ' && *q != '\n' && i + 1 < sizeof host; ++q)
			host[i++] = *q;
		host[i] = 0;
	}
	free(s);
	if(pid <= 1 || !host[0]) return pp ? LOCK_UNVERIFIABLE : LOCK_UNSTAMPED;
	if(pid_out) *pid_out = pid;
#if defined(_WIN32)
	(void)host;
	return LOCK_UNVERIFIABLE; /* no liveness check on this platform: never reclaimed as stale */
#else
	char local[128] = "";
	if(gethostname(local, sizeof local - 1) != 0) return LOCK_UNVERIFIABLE;
	local[sizeof local - 1] = 0;
	if(strcmp(local, host) != 0) return LOCK_UNVERIFIABLE; /* another host's pid namespace */
	if(kill((pid_t)pid, 0) == 0) return LOCK_LIVE;
	if(errno == EPERM) return LOCK_LIVE;
	if(errno == ESRCH) return LOCK_DEAD;
	return LOCK_UNVERIFIABLE;
#endif
}

/* ---- record scan: parseable prefix, torn tail, mid-log corruption ---- */
typedef struct
{
	size_t records;
	int torn;		 /* final segment unparseable and the file does not end with a newline */
	size_t torn_off; /* byte offset where the torn segment begins */
	int corrupt;	 /* an unparseable line that is not a torn tail */
} record_scan;
static void scan_records(const char *dir, record_scan *sc)
{
	memset(sc, 0, sizeof *sc);
	char lp[1024];
	snprintf(lp, sizeof lp, "%s/anchors.log", dir);
	char *raw = NULL;
	size_t n = 0;
	const char *err = NULL;
	if(!pchie_anchor_slurp(lp, &raw, &n, &err)) return; /* missing log: zero records */
	size_t start = 0;
	while(start < n)
	{
		size_t end = start;
		while(end < n && raw[end] != '\n')
			++end;
		const int has_nl = end < n;
		const size_t len = end - start;
		if(len == 0 && !has_nl) break;
		char *line = malloc(len + 1);
		if(!line)
		{
			free(raw);
			sc->corrupt = 1;
			return;
		}
		memcpy(line, raw + start, len);
		line[len] = 0;
		pchie_anchor_record rec;
		const bool ok = pchie_anchor_record_parse(line, &rec, &err);
		if(ok) pchie_anchor_record_free(&rec);
		free(line);
		if(!ok)
		{
			if(!has_nl)
			{
				sc->torn = 1;
				sc->torn_off = start;
			}
			else
			{
				sc->corrupt = 1;
			}
			free(raw);
			return;
		}
		++sc->records;
		start = has_nl ? end + 1 : n;
	}
	free(raw);
}

/* ---- inspection ---- */
static bool inspect_ex(const char *dir, pchie_anchor_report *rep, int unstamped_as_stale, const char **err)
{
	(void)err; /* internal probes report through the classification, not the error string */
	const char *ierr = NULL;
	memset(rep, 0, sizeof *rep);
	rep->state = PCHIE_ANCHOR_STATE_MISSING;
	char p[1024];
	struct stat st;
	snprintf(p, sizeof p, "%s/log_id.txt", dir);
	if(stat(p, &st) != 0)
	{
		detailf(rep, "no log_id.txt: not an anchor log directory");
		return true;
	}
	/* Locks. */
	static const struct
	{
		const char *rel;
		uint32_t stale_bit;
		const char *name;
	} locks[2] = {
		{"anchors.lock", PCHIE_ANCHOR_C_STALE_ANCHORS_LOCK, "anchors.lock"},
		{"keys/signing.key.lock", PCHIE_ANCHOR_C_STALE_KEY_LOCK, "signing.key.lock"},
	};
	for(int i = 0; i < 2; ++i)
	{
		snprintf(p, sizeof p, "%s/%s", dir, locks[i].rel);
		long pid = -1;
		switch(lock_classify(p, &pid))
		{
		case LOCK_ABSENT:
			break;
		case LOCK_DEAD:
			rep->conditions |= locks[i].stale_bit;
			detailf(rep, "%s left by verified-dead holder pid %ld", locks[i].name, pid);
			break;
		case LOCK_UNSTAMPED:
			rep->conditions |= PCHIE_ANCHOR_C_UNSTAMPED_LOCK;
			if(unstamped_as_stale)
			{
				rep->conditions |= locks[i].stale_bit;
				detailf(rep, "%s is unstamped and treated as stale by operator option", locks[i].name);
			}
			else
			{
				rep->conditions |= PCHIE_ANCHOR_C_LIVE_LOCK;
				detailf(rep, "%s is unstamped (pre-C1 or pre-stamp crash): holder unknown", locks[i].name);
			}
			break;
		case LOCK_LIVE:
			rep->conditions |= PCHIE_ANCHOR_C_LIVE_LOCK;
			detailf(rep, "%s held by live pid %ld", locks[i].name, pid);
			break;
		case LOCK_UNVERIFIABLE:
			rep->conditions |= PCHIE_ANCHOR_C_LIVE_LOCK;
			detailf(rep, "%s holder cannot be verified: treated as live", locks[i].name);
			break;
		}
	}
	/* Records. */
	record_scan sc;
	scan_records(dir, &sc);
	rep->records = sc.records;
	if(sc.torn)
	{
		rep->conditions |= PCHIE_ANCHOR_C_TORN_TAIL;
		detailf(rep, "final record is torn at byte %zu (never acknowledged)", sc.torn_off);
	}
	if(sc.corrupt)
	{
		rep->conditions |= PCHIE_ANCHOR_C_RECORD_CORRUPT;
		detailf(rep, "an unparseable record is not a torn tail");
	}
	/* Signing key. */
	pchie_anchor_log lg;
	const bool have_log = pchie_anchor_log_load(&lg, dir, &ierr);
	char kp[1024];
	snprintf(kp, sizeof kp, "%s/keys/signing.key", dir);
	pchie_hbs_key k = {0};
	if(pchie_anchor_load_key(kp, &k, &ierr))
	{
		rep->key_read = 1;
		rep->key_next_q = k.next_q;
		pchie_hbs_key_free(&k);
	}
	else
	{
		rep->conditions |= PCHIE_ANCHOR_C_KEY_UNREADABLE;
		detailf(rep, "signing key file does not parse");
	}
	/* STHs: every persisted signature verified, every root recomputed. */
	uint8_t pub[48];
	const bool have_pub = have_log && pchie_anchor_log_pub(&lg, pub, &ierr);
	int used[PCHIE_HBS_LEAVES];
	memset(used, 0, sizeof used);
	size_t covered = 0;
	/* Fix run 2026-12-22 (review L6): the scan list is the plausible range
	 * 1..records+2 PLUS any larger tree size actually present in the sth
	 * directory. The old loop never examined an STH naming a size above
	 * records+2 (written when the log was longer, before a truncation), so
	 * such an STH could never be flagged STH_INVALID by inspection. Coverage
	 * credit is unaffected: it is granted only to verified STHs below. */
	size_t *sizes = NULL;
	size_t n_sizes = 0, cap_sizes = 0;
	for(size_t tn = 1; tn <= sc.records + 2; ++tn)
	{
		if(n_sizes == cap_sizes)
		{
			const size_t nc = cap_sizes ? 2 * cap_sizes : PCHIE_ANCHOR_MIN_CAP;
			size_t *ns = (size_t *)realloc(sizes, nc * sizeof *ns);
			if(!ns) break;
			sizes = ns;
			cap_sizes = nc;
		}
		sizes[n_sizes++] = tn;
	}
#if !defined(_WIN32)
	{
		char sd[1024];
		snprintf(sd, sizeof sd, "%s/sth", dir);
		DIR *dh = opendir(sd);
		if(dh)
		{
			struct dirent *de;
			while((de = readdir(dh)) != NULL)
			{
				unsigned long long v = 0;
				char tail = 0;
				if(sscanf(de->d_name, "sth_%llu.txt%c", &v, &tail) == 1 && v > sc.records + 2 &&
				   v <= (unsigned long long)((size_t)-1))
				{
					if(n_sizes == cap_sizes)
					{
						const size_t nc = cap_sizes ? 2 * cap_sizes : PCHIE_ANCHOR_MIN_CAP;
						size_t *ns = (size_t *)realloc(sizes, nc * sizeof *ns);
						if(!ns) break;
						sizes = ns;
						cap_sizes = nc;
					}
					sizes[n_sizes++] = (size_t)v;
				}
			}
			closedir(dh);
		}
	}
#endif
	for(size_t si = 0; si < n_sizes; ++si)
	{
		const size_t tn = sizes[si];
		char sp[1024];
		snprintf(sp, sizeof sp, "%s/sth/sth_%zu.txt", dir, tn);
		char *s = NULL;
		size_t m = 0;
		if(!pchie_anchor_slurp(sp, &s, &m, &ierr)) continue;
		char *t = pchie_anchor_trim_dup(s);
		free(s);
		pchie_sth sth;
		if(!pchie_sth_parse(t, &sth, &ierr))
		{
			free(t);
			rep->conditions |= PCHIE_ANCHOR_C_STH_INVALID;
			detailf(rep, "sth_%zu.txt does not parse", tn);
			continue;
		}
		free(t);
		if(sth.sig_len >= 4)
		{
			const uint32_t q = ((uint32_t)sth.sig[0] << 24) | ((uint32_t)sth.sig[1] << 16) |
							   ((uint32_t)sth.sig[2] << 8) | (uint32_t)sth.sig[3];
			if(q < PCHIE_HBS_LEAVES) used[q] = 1;
			if(!rep->have_used_q || q > rep->max_used_q) rep->max_used_q = q;
			rep->have_used_q = 1;
		}
		int valid = 0;
		if(have_pub)
		{
			pchie_buf txt;
			pchie_buf_init(&txt);
			(void)pchie_sth_signed_text(&sth, &txt);
			valid = pchie_hbs_verify(pub, (const uint8_t *)pchie_buf_cstr(&txt), txt.len, sth.sig, sth.sig_len);
			pchie_buf_free(&txt);
		}
		uint8_t root[32];
		const bool root_ok = have_log && sth.tree_size <= lg.n &&
							 pchie_anchor_log_root(&lg, (size_t)sth.tree_size, root, &ierr) &&
							 memcmp(root, sth.root, 32) == 0;
		if(!valid || !root_ok || sth.tree_size > sc.records)
		{
			rep->conditions |= PCHIE_ANCHOR_C_STH_INVALID;
			detailf(rep, "sth_%zu.txt fails verification (signature %s, root %s)", tn, valid ? "ok" : "BAD",
					root_ok ? "ok" : "BAD");
		}
		else if(sth.tree_size > covered)
		{
			covered = (size_t)sth.tree_size;
		}
		pchie_sth_free(&sth);
	}
	free(sizes);
	rep->covered = covered;
	if(have_log) pchie_anchor_log_free(&lg);
	/* One-time index consistency: the key must stand past every leaf already used. */
	if(rep->key_read && rep->have_used_q)
	{
		if(rep->key_next_q <= rep->max_used_q)
		{
			rep->conditions |= PCHIE_ANCHOR_C_Q_REUSE_RISK;
			detailf(rep, "key next_q %u does not exceed used leaf %u: reuse risk", rep->key_next_q, rep->max_used_q);
		}
		uint32_t burned = 0;
		for(uint32_t q = 0; q < rep->key_next_q && q < PCHIE_HBS_LEAVES; ++q)
			if(!used[q]) ++burned;
		rep->burned_leaves = burned;
		if(burned)
		{
			rep->conditions |= PCHIE_ANCHOR_C_BURNED_LEAVES;
			detailf(rep, "%u reserved leaf/leaves never signed with (burned by interrupted signing)", burned);
		}
	}
	if(rep->records > rep->covered)
	{
		rep->conditions |= PCHIE_ANCHOR_C_UNACKED_RECORDS;
		detailf(rep, "%zu record(s) appended beyond STH coverage %zu", rep->records - rep->covered, rep->covered);
	}
	/* State decision, in the order the amendment names the states. */
	const uint32_t bad = PCHIE_ANCHOR_C_KEY_UNREADABLE | PCHIE_ANCHOR_C_Q_REUSE_RISK | PCHIE_ANCHOR_C_RECORD_CORRUPT |
						 PCHIE_ANCHOR_C_STH_INVALID;
	if(rep->conditions & bad)
		rep->state = PCHIE_ANCHOR_STATE_INCONSISTENT;
	else if(rep->conditions & PCHIE_ANCHOR_C_LIVE_LOCK)
		rep->state = PCHIE_ANCHOR_STATE_ACTIVE;
	else if(rep->conditions & (PCHIE_ANCHOR_C_STALE_ANCHORS_LOCK | PCHIE_ANCHOR_C_STALE_KEY_LOCK |
							   PCHIE_ANCHOR_C_UNACKED_RECORDS | PCHIE_ANCHOR_C_TORN_TAIL))
		rep->state = PCHIE_ANCHOR_STATE_INTERRUPTED;
	else
		rep->state = PCHIE_ANCHOR_STATE_COMPLETED;
	return true;
}

bool pchie_anchor_inspect(const char *dir, pchie_anchor_report *rep, const char **err)
{
	return inspect_ex(dir, rep, 0, err);
}

/* C1-R04: reclaim one stale lock by quarantine, never by unlink-by-path. The lock file
 * is renamed to a unique quarantine name and the inode that lands there is compared
 * with the inode that was just classified: recovery removes ONLY the exact file it
 * classified. If a different file was swapped into the lock path between
 * classification and reclaim, the foreign file is put back (when the path is still
 * free) or left quarantined under its quarantine name, never deleted, and recovery
 * refuses. On POSIX this closes the claim-file race window the C1 report disclosed:
 * there is no moment at which a removal by path can take a lock recovery did not
 * itself classify. Returns 1 on success (including the lock having vanished on its
 * own, which the caller's re-inspection then judges), 0 on refusal. */
/* POSIX only: the sole caller is reclaim_lock's POSIX branch, so the
 * definition carries the platform guard instead of an empty Windows
 * body (an uncalled static function fails the Windows build under
 * -Werror). */
#if !defined(_WIN32)
static void fsync_parent_dir(const char *path)
{
	char buf[1100];
	snprintf(buf, sizeof buf, "%s", path);
	char *slash = strrchr(buf, '/');
	if(!slash) return;
	if(slash == buf)
		slash[1] = 0;
	else
		*slash = 0;
	const int fd = open(buf, O_RDONLY);
	if(fd >= 0)
	{
		(void)fsync(fd);
		close(fd);
	}
}
#endif
static int reclaim_lock(const char *path, int allow_unstamped, const char **err)
{
#if defined(_WIN32)
	/* No inode identity on this platform: keep the C1 behavior. Classification here
	 * never reports a stamped lock stale (LOCK_UNVERIFIABLE), so this path is reached
	 * only for operator-accepted unstamped locks; the residual is the platform one
	 * already recorded for recovery. */
	(void)allow_unstamped;
	if(unlink(path) != 0 && errno != ENOENT)
	{
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_CANNOT_REMOVE_A_STALE_LOCK;
		return 0;
	}
	return 1;
#else
	struct stat st1;
	if(stat(path, &st1) != 0)
	{
		if(errno == ENOENT) return 1; /* vanished on its own; re-inspection judges */
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_CANNOT_STAT_A_STALE_LOCK;
		return 0;
	}
	long pid = -1;
	const enum lock_class cls = lock_classify(path, &pid);
	if(!(cls == LOCK_DEAD || (allow_unstamped && cls == LOCK_UNSTAMPED)))
	{
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_A_LOCK_CHANGED_STATE_DURING_RECOVERY;
		return 0;
	}
	static unsigned reclaim_counter = 0;
	char quarantine[1100];
	snprintf(quarantine, sizeof quarantine, "%s.reclaim-%ld-%u", path, (long)getpid(), ++reclaim_counter);
	if(rename(path, quarantine) != 0)
	{
		if(errno == ENOENT) return 1; /* another recovery took it; re-inspection judges */
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_CANNOT_QUARANTINE_A_STALE_LOCK;
		return 0;
	}
	struct stat st2;
	if(stat(quarantine, &st2) != 0 || st2.st_ino != st1.st_ino || st2.st_dev != st1.st_dev)
	{
		struct stat cur;
		if(stat(path, &cur) != 0 && errno == ENOENT) (void)rename(quarantine, path);
		if(err)
			*err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_A_LOCK_FILE_WAS_SWAPPED_DURING_RECOVERY
				"file was preserved, not deleted (C1-R04)";
		return 0;
	}
	if(unlink(quarantine) != 0 && errno != ENOENT)
	{
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_CANNOT_REMOVE_THE_QUARANTINED_STALE_LOCK;
		return 0;
	}
	fsync_parent_dir(path);
	return 1;
#endif
}

/* E-006 (mirrors the Stage 5 VSR CONF-2 shape): preserve the full
 * anchors.log, torn segment included, in a separate copy BEFORE any
 * truncation, following the backup-first pattern of
 * pchie_neml_journal_repair_tail. The copy is created exclusively (never
 * overwrites an earlier preservation) and fsynced. Returns false when
 * preservation cannot be completed; recovery then refuses and the live log
 * is left byte-identical. On Windows this fails closed: the torn-tail
 * truncation path is unimplemented there, so preservation is not pretended
 * either, and recovery of a torn log refuses as it did before. */
static bool preserve_torn_log(const char *dir, const char **err)
{
	char lp[1024];
	snprintf(lp, sizeof lp, "%s/anchors.log", dir);
	char *raw = NULL;
	size_t n = 0;
	if(!pchie_anchor_slurp(lp, &raw, &n, err))
	{
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_CANNOT_READ_ANCHORS_LOG_TO_PRESERVE_THE;
		return false;
	}
	char stamp[32];
	const time_t t = time(NULL);
	struct tm tmv;
	gmtime_r(&t, &tmv);
	strftime(stamp, sizeof stamp, "%Y%m%dT%H%M%SZ", &tmv);
	/* Preserved copies live in their own subdirectory of the log directory,
	 * created here when absent. If it cannot be created or written,
	 * preservation fails and recovery refuses. */
	char pdir[1024];
	snprintf(pdir, sizeof pdir, "%s/preserved", dir);
	if(!pchie_anchor_mkdir_p(pdir))
	{
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_CANNOT_CREATE_THE_PRESERVED_COPIES;
		free(raw);
		return false;
	}
	bool done = false;
	for(int k = 0; k < 100 && !done; ++k)
	{
		char name[1024];
		const int w = snprintf(name, sizeof name, "%s/anchors.log.torn-%s-%d.preserved", pdir, stamp, k);
		if(w < 0 || (size_t)w >= sizeof name) break;
		FILE *f = fopen(name, "wbx");
		if(!f) continue;
		const bool wrote = fwrite(raw, 1, n, f) == n;
		bool ok = wrote && fflush(f) == 0;
		if(ok) ok = fsync(fileno(f)) == 0;
		if(fclose(f) != 0) ok = false;
		if(!ok)
		{
			if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_CANNOT_WRITE_THE_PRESERVED_COPY_OF_THE;
			free(raw);
			return false;
		}
		done = true;
	}
	free(raw);
	if(!done && err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_CANNOT_CREATE_A_PRESERVED_COPY_OF_THE;
	return done;
}

bool pchie_anchor_recover(const char *dir,
						  const pchie_anchor_recover_opts *opts,
						  pchie_anchor_report *rep,
						  const char **err)
{
	const int allow_unstamped = opts && opts->allow_unstamped;
	if(!inspect_ex(dir, rep, allow_unstamped, err)) return false;
	if(rep->state == PCHIE_ANCHOR_STATE_COMPLETED) return true;
	if(rep->state != PCHIE_ANCHOR_STATE_INTERRUPTED)
	{
		if(err)
		{
			*err = rep->state == PCHIE_ANCHOR_STATE_ACTIVE
					   ? "anchor recovery refused: an operation is active or its holder cannot be verified dead"
				   : rep->state == PCHIE_ANCHOR_STATE_INCONSISTENT
					   ? "anchor recovery refused: inconsistent state requires operator intervention"
					   : "anchor recovery refused: not an anchor log directory";
		}
		return false;
	}
	/* E-006: preserve first, before any lock reclaim or truncation. If the
	 * torn segment cannot be preserved, recovery refuses here and nothing in
	 * the log directory has been changed by this call yet. */
	{
		record_scan early;
		scan_records(dir, &early);
		if(early.torn && !preserve_torn_log(dir, err)) return false;
	}
	/* Reclaim the stale locks through the C1-R04 quarantine path (re-classify, rename,
	 * verify the inode, remove only the classified file). Then take the writer claim
	 * for the repair itself; if the claim fails, a writer raced the recovery and the
	 * classification is stale, so refuse. */
	static const struct
	{
		const char *rel;
		uint32_t stale_bit;
	} locks[2] = {
		{"anchors.lock", PCHIE_ANCHOR_C_STALE_ANCHORS_LOCK},
		{"keys/signing.key.lock", PCHIE_ANCHOR_C_STALE_KEY_LOCK},
	};
	for(int i = 0; i < 2; ++i)
	{
		if(!(rep->conditions & locks[i].stale_bit)) continue;
		char lp2[1024];
		snprintf(lp2, sizeof lp2, "%s/%s", dir, locks[i].rel);
		if(!reclaim_lock(lp2, allow_unstamped, err)) return false;
	}
	char lockp[1024];
	snprintf(lockp, sizeof lockp, "%s/anchors.lock", dir);
	pchie_anchor_lock lk;
	char lerr[160];
	if(!pchie_anchor_lock_acquire(&lk, lockp, lerr, sizeof lerr))
	{
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_REFUSED_THE_LOG_BECAME_BUSY_DURING_RECOVERY;
		return false;
	}
	int ok = 1;
	record_scan sc;
	scan_records(dir, &sc);
	if(ok && sc.torn)
	{
		char lp[1024];
		snprintf(lp, sizeof lp, "%s/anchors.log", dir);
#if defined(_WIN32)
		{
			/* _chsize_s is the Windows counterpart of truncate(). */
			const int fd = _open(lp, _O_WRONLY | _O_BINARY);
			if(fd < 0) ok = 0;
			else
			{
				if(_chsize_s(fd, (long long)sc.torn_off) != 0) ok = 0;
				else (void)_commit(fd);
				_close(fd);
			}
		}
#else
		if(truncate(lp, (off_t)sc.torn_off) != 0)
			ok = 0;
		else
		{
			const int fd = open(lp, O_WRONLY | O_CLOEXEC);
			if(fd >= 0)
			{
				(void)fsync(fd);
				close(fd);
			}
		}
#endif
	}
	if(ok && sc.records > rep->covered)
	{
		/* Fix run 2026-12-22 (review L7): recheck coverage under the lock
		 * before spending a one-time signing leaf. The decision to issue used
		 * the pre-lock inspection, which can undercount or go stale if a
		 * racing emit covered the records in the meantime. */
		pchie_anchor_report fresh;
		const char *ferr = NULL;
		if(inspect_ex(dir, &fresh, allow_unstamped, &ferr) && fresh.covered >= sc.records)
		{
			/* already covered: no covering STH is issued */
		}
		else
		{
			pchie_anchor_log lg;
			if(!pchie_anchor_log_load(&lg, dir, err))
				ok = 0;
			else
			{
				pchie_sth sth;
				if(!pchie_anchor_make_sth(&lg, sc.records, &sth, err))
					ok = 0;
				else
					pchie_sth_free(&sth);
				pchie_anchor_log_free(&lg);
			}
		}
	}
	pchie_anchor_lock_release(&lk);
	if(!ok)
	{
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_FAILED_PART_WAY_RE_INSPECT_BEFORE_RETRYING;
		(void)inspect_ex(dir, rep, allow_unstamped, err);
		return false;
	}
	if(!inspect_ex(dir, rep, 0, err)) return false;
	if(rep->state != PCHIE_ANCHOR_STATE_COMPLETED)
	{
		if(err) *err = PCHIE_ANCHOR_ERR_ANCHOR_RECOVERY_DID_NOT_REACH_A_COMPLETED_STATE;
		return false;
	}
	return true;
}
