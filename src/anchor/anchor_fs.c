/* Crash-safe writes and an exclusive writer claim for key and witness state.
 * No flock: O_CREAT|O_EXCL claim, temp+fsync+rename, O_APPEND appends. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "pchie_c/anchor.h"
#include "pchie_c/stream_auth.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#endif
#include "pchie_c/posix_compat.h"
#ifndef O_BINARY
#define O_BINARY 0
#endif
#define PCHIE_O_BINARY O_BINARY

#if defined(_WIN32)
/* Open an exclusive new lock file that other processes may still rename or
 * delete. Recovery quarantines a stale claim by renaming it, and the D-006
 * checks do the same by hand; the default Windows share mode refuses that
 * while the handle is open. */
static int open_lock_excl(const char *path, int flags)
{
	(void)flags;
	HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
						   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_NEW,
						   FILE_ATTRIBUTE_NORMAL, NULL);
	if(h == INVALID_HANDLE_VALUE)
	{
		const DWORD e = GetLastError();
		errno = (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) ? EEXIST : EACCES;
		return -1;
	}
	const int fd = _open_osfhandle((intptr_t)h, _O_RDWR | _O_BINARY);
	if(fd < 0) CloseHandle(h);
	return fd;
}
#else
static int open_lock_excl(const char *path, int flags)
{
	return open(path, flags, 0600);
}
#endif
static const char *seterr(const char **err, const char *m)
{
	if(err) *err = m;
	return m;
}

static bool unique_suffix(char *out, size_t cap, const char **err)
{
	uint8_t r[12];
	if(!pchie_os_random_bytes(r, sizeof r))
	{
		seterr(err, "no OS random bytes for a temp file name");
		return false;
	}
	static const char *d = "0123456789abcdef";
	int n = snprintf(out, cap, ".tmp.%ld.", (long)getpid());
	if(n < 0 || (size_t)n >= cap) return false;
	if(cap - (size_t)n < 25) return false;
	char *p = out + n;
	for(int i = 0; i < 12; ++i)
	{
		*p++ = d[r[i] >> 4];
		*p++ = d[r[i] & 15];
	}
	*p = 0;
	return true;
}

static bool replace_file(const char *tmp, const char *path)
{
#if defined(_WIN32)
	/* Windows rename() will not replace an existing file (E-001). */
	return MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
	return rename(tmp, path) == 0;
#endif
}

static bool write_all_fd(int fd, const char *data, size_t n)
{
	size_t off = 0;
	while(off < n)
	{
		const ssize_t w = write(fd, data + off, n - off);
		if(w < 0 && errno == EINTR) continue;
		if(w <= 0) return false;
		off += (size_t)w;
	}
	return true;
}

bool pchie_anchor_durable_write(const char *path, const char *data, size_t n, const char **err)
{
	if(!path)
	{
		seterr(err, "write fail");
		return false;
	}
	if(!data) data = "";
	char suf[64];
	if(!unique_suffix(suf, sizeof suf, err)) return false;
	char tmp[1088];
	if(snprintf(tmp, sizeof tmp, "%s%s", path, suf) >= (int)sizeof tmp)
	{
		seterr(err, "write fail");
		return false;
	}
	const int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | PCHIE_O_BINARY, 0600);
	if(fd < 0)
	{
		seterr(err, "cannot create temp");
		return false;
	}
	bool ok = write_all_fd(fd, data, n) && fsync(fd) == 0;
	ok = (close(fd) == 0) && ok;
	if(!ok || !replace_file(tmp, path))
	{
		unlink(tmp);
		seterr(err, "write fail");
		return false;
	}
	char parent[1024];
	const char *slash = strrchr(path, '/');
	if(!slash)
		snprintf(parent, sizeof parent, ".");
	else
	{
		size_t pl = (size_t)(slash - path);
		if(pl == 0) pl = 1; /* "/" */
		if(pl >= sizeof parent)
		{
			/* A parent longer than the buffer used to be cut short and the cut path
			 * opened instead; refuse rather than sync some other directory. */
			seterr(err, "write fail: parent directory path too long");
			return false;
		}
		memcpy(parent, path, pl);
		parent[pl] = 0;
		if(slash == path) memcpy(parent, "/", 2);
	}
#if defined(_WIN32)
	/* Windows cannot open a directory with open(); CreateFile with backup semantics can. */
	HANDLE dh = CreateFileA(parent, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
						   NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
	if(dh == INVALID_HANDLE_VALUE)
	{
		seterr(err, "write fail: cannot open parent directory for sync");
		return false;
	}
	const bool dsync_ok = FlushFileBuffers(dh) != 0;
	CloseHandle(dh);
	if(!dsync_ok)
	{
		seterr(err, "write fail: directory sync failed");
		return false;
	}
	return true;
#else
	const int dfd = open(parent, O_RDONLY | O_CLOEXEC);
	if(dfd < 0)
	{
		/* GZ-001: the rename has completed, so the file is in place, but
		 * the directory sync that makes the rename itself durable could
		 * not even be attempted. A completed rename is not a verified
		 * durable commit: report the write as failed, and leave the file
		 * in place for inspection rather than unlinking it. */
		seterr(err, "write fail: cannot open parent directory for sync");
		return false;
	}
	/* E-003: a directory sync failure is a durability failure of this
	 * write, not a silent best-effort skip: report it as one. */
	const bool dsync_ok = fsync(dfd) == 0;
	close(dfd);
	if(!dsync_ok)
	{
		seterr(err, "write fail: directory sync failed");
		return false;
	}
	return true;
#endif
}

