/* Bolt PCHIE (C port) - C1 run close protocol and generation publication.
 * See include/pchie_c/run_close.h for the contract. MIT License. */
#include "pchie_c/run_close.h"
#include "pchie_c/sha256.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

static bool dir_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void rc_err(const char **err, const char *msg)
{
	if(err) *err = msg;
}

/* ---- shared file helpers ---- */
static bool read_file_bytes(const char *path, uint8_t **out, size_t *n, size_t cap)
{
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	uint8_t *buf = (uint8_t *)malloc(cap + 1);
	if(!buf)
	{
		fclose(f);
		return false;
	}
	size_t got = fread(buf, 1, cap + 1, f);
	bool bad = ferror(f) != 0 || got > cap;
	fclose(f);
	if(bad)
	{
		free(buf);
		return false;
	}
	*out = buf;
	*n = got;
	return true;
}
static bool file_exists(const char *path)
{
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	fclose(f);
	return true;
}
static void joinp(char *out, size_t cap, const char *dir, const char *name)
{
	size_t dl = strlen(dir);
	snprintf(out, cap, "%s%s%s", dir, (dl && dir[dl - 1] != '/') ? "/" : "", name);
}
/* E-003: directory sync failure is reported, not swallowed, and
 * propagates at the call sites. E-002: the Windows branch performs the
 * real directory flush (a directory handle opened with
 * FILE_FLAG_BACKUP_SEMANTICS, then FlushFileBuffers) instead of the
 * former no-op. Windows verification is BLOCKED on this bench (no
 * Windows host); the POSIX path is byte-identical in behavior. */
static bool fsync_dir(const char *path)
{
#ifndef _WIN32
	int fd = open(path, O_RDONLY);
	if(fd < 0) return false;
	bool ok = fsync(fd) == 0;
	close(fd);
	return ok;
#else
	HANDLE h = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
						   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
	if(h == INVALID_HANDLE_VALUE) return false;
	bool ok = FlushFileBuffers(h) != 0;
	CloseHandle(h);
	return ok;
#endif
}

