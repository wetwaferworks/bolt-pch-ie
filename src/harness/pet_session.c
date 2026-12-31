/* Bolt PCHIE (C port) - the Tensor Pets live session. See pchie_c/pet_session.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _FILE_OFFSET_BITS 64
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/pet_session.h"
#include "pchie_c/sha256.h"
#include <errno.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif
#include <sys/stat.h>

/* Crash and fault injection for the recovery tests (Dec 30, 2026 review). Both are
 * inert unless the environment names a point: PCHIE_PET_CRASH_AT ends the process
 * at that point, exactly as a power loss would, and PCHIE_PET_FAIL_AT makes the
 * named write fail once. */
static bool inject_at(const char *var, const char *point)
{
	const char *want = getenv(var);
	return want && strcmp(want, point) == 0;
}
static void crash_at(const char *point)
{
	if(inject_at("PCHIE_PET_CRASH_AT", point)) _exit(86);
}

static const char DEFAULT_PERSONA[] = "You are a small, friendly Tensor Pet. Reply in one short sentence.";
static const char SITTING_FILE[] = "sitting.pchie";

/* ---- small file helpers ---- */
static bool path_join(char *out, size_t cap, const char *dir, const char *name)
{
	const int n = snprintf(out, cap, "%s/%s", dir, name);
	return n > 0 && (size_t)n < cap;
}

static void make_dir(const char *d)
{
#if defined(_WIN32)
	(void)_mkdir(d);
#else
	(void)mkdir(d, 0700);
#endif
}

/* Push a stream's bytes to the disk before returning (the standard pillars.c
 * already holds its own writes to). Best effort on exotic filesystems: a flush
 * failure is reported, a sync the OS refuses is not retried forever. */
static bool flush_durable(FILE *f)
{
	if(fflush(f) != 0) return false;
#if defined(_WIN32)
	return _commit(_fileno(f)) == 0;
#else
	return fsync(fileno(f)) == 0;
#endif
}

/* Push a folder itself to the disk after a rename inside it, so the rename is
 * durable too. Best effort: some filesystems cannot sync a folder at all. */
static bool sync_parent_dir(const char *path)
{
#if !defined(_WIN32)
	char dir[1100];
	const int n = snprintf(dir, sizeof dir, "%s", path);
	if(n <= 0 || (size_t)n >= sizeof dir) return false;
	char *slash = strrchr(dir, '/');
	if(!slash)
	{
		/* A bare filename lives in the current directory. */
		dir[0] = '.';
		dir[1] = '\0';
	}
	else if(slash == dir)
		slash[1] = '\0';
	else
		*slash = '\0';
	const int fd = open(dir, O_RDONLY);
	if(fd < 0) return false;
	/* E-003: the directory sync result is reported to callers that can
	 * propagate it, not swallowed. */
	bool ok = fsync(fd) == 0;
	close(fd);
	return ok;
#else
	(void)path;
	return true;
#endif
}

static unsigned long proc_id(void)
{
#if defined(_WIN32)
	return (unsigned long)GetCurrentProcessId();
#else
	return (unsigned long)getpid();
#endif
}

/* Staging names carry the process id and a per-process counter (code review
 * H2, Dec 9, 2026): two writers can never collide on the same temp file, and
 * a crashed writer's leftover is recognisably its own. */
static unsigned g_tmp_seq = 0;
static bool tmp_name(const char *path, char *out, size_t cap)
{
	const int n = snprintf(out, cap, "%s.tmp-%lu-%u", path, proc_id(), ++g_tmp_seq);
	return n > 0 && (size_t)n < cap;
}

static bool replace_file(const char *tmp, const char *path)
{
#if defined(_WIN32)
	/* Windows rename() will not replace an existing file. */
	return MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
	return rename(tmp, path) == 0;
#endif
}

/* Whole small file into a NUL-terminated buffer; NULL if missing or over cap.
 * Only ENOENT counts as missing (code review M1, Dec 9, 2026): a file that is
 * there but unreadable is an error, never a fresh start. */
static char *read_small(const char *path, size_t cap, size_t *len_out, bool *missing)
{
	*missing = false;
	errno = 0;
	FILE *f = fopen(path, "rb");
	if(!f)
	{
		*missing = errno == ENOENT;
		return NULL;
	}
	char *buf = malloc(cap + 1);
	if(!buf)
	{
		fclose(f);
		return NULL;
	}
	size_t n = fread(buf, 1, cap + 1, f);
	const bool bad = ferror(f) || n > cap;
	fclose(f);
	if(bad)
	{
		free(buf);
		return NULL;
	}
	buf[n] = '\0';
	*len_out = n;
	return buf;
}

static int hexval(char c)
{
	if(c >= '0' && c <= '9') return c - '0';
	if(c >= 'a' && c <= 'f') return c - 'a' + 10;
	return -1;
}
/* Lower-case hex only, exactly 2n characters. */
static bool parse_hex(const char *s, size_t nbytes, uint8_t *out)
{
	for(size_t i = 0; i < nbytes; ++i)
	{
		const int hi = hexval(s[2 * i]), lo = hi < 0 ? -1 : hexval(s[2 * i + 1]);
		if(hi < 0 || lo < 0) return false;
		out[i] = (uint8_t)(hi << 4 | lo);
	}
	return true;
}

static void sitting_text(char *out, size_t cap, uint64_t sitting, const uint8_t head[32], size_t records)
{
	char hx[65];
	pchie_pet_hex(head, 32, hx);
	snprintf(out, cap, "PCHIE-SITTING 1\nsitting %llu\nhead %s\nrecords %llu\nEND\n", (unsigned long long)sitting, hx,
			 (unsigned long long)records);
}

/* sitting.pchie: present or not; when present it must be byte-for-byte canonical. */
static bool
read_sitting(const char *dir, bool *present, uint64_t *sitting, uint8_t head[32], size_t *records, pchie_err *err)
{
	char path[1100];
	*present = false;
	if(!path_join(path, sizeof path, dir, SITTING_FILE))
	{
		if(err) pchie_err_set(err, "pet session: self folder path too long");
		return false;
	}
	size_t len = 0;
	bool missing = false;
	char *buf = read_small(path, 512, &len, &missing);
	if(!buf)
	{
		if(missing) return true;
		if(err) pchie_err_set(err, "pet session: %s could not be read", path);
		return false;
	}
	unsigned long long sn = 0, rc = 0;
	char hx[65] = {0};
	const bool parsed = sscanf(buf, "PCHIE-SITTING 1 sitting %llu head %64s records %llu", &sn, hx, &rc) == 3 &&
						strlen(hx) == 64 && parse_hex(hx, 32, head) && sn >= 1;
	bool canonical = false;
	if(parsed)
	{
		char again[256];
		sitting_text(again, sizeof again, sn, head, (size_t)rc);
		canonical = strlen(again) == len && memcmp(again, buf, len) == 0;
	}
	free(buf);
	if(!canonical)
	{
		if(err) pchie_err_set(err, "pet session: %s is not a canonical sitting record; refusing to link to it", path);
		return false;
	}
	*present = true;
	*sitting = sn;
	*records = (size_t)rc;
	return true;
}

static bool write_atomic_text(const char *path, const char *text, pchie_err *err)
{
	char tmp[1200];
	if(!tmp_name(path, tmp, sizeof tmp))
	{
		if(err) pchie_err_set(err, "pet session: path too long");
		return false;
	}
	FILE *f = fopen(tmp, "wb");
	if(!f)
	{
		if(err) pchie_err_set(err, "pet session: cannot write %s", tmp);
		return false;
	}
	const size_t n = strlen(text);
	bool ok = fwrite(text, 1, n, f) == n;
	if(ok) ok = flush_durable(f);
	ok = fclose(f) == 0 && ok;
	if(ok) ok = replace_file(tmp, path);
	if(ok)
		ok = sync_parent_dir(path); /* E-003: a failed directory sync fails the write */
	else
		remove(tmp);
	if(!ok && err) pchie_err_set(err, "pet session: could not replace %s", path);
	return ok;
}

static bool journal_path(const pchie_pet_session *ps, uint64_t sitting, char *out, size_t cap)
{
	char name[64];
	snprintf(name, sizeof name, "journal-sitting-%04llu.jsonl", (unsigned long long)sitting);
	return path_join(out, cap, ps->self_dir, name);
}

/* ---- persistence state that has no home in the public struct ----
 * The writer lock, the committed generation and the journal flush watermark,
 * keyed by session pointer (a session must not move in memory anyway: the
 * journal observer keeps a pointer into it). One slot per live session.
 * The slot list and the temp-name counter are not synchronized: sessions are
 * driven from one coordinator thread, and must not be opened, saved or closed
 * from two threads at once. */