bool pchie_anchor_durable_append(const char *path, const char *data, size_t n, const char **err)
{
	if(!path)
	{
		seterr(err, "append fail");
		return false;
	}
	if(!data) data = "";
	const int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | PCHIE_O_BINARY, 0600);
	if(fd < 0)
	{
		seterr(err, "cannot open for append");
		return false;
	}
	bool ok = write_all_fd(fd, data, n) && fsync(fd) == 0;
	ok = (close(fd) == 0) && ok;
	if(!ok)
	{
		seterr(err, "append fail");
		return false;
	}
	return true;
}

bool pchie_anchor_lock_acquire(pchie_anchor_lock *lk, const char *path, char *err, size_t err_cap)
{
	if(!lk || !path) return false;
	memset(lk, 0, sizeof *lk);
	lk->fd = -1;
	if(strlen(path) >= sizeof lk->path)
	{
		if(err && err_cap) snprintf(err, err_cap, "cannot open lock %s", path);
		return false;
	}
	memcpy(lk->path, path, strlen(path) + 1);
	/* Read and write: release reads the stamp back through this same handle to
	 * prove the claim at the path is still this one. A write-only handle cannot
	 * be read on Windows, so the lock used to stay behind after release. */
	const int fd = open_lock_excl(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | PCHIE_O_BINARY);
	if(fd < 0)
	{
		if(err && err_cap)
		{
			if(errno == EEXIST)
				snprintf(err, err_cap, "%s", PCHIE_ANCHOR_BUSY);
			else
				snprintf(err, err_cap, "cannot open lock %s", path);
		}
		return false;
	}
	lk->fd = fd;
	/* Stamp the claim with the holder's identity (C1, C1-A01): a lock left behind by a crash
	 * must be distinguishable from a live writer's lock, which is what makes transactional
	 * recovery possible without weakening the claim while the holder lives. Best effort: an
	 * unstamped lock is treated as held by an unknown holder, never as stale. */
	{
		char host[128];
		host[0] = 0;
#if !defined(_WIN32)
		if(gethostname(host, sizeof host - 1) != 0) snprintf(host, sizeof host, "?");
		host[sizeof host - 1] = 0;
#else
		snprintf(host, sizeof host, "?");
#endif
		uint8_t r[8];
		unsigned long long nonce = 0;
		if(pchie_os_random_bytes(r, sizeof r))
			for(int i = 0; i < 8; ++i)
				nonce = (nonce << 8) | (unsigned long long)r[i];
		char stamp[256];
		const int sn = snprintf(stamp, sizeof stamp, "pid=%ld host=%s nonce=%016llx\n", (long)getpid(), host, nonce);
		if(sn > 0)
		{
			/* E-003: the stamp write and its sync are part of acquiring the
			 * claim; if either fails the claim is not held, so fail the
			 * acquire and leave no claim file behind. */
			const ssize_t w = write(fd, stamp, (size_t)sn);
			if(w != (ssize_t)sn || fsync(fd) != 0)
			{
				close(fd);
				lk->fd = -1;
				unlink(path);
				lk->path[0] = 0;
				if(err && err_cap) snprintf(err, err_cap, "cannot stamp lock %s", path);
				return false;
			}
		}
	}
	return true;
}

#if defined(_WIN32)
/* D-006, Windows form: extract the nonce field from a lock stamp buffer. */
static bool stamp_nonce(const char *buf, char *out, size_t cap)
{
	const char *p = strstr(buf, "nonce=");
	if(!p) return false;
	p += 6;
	size_t i = 0;
	while(p[i] && p[i] != '\n' && p[i] != ' ' && i + 1 < cap)
	{
		out[i] = p[i];
		++i;
	}
	out[i] = 0;
	return i > 0;
}
#endif

void pchie_anchor_lock_release(pchie_anchor_lock *lk)
{
	if(!lk) return;
	/* D-006: unlink only the file this handle actually acquired. If the
	 * claim at the path is a different file now (the held claim was
	 * quarantined and a new holder acquired the same path), releasing the
	 * old handle must not remove the new holder's live claim. */
	bool may_unlink = false;
	if(lk->fd >= 0 && lk->path[0])
	{
#if defined(_WIN32)
		/* No inode identity on this platform: compare the stamped nonce
		 * read back through the held handle against the nonce of the file
		 * currently at the path. */
		char held[256] = {0}, current[256] = {0};
		if(lseek(lk->fd, 0, SEEK_SET) == 0)
		{
			const ssize_t hn = read(lk->fd, held, sizeof held - 1);
			if(hn > 0) held[hn] = 0;
		}
		const int cfd = open(lk->path, O_RDONLY | O_CLOEXEC);
		if(cfd >= 0)
		{
			const ssize_t cn = read(cfd, current, sizeof current - 1);
			if(cn > 0) current[cn] = 0;
			close(cfd);
		}
		char nonce_held[32] = {0}, nonce_current[32] = {0};
		may_unlink = stamp_nonce(held, nonce_held, sizeof nonce_held) &&
					 stamp_nonce(current, nonce_current, sizeof nonce_current) &&
					 strcmp(nonce_held, nonce_current) == 0;
#else
		struct stat held_st, path_st;
		may_unlink = fstat(lk->fd, &held_st) == 0 && stat(lk->path, &path_st) == 0 &&
					 held_st.st_dev == path_st.st_dev && held_st.st_ino == path_st.st_ino;
#endif
	}
	if(lk->fd >= 0)
	{
		close(lk->fd);
		lk->fd = -1;
	}
	if(lk->path[0] && may_unlink) unlink(lk->path);
	lk->path[0] = 0;
}