/* ---- session ---- */
bool pchie_run_session_open(pchie_run_session *s,
							const char *chainfile_path,
							const pchie_ratchet_genesis *genesis,
							const char **err)
{
	memset(s, 0, sizeof *s);
	if(!chainfile_path || !chainfile_path[0] || strlen(chainfile_path) >= sizeof s->chainfile_path)
	{
		rc_err(err, "run session: bad chain file path");
		return false;
	}
	snprintf(s->chainfile_path, sizeof s->chainfile_path, "%s", chainfile_path);
	if(!pchie_chain_init_ratchet(&s->chain, genesis, err)) return false;
	pchie_chain_head(&s->chain, s->genesis_head);
	if(!pchie_ratchet_file_writer_open(&s->writer, chainfile_path, &s->chain, err))
	{
		pchie_chain_destroy(&s->chain);
		return false;
	}
	s->writer_open = 1;
	return true;
}
void pchie_run_session_genesis_head(const pchie_run_session *s, uint8_t out[32]) { memcpy(out, s->genesis_head, 32); }
bool pchie_run_session_bind(pchie_run_session *s, const pchie_manifest *m, const char **err)
{
	if(!s->writer_open || s->closed)
	{
		rc_err(err, "run session: not open");
		return false;
	}
	if(s->bound)
	{
		rc_err(err, "run session: already bound");
		return false;
	}
	const pchie_manifest_field *f = pchie_manifest_get(m, PCHIE_MF_JOURNAL_GENESIS_HEAD);
	if(!f || f->len != 32 || memcmp(f->data, s->genesis_head, 32) != 0)
	{
		rc_err(err, "run session: manifest JOURNAL_GENESIS_HEAD does not match this session's genesis head");
		return false;
	}
	if(!pchie_manifest_check_complete(m, err)) return false;
	/* Owned copy via the canonical serialization round trip. */
	pchie_bytebuf ser = {0};
	pchie_manifest_init(&s->manifest);
	if(!pchie_manifest_serialize(m, &ser, err) || !pchie_manifest_parse(ser.p, ser.n, &s->manifest, err))
	{
		pchie_bytes_free(&ser);
		pchie_manifest_free(&s->manifest);
		return false;
	}
	pchie_bytes_free(&ser);
	if(!pchie_manifest_digest_full(&s->manifest, s->manifest_full_digest, err))
	{
		pchie_manifest_free(&s->manifest);
		return false;
	}
	pchie_chain_record rec;
	rec.kind = PCHIE_REC_CUSTOM;
	rec.payload = s->manifest_full_digest;
	rec.payload_len = 32;
	if(!pchie_ratchet_file_writer_append(&s->writer, &rec, err))
	{
		pchie_manifest_free(&s->manifest);
		return false;
	}
	s->bound = 1;
	return true;
}
bool pchie_run_session_append(pchie_run_session *s, const pchie_chain_record *r, const char **err)
{
	if(!s->writer_open || s->closed)
	{
		rc_err(err, "run session: journal is frozen or not open");
		return false;
	}
	if(!s->bound)
	{
		rc_err(err, "run session: append before binding is refused (bind the manifest first)");
		return false;
	}
	return pchie_ratchet_file_writer_append(&s->writer, r, err);
}
bool pchie_run_session_set_source_diff(pchie_run_session *s, const char *path, const char **err)
{
	if(!path || !path[0] || strlen(path) >= sizeof s->source_diff_path)
	{
		rc_err(err, "run session: bad source diff path");
		return false;
	}
	if(s->closed)
	{
		rc_err(err, "run session: already closed");
		return false;
	}
	snprintf(s->source_diff_path, sizeof s->source_diff_path, "%s", path);
	return true;
}
static char *prov_dup(const char *p)
{
	const size_t n = strlen(p) + 1;
	char *q = (char *)malloc(n);
	if(q) memcpy(q, p, n);
	return q;
}
static void prov_clear(pchie_run_session *s)
{
	if(s->prov_untracked)
	{
		for(size_t i = 0; i < s->prov_n_untracked; ++i)
		{
			free((void *)s->prov_untracked[i].rel_path);
			free((void *)s->prov_untracked[i].abs_path);
		}
		free(s->prov_untracked);
		s->prov_untracked = NULL;
	}
	s->prov_n_untracked = 0;
	s->prov_capture_path[0] = 0;
	s->prov_diff_path[0] = 0;
	s->prov_executable_path[0] = 0;
	s->prov_registered = 0;
}
bool pchie_run_session_set_source_provenance(pchie_run_session *s,
											 const pchie_source_provenance *prov,
											 const char **err)
{
	if(s->closed)
	{
		rc_err(err, "run session: already closed");
		return false;
	}
	if(!prov || !prov->capture_path || !prov->capture_path[0] ||
	   strlen(prov->capture_path) >= sizeof s->prov_capture_path || !prov->diff_path || !prov->diff_path[0] ||
	   strlen(prov->diff_path) >= sizeof s->prov_diff_path || (prov->n_untracked && !prov->untracked) ||
	   (prov->executable_path && strlen(prov->executable_path) >= sizeof s->prov_executable_path))
	{
		rc_err(err, "run session: bad source provenance registration (C1-R01)");
		return false;
	}
	prov_clear(s);
	if(prov->n_untracked)
	{
		s->prov_untracked = (pchie_source_file *)calloc(prov->n_untracked, sizeof *s->prov_untracked);
		if(!s->prov_untracked)
		{
			rc_err(err, "run session: out of memory (C1-R01)");
			return false;
		}
		s->prov_n_untracked = prov->n_untracked;
		for(size_t i = 0; i < prov->n_untracked; ++i)
		{
			if(!prov->untracked[i].rel_path || !prov->untracked[i].abs_path)
			{
				prov_clear(s);
				rc_err(err, "run session: bad untracked entry in the provenance registration (C1-R01)");
				return false;
			}
			char *rel = prov_dup(prov->untracked[i].rel_path);
			char *abs = prov_dup(prov->untracked[i].abs_path);
			if(!rel || !abs)
			{
				free(rel);
				free(abs);
				prov_clear(s);
				rc_err(err, "run session: out of memory (C1-R01)");
				return false;
			}
			s->prov_untracked[i].rel_path = rel;
			s->prov_untracked[i].abs_path = abs;
		}
	}
	snprintf(s->prov_capture_path, sizeof s->prov_capture_path, "%s", prov->capture_path);
	snprintf(s->prov_diff_path, sizeof s->prov_diff_path, "%s", prov->diff_path);
	if(prov->executable_path)
		snprintf(s->prov_executable_path, sizeof s->prov_executable_path, "%s", prov->executable_path);
	s->prov_registered = 1;
	return true;
}
bool pchie_run_session_close(pchie_run_session *s,
							 const uint8_t *salt,
							 size_t salt_len,
							 bool have_salt,
							 const uint8_t result_digest[32],
							 const char *result_id,
							 uint32_t completion_status,
							 const pchie_ed_key *key,
							 const char *role,
							 const pchie_trust_policy *pol,
							 uint64_t signed_unix,
							 pchie_receipt *out_receipt,
							 uint8_t sig[64],
							 const char **err)
{
	if(!s->writer_open || s->closed)
	{
		rc_err(err, "run session: not open");
		return false;
	}
	if(!s->bound)
	{
		rc_err(err, "run session: cannot close an unbound session");
		return false;
	}
	/* Dirty-tree rule (P2-PROV-DIRTYTREE), enforced before any mutation. */
	const pchie_manifest_field *df = pchie_manifest_get(&s->manifest, PCHIE_MF_CODE_DIRTY);
	int dirty = (df && df->len == 1 && df->data[0] != 0) ? 1 : 0;
	uint8_t diff_digest[32];
	memset(diff_digest, 0, sizeof diff_digest);
	if(dirty && !s->source_diff_path[0])
	{
		rc_err(err, "run session: the manifest declares a dirty tree but no source diff was supplied; "
					"refusing to close (P2-PROV-DIRTYTREE)");
		return false;
	}
	if(!dirty && s->source_diff_path[0])
	{
		rc_err(err, "run session: a source diff was supplied for a clean-tree run; provenance is inconsistent");
		return false;
	}
	if(dirty)
	{
		uint64_t dsz = 0;
		if(!pchie_manifest_hash_file(s->source_diff_path, diff_digest, &dsz, err)) return false;
	}
	/* C1-R01 complete source provenance, also enforced before any mutation. A manifest
	 * that commits to a source capture cannot close without the registration, and the
	 * registration must re-verify at completion: the archive still hashes to the
	 * committed digest and is internally consistent, a rebuild from the registered
	 * inputs reproduces the committed digest (the source did not move after capture),
	 * and the executable still hashes to the committed EXECUTABLE_SHA256. */
	const pchie_manifest_field *capf = pchie_manifest_get(&s->manifest, PCHIE_MF_SOURCE_CAPTURE_SHA256);
	if(capf && !s->prov_registered)
	{
		rc_err(err, "run session: the manifest commits to a source capture but no source provenance "
					"was registered; refusing to close (C1-R01)");
		return false;
	}
	if(s->prov_registered)
	{
		if(!capf || capf->len != 32)
		{
			rc_err(err, "run session: source provenance was registered but the manifest carries no "
						"SOURCE_CAPTURE_SHA256; provenance is inconsistent (C1-R01)");
			return false;
		}
		const char *verr = NULL;
		if(!pchie_source_capture_verify(s->prov_capture_path, capf->data, &verr))
		{
			rc_err(err, verr ? verr : "run session: source capture verification failed (C1-R01)");
			return false;
		}
		uint8_t rebuilt[32];
		const bool rb = pchie_source_capture_rebuild_digest(s->prov_diff_path, s->prov_untracked, s->prov_n_untracked,
															rebuilt, &verr);
		if(!rb || memcmp(rebuilt, capf->data, 32) != 0)
		{
			rc_err(err, (!rb && verr) ? verr
									  : "run session: the source inputs changed after capture; the capture "
										"no longer describes the source that produced this run (C1-R01)");
			return false;
		}
		const pchie_manifest_field *exf = pchie_manifest_get(&s->manifest, PCHIE_MF_EXECUTABLE_SHA256);
		if(!exf || exf->len != 32 || !s->prov_executable_path[0])
		{
			rc_err(err, "run session: source provenance requires the manifest EXECUTABLE_SHA256 and a "
						"registered executable (C1-R01)");
			return false;
		}
		uint8_t exd[32];
		uint64_t exsz = 0;
		if(!pchie_manifest_hash_file(s->prov_executable_path, exd, &exsz, err)) return false;
		if(memcmp(exd, exf->data, 32) != 0)
		{
			rc_err(err, "run session: the executable changed after capture; its digest no longer matches "
						"the manifest (C1-R01)");
			return false;
		}
	}
	/* Terminal commit record: the pre-close head and length, the completion
	 * status, the manifest digest, and the source-diff digest. */
	uint8_t pre_head[32];
	pchie_chain_head(&s->chain, pre_head);
	uint64_t pre_len = (uint64_t)pchie_chain_length(&s->chain);
	uint8_t payload[PCHIE_PCLOSE_PAYLOAD_LEN];
	memcpy(payload, PCHIE_PCLOSE_MAGIC, 8);
	memcpy(payload + 8, pre_head, 32);
	for(int i = 0; i < 8; ++i)
		payload[40 + i] = (uint8_t)(pre_len >> (56 - 8 * i));
	payload[48] = (uint8_t)(completion_status >> 24);
	payload[49] = (uint8_t)(completion_status >> 16);
	payload[50] = (uint8_t)(completion_status >> 8);
	payload[51] = (uint8_t)completion_status;
	memcpy(payload + 52, s->manifest_full_digest, 32);
	memcpy(payload + 84, diff_digest, 32);
	pchie_chain_record rec;
	rec.kind = PCHIE_REC_COMMIT;
	rec.payload = payload;
	rec.payload_len = sizeof payload;
	if(!pchie_ratchet_file_writer_append(&s->writer, &rec, err)) return false;
	/* Freeze: no further appends, and the file is complete on disk before the
	 * receipt producer re-reads it. A close failure (flush, sync, or fclose)
	 * fails the session close: no receipt is signed over a chain file whose
	 * final state is not durable (E-004). */
	if(!pchie_ratchet_file_writer_close(&s->writer))
	{
		s->writer_open = 0;
		rc_err(err, "run session: chain file close failed");
		return false;
	}
	s->writer_open = 0;
	s->closed = 1;
	if(pol)
	{
		return pchie_receipt_close_and_sign2(out_receipt, sig, &s->manifest, s->chainfile_path, salt, salt_len,
											 have_salt, result_digest, result_id, completion_status, key, role, pol,
											 signed_unix, err);
	}
	char policy_id[128] = "";
	const char *pid = NULL;
	size_t pid_len = 0;
	if(pchie_manifest_get_str(&s->manifest, PCHIE_MF_TRUST_POLICY_ID, &pid, &pid_len) && pid_len < sizeof policy_id)
	{
		memcpy(policy_id, pid, pid_len);
		policy_id[pid_len] = 0;
	}
	return pchie_receipt_close_and_sign(out_receipt, sig, &s->manifest, s->chainfile_path, salt, salt_len, have_salt,
										result_digest, result_id, completion_status, key, role, policy_id, signed_unix,
										err);
}
void pchie_run_session_free(pchie_run_session *s)
{
	if(!s) return;
	if(s->writer_open)
	{
		pchie_ratchet_file_writer_close(&s->writer);
		s->writer_open = 0;
	}
	if(s->bound) pchie_manifest_free(&s->manifest);
	prov_clear(s);
	pchie_chain_destroy(&s->chain);
	memset(s, 0, sizeof *s);
}