typedef struct persist_slot
{
	const pchie_pet_session *ps;
	int lock_fd;			/* POSIX writer lock fd, -1 when none */
	void *lock_handle;		/* Windows writer lock HANDLE, NULL when none */
	uint64_t generation;	/* the last generation this session committed (0: none) */
	uint64_t flush_sitting; /* the sitting the journal watermark belongs to */
	size_t flushed_records; /* journal records known durable in that sitting's file */
	uint64_t flushed_bytes; /* that file's size at the watermark */
	bool pillars_staged;	/* the pillars on disk already hold this session's live pillar state for the next commit */
	struct persist_slot *next;
} persist_slot;
static persist_slot *g_slots = NULL;

static persist_slot *slot_for(const pchie_pet_session *ps, bool create)
{
	for(persist_slot *s = g_slots; s; s = s->next)
		if(s->ps == ps) return s;
	if(!create) return NULL;
	persist_slot *s = calloc(1, sizeof *s);
	if(!s) return NULL;
	s->ps = ps;
	s->lock_fd = -1;
	s->next = g_slots;
	g_slots = s;
	return s;
}

static void slot_release(const pchie_pet_session *ps)
{
	persist_slot **link = &g_slots;
	while(*link && (*link)->ps != ps)
		link = &(*link)->next;
	if(!*link) return;
	persist_slot *s = *link;
	*link = s->next;
#if defined(_WIN32)
	if(s->lock_handle) CloseHandle((HANDLE)s->lock_handle);
#else
	if(s->lock_fd >= 0) close(s->lock_fd);
#endif
	free(s);
}

/* One authorized writer per identity (code review H2, Dec 9, 2026): an
 * OS-backed lock on writer.lock in the self folder, taken when the self comes
 * home and held until the session closes. The OS releases it if the process
 * dies, so a crashed writer never leaves a stale lock behind. Taking it again
 * for the same session is a no-op, so a failed load_self may be retried. */
static const char WRITER_FILE[] = "writer.lock";
static bool acquire_writer(pchie_pet_session *ps, persist_slot *slot, pchie_err *err)
{
	if(slot->lock_fd >= 0 || slot->lock_handle) return true;
	char path[1100];
	if(!path_join(path, sizeof path, ps->self_dir, WRITER_FILE))
	{
		if(err) pchie_err_set(err, "pet session: self folder path too long");
		return false;
	}
#if defined(_WIN32)
	HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if(h == INVALID_HANDLE_VALUE)
	{
		if(err)
			pchie_err_set(err,
						  "pet session: another live session owns the self in %s, or its writer lock cannot be taken; "
						  "refusing a second writer",
						  ps->self_dir);
		return false;
	}
	slot->lock_handle = (void *)h;
#else
	const int fd = open(path, O_CREAT | O_RDWR, 0600);
	if(fd < 0)
	{
		if(err) pchie_err_set(err, "pet session: cannot open the writer lock %s", path);
		return false;
	}
	if(flock(fd, LOCK_EX | LOCK_NB) != 0)
	{
		close(fd);
		if(err)
			pchie_err_set(err,
						  "pet session: another live session owns the self in %s, or its writer lock cannot be taken; "
						  "refusing a second writer",
						  ps->self_dir);
		return false;
	}
	slot->lock_fd = fd;
#endif
	return true;
}

/* ---- the pillars on disk: digest, snapshot, restore ----
 * The five pillar files, in pillar order (pillars.h). The digest names the
 * pillar state of one generation; the snapshot in prev-gen/ retains the
 * previous committed generation so a torn later save can be rolled back. */
static const char *const PILLAR_FILES[PCHIE_PILLAR_COUNT] = {"personality.pchie", "preferences.pchie", "memory.pchie",
															 "mood.pchie", "emotion.pchie"};
static const char PREV_GEN_DIR[] = "prev-gen";
static bool read_checkpoint(const char *dir, bool *present, uint64_t *generation, uint64_t *sitting, uint8_t head[32],
							size_t *records, uint8_t pillars[32], pchie_err *err);

/* SHA-256 over the five pillar files of dir, each framed by its byte length
 * (a missing file hashes as a sentinel length). A file that is there but
 * unreadable fails closed, like every other read here. */
static bool pillars_digest(const char *dir, uint8_t out[32], pchie_err *err)
{
	pchie_sha256_ctx s;
	pchie_sha256_init(&s);
	for(size_t i = 0; i < PCHIE_PILLAR_COUNT; ++i)
	{
		char path[1100];
		if(!path_join(path, sizeof path, dir, PILLAR_FILES[i]))
		{
			if(err) pchie_err_set(err, "pet session: self folder path too long");
			return false;
		}
		errno = 0;
		FILE *f = fopen(path, "rb");
		if(!f)
		{
			if(errno != ENOENT)
			{
				if(err) pchie_err_set(err, "pet session: %s could not be read", path);
				return false;
			}
			const uint8_t missing[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
			pchie_sha256_update(&s, missing, 8);
			continue;
		}
		bool ok = fseek(f, 0, SEEK_END) == 0;
		/* 64-bit offsets: long is 32 bits on Windows, so ftell fails past 2 GiB. */
#if defined(_WIN32)
		const long long size = ok ? _ftelli64(f) : -1;
#else
		const long long size = ok ? (long long)ftell(f) : -1;
#endif
		ok = ok && size >= 0 && fseek(f, 0, SEEK_SET) == 0;
		if(ok)
		{
			uint8_t frame[8];
			const uint64_t v = (uint64_t)size;
			for(int k = 0; k < 8; ++k)
				frame[k] = (uint8_t)(v >> (56 - 8 * k));
			pchie_sha256_update(&s, frame, 8);
			uint8_t buf[8192];
			long long left = size;
			while(ok && left > 0)
			{
				const size_t want = left > (long long)sizeof buf ? sizeof buf : (size_t)left;
				const size_t got = fread(buf, 1, want, f);
				if(got == 0)
					ok = false;
				else
				{
					pchie_sha256_update(&s, buf, got);
					left -= (long long)got;
				}
			}
		}
		fclose(f);
		if(!ok)
		{
			if(err) pchie_err_set(err, "pet session: %s could not be read", path);
			return false;
		}
	}
	pchie_sha256_final(&s, out);
	return true;
}

/* Copy one file durably: the bytes go to a unique sibling temp file, are synced,
 * and only then replace the target, so a crash mid-copy leaves the old copy whole. */
static bool copy_path(const char *from, const char *to)
{
	FILE *a = fopen(from, "rb");
	if(!a) return false;
	char tmp[1200];
	if(!tmp_name(to, tmp, sizeof tmp))
	{
		fclose(a);
		return false;
	}
	FILE *b = fopen(tmp, "wb");
	if(!b)
	{
		fclose(a);
		return false;
	}
	bool ok = true;
	uint8_t buf[8192];
	size_t n;
	while((n = fread(buf, 1, sizeof buf, a)) > 0)
		if(fwrite(buf, 1, n, b) != n)
		{
			ok = false;
			break;
		}
	if(ferror(a)) ok = false;
	if(ok) ok = flush_durable(b);
	ok = fclose(b) == 0 && ok;
	fclose(a);
	if(ok) ok = replace_file(tmp, to);
	if(!ok) remove(tmp);
	return ok;
}

/* True when path names an existing folder. */
static bool dir_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR;
}

/* Sync the retained generation's folder after its files were replaced. */
static bool sync_dir(const char *dir)
{
#if !defined(_WIN32)
	const int fd = open(dir, O_RDONLY);
	if(fd < 0) return false;
	const bool ok = fsync(fd) == 0;
	close(fd);
	return ok;
#else
	(void)dir;
	return true;
#endif
}

/* Retain the pillars exactly as they stand (the last committed generation)
 * in prev-gen/, before a turn saves over them.
 * The live files are the last committed generation only while no save is
 * outstanding. After a save whose checkpoint did not land, they hold the
 * uncommitted (or, after a failed save, mixed) state, and the committed
 * generation survives only in prev-gen/. Copying the live files over it then
 * would destroy the one copy a later crash can roll back to, so when a
 * checkpoint exists and the live files do not match it, prev-gen/ is kept. */
