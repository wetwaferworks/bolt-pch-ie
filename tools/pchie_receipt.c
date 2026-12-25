/* Bolt PCHIE (C port) - P2 receipt producer (schema PCRC/1).
 *
 * Subcommands:
 *   keygen --out KEYFILE --role ROLE [--pub PUBFILE]
 *       Generate an Ed25519 signing key. Refuses to write a secret key inside
 *       a git working tree (keys live outside models and repositories, packet
 *       Section 3) and refuses to overwrite an existing file. Prints the key
 *       ID and paths only, never key material.
 *   sign --bundle ROOT --generation ID --manifest FILE --journal FILE --result FILE
 *        --key KEYFILE --role ROLE [--policy FILE | --policy-id ID]
 *        --status CLEAN|ABORTED|INCOMPLETE
 *        [--salt-file FILE] [--signed-unix N] [--source-diff FILE]
 *       Close the run: build the completed-experiment receipt over the
 *       manifest and journal, sign it, and publish the bundle as a
 *       GENERATION under the bundle root (C1-A02: staged, verified as
 *       staged, re-read member by member, then renamed into
 *       <root>/generations/<id> with <root>/CURRENT updated; see
 *       run_close.h). With --policy FILE the parsed trust policy's canonical
 *       digest is bound into the receipt (C1-A04); --policy-id alone keeps
 *       the P2 form. --source-diff FILE is published as the bundle member
 *       source-diff.patch for dirty-tree runs whose journal carries a
 *       PCLOSE/1 terminal record committing to its digest.
 *   show --bundle DIR
 *       Parse and print the bundle's receipt fields. DIR is a bundle or
 *       generation directory.
 *
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/common.h"
#include "pchie_c/receipt.h"
#include "pchie_c/run_close.h"
#include "pchie_c/run_manifest.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#include <windows.h>
#endif

static const char *argval(int argc, char **argv, const char *name)
{
	for(int i = 1; i + 1 < argc; ++i)
		if(strcmp(argv[i], name) == 0) return argv[i + 1];
	return NULL;
}

/* True when any ancestor directory of path (starting at its directory part)
 * contains a .git entry: the packet's key discipline keeps secret keys out of
 * repositories. */
static bool path_in_git_tree(const char *path)
{
#ifndef _WIN32
	char dir[1024];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if(slash)
		*slash = 0;
	else
		snprintf(dir, sizeof dir, ".");
	if(dir[0] == 0) snprintf(dir, sizeof dir, "/");
	for(;;)
	{
		char probe[1100];
		snprintf(probe, sizeof probe, "%s/.git", dir);
		struct stat st;
		if(stat(probe, &st) == 0) return true;
		if(strcmp(dir, "/") == 0) return false;
		char *s = strrchr(dir, '/');
		if(!s) return false;
		if(s == dir)
			snprintf(dir, sizeof dir, "/");
		else
			*s = 0;
	}
#else
	/* E-012: the ancestor walk for Windows paths (backslash separators,
	 * drive root), so keygen's git-tree refusal can fire on Windows too.
	 * Verification BLOCKED (no Windows host on this bench). */
	char dir[1024];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '\\');
	char *fwd = strrchr(dir, '/');
	if(fwd && (!slash || fwd > slash)) slash = fwd;
	if(slash)
		*slash = 0;
	else
		snprintf(dir, sizeof dir, ".");
	if(dir[0] == 0) snprintf(dir, sizeof dir, "\\");
	for(;;)
	{
		char probe[1100];
		snprintf(probe, sizeof probe, "%s\\.git", dir);
		struct stat st;
		if(stat(probe, &st) == 0) return true;
		/* The drive root (for example C:\\) or a bare root ends the walk. */
		if((dir[0] && dir[1] == ':' && dir[2] == '\\' && dir[3] == 0) || strcmp(dir, "\\") == 0) return false;
		char *s = strrchr(dir, '\\');
		char *f2 = strrchr(dir, '/');
		if(f2 && (!s || f2 > s)) s = f2;
		if(!s) return false;
		if(s == dir)
			snprintf(dir, sizeof dir, "\\");
		else if(s == dir + 2 && dir[1] == ':')
			s[1] = 0; /* keep the drive root, C:\\ */
		else
			*s = 0;
	}