/* ---- generation publication (C1-A02) ---- */
static bool valid_generation_id(const char *id)
{
	if(!id || !id[0] || id[0] == '.') return false;
	if(strlen(id) > PCHIE_GENERATION_ID_MAX_LEN) return false;
	for(const char *p = id; *p; ++p)
	{
		char c = *p;
		bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
				  c == '_';
		if(!ok) return false;
		if(c == '.' && p[1] == '.') return false;
	}
	return true;
}
static const char *const BUNDLE_MEMBERS[5] = {"manifest.pcmf", "journal.chainfile", "result.bin", "receipt.pcrc",
											  "receipt.sig"};

/* E-009: verify through pchie_verify_bundle2 when a current policy is
 * supplied, so a present-day authorization failure fails the overall
 * verdict (see receipt.c); otherwise the historical-only v1 check. */
static bool verify_maybe_current(const char *bundle_dir,
								 const pchie_trust_policy *pol,
								 const pchie_trust_policy *current_pol,
								 const char *profile,
								 const uint8_t *salt,
								 size_t salt_len,
								 bool have_salt,
								 pchie_verify_result *out,
								 const char **err)
{
	if(current_pol)
		return pchie_verify_bundle2(bundle_dir, pol, current_pol, profile, salt, salt_len, have_salt, false, out, err);
	return pchie_verify_bundle(bundle_dir, pol, profile, salt, salt_len, have_salt, false, out, err);
}