static bool snapshot_pillars(pchie_pet_session *ps, pchie_err *err)
{
	char dir[1100];
	if(!path_join(dir, sizeof dir, ps->self_dir, PREV_GEN_DIR))
	{
		if(err) pchie_err_set(err, "pet session: self folder path too long");
		return false;
	}
	{
		bool ck_present = false;
		uint64_t gen = 0, sitting = 0;
		size_t records = 0;
		uint8_t head[32], ck_pillars[32], live[32];
		if(!read_checkpoint(ps->self_dir, &ck_present, &gen, &sitting, head, &records, ck_pillars, err)) return false;
		if(ck_present)
		{
			if(!pillars_digest(ps->self_dir, live, err)) return false;
			if(memcmp(live, ck_pillars, 32) != 0) return true; /* prev-gen/ still holds the committed generation */
		}
	}
	make_dir(dir);
	for(size_t i = 0; i < PCHIE_PILLAR_COUNT; ++i)
	{
		char src[1100], dst[1100];
		if(!path_join(src, sizeof src, ps->self_dir, PILLAR_FILES[i]) ||
		   !path_join(dst, sizeof dst, dir, PILLAR_FILES[i]))
		{
			if(err) pchie_err_set(err, "pet session: self folder path too long");
			return false;
		}
		errno = 0;
		FILE *probe = fopen(src, "rb");
		if(!probe)
		{
			if(errno == ENOENT)
			{
				remove(dst); /* the retained generation has no such pillar either */
				continue;
			}
			if(err) pchie_err_set(err, "pet session: %s could not be read", src);
			return false;
		}
		fclose(probe);
		if(!copy_path(src, dst))
		{
			if(err) pchie_err_set(err, "pet session: could not retain the current pillars in %s", dir);
			return false;
		}
	}
	if(!sync_dir(dir))
	{
		if(err) pchie_err_set(err, "pet session: could not sync the retained generation in %s", dir);
		return false;
	}
	return true;
}

/* Roll the pillars back to the generation the checkpoint names, from the
 * retained copy in prev-gen/. The retained copy is only trusted once its own
 * digest matches the checkpoint. */
static bool restore_pillars(pchie_pet_session *ps, const uint8_t want[32], pchie_err *err)
{
	char dir[1100];
	if(!path_join(dir, sizeof dir, ps->self_dir, PREV_GEN_DIR))
	{
		if(err) pchie_err_set(err, "pet session: self folder path too long");
		return false;
	}
	uint8_t kept[32];
	if(!pillars_digest(dir, kept, err)) return false;
	if(memcmp(kept, want, 32) != 0)
	{
		if(err)
			pchie_err_set(err,
						  "pet session: the pillars in %s match neither the committed checkpoint nor the retained "
						  "previous generation; refusing to load a mixed-generation self",
						  ps->self_dir);
		return false;
	}
	for(size_t i = 0; i < PCHIE_PILLAR_COUNT; ++i)
	{
		char src[1100], dst[1100];
		if(!path_join(src, sizeof src, dir, PILLAR_FILES[i]) ||
		   !path_join(dst, sizeof dst, ps->self_dir, PILLAR_FILES[i]))
		{
			if(err) pchie_err_set(err, "pet session: self folder path too long");
			return false;
		}
		errno = 0;
		FILE *probe = fopen(src, "rb");
		if(!probe)
		{
			if(errno == ENOENT)
			{
				remove(dst); /* the committed generation has no such pillar */
				continue;
			}
			if(err) pchie_err_set(err, "pet session: %s could not be read", src);
			return false;
		}
		fclose(probe);
		if(!copy_path(src, dst))
		{
			if(err) pchie_err_set(err, "pet session: could not restore the pillars from %s", dir);
			return false;
		}
	}
	uint8_t now[32];
	if(!pillars_digest(ps->self_dir, now, err)) return false;
	if(memcmp(now, want, 32) != 0)
	{
		if(err)
			pchie_err_set(
				err, "pet session: the restored pillars still do not match the committed checkpoint; refusing to load");
		return false;
	}
	return true;
}

/* True when every pillar file on disk holds exactly the live pillar state, compared by
 * the same canonical digest the pillar module computes for each pillar. */
static bool live_pillars_on_disk(pchie_pet_session *ps)
{
	for(int k = 0; k < PCHIE_PILLAR_COUNT; ++k)
	{
		char path[1100];
		if(!path_join(path, sizeof path, ps->self_dir, PILLAR_FILES[k])) return false;
		FILE *f = fopen(path, "rb");
		if(!f) return false;
		pchie_sha256_ctx c;
		pchie_sha256_init(&c);
		uint8_t buf[8192], filed[32], live[32];
		size_t n;
		bool ok = true;
		while((n = fread(buf, 1, sizeof buf, f)) > 0)
			pchie_sha256_update(&c, buf, n);
		if(ferror(f)) ok = false;
		fclose(f);
		if(!ok) return false;
		pchie_sha256_final(&c, filed);
		pchie_pillars_digest(ps->pp, (pchie_pillar_kind)k, live);
		if(memcmp(filed, live, 32) != 0) return false;
	}
	return true;
}

/* ---- the commit checkpoint (code review H1, Dec 9, 2026) ----
 * checkpoint.pchie is the single commit manifest of a generation: refresh
 * stages the journal, the sitting record and (in a turn, before it) the
 * pillars, and writes the checkpoint LAST, atomically. A crash before it
 * lands leaves the previous generation's checkpoint in place, and load
 * recovers that generation whole. With no checkpoint (a self saved before
 * checkpoints existed) load follows the sitting record exactly as it used
 * to, so old saves keep working untouched. */
static const char CHECKPOINT_FILE[] = "checkpoint.pchie";

static void checkpoint_text(char *out,
							size_t cap,
							uint64_t generation,
							uint64_t sitting,
							const uint8_t head[32],
							size_t records,
							const uint8_t pillars[32])
{
	char hx[65], px[65];
	pchie_pet_hex(head, 32, hx);
	pchie_pet_hex(pillars, 32, px);
	snprintf(out, cap, "PCHIE-CHECKPOINT 1\ngeneration %llu\nsitting %llu\nhead %s\nrecords %llu\npillars %s\nEND\n",
			 (unsigned long long)generation, (unsigned long long)sitting, hx, (unsigned long long)records, px);
}

/* checkpoint.pchie: present or not; when present it must be byte-for-byte canonical. */
static bool read_checkpoint(const char *dir,
							bool *present,
							uint64_t *generation,
							uint64_t *sitting,
							uint8_t head[32],
							size_t *records,
							uint8_t pillars[32],
							pchie_err *err)
{
	char path[1100];
	*present = false;
	if(!path_join(path, sizeof path, dir, CHECKPOINT_FILE))
	{
		if(err) pchie_err_set(err, "pet session: self folder path too long");
		return false;
	}
	size_t len = 0;
	bool missing = false;
	char *buf = read_small(path, 1024, &len, &missing);
	if(!buf)
	{
		if(missing) return true;
		if(err) pchie_err_set(err, "pet session: %s could not be read", path);
		return false;
	}
	unsigned long long gn = 0, sn = 0, rc = 0;
	char hx[65] = {0}, px[65] = {0};
	const bool parsed =
		sscanf(buf, "PCHIE-CHECKPOINT 1 generation %llu sitting %llu head %64s records %llu pillars %64s", &gn, &sn, hx,
			   &rc, px) == 5 &&
		strlen(hx) == 64 && strlen(px) == 64 && parse_hex(hx, 32, head) && parse_hex(px, 32, pillars) && gn >= 1 &&
		sn >= 1;
	bool canonical = false;
	if(parsed)
	{
		char again[512];
		checkpoint_text(again, sizeof again, gn, sn, head, (size_t)rc, pillars);
		canonical = strlen(again) == len && memcmp(again, buf, len) == 0;
	}
	free(buf);
	if(!canonical)
	{
		if(err) pchie_err_set(err, "pet session: %s is not a canonical checkpoint; refusing to trust it", path);
		return false;
	}
	*present = true;
	*generation = gn;
	*sitting = sn;
	*records = (size_t)rc;
	return true;
}

/* Write the commit manifest for the state just staged, and remember the new
 * generation. The pillars are hashed as they stand on disk right now. */
static bool write_checkpoint(pchie_pet_session *ps, persist_slot *slot, pchie_err *err)
{
	char path[1100];
	if(!path_join(path, sizeof path, ps->self_dir, CHECKPOINT_FILE))
	{
		if(err) pchie_err_set(err, "pet session: self folder path too long");
		return false;
	}
	uint8_t digest[32];
	if(!pillars_digest(ps->self_dir, digest, err)) return false;
	const uint64_t generation = (slot ? slot->generation : 0) + 1;
	char text[512];
	checkpoint_text(text, sizeof text, generation, ps->sitting, ps->shown.head, ps->shown.records, digest);
	if(ps->turns > 0 && inject_at("PCHIE_PET_FAIL_AT", "checkpoint"))
	{
		if(err) pchie_err_set(err, "pet session: could not replace %s", path);
		return false;
	}
	if(!write_atomic_text(path, text, err)) return false;
	crash_at("after-checkpoint");
	if(slot)
	{
		slot->generation = generation;
		slot->pillars_staged = false; /* this commit consumed the staging; the next one stages afresh */
	}
	return true;
}

