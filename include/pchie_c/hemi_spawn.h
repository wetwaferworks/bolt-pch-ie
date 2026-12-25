/* Bolt PCHIE (C port) - starting a helper program without a shell. Port of Spawn.h.
 *
 * The hemispheres tool asks Mjolnir's mj_hemi for every keep-or-roll-back decision. The
 * program and its arguments are passed as a list, never as one command line for a shell, so
 * a path or a note cannot run anything: no quoting, no %VAR%, no $(...), no ;, & or |. On
 * Windows the program is started with CreateProcessW by its full path (no search), and each
 * argument is quoted the way the C runtime reads it back. Elsewhere it is posix_spawn with an
 * argv array. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_HEMI_SPAWN_H
#define PCHIE_C_HEMI_SPAWN_H
#define PCHIE_HEMI_SPAWN_MIN_CAP 64
#include "pchie_c/common.h"

/* Runs argv[0] with the arguments argv[1..argc), waits, and returns its exit code; 127 when it
 * could not be started (or argc is 0, or an argument is not valid UTF-8). */
int pchie_run_program(const char *const *argv, size_t argc);

/* The Windows command line run_program builds, as UTF-16 code units (exposed for the tests).
 * *out is malloc'd (NUL-terminated, *out_len units without the NUL); free it. ok as in C++. */
bool pchie_windows_command_line(const char *const *argv, size_t argc, uint16_t **out, size_t *out_len);
/* The same with explicit byte lengths (an argument holding a NUL byte is refused, as in C++). */
bool pchie_windows_command_line_n(
	const char *const *argv, const size_t *lens, size_t argc, uint16_t **out, size_t *out_len);

/* A path given on the command line: not empty, at most 1024 bytes, no control characters, and
 * none of the characters Windows refuses in a path (" < > | ? *). len lets a NUL be checked. */
bool pchie_path_ok(const char *p, size_t len, pchie_err *why);

#endif