static bool publish_generation_impl(const char *root,
									const char *src_dir,
									const char *generation_id,
									const pchie_trust_policy *pol,
									const pchie_trust_policy *current_pol,
									const char *profile,
									const uint8_t *salt,
									size_t salt_len,
									bool have_salt,
									pchie_publish_report *rep,
									const char **err)
{
	if(rep)
	{
		memset(rep, 0, sizeof *rep);
		rep->current_authorization = PCHIE_VC_NA;
	}
	if(!root || !src_dir || !valid_generation_id(generation_id))
	{
		rc_err(err, "publish: bad root, source directory, or generation id");
		return false;
	}
	if(!pol)
	{
		rc_err(err, "publish: a parsed trust policy is required");
		return false;
	}
	char gens_dir[1200], gen_dir[1200], staging[1200], cur_path[1200];
	joinp(gens_dir, sizeof gens_dir, root, "generations");
	joinp(gen_dir, sizeof gen_dir, gens_dir, generation_id);
	joinp(cur_path, sizeof cur_path, root, "CURRENT");
	if(file_exists(gen_dir))
	{
		rc_err(err, "publish: this generation id is already published; duplicate or conflicting "
					"publication under one id is refused");
		return false;
	}
	if(!pchie_anchor_mkdir_p(root) || !pchie_anchor_mkdir_p(gens_dir))
	{
		rc_err(err, "publish: cannot create the publication root");
		return false;
	}
	/* Staging name carries a nonce so a retry after an interrupted attempt
	 * never collides with the orphan it left behind. */
	/* D-005: the nonce counter is a C11 atomic (the tree's own idiom, see
	 * gate.c), so two threads in one process never draw the same nonce
	 * from shared mutable state. Cross-process separation still comes
	 * from the pid term below; the publication root's single-writer
	 * contract is stated in run_close.h. */
	static atomic_uint counter = 0;
	uint8_t nonce[8];
	{
		const unsigned drawn = atomic_fetch_add_explicit(&counter, 1u, memory_order_relaxed) + 1u;
		uint64_t mix = (uint64_t)(uintptr_t)&counter ^ ((uint64_t)drawn << 32);
#ifndef _WIN32
		mix ^= (uint64_t)getpid() << 16;
#endif
		for(int i = 0; i < 8; ++i)
		{
			mix ^= mix >> 29;
			mix *= 0xBF58476D1CE4E5B9ull;
			nonce[i] = (uint8_t)(mix >> 56);
			mix ^= mix >> 32;
		}
	}
	char nonce_hex[17];
	pchie_hex(nonce, 8, nonce_hex);
	{
		char name[512];
		if(snprintf(name, sizeof name, ".staging-%s-%s", generation_id, nonce_hex) >= (int)sizeof name)
		{
			rc_err(err, "publish: staging directory name too long");
			return false;
		}
		joinp(staging, sizeof staging, root, name);
	}
	if(rep) snprintf(rep->staging_dir, sizeof rep->staging_dir, "%s", staging);
	if(!pchie_anchor_mkdir_p(staging))
	{
		rc_err(err, "publish: cannot create the staging directory");
		return false;
	}
	/* Stage every member by durable write. Optional provenance members (the C1
	 * dirty-tree diff; the C1-R01 source capture) are staged, verified, and
	 * re-read-compared exactly like the required members when present. */
	const char *members[7];
	int nmembers = 0;
	for(int i = 0; i < 5; ++i)
		members[nmembers++] = BUNDLE_MEMBERS[i];
	static const char *const OPTIONAL_MEMBERS[2] = {"source-diff.patch", "source-capture.bin"};
	for(int i = 0; i < 2; ++i)
	{
		char src[1200];
		joinp(src, sizeof src, src_dir, OPTIONAL_MEMBERS[i]);
		if(file_exists(src)) members[nmembers++] = OPTIONAL_MEMBERS[i];
	}
	for(int i = 0; i < nmembers; ++i)
	{
		const char *member = members[i];
		char src[1200], dst[1200];
		joinp(src, sizeof src, src_dir, member);
		joinp(dst, sizeof dst, staging, member);
		uint8_t *buf = NULL;
		size_t n = 0;
		const char *werr = "";
		if(!read_file_bytes(src, &buf, &n, 67108864) || !pchie_anchor_durable_write(dst, (const char *)buf, n, &werr))
		{
			free(buf);
			rc_err(err, "publish: cannot stage a bundle member (the staging directory is left as evidence)");
			return false;
		}
		free(buf);
	}
	if(!fsync_dir(staging))
	{
		rc_err(err, "publish: cannot synchronize the staging directory");
		return false;
	}
	/* Verify the STAGED copy, not the source: what is published is what was
	 * checked. */
	pchie_verify_result vr;
	if(!verify_maybe_current(staging, pol, current_pol, profile, salt, salt_len, have_salt, &vr, err))
	{
		if(rep)
		{
			rep->verify = vr;
			rep->current_authorization = vr.current_authorization;
		}
		rc_err(err, "publish: staged bundle failed verification; nothing was published");
		return false;
	}
	if(rep)
	{
		rep->verify = vr;
		rep->current_authorization = vr.current_authorization;
	}
	if(strcmp(vr.verdict, "PASS") != 0)
	{
		rc_err(err, "publish: staged bundle did not verify PASS; nothing was published");
		return false;
	}
	/* Re-read every staged member and compare it against its source member. */
	for(int i = 0; i < nmembers; ++i)
	{
		const char *member = members[i];
		char src[1200], dst[1200];
		joinp(src, sizeof src, src_dir, member);
		joinp(dst, sizeof dst, staging, member);
		uint8_t *a = NULL, *b = NULL;
		size_t na = 0, nb = 0;
		bool ok = read_file_bytes(src, &a, &na, 67108864) && read_file_bytes(dst, &b, &nb, 67108864) && na == nb &&
				  (na == 0 || memcmp(a, b, na) == 0);
		free(a);
		free(b);
		if(!ok)
		{
			rc_err(err, "publish: a staged member differs from its source on re-read; nothing was published");
			return false;
		}
	}
	/* Atomic publication: rename the verified generation into place, then
	 * record it as current. */
	if(rename(staging, gen_dir) != 0)
	{
		rc_err(err, "publish: cannot move the staged generation into place");
		return false;
	}
	if(!fsync_dir(gens_dir))
	{
		rc_err(err, "publish: generation is in place but its directory could not be synchronized");
		return false;
	}
	{
		char cur[256];
		int cn = snprintf(cur, sizeof cur, "%s\n", generation_id);
		const char *werr = "";
		if(cn < 0 || (size_t)cn >= sizeof cur || !pchie_anchor_durable_write(cur_path, cur, (size_t)cn, &werr))
		{
			rc_err(err, "publish: generation is in place but CURRENT could not be recorded");
			return false;
		}
	}
	if(!fsync_dir(root))
	{
		rc_err(err, "publish or adopt: CURRENT is recorded but the root directory could not be synchronized");
		return false;
	}
	if(rep) snprintf(rep->generation_dir, sizeof rep->generation_dir, "%s", gen_dir);
	return true;
}
bool pchie_bundle_publish_generation(const char *root,
									 const char *src_dir,
									 const char *generation_id,
									 const pchie_trust_policy *pol,
									 const char *profile,
									 const uint8_t *salt,
									 size_t salt_len,
									 bool have_salt,
									 pchie_publish_report *rep,
									 const char **err)
{
	return publish_generation_impl(root, src_dir, generation_id, pol, NULL, profile, salt, salt_len, have_salt, rep,
								   err);
}
bool pchie_bundle_publish_generation2(const char *root,
									  const char *src_dir,
									  const char *generation_id,
									  const pchie_trust_policy *pol,
									  const pchie_trust_policy *current_pol,
									  const char *profile,
									  const uint8_t *salt,
									  size_t salt_len,
									  bool have_salt,
									  pchie_publish_report *rep,
									  const char **err)
{
	return publish_generation_impl(root, src_dir, generation_id, pol, current_pol, profile, salt, salt_len, have_salt,
								   rep, err);
}
bool pchie_bundle_read_current(const char *root, char *out, size_t cap, const char **err)
{
	char cur_path[1200];
	joinp(cur_path, sizeof cur_path, root, "CURRENT");
	uint8_t *buf = NULL;
	size_t n = 0;
	if(!read_file_bytes(cur_path, &buf, &n, 4096))
	{
		rc_err(err, "publish: no CURRENT generation recorded");
		return false;
	}
	/* GZ-002: validate the raw byte sequence before any C-string
	 * treatment. The on-disk format is exactly one generation id and
	 * one trailing newline; an embedded NUL, extra content, or an
	 * overlong id is malformed state and fails closed, never a
	 * silently truncated id. */
	if(n && buf[n - 1] == '\n') --n;
	bool malformed = (n == 0 || n >= cap || n > PCHIE_GENERATION_ID_MAX_LEN);
	for(size_t i = 0; !malformed && i < n; ++i)
		if(buf[i] == 0) malformed = true;
	if(!malformed)
	{
		buf[n] = 0; /* read_file_bytes allocates cap + 1, so this is in bounds */
		if(!valid_generation_id((const char *)buf)) malformed = true;
	}
	if(malformed)
	{
		free(buf);
		rc_err(err, "publish: CURRENT is malformed");
		return false;
	}
	memcpy(out, buf, n);
	out[n] = 0;
	free(buf);
	return true;
}
bool pchie_bundle_resolve_current(const char *root, char *out_dir, size_t cap, const char **err)
{
	char id[256];
	if(!pchie_bundle_read_current(root, id, sizeof id, err)) return false;
	if(!valid_generation_id(id))
	{
		rc_err(err, "publish: CURRENT names a malformed generation id");
		return false;
	}
	char gens_dir[1200], gen_dir[1200];
	joinp(gens_dir, sizeof gens_dir, root, "generations");
	joinp(gen_dir, sizeof gen_dir, gens_dir, id);
	if(!dir_exists(gen_dir))
	{
		rc_err(err, "publish: CURRENT names a generation that does not exist on disk");
		return false;
	}
	if(strlen(gen_dir) >= cap)
	{
		rc_err(err, "publish: generation path too long");
		return false;
	}
	snprintf(out_dir, cap, "%s", gen_dir);
	return true;
}
static bool adopt_generation_impl(const char *root,
								  const char *generation_id,
								  const pchie_trust_policy *pol,
								  const pchie_trust_policy *current_pol,
								  const char *profile,
								  const uint8_t *salt,
								  size_t salt_len,
								  bool have_salt,
								  pchie_publish_report *rep,
								  const char **err)
{
	if(rep)
	{
		memset(rep, 0, sizeof *rep);
		rep->current_authorization = PCHIE_VC_NA;
	}
	if(!root || !valid_generation_id(generation_id))
	{
		rc_err(err, "adopt: bad root or generation id (C1-R06)");
		return false;
	}
	if(!pol)
	{
		rc_err(err, "adopt: a parsed trust policy is required (C1-R06)");
		return false;
	}
	char gens_dir[1200], gen_dir[1200], cur_path[1200];
	joinp(gens_dir, sizeof gens_dir, root, "generations");
	joinp(gen_dir, sizeof gen_dir, gens_dir, generation_id);
	joinp(cur_path, sizeof cur_path, root, "CURRENT");
	if(!dir_exists(gen_dir))
	{
		rc_err(err, "adopt: the named generation does not exist on disk (C1-R06)");
		return false;
	}
	/* Never displace a verified incumbent: when CURRENT names a different generation
	 * that exists and verifies PASS, adoption is refused outright. A CURRENT that is
	 * missing, malformed, or names a generation that fails verification is exactly the
	 * corruption this recovery path exists to repair. */
	char cur_id[256];
	if(pchie_bundle_read_current(root, cur_id, sizeof cur_id, NULL) && valid_generation_id(cur_id) &&
	   strcmp(cur_id, generation_id) != 0)
	{
		char other[1200];
		joinp(other, sizeof other, gens_dir, cur_id);
		if(dir_exists(other))
		{
			pchie_verify_result vr;
			if(verify_maybe_current(other, pol, current_pol, profile, salt, salt_len, have_salt, &vr, NULL) &&
			   strcmp(vr.verdict, "PASS") == 0)
			{
				rc_err(err, "adopt: CURRENT already names a different generation that verifies PASS; "
							"adoption never displaces a verified incumbent (C1-R06)");
				return false;
			}
		}
	}
	pchie_verify_result vr;
	if(!verify_maybe_current(gen_dir, pol, current_pol, profile, salt, salt_len, have_salt, &vr, err))
	{
		if(rep)
		{
			rep->verify = vr;
			rep->current_authorization = vr.current_authorization;
		}
		rc_err(err, "adopt: the named generation failed verification; it cannot become the "
					"incumbent (C1-R06)");
		return false;
	}
	if(rep)
	{
		rep->verify = vr;
		rep->current_authorization = vr.current_authorization;
	}
	if(strcmp(vr.verdict, "PASS") != 0)
	{
		rc_err(err, "adopt: the named generation did not verify PASS; it cannot become the "
					"incumbent (C1-R06)");
		return false;
	}
	char cur[256];
	const int cn = snprintf(cur, sizeof cur, "%s\n", generation_id);
	const char *werr = "";
	if(cn < 0 || (size_t)cn >= sizeof cur || !pchie_anchor_durable_write(cur_path, cur, (size_t)cn, &werr))
	{
		rc_err(err, "adopt: the generation verifies but CURRENT could not be recorded (C1-R06)");
		return false;
	}
	if(!fsync_dir(root))
	{
		rc_err(err, "publish or adopt: CURRENT is recorded but the root directory could not be synchronized");
		return false;
	}
	if(rep) snprintf(rep->generation_dir, sizeof rep->generation_dir, "%s", gen_dir);
	return true;
}
bool pchie_bundle_adopt_generation(const char *root,
								   const char *generation_id,
								   const pchie_trust_policy *pol,
								   const char *profile,
								   const uint8_t *salt,
								   size_t salt_len,
								   bool have_salt,
								   pchie_publish_report *rep,
								   const char **err)
{
	return adopt_generation_impl(root, generation_id, pol, NULL, profile, salt, salt_len, have_salt, rep, err);
}
bool pchie_bundle_adopt_generation2(const char *root,
									const char *generation_id,
									const pchie_trust_policy *pol,
									const pchie_trust_policy *current_pol,
									const char *profile,
									const uint8_t *salt,
									size_t salt_len,
									bool have_salt,
									pchie_publish_report *rep,
									const char **err)
{
	return adopt_generation_impl(root, generation_id, pol, current_pol, profile, salt, salt_len, have_salt, rep, err);
}
int pchie_bundle_orphaned_staging(const char *root)
{
#ifndef _WIN32
	DIR *d = opendir(root);
	if(!d) return -1;
	int count = 0;
	struct dirent *e;
	while((e = readdir(d)) != NULL)
		if(strncmp(e->d_name, ".staging-", 9) == 0) ++count;
	closedir(d);
	return count;
#else
	(void)root;
	return -1;
#endif
}