/* ---- incremental journal writes (roadmap section 6, Dec 9, 2026) ----
 * A refresh used to rewrite the sitting's whole journal file every time.
 * Within a sitting the journal only grows, so refresh now APPENDS the records
 * sealed since the last flush and leaves the rest of the file alone. The
 * watermark (records + exact byte size) is trusted only while the file on
 * disk is exactly as long as this session left it; any surprise (a torn
 * append, an outside hand, a lost file) falls back to the full atomic
 * rewrite, which replaces whatever is there. Appended lines are formatted
 * with the very helpers pchie_pet_write_jsonl uses, so an appended file is
 * byte-for-byte the file a full rewrite would have written. */
static bool file_size(const char *path, uint64_t *size, bool *exists)
{
	*exists = false;
	errno = 0;
	FILE *f = fopen(path, "rb");
	if(!f) return errno == ENOENT;
	bool ok = fseek(f, 0, SEEK_END) == 0;
#if defined(_WIN32)
	const long long end = ok ? _ftelli64(f) : -1;
#else
	const long long end = ok ? (long long)ftell(f) : -1;
#endif
	ok = ok && end >= 0;
	fclose(f);
	if(!ok) return false;
	*size = (uint64_t)end;
	*exists = true;
	return true;
}

static bool append_records(pchie_pet_session *ps, const char *jp, size_t from, pchie_err *err)
{
	FILE *f = fopen(jp, "ab");
	if(!f)
	{
		if(err) pchie_err_set(err, "pet session: cannot append to the journal %s", jp);
		return false;
	}
	char desc[2048];
	for(size_t i = from; i < ps->log.n; ++i)
	{
		const pchie_pet_rec *r = &ps->log.v[i];
		char rh[65];
		pchie_pet_hex(r->head, 32, rh);
		char *ph = malloc(r->len * 2 + 1);
		if(!ph)
		{
			fclose(f);
			if(err) pchie_err_set(err, "pet session: out of memory");
			return false;
		}
		pchie_pet_hex(r->payload, r->len, ph);
		pchie_pet_describe(r, desc, sizeof desc);
		fprintf(f, "{\"seq\":%zu,\"kind\":%u,\"event\":\"%s\",\"head\":\"%s\",\"what\":", i + 1, r->kind,
				pchie_pet_event_name(r), rh);
		pchie_pet_json_str(f, desc, strlen(desc));
		fprintf(f, ",\"payload_hex\":\"%s\"}\n", ph);
		free(ph);
	}
	bool ok = !ferror(f);
	if(ok) ok = flush_durable(f);
	ok = fclose(f) == 0 && ok;
	if(!ok && err) pchie_err_set(err, "pet session: could not append to the journal %s", jp);
	return ok;
}

static bool flush_journal(pchie_pet_session *ps, const char *jp, pchie_err *err)
{
	persist_slot *slot = slot_for(ps, true);
	const size_t want = ps->log.n;
	if(slot && !ps->log.oom && slot->flush_sitting == ps->sitting && slot->flushed_records <= want)
	{
		uint64_t size = 0;
		bool exists = false;
		if(file_size(jp, &size, &exists) && exists && size == slot->flushed_bytes)
		{
			if(slot->flushed_records == want) return true; /* nothing new to stage */
			if(!append_records(ps, jp, slot->flushed_records, err)) return false;
			uint64_t now = 0;
			bool there = false;
			if(file_size(jp, &now, &there) && there)
			{
				slot->flushed_records = want;
				slot->flushed_bytes = now;
			}
			else
			{
				slot->flush_sitting = 0; /* distrust the watermark; rewrite next time */
			}
			return true;
		}
	}
	if(!pchie_pet_session_write_journal(ps, jp, err)) return false;
	if(slot)
	{
		uint64_t size = 0;
		bool exists = false;
		slot->flush_sitting = ps->sitting;
		slot->flushed_records = want;
		slot->flushed_bytes = 0;
		if(file_size(jp, &size, &exists) && exists)
			slot->flushed_bytes = size;
		else
			slot->flush_sitting = 0;
	}
	return true;
}

/* ---- adopting the previous sitting's journal at load ----
 * The chain verifier below is the only judge: it recomputes every record.
 * Load adds generation semantics around it (code review H1, Dec 9, 2026):
 * the journal may stand AHEAD of the committed checkpoint (a crash between
 * the journal write and the commit), in which case the committed prefix is
 * adopted and the uncommitted tail is left unlinked; and a journal written
 * by appends may end in a torn fragment (a crash mid-append), which is not a
 * record at all and is trimmed before the verifier judges again. A complete
 * line is never trimmed, and a journal that fails verification for any other
 * reason refuses the link, exactly as before. */
static long read_line_dyn(FILE *f, char **buf, size_t *cap)
{
	size_t n = 0;
	for(;;)
	{
		if(n + 1 >= *cap)
		{
			const size_t bigger = *cap ? *cap * 2 : 256;
			char *nb = realloc(*buf, bigger);
			if(!nb) return -2;
			*buf = nb;
			*cap = bigger;
		}
		if(!fgets(*buf + n, (int)(*cap - n), f))
		{
			if(n == 0) return -1; /* EOF, nothing read */
			break;				  /* EOF after an unterminated line */
		}
		n += strlen(*buf + n);
		if(n && (*buf)[n - 1] == '\n') break;
		if(feof(f)) break;
	}
	return (long)n;
}

/* The head a journal file states after its recno-th record (1-based). Only
 * trusted because the caller runs the full verifier over the file first:
 * the verifier recomputes every stated head, this only reads one back. */
static bool stated_head_at(const char *path, size_t recno, uint8_t out[32], pchie_err *err)
{
	if(recno == 0)
	{
		memset(out, 0, 32);
		return true;
	}
	FILE *f = fopen(path, "rb");
	if(!f)
	{
		if(err) pchie_err_set(err, "pet session: cannot read %s", path);
		return false;
	}
	char *line = NULL;
	size_t cap = 0;
	bool found = false;
	for(size_t at = 1; at <= recno; ++at)
	{
		const long n = read_line_dyn(f, &line, &cap);
		if(n < 0) break;
		if(at == recno)
		{
			const char *hd = strstr(line, "\"head\":\"");
			found = hd && parse_hex(hd + 8, 32, out);
		}
	}
	free(line);
	fclose(f);
	if(!found && err) pchie_err_set(err, "pet session: %s does not state a head at record %zu", path, recno);
	return found;
}

/* Repair a torn append fragment, the bytes after the file's last newline,
 * ONLY by the backup-first protocol (E-006, mirroring the CITED bolt-vsr
 * CONF-1 shape and this tree's pchie_neml_journal_repair_tail): the complete
 * original file is preserved in a separate timestamped copy first, the
 * preservation is recorded in a sibling record file, and truncation happens
 * only after both writes succeed. If preservation fails, repair refuses and
 * the journal is left byte-identical: there is no in-place silent repair
 * path in this module. False when there is nothing to trim (the file is
 * whole lines throughout, or empty), in which case a verification failure
 * is genuine corruption. */
static bool repair_tail(const char *path)
{
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	uint8_t *all = NULL;
	size_t size = 0, capb = 0;
	long long last_nl = -1;
	uint8_t buf[8192];
	size_t n;
	while((n = fread(buf, 1, sizeof buf, f)) > 0)
	{
		for(size_t i = 0; i < n; ++i)
			if(buf[i] == '\n') last_nl = (long long)(size + i);
		if(size + n > capb)
		{
			const size_t nc = capb ? capb * 2 : 16384;
			if(nc < size + n)
			{
				free(all);
				fclose(f);
				return false;
			}
			uint8_t *nb = (uint8_t *)realloc(all, nc);
			if(!nb)
			{
				free(all);
				fclose(f);
				return false;
			}
			all = nb;
			capb = nc;
		}
		memcpy(all + size, buf, n);
		size += n;
	}
	const bool read_bad = ferror(f) != 0;
	fclose(f);
	if(read_bad || last_nl < 0 || (uint64_t)(last_nl + 1) == (uint64_t)size)
	{
		free(all);
		return false;
	}
	/* Preserve the original bytes, in full, before cutting anything. */
	char stamp[32] = {0};
	const time_t now = time(NULL);
	struct tm tmv = {0};
#if defined(_WIN32)
	gmtime_s(&tmv, &now);
#else
	gmtime_r(&now, &tmv);
#endif
	strftime(stamp, sizeof stamp, "%Y%m%dT%H%M%SZ", &tmv);
	char backup[1200] = {0};
	bool preserved = false;
	for(int k = 0; k < 100 && !preserved; ++k)
	{
		const int w = snprintf(backup, sizeof backup, "%s.torn-%s-%d.preserved", path, stamp, k);
		if(w < 0 || (size_t)w >= sizeof backup) break;
		FILE *bf = fopen(backup, "wbx");
		if(!bf) continue;
		const bool wrote = fwrite(all, 1, size, bf) == size;
		bool ok = wrote && flush_durable(bf);
		if(fclose(bf) != 0) ok = false;
		if(!ok)
		{
			free(all);
			return false; /* preservation failed: refuse, journal untouched */
		}
		preserved = true;
	}
	if(!preserved)
	{
		free(all);
		return false;
	}
	/* Record the preservation next to the copy, so the repair is auditable. */
	{
		char rec[1300] = {0};
		const int w = snprintf(rec, sizeof rec, "%s.record.txt", backup);
		if(w < 0 || (size_t)w >= sizeof rec)
		{
			free(all);
			return false;
		}
		FILE *rf = fopen(rec, "wx");
		if(!rf)
		{
			free(all);
			return false;
		}
		const bool ok =
			fprintf(rf, "pet-journal-repair/1\njournal=%s\npreserved=%s\noriginal_bytes=%zu\nkept_bytes=%lld\n", path,
					backup, size, last_nl + 1) >= 0 &&
			flush_durable(rf);
		if(fclose(rf) != 0 || !ok)
		{
			free(all);
			return false;
		}
	}
	free(all);
#if defined(_WIN32)
	HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if(h == INVALID_HANDLE_VALUE) return false;
	LARGE_INTEGER pos;
	pos.QuadPart = last_nl + 1;
	const bool ok = SetFilePointerEx(h, pos, NULL, FILE_BEGIN) && SetEndOfFile(h);
	CloseHandle(h);
	return ok;
#else
	return truncate(path, (off_t)(last_nl + 1)) == 0;
#endif
}