#endif
}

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

/* Durable write: temp file in the same directory, fsync, rename, directory
 * fsync (best effort). Mirrors the anchor's durable-write discipline. */
static bool durable_write(const char *path, const uint8_t *data, size_t n)
{
#ifndef _WIN32
	char tmp[1200];
	snprintf(tmp, sizeof tmp, "%s.tmp-%ld", path, (long)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0644);
	if(fd < 0) return false;
	size_t off = 0;
	while(off < n)
	{
		ssize_t w = write(fd, data + off, n - off);
		if(w <= 0)
		{
			close(fd);
			unlink(tmp);
			return false;
		}
		off += (size_t)w;
	}
	if(fsync(fd) != 0)
	{
		/* E-003: sync failure is operation failure; do not rename a payload
		 * whose bytes may not be durable. */
		close(fd);
		unlink(tmp);
		return false;
	}
	if(close(fd) != 0)
	{
		unlink(tmp);
		return false;
	}
	if(rename(tmp, path) != 0)
	{
		unlink(tmp);
		return false;
	}
	return true;
#else
	/* E-002: the Windows branch takes the POSIX shape (temp file in the
	 * same directory, write, _commit, close, replace) instead of the
	 * former plain overwrite, which could leave a torn file after a
	 * crash. The replace step uses MoveFileExA with REPLACE_EXISTING and
	 * WRITE_THROUGH, the tree's own Windows replace pattern
	 * (pet_session.c replace_file). Verification BLOCKED (no Windows
	 * host on this bench). */
	char tmp[1200];
	snprintf(tmp, sizeof tmp, "%s.tmp-%ld", path, (long)_getpid());
	FILE *f = fopen(tmp, "wbx");
	if(!f) return false;
	bool ok = fwrite(data, 1, n, f) == n;
	if(ok) ok = fflush(f) == 0 && _commit(_fileno(f)) == 0;
	if(fclose(f) != 0) ok = false;
	if(!ok)
	{
		remove(tmp);
		return false;
	}
	if(!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
	{
		remove(tmp);
		return false;
	}
	return true;
#endif
}
static bool mkdir_p_local(const char *path)
{
#ifndef _WIN32
	char tmp[1200];
	snprintf(tmp, sizeof tmp, "%s", path);
	for(char *p = tmp + 1; *p; ++p)
	{
		if(*p == '/')
		{
			*p = 0;
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	if(mkdir(tmp, 0755) != 0)
	{
		struct stat st;
		return stat(tmp, &st) == 0 && S_ISDIR(st.st_mode);
	}
	return true;
#else
	(void)path;
	return false;
#endif
}
static bool copy_file_durable(const char *src, const char *dst)
{
	if(strcmp(src, dst) == 0) return true;
	uint8_t *buf = NULL;
	size_t n = 0;
	if(!read_file_bytes(src, &buf, &n, 67108864)) return false;
	bool ok = durable_write(dst, buf, n);
	free(buf);
	return ok;
}
static void joinp(char *out, size_t cap, const char *dir, const char *name)
{
	size_t dl = strlen(dir);
	snprintf(out, cap, "%s%s%s", dir, (dl && dir[dl - 1] != '/') ? "/" : "", name);
}

static int cmd_keygen(int argc, char **argv)
{
	const char *out = argval(argc, argv, "--out");
	const char *role = argval(argc, argv, "--role");
	const char *pub = argval(argc, argv, "--pub");
	if(!out || !role)
	{
		fprintf(stderr, "usage: pchie_receipt keygen --out KEYFILE --role ROLE [--pub PUBFILE]\n");
		return 6;
	}
	if(path_in_git_tree(out))
	{
		fprintf(stderr, "keygen: refusing to write a secret key inside a git working tree: %s\n", out);
		return 6;
	}
	const char *err = "";
	pchie_ed_key k;
	if(!pchie_ed_key_generate(&k, &err))
	{
		fprintf(stderr, "keygen: %s\n", err);
		return 6;
	}
	if(!pchie_ed_key_write(out, &k, role, &err))
	{
		fprintf(stderr, "keygen: %s\n", err);
		pchie_ed_key_free(&k);
		return 6;
	}
	if(pub && !pchie_ed_pub_write(pub, k.pub, role, &err))
	{
		fprintf(stderr, "keygen: %s\n", err);
		pchie_ed_key_free(&k);
		return 6;
	}
	printf("key_id=%s\nrole=%s\nkey_file=%s\n", k.key_id, role, out);
	if(pub) printf("pub_file=%s\n", pub);
	pchie_ed_key_free(&k);
	return 0;
}

static int cmd_sign(int argc, char **argv)
{
	const char *bundle = argval(argc, argv, "--bundle");
	const char *generation = argval(argc, argv, "--generation");
	const char *mpath = argval(argc, argv, "--manifest");
	const char *jpath = argval(argc, argv, "--journal");
	const char *rpath = argval(argc, argv, "--result");
	const char *kpath = argval(argc, argv, "--key");
	const char *role = argval(argc, argv, "--role");
	const char *policy_id = argval(argc, argv, "--policy-id");
	const char *policy_file = argval(argc, argv, "--policy");
	const char *status_s = argval(argc, argv, "--status");
	const char *saltf = argval(argc, argv, "--salt-file");
	const char *when_s = argval(argc, argv, "--signed-unix");
	const char *diff_path = argval(argc, argv, "--source-diff");
	if(!bundle || !generation || !mpath || !jpath || !rpath || !kpath || !role || !status_s)
	{
		fprintf(stderr, "usage: pchie_receipt sign --bundle ROOT --generation ID --manifest FILE --journal FILE "
						"--result FILE --key KEYFILE --role ROLE [--policy FILE | --policy-id ID] --status "
						"CLEAN|ABORTED|INCOMPLETE [--salt-file FILE] [--signed-unix N] [--source-diff FILE]\n");
		return 6;
	}
	uint32_t status = 0;
	if(strcmp(status_s, "CLEAN") == 0)
		status = PCHIE_RC_STATUS_CLEAN;
	else if(strcmp(status_s, "ABORTED") == 0)
		status = PCHIE_RC_STATUS_ABORTED;
	else if(strcmp(status_s, "INCOMPLETE") == 0)
		status = PCHIE_RC_STATUS_INCOMPLETE;
	else
	{
		fprintf(stderr, "sign: unknown status %s\n", status_s);
		return 6;
	}
	const char *err = "";
	pchie_manifest m;
	if(!pchie_manifest_read_file(mpath, &m, &err))
	{
		fprintf(stderr, "sign: manifest: %s\n", err);
		return 6;
	}
	pchie_ed_key k;
	char krole[64] = "";
	if(!pchie_ed_key_read(kpath, &k, krole, sizeof krole, &err))
	{
		fprintf(stderr, "sign: key: %s\n", err);
		pchie_manifest_free(&m);
		return 6;
	}
	if(strcmp(krole, role) != 0)
	{
		fprintf(stderr, "sign: key file role '%s' does not match --role '%s'\n", krole, role);
		pchie_ed_key_free(&k);
		pchie_manifest_free(&m);
		return 6;
	}
	pchie_trust_policy pol;
	int have_pol = 0;
	if(policy_file)
	{
		if(!pchie_trust_policy_read_file(policy_file, &pol, &err))
		{
			fprintf(stderr, "sign: policy: %s\n", err);
			pchie_ed_key_free(&k);
			pchie_manifest_free(&m);
			return 6;
		}
		have_pol = 1;
	}
	uint8_t salt[64];
	size_t salt_len = 0;
	bool have_salt = false;
	if(saltf)
	{
		uint8_t *sb = NULL;
		size_t sn = 0;
		if(!read_file_bytes(saltf, &sb, &sn, 64) || sn == 0)
		{
			fprintf(stderr, "sign: cannot read salt file\n");
			if(have_pol) pchie_trust_policy_free(&pol);
			pchie_ed_key_free(&k);
			pchie_manifest_free(&m);
			return 6;
		}
		memcpy(salt, sb, sn);
		salt_len = sn;
		have_salt = true;
		free(sb);
	}
	uint8_t result_digest[32];
	uint64_t rsz = 0;
	if(!pchie_manifest_hash_file(rpath, result_digest, &rsz, &err))
	{
		fprintf(stderr, "sign: result: %s\n", err);
		if(have_pol) pchie_trust_policy_free(&pol);
		pchie_ed_key_free(&k);
		pchie_manifest_free(&m);
		return 6;
	}
	const char *result_id = strrchr(rpath, '/');
	result_id = result_id ? result_id + 1 : rpath;
	uint64_t when = when_s ? strtoull(when_s, NULL, 10) : (uint64_t)time(NULL);
	pchie_receipt r;
	uint8_t sig[64];
	bool signed_ok;
	if(have_pol)
	{
		signed_ok = pchie_receipt_close_and_sign2(&r, sig, &m, jpath, salt, salt_len, have_salt, result_digest,
												  result_id, status, &k, role, &pol, when, &err);
	}
	else
	{
		signed_ok = pchie_receipt_close_and_sign(&r, sig, &m, jpath, salt, salt_len, have_salt, result_digest,
												 result_id, status, &k, role, policy_id ? policy_id : "", when, &err);
	}
	if(!signed_ok)
	{
		fprintf(stderr, "sign: %s\n", err);
		if(have_pol) pchie_trust_policy_free(&pol);
		pchie_ed_key_free(&k);
		pchie_manifest_free(&m);
		return 2;
	}
	if(!have_pol)
	{
		fprintf(stderr, "sign: no --policy file supplied; generation publication requires a parsed trust policy "
						"(the receipt was signed but nothing was published)\n");
		pchie_receipt_free(&r);
		pchie_ed_key_free(&k);
		pchie_manifest_free(&m);
		return 6;
	}
	/* Stage the source members, then publish by generation (C1-A02). */
	char stage[1200];
	snprintf(stage, sizeof stage, "%s/.receipt-stage-%ld", bundle,
			 (long)
#ifndef _WIN32
				 getpid()
#else
				 0
#endif
	);
	if(!mkdir_p_local(stage))
	{
		fprintf(stderr, "sign: cannot create staging area %s\n", stage);
		goto fail6;
	}
	pchie_bytebuf ser;
	pchie_bytes_init(&ser);
	if(!pchie_receipt_serialize(&r, &ser, &err))
	{
		fprintf(stderr, "sign: %s\n", err);
		pchie_bytes_free(&ser);
		goto fail6;
	}
	char dst[1200];
	joinp(dst, sizeof dst, stage, "manifest.pcmf");
	if(!copy_file_durable(mpath, dst))
	{
		fprintf(stderr, "sign: cannot stage manifest.pcmf\n");
		pchie_bytes_free(&ser);
		goto fail6;
	}
	joinp(dst, sizeof dst, stage, "journal.chainfile");
	if(!copy_file_durable(jpath, dst))
	{
		fprintf(stderr, "sign: cannot stage journal.chainfile\n");
		pchie_bytes_free(&ser);
		goto fail6;
	}
	joinp(dst, sizeof dst, stage, "result.bin");
	if(!copy_file_durable(rpath, dst))
	{
		fprintf(stderr, "sign: cannot stage result.bin\n");
		pchie_bytes_free(&ser);
		goto fail6;
	}
	joinp(dst, sizeof dst, stage, "receipt.pcrc");
	if(!durable_write(dst, ser.p, ser.n))
	{
		fprintf(stderr, "sign: cannot stage receipt.pcrc\n");
		pchie_bytes_free(&ser);
		goto fail6;
	}
	pchie_bytes_free(&ser);
	joinp(dst, sizeof dst, stage, "receipt.sig");
	if(!durable_write(dst, sig, 64))
	{
		fprintf(stderr, "sign: cannot stage receipt.sig\n");
		goto fail6;
	}
	if(diff_path)
	{
		joinp(dst, sizeof dst, stage, "source-diff.patch");
		if(!copy_file_durable(diff_path, dst))
		{
			fprintf(stderr, "sign: cannot stage source-diff.patch\n");
			goto fail6;
		}
	}
	{
		char profile[128] = "";
		const char *pf = NULL;
		size_t pfl = 0;
		if(pchie_manifest_get_str(&m, PCHIE_MF_PROFILE, &pf, &pfl) && pfl < sizeof profile)
		{
			memcpy(profile, pf, pfl);
			profile[pfl] = 0;
		}
		pchie_publish_report rep;
		if(!pchie_bundle_publish_generation(bundle, stage, generation, &pol, profile, salt, salt_len, have_salt, &rep,
											&err))
		{
			fprintf(stderr, "sign: publish: %s\n", err);
			goto fail6;
		}
		uint8_t rd[32];
		char rdh[65], th[65];
		pchie_receipt_digest(&r, rd, &err);
		pchie_hex(rd, 32, rdh);
		uint8_t term[32];
		pchie_receipt_get_sha256(&r, PCHIE_RC_TERMINAL_JOURNAL_HEAD, term);
		pchie_hex(term, 32, th);
		uint64_t cnt = 0;
		pchie_receipt_get_u64(&r, PCHIE_RC_RECORD_COUNT, &cnt);
		printf("receipt_digest=%s\nterminal_head=%s\nrecord_count=%llu\nkey_id=%s\ngeneration=%s\ngeneration_dir=%s\n",
			   rdh, th, (unsigned long long)cnt, k.key_id, generation, rep.generation_dir);
	}
	pchie_receipt_free(&r);
	pchie_trust_policy_free(&pol);
	pchie_ed_key_free(&k);
	pchie_manifest_free(&m);
	return 0;
fail6:
	pchie_receipt_free(&r);
	if(have_pol) pchie_trust_policy_free(&pol);
	pchie_ed_key_free(&k);
	pchie_manifest_free(&m);
	return 6;
}

static int cmd_show(int argc, char **argv)
{
	const char *bundle = argval(argc, argv, "--bundle");
	if(!bundle)
	{
		fprintf(stderr, "usage: pchie_receipt show --bundle DIR\n");
		return 6;
	}
	char rp[1200];
	joinp(rp, sizeof rp, bundle, "receipt.pcrc");
	uint8_t *raw = NULL;
	size_t n = 0;
	if(!read_file_bytes(rp, &raw, &n, 262144))
	{
		fprintf(stderr, "show: cannot read receipt.pcrc\n");
		return 6;
	}
	const char *err = "";
	pchie_receipt r;
	if(!pchie_receipt_parse(raw, n, &r, &err))
	{
		fprintf(stderr, "show: %s\n", err);
		free(raw);
		return 2;
	}
	free(raw);
	for(size_t i = 0; i < r.n; ++i)
	{
		const pchie_receipt_field *f = &r.fields[i];
		printf("%s=", pchie_receipt_field_name(f->tag));
		if(f->type == PCHIE_RT_STR)
			printf("%.*s", (int)f->len, (const char *)f->data);
		else if(f->type == PCHIE_RT_SHA256)
		{
			char h[65];
			pchie_hex(f->data, 32, h);
			printf("%s", h);
		}
		else if(f->type == PCHIE_RT_U64)
		{
			uint64_t v = 0;
			pchie_receipt_get_u64(&r, f->tag, &v);
			printf("%llu", (unsigned long long)v);
		}
		else if(f->type == PCHIE_RT_U32)
		{
			uint32_t v = 0;
			pchie_receipt_get_u32(&r, f->tag, &v);
			printf("%u", v);
		}
		printf("\n");
	}
	uint8_t rd[32];
	char rdh[65];
	if(pchie_receipt_digest(&r, rd, &err))
	{
		pchie_hex(rd, 32, rdh);
		printf("receipt_digest=%s\n", rdh);
	}
	pchie_receipt_free(&r);
	return 0;
}

int main(int argc, char **argv)
{
	if(argc < 2)
	{
		fprintf(stderr, "usage: pchie_receipt <keygen|sign|show> ...\n");
		return 6;
	}
	if(strcmp(argv[1], "keygen") == 0) return cmd_keygen(argc, argv);
	if(strcmp(argv[1], "sign") == 0) return cmd_sign(argc, argv);
	if(strcmp(argv[1], "show") == 0) return cmd_show(argc, argv);
	fprintf(stderr, "pchie_receipt: unknown subcommand %s\n", argv[1]);
	return 6;
}