static uint64_t get_u64be(const uint8_t *p)
{
	uint64_t v = 0;
	for(int i = 0; i < 8; ++i)
		v = v << 8 | p[i];
	return v;
}

/* The model a self was built under (B13 repair, Dec 11, 2026): the previous
 * sitting's journal seals a FEED_HEMI record for every pack seated into a
 * hemisphere, and that record carries the pack's generation. When this
 * session has itself seated a pack, loading a self whose committed journal
 * names a different generation for the same side is refused here, before the
 * pillars are linked: a self may not silently change the model it belongs to.
 * Only the committed prefix of the previous journal is consulted (the first
 * 'records' lines), the last record for a side wins, and a side this session
 * has not seated, or a previous journal that names no pack, carries no
 * binding: the legacy surface stays exactly as open as it was. */
static bool check_previous_pack_identity(pchie_pet_session *ps, const char *jp, size_t records, pchie_err *err)
{
	FILE *f = fopen(jp, "rb");
	if(!f)
	{
		if(err)
			pchie_err_set(err, "pet session: cannot read %s, so its pack identity cannot be checked; refusing to link",
						  jp);
		return false;
	}
	bool found[2] = {false, false};
	uint64_t previous[2] = {0, 0};
	char *line = NULL;
	size_t cap = 0;
	bool ok = true;
	for(size_t at = 0; ok && at < records; ++at)
	{
		if(read_line_dyn(f, &line, &cap) < 0) break;
		const char *ph = strstr(line, "\"payload_hex\":\"");
		if(!ph) continue;
		const char *hx = ph + 15;
		const char *q = strchr(hx, '"');
		if(!q || ((size_t)(q - hx)) % 2 != 0) continue;
		const size_t plen = (size_t)(q - hx) / 2;
		if(plen < 1) continue;
		uint8_t *payload = malloc(plen);
		if(!payload)
		{
			if(err) pchie_err_set(err, "pet session: out of memory");
			ok = false;
			break;
		}
		if(!parse_hex(hx, plen, payload))
		{
			free(payload);
			continue;
		}
		if(payload[0] == PCHIE_META_EV_FEED_HEMI)
		{
			if(plen < 6)
			{
				if(err) pchie_err_set(err, "pet session: %s holds a malformed pack record; refusing to link", jp);
				ok = false;
			}
			else
			{
				const int side = payload[1];
				uint32_t source_len = 0;
				for(int k = 0; k < 4; ++k)
					source_len = source_len << 8 | payload[2 + k];
				const size_t gen_at = 6 + (size_t)source_len + 32;
				if((side != PCHIE_IV_LEFT && side != PCHIE_IV_RIGHT) || gen_at + 8 > plen)
				{
					if(err) pchie_err_set(err, "pet session: %s holds a malformed pack record; refusing to link", jp);
					ok = false;
				}
				else
				{
					found[side] = true;
					previous[side] = get_u64be(payload + gen_at);
				}
			}
		}
		free(payload);
	}
	free(line);
	fclose(f);
	if(!ok) return false;
	static const char *const SIDE_NAMES[2] = {"left", "right"};
	for(int side = 0; side < 2; ++side)
	{
		if(!found[side]) continue;
		const pchie_metacognate_pack_identity *current = pchie_metacognate_system_hemisphere_pack(&ps->sys, side);
		if(!current || !current->loaded) continue;
		if(current->generation != previous[side])
		{
			if(err)
				pchie_err_set(
					err,
					"pet session: the self in %s was built under a different model for the %s hemisphere (generation "
					"%016llx) than the pack now seated (generation %016llx); refusing to load it under a changed model",
					ps->self_dir, SIDE_NAMES[side], (unsigned long long)previous[side],
					(unsigned long long)current->generation);
			return false;
		}
	}
	return true;
}

static bool verify_prev_journal(const char *jp, const uint8_t head[32], size_t records, bool repair_ok, pchie_err *err)
{
	uint8_t replay[32];
	size_t n = 0;
	bool ok = pchie_pet_journal_verify_file(jp, replay, &n, err);
	if(!ok && repair_ok && repair_tail(jp))
	{
		if(err) pchie_err_clear(err);
		ok = pchie_pet_journal_verify_file(jp, replay, &n, err);
	}
	if(!ok) return false;
	if(n < records)
	{
		if(err)
			pchie_err_set(
				err, "pet session: %s replays to %zu records, fewer than the %zu the commit names; refusing to link",
				jp, n, records);
		return false;
	}
	if(n == records)
	{
		if(memcmp(replay, head, 32) != 0)
		{
			if(err)
				pchie_err_set(
					err, "pet session: %s replays to a different head than the commit names; refusing to link", jp);
			return false;
		}
		return true;
	}
	uint8_t prefix[32];
	if(!stated_head_at(jp, records, prefix, err)) return false;
	if(memcmp(prefix, head, 32) != 0)
	{
		if(err)
			pchie_err_set(
				err, "pet session: %s replays past the committed head without passing through it; refusing to link",
				jp);
		return false;
	}
	return true;
}

/* ---- replaying a journal file ---- */
static const char *find_last(const char *hay, const char *end, const char *needle)
{
	const size_t nl = strlen(needle);
	const char *last = NULL;
	for(const char *p = hay; p + nl <= end; ++p)
		if(memcmp(p, needle, nl) == 0) last = p;
	return last;
}

static const char *find_in_line(const char *hay, const char *end, const char *needle)
{
	const size_t nl = strlen(needle);
	for(const char *p = hay; p + nl <= end; ++p)
		if(memcmp(p, needle, nl) == 0) return p;
	return NULL;
}

/* Compare a JSON string in the line with the plain text it must decode to.
 * The writer escapes only quote, backslash, LF, CR, TAB and other control
 * characters (the latter as \u00xx); a \u escape above ASCII is therefore not
 * a line this writer can have produced. */
static bool json_string_matches(const char *p, const char *end, const char *expected)
{
	size_t i = 0;
	while(p < end)
	{
		unsigned char c = (unsigned char)*p++;
		if(c == '"') return expected[i] == '\0';
		if(c == '\\')
		{
			if(p >= end) return false;
			const char esc = *p++;
			if(esc == '"' || esc == '\\')
				c = (unsigned char)esc;
			else if(esc == 'n')
				c = '\n';
			else if(esc == 'r')
				c = '\r';
			else if(esc == 't')
				c = '\t';
			else if(esc == 'u')
			{
				if(p + 4 > end) return false;
				unsigned int code = 0;
				for(int k = 0; k < 4; ++k)
				{
					const int v = hexval(p[k]);
					if(v < 0) return false;
					code = code << 4 | (unsigned int)v;
				}
				p += 4;
				if(code > 0x7f) return false;
				c = (unsigned char)code;
			}
			else
				return false;
		}
		else if(c < 0x20)
			return false;
		if(expected[i] == '\0' || (unsigned char)expected[i] != c) return false;
		++i;
	}
	return false;
}

/* The display fields of a journal line (seq, event, what) are not covered by
 * the chain hash, which is over kind and payload only. They are, however,
 * deterministic functions of the line's position and hashed payload, and the
 * line must end immediately after the payload field. Recomputing them here
 * makes an edit to any of them detectable without changing the journal
 * format, so journals written before this check still verify (B13 repair,
 * Dec 11, 2026). */
static bool journal_line_display_matches(
	const char *line, const char *end, size_t seq, const pchie_pet_rec *rec, const char *payload_close)
{
	static const char SEQ_PREFIX[] = "{\"seq\":";
	if((size_t)(end - line) < sizeof SEQ_PREFIX - 1 || memcmp(line, SEQ_PREFIX, sizeof SEQ_PREFIX - 1) != 0)
		return false;
	const char *p = line + sizeof SEQ_PREFIX - 1;
	if(p >= end || *p < '1' || *p > '9') return false;
	size_t stated = 0;
	while(p < end && *p >= '0' && *p <= '9')
	{
		const size_t digit = (size_t)(*p - '0');
		if(stated > (SIZE_MAX - digit) / 10) return false;
		stated = stated * 10 + digit;
		++p;
	}
	if(stated != seq || p >= end || *p != ',') return false;

	const char *event_key = find_in_line(line, end, "\"event\":\"");
	if(!event_key) return false;
	const char *event = event_key + 9;
	const char *expected_event = pchie_pet_event_name(rec);
	const size_t event_len = strlen(expected_event);
	if((size_t)(end - event) <= event_len || memcmp(event, expected_event, event_len) != 0 || event[event_len] != '"')
		return false;

	const char *what_key = find_in_line(line, end, "\"what\":\"");
	if(!what_key) return false;
	char desc[2048];
	pchie_pet_describe(rec, desc, sizeof desc);
	if(!json_string_matches(what_key + 8, end, desc)) return false;

	return payload_close && payload_close + 1 < end && payload_close[1] == '}' && payload_close + 2 == end;
}

bool pchie_pet_journal_verify_file(const char *path, uint8_t head_out[32], size_t *records_out, pchie_err *err)
{
	size_t len = 0;
	bool missing = false;
	char *buf = read_small(path, (size_t)256 << 20, &len, &missing);
	if(!buf)
	{
		if(err) pchie_err_set(err, "journal replay: cannot read %s", path ? path : "(null)");
		return false;
	}
	uint8_t h[32] = {0};
	size_t n = 0;
	bool ok = true;
	char *line = buf;
	while(ok && *line)
	{
		char *eol = strchr(line, '\n');
		char *end = eol ? eol : line + strlen(line);
		if(end == line)
		{
			line = eol ? eol + 1 : end;
			continue;
		}
		const char *k = strstr(line, "\"kind\":");
		const char *hd = strstr(line, "\"head\":\"");
		const char *ph = find_last(line, end, "\"payload_hex\":\"");
		ok = k && hd && ph && k < end && hd < end;
		unsigned long kind = 0;
		uint8_t claimed[32];
		if(ok)
		{
			char *ke = NULL;
			kind = strtoul(k + 7, &ke, 10);
			ok = ke != k + 7 && hd + 8 + 64 <= end && parse_hex(hd + 8, 32, claimed);
		}
		const char *hx = ok ? ph + 15 : NULL;
		const char *q = ok ? memchr(hx, '"', (size_t)(end - hx)) : NULL;
		ok = ok && q && ((size_t)(q - hx)) % 2 == 0;
		uint8_t *payload = NULL;
		size_t plen = 0;
		if(ok)
		{
			plen = (size_t)(q - hx) / 2;
			payload = malloc(plen ? plen : 1);
			ok = payload && parse_hex(hx, plen, payload);
		}
		if(ok)
		{
			const pchie_chain_record r = {(uint32_t)kind, payload, plen};
			uint8_t hdr[8];
			pchie_record_header(&r, hdr);
			pchie_sha256_ctx s;
			pchie_sha256_init(&s);
			pchie_sha256_update(&s, h, 32);
			pchie_sha256_update(&s, hdr, 8);
			if(plen) pchie_sha256_update(&s, payload, plen);
			pchie_sha256_final(&s, h);
			++n;
			if(memcmp(h, claimed, 32) != 0)
			{
				if(err)
					pchie_err_set(err, "journal replay: record %zu of %s does not reach the head it states", n, path);
				free(payload);
				free(buf);
				return false;
			}
			const pchie_pet_rec rec = {(uint32_t)kind, payload, plen, {0}};
			if(!journal_line_display_matches(line, end, n, &rec, q))
			{
				if(err)
					pchie_err_set(
						err, "journal replay: record %zu of %s does not match the display fields its payload requires",
						n, path);
				free(payload);
				free(buf);
				return false;
			}
		}
		free(payload);
		if(!ok)
		{
			if(err) pchie_err_set(err, "journal replay: line %zu of %s is not a journal record", n + 1, path);
			break;
		}
		line = eol ? eol + 1 : end;
	}
	free(buf);
	if(!ok) return false;
	if(head_out) memcpy(head_out, h, 32);
	if(records_out) *records_out = n;
	return true;
}

/* ---- the session ---- */
bool pchie_pet_session_open(pchie_pet_session *ps,
							pchie_rec_interpreter left,
							pchie_rec_interpreter right,
							pchie_metacognate meta,
							int required_bits,
							pchie_err *err)
{
	if(!ps)
	{
		if(err) pchie_err_set(err, "pet session: no session");
		return false;
	}
	memset(ps, 0, sizeof *ps);
	if(!pchie_metacognate_system_init(&ps->sys, left, right, meta, err)) return false;
	if(!pchie_metacognate_system_require_pack_bits(&ps->sys, required_bits, err))
	{
		pchie_metacognate_system_destroy(&ps->sys);
		return false;
	}
	/* The session must not move in memory after this: the observer keeps a pointer. */
	ps->sys.journal.observer = pchie_pet_rec_log_observe;
	ps->sys.journal.observer_ctx = &ps->log;
	ps->open = true;
	return true;
}

bool pchie_pet_session_seat(
	pchie_pet_session *ps, const char *pack, FILE *progress, pchie_pet_seating *out, pchie_err *err)
{
	return pchie_pet_session_seat_ex(ps, pack, progress, NULL, out, err);
}

bool pchie_pet_session_seat_ex(pchie_pet_session *ps,
							   const char *pack,
							   FILE *progress,
							   const pchie_pet_seat_opts *opts,
							   pchie_pet_seating *out,
							   pchie_err *err)
{
	if(!ps || !ps->open || ps->seated)
	{
		if(err) pchie_err_set(err, "pet session: seat once, on an open session");
		return false;
	}
	pchie_pet_seating local;
	if(!pchie_pet_seat_all_ex(&ps->sys, pack, progress, opts, out ? out : &local, err)) return false;
	ps->seated = true;
	return true;
}

static bool read_state(pchie_pet_session *ps)
{
	pchie_pet_state *st = &ps->shown;
	memset(st, 0, sizeof *st);
	st->sitting = ps->sitting;
	st->linked = ps->linked;
	st->prev_verified = ps->prev_verified;
	memcpy(st->prev_head, ps->prev_head, 32);
	const char *sv = NULL;
	int state = 0;
	/* Each read of a present entry is a journaled pillar act (0x73), inside the record. */
	if(pchie_pillars_get(ps->pp, PCHIE_PILLAR_MOOD, "valence", &sv, &state))
	{
		st->has_valence = true;
		st->valence = atoi(sv);
		st->valence_decided = state == PCHIE_ENTRY_DECIDED;
	}
	if(pchie_pillars_get(ps->pp, PCHIE_PILLAR_MOOD, "arousal", &sv, &state))
	{
		st->has_arousal = true;
		st->arousal = atoi(sv);
		st->arousal_decided = state == PCHIE_ENTRY_DECIDED;
	}
	for(size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i)
		st->has_emotion[i] = pchie_pillars_emotion_get(ps->pp, pchie_pillars_emotion_name(i), &st->emotion[i]);
	st->memory_entries = pchie_pillars_count(ps->pp, PCHIE_PILLAR_MEMORY);
	pchie_metacognate_system_journal_head(&ps->sys, st->head);
	st->records = pchie_metacognate_system_journal_length(&ps->sys);
	return true;
}

bool pchie_pet_session_write_journal(const pchie_pet_session *ps, const char *path, pchie_err *err)
{
	char tmp[1200];
	if(!ps || !path || !tmp_name(path, tmp, sizeof tmp))
	{
		if(err) pchie_err_set(err, "pet session: bad journal path");
		return false;
	}
	FILE *f = fopen(tmp, "wb");
	if(!f)
	{
		if(err) pchie_err_set(err, "pet session: cannot write %s", tmp);
		return false;
	}
	bool ok = pchie_pet_write_jsonl(f, &ps->log);
	if(ok) ok = flush_durable(f);
	ok = fclose(f) == 0 && ok;
	if(ok) ok = replace_file(tmp, path);
	if(ok)
		ok = sync_parent_dir(path); /* E-003: a failed directory sync fails the write */
	else
		remove(tmp);
	if(!ok && err) pchie_err_set(err, "pet session: could not write the journal %s", path);
	return ok;
}

bool pchie_pet_session_refresh(pchie_pet_session *ps, pchie_err *err)
{
	if(!ps || !ps->open || !ps->self_home)
	{
		if(err) pchie_err_set(err, "pet session: the self is not home");
		return false;
	}
	read_state(ps);
	if(!ps->self_dir[0]) return true;
	/* Stage the generation, then commit it: the pillars (retained first), the
	 * journal, then the sitting record that points at it, then the checkpoint
	 * manifest LAST. A crash anywhere before the checkpoint lands recovers the
	 * previous committed generation whole (code review H1, Dec 9, 2026).
	 * The pillar staging lives here, not only in the turn (B13 repair,
	 * Dec 11, 2026): a pillar change made outside a turn (an emotion write,
	 * the load's own proposals) used to be committed by this refresh in the
	 * journal and the checkpoint while the pillar FILES still held the older
	 * bytes, and the checkpoint's pillar digest certified those older bytes,
	 * so the committed generation did not recover the state it named. A commit
	 * now stages every state file it names; the save is journaled like every
	 * pillar act, so the record of the save is part of the generation it
	 * commits. A turn stages the pillars itself before it refreshes and marks
	 * the slot, so the staging happens once per commit either way. */
	persist_slot *slot = slot_for(ps, true);
	if(!slot)
	{
		if(err) pchie_err_set(err, "pet session: out of memory");
		return false;
	}
	/* Always write the current pillar state: a retry after a failed commit may
	 * follow further in-memory changes, which the earlier staging does not hold.
	 * snapshot_pillars keeps the committed copy in prev-gen/ when the live files
	 * are not the committed generation. */
	/* A turn stages the pillars before it refreshes. If that staging still holds the
	 * live state, it is not written again (which would seal five more save records).
	 * If the pillar state changed after the staging, or the staging belongs to a
	 * commit that failed, the current state is written now; snapshot_pillars keeps
	 * the committed copy in prev-gen/ when the live files are not committed. */
	if(!slot->pillars_staged || !live_pillars_on_disk(ps))
	{
		if(!snapshot_pillars(ps, err)) return false;
		if(!pchie_pillars_save(ps->pp, ps->self_dir, err)) return false;
		slot->pillars_staged = true;
	}
	char jp[1100], sp[1100], text[256];
	if(!journal_path(ps, ps->sitting, jp, sizeof jp) || !path_join(sp, sizeof sp, ps->self_dir, SITTING_FILE))
	{
		if(err) pchie_err_set(err, "pet session: self folder path too long");
		return false;
	}
	if(!flush_journal(ps, jp, err)) return false;
	sitting_text(text, sizeof text, ps->sitting, ps->shown.head, ps->shown.records);
	if(!write_atomic_text(sp, text, err)) return false;
	crash_at("after-sitting");
	return write_checkpoint(ps, slot, err);
}

bool pchie_pet_session_load_self(pchie_pet_session *ps, const char *self_dir, const char *persona, pchie_err *err)
{
	if(!ps || !ps->open || ps->self_home)
	{
		if(err) pchie_err_set(err, "pet session: bring the self home once, on an open session");
		return false;
	}
	if(self_dir && *self_dir)
	{
		if(strlen(self_dir) >= sizeof ps->self_dir - 64)
		{
			if(err) pchie_err_set(err, "pet session: self folder path too long");
			return false;
		}
		snprintf(ps->self_dir, sizeof ps->self_dir, "%s", self_dir);
		make_dir(ps->self_dir);
	}
	/* A failed load may be retried (see acquire_writer): drop what the failed
	 * attempt allocated instead of leaking it. */
	if(ps->pp)
	{
		pchie_metacognate_system_attach_pillars(&ps->sys, NULL);
		pchie_pillars_free(ps->pp);
		ps->pp = NULL;
	}
	ps->pp = pchie_pillars_new();
	if(!ps->pp)
	{
		if(err) pchie_err_set(err, "pet session: out of memory");
		return false;
	}
	pchie_metacognate_system_attach_pillars(&ps->sys, ps->pp);
	ps->sitting = 1;
	if(ps->self_dir[0])
	{
		persist_slot *slot = slot_for(ps, true);
		if(!slot)
		{
			if(err) pchie_err_set(err, "pet session: out of memory");
			return false;
		}
		if(!acquire_writer(ps, slot, err)) return false;
		/* The committed generation, when a checkpoint exists, is the authority
		 * on the previous sitting: the sitting record may stand ahead of it
		 * (a crash between the two writes) but may not contradict it. With no
		 * checkpoint the sitting record rules exactly as it always has. */
		bool ck_present = false;
		uint64_t ck_sitting = 0;
		size_t ck_records = 0;
		uint8_t ck_head[32], ck_pillars[32];
		if(!read_checkpoint(ps->self_dir, &ck_present, &slot->generation, &ck_sitting, ck_head, &ck_records, ck_pillars,
							err))
			return false;
		if(!ck_present)
		{
			/* A self saved before checkpoints existed has no prev-gen/ either. A
			 * missing checkpoint beside a retained generation means the manifest of
			 * a current self was lost, so refuse instead of loading by the sitting
			 * record alone without checking the pillar digest. */
			char prev_dir[1100];
			if(!path_join(prev_dir, sizeof prev_dir, ps->self_dir, PREV_GEN_DIR))
			{
				if(err) pchie_err_set(err, "pet session: self folder path too long");
				return false;
			}
			if(dir_exists(prev_dir))
			{
				if(err)
					pchie_err_set(err, "pet session: %s is missing but %s is present, so this is not an old save; "
									   "refusing to load without the commit checkpoint",
								  CHECKPOINT_FILE, PREV_GEN_DIR);
				return false;
			}
		}
		bool present = false;
		uint64_t prev = 0;
		size_t prev_records = 0;
		uint8_t head[32];
		if(!read_sitting(ps->self_dir, &present, &prev, head, &prev_records, err)) return false;
		if(ck_present)
		{
			/* A crash between the sitting record and the checkpoint leaves the
			 * sitting record naming the next, uncommitted sitting. The checkpoint
			 * is the committed generation, so recover from it and open that next
			 * sitting again. Any other disagreement is refused. */
			if(present && prev != ck_sitting && prev == ck_sitting + 1) present = false;
			if(present && prev != ck_sitting)
			{
				if(err)
					pchie_err_set(
						err,
						"pet session: %s names sitting %llu but the checkpoint names sitting %llu; refusing to link",
						SITTING_FILE, (unsigned long long)prev, (unsigned long long)ck_sitting);
				return false;
			}
			present = true;
			prev = ck_sitting;
			prev_records = ck_records;
			memcpy(head, ck_head, 32);
		}
		if(present)
		{
			char jp[1100];
			if(!journal_path(ps, prev, jp, sizeof jp))
			{
				if(err) pchie_err_set(err, "pet session: self folder path too long");
				return false;
			}
			errno = 0;
			FILE *probe = fopen(jp, "rb");
			if(!probe && errno != ENOENT)
			{
				/* There but unreadable is not "missing": refuse rather than link unchecked. */
				if(err)
					pchie_err_set(
						err,
						"pet session: cannot read %s, so the link to sitting %llu cannot be checked; refusing to link",
						jp, (unsigned long long)prev);
				return false;
			}
			if(!probe)
			{
				/* The previous journal is missing: the link can only be asserted. Say so in
				 * the chain itself, before the linked load names the claimed head (code review
				 * H2, Dec 7, 2026), so the link is never trusted silently. */
				if(!pchie_metacognate_system_note_unverified_link(
					   &ps->sys, prev, head,
					   "the previous sitting's journal file is missing, so this link is not replayed", err))
					return false;
			}
			else
			{
				fclose(probe);
				if(!verify_prev_journal(jp, head, prev_records, ck_present, err)) return false;
				ps->prev_verified = true;
				if(!check_previous_pack_identity(ps, jp, prev_records, err)) return false;
			}
			if(ck_present)
			{
				/* The pillars must be the ones the checkpoint committed; a torn
				 * later save is rolled back from the retained generation. */
				uint8_t digest[32];
				if(!pillars_digest(ps->self_dir, digest, err)) return false;
				if(memcmp(digest, ck_pillars, 32) != 0 && !restore_pillars(ps, ck_pillars, err)) return false;
			}
			if(!pchie_pillars_load_linked_as_is(ps->pp, ps->self_dir, head, err)) return false;
			memcpy(ps->prev_head, head, 32);
			ps->linked = true;
			ps->sitting = prev + 1;
		}
		else if(!pchie_pillars_load_as_is(ps->pp, ps->self_dir, err))
		{
			return false; /* a corrupt pillar fails closed; a missing one loads empty */
		}
	}
	const char *v = NULL;
	const char *voice = persona && *persona ? persona : DEFAULT_PERSONA;
	if(!pchie_pillars_get(ps->pp, PCHIE_PILLAR_PERSONALITY, "voice", &v, NULL))
	{
		if(!pchie_pillars_propose(ps->pp, PCHIE_PILLAR_PERSONALITY, "voice", voice, err) ||
		   !pchie_pillars_accept(ps->pp, PCHIE_PILLAR_PERSONALITY, "voice", err))
			return false;
	}
	/* Neutral and only PROPOSED, axis by axis: nothing has decided the pet's mood. */
	int mv = 0;
	if(!pchie_pillars_mood_get(ps->pp, "valence", &mv) &&
	   !pchie_pillars_propose(ps->pp, PCHIE_PILLAR_MOOD, "valence", "0", err))
		return false;
	if(!pchie_pillars_mood_get(ps->pp, "arousal", &mv) &&
	   !pchie_pillars_propose(ps->pp, PCHIE_PILLAR_MOOD, "arousal", "0", err))
		return false;
	ps->self_home = true;
	return pchie_pet_session_refresh(ps, err);
}

bool pchie_pet_session_turn(pchie_pet_session *ps, int side, const char *line, pchie_buf *reply, pchie_err *err)
{
	if(!ps || !ps->open || !ps->self_home)
	{
		if(err) pchie_err_set(err, "pet session: the self is not home");
		return false;
	}
	const size_t n = line ? strlen(line) : 0;
	if(n == 0 || n > PCHIE_PET_LINE_CAP)
	{
		if(err) pchie_err_set(err, "pet session: say 1 to %d bytes in one line", PCHIE_PET_LINE_CAP);
		return false;
	}
	for(size_t i = 0; i < n; ++i)
		if((unsigned char)line[i] < 0x20 || line[i] == 0x7f)
		{
			if(err) pchie_err_set(err, "pet session: a line may not hold line breaks or other control characters");
			return false;
		}
	char told[PCHIE_PET_LINE_CAP + 8];
	snprintf(told, sizeof told, "user: %s", line);
	if(!pchie_pillars_remember(ps->pp, told, NULL, 0, err)) return false;
	pchie_rec_reading rd;
	pchie_rec_reading_init(&rd);
	if(!pchie_metacognate_system_sample_pillar(&ps->sys, side, PCHIE_PILLAR_MEMORY, (size_t)-1, &rd, err))
	{
		/* What was said stays said: keep the files in step with the sealed record. */
		pchie_rec_reading_free(&rd);
		pchie_err keep;
		pchie_err_clear(&keep);
		(void)pchie_pet_session_refresh(ps, &keep);
		return false;
	}
	const char *text = pchie_buf_cstr(&rd.text);
	if(!text) text = "";
	const size_t tl = strlen(text);
	/* The own-turn speaker tag is the canonical "being: " (7 bytes; ratified
	 * in bolt, Dec 11, 2026 — see include/pchie_c/pet_session.h). Entries
	 * sealed before the ratification carry the historical "pet: " and are
	 * never rewritten; readers classify both (glimmer_process.c). */
	char *said = malloc(tl + 8);
	bool ok = said != NULL;
	if(ok)
	{
		memcpy(said, "being: ", 7);
		memcpy(said + 7, text, tl + 1);
		ok = pchie_pillars_remember(ps->pp, said, NULL, 0, err);
	}
	else if(err)
	{
		pchie_err_set(err, "pet session: out of memory");
	}
	free(said);
	if(ok && reply) ok = pchie_buf_append(reply, text, tl);
	pchie_rec_reading_free(&rd);
	if(!ok) return false;
	if(ps->self_dir[0])
	{
		/* Retain the committed pillars before saving over them, so a crash
		 * before this turn's checkpoint lands can roll back to them. */
		if(!snapshot_pillars(ps, err)) return false;
		if(!pchie_pillars_save(ps->pp, ps->self_dir, err)) return false;
		crash_at("after-pillars");
		persist_slot *slot = slot_for(ps, false);
		if(slot) slot->pillars_staged = true; /* refresh must not stage them a second time for this commit */
	}
	++ps->turns;
	return pchie_pet_session_refresh(ps, err);
}

const pchie_pet_state *pchie_pet_session_shown(const pchie_pet_session *ps) { return ps ? &ps->shown : NULL; }

bool pchie_pet_session_verify(const pchie_pet_session *ps)
{
	return ps && ps->open && pchie_pet_rec_log_matches(&ps->log, &ps->sys);
}

void pchie_pet_session_close(pchie_pet_session *ps)
{
	if(!ps || !ps->open) return;
	pchie_metacognate_system_destroy(&ps->sys);
	pchie_pillars_free(ps->pp);
	pchie_pet_rec_log_free(&ps->log);
	slot_release(ps); /* the writer lock and the flush watermark go with the session */
	ps->pp = NULL;
	ps->open = ps->seated = ps->self_home = false;
}

/* ---- showing the state ---- */
static const char *entry_state(bool has, bool decided) { return !has ? "unset" : decided ? "DECIDED" : "PROPOSED"; }

bool pchie_pet_state_canonical(const pchie_pet_state *st, pchie_buf *out)
{
	char hx[65], ph[65];
	pchie_pet_hex(st->head, 32, hx);
	pchie_pet_hex(st->prev_head, 32, ph);
	bool ok =
		pchie_buf_printf(out, "PET-STATE 1\nsitting %llu\nlinked %s %s verified %s\n", (unsigned long long)st->sitting,
						 st->linked ? "yes" : "no", st->linked ? ph : "-", st->prev_verified ? "yes" : "no");
	if(st->has_valence)
		ok = ok && pchie_buf_printf(out, "mood valence %d %s\n", st->valence, entry_state(true, st->valence_decided));
	else
		ok = ok && pchie_buf_append_str(out, "mood valence unset\n");
	if(st->has_arousal)
		ok = ok && pchie_buf_printf(out, "mood arousal %d %s\n", st->arousal, entry_state(true, st->arousal_decided));
	else
		ok = ok && pchie_buf_append_str(out, "mood arousal unset\n");
	size_t set = 0;
	for(size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i)
		if(st->has_emotion[i])
		{
			++set;
			ok =
				ok && pchie_buf_printf(out, "emotion %s %u\n", pchie_pillars_emotion_name(i), (unsigned)st->emotion[i]);
		}
	if(!set) ok = ok && pchie_buf_append_str(out, "emotion none set\n");
	ok = ok && pchie_buf_printf(out, "memory %zu\nneeds %s\njournal %zu %s\n", st->memory_entries, PCHIE_PET_NEEDS_TODO,
								st->records, hx);
	return ok;
}

void pchie_pet_state_print(const pchie_pet_state *st, FILE *f)
{
	char hx[65];
	pchie_pet_hex(st->head, 32, hx);
	fprintf(f, "  ---- state, read from the seat's pillars (sitting %llu) ----\n", (unsigned long long)st->sitting);
	if(!st->has_valence && !st->has_arousal)
		fprintf(f, "  mood     unset\n");
	else if(st->valence == 0 && st->arousal == 0 && !st->valence_decided && !st->arousal_decided)
		fprintf(f, "  mood     Neutral, undecided (valence 0 and arousal 0, proposed, not decided)\n");
	else
		fprintf(f, "  mood     valence %d (%s), arousal %d (%s)\n", st->valence,
				entry_state(st->has_valence, st->valence_decided), st->arousal,
				entry_state(st->has_arousal, st->arousal_decided));
	size_t set = 0;
	for(size_t i = 0; i < PCHIE_EMOTION_COUNT; ++i)
		if(st->has_emotion[i])
		{
			if(!set) fprintf(f, "  emotion ");
			fprintf(f, " %s %u;", pchie_pillars_emotion_name(i), (unsigned)st->emotion[i]);
			++set;
		}
	if(set)
		fprintf(f, "\n");
	else
		fprintf(f, "  emotion  all %d categories not set (nothing derives them yet)\n", PCHIE_EMOTION_COUNT);
	fprintf(f, "  needs    %s\n", PCHIE_PET_NEEDS_TODO);
	fprintf(f, "  memory   %zu entries\n", st->memory_entries);
	if(st->linked)
	{
		char ph[65];
		pchie_pet_hex(st->prev_head, 32, ph);
		fprintf(f, "  linked   to sitting %llu, head %.16s... (%s)\n", (unsigned long long)(st->sitting - 1), ph,
				st->prev_verified ? "its journal file recomputes to it"
								  : "its journal file is missing, so the link is unchecked and sealed as unverified");
	}
	fprintf(f, "  journal  %zu records, head %s\n", st->records, hx);
}